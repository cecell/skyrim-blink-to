#include "Jump.h"

#include "Parse.h"
#include "Places.h"

#include <chrono>

namespace Jump
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using Parse::EqualsNoCase;
		using Parse::Trim;
		using namespace std::chrono_literals;

		constexpr float      kCellSize = 4096.0f;
		constexpr float      kAboveGround = 40.0f;     // "a few units above" the ground
		constexpr float      kGridStep = 128.0f;       // spacing of the spots tried around the center
		constexpr float      kRayTop = 50000.0f;       // above the highest ground in any worldspace
		constexpr float      kRayBottom = -50000.0f;
		constexpr float      kMinNormalZ = 0.7f;       // walkable: up to about 45 degrees
		constexpr float      kClearance = 70.0f;       // room around the spot at body height
		constexpr auto       kSettle = 1500ms;         // after the cell attaches, for objects' collision to load
		constexpr auto       kStable = 500ms;          // and no new 3D loaded for this long
		constexpr auto       kSettleMax = 8s;
		constexpr auto       kLoadTimeout = 60s;
		constexpr auto       kLandTimeout = 30s;
		constexpr RE::FormID kTamriel = 0x3C;

		void Print(std::string_view a_line)
		{
			SKSE::log::info("{}", a_line);
			if (auto* console = RE::ConsoleLog::GetSingleton()) {
				const std::string line{ a_line };
				console->Print("%s", line.c_str());
			}
		}

		// The flag tgm toggles.
		bool& GodMode()
		{
			static REL::Relocation<bool*> flag{ RELOCATION_ID(517711, 404238) };
			return *flag;
		}

		RE::TESWorldSpace* FindWorld(std::string_view a_text)
		{
			if (const auto id = Parse::FormId(a_text)) {
				if (auto* world = RE::TESForm::LookupByID<RE::TESWorldSpace>(*id)) {
					return world;
				}
			}
			for (auto* world : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESWorldSpace>()) {
				const auto* edid = world ? world->GetFormEditorID() : nullptr;
				if (edid && EqualsNoCase(edid, a_text)) {
					return world;
				}
			}
			return nullptr;
		}

		RE::TESObjectCELL* FindCell(std::string_view a_text)
		{
			if (const auto id = Parse::FormId(a_text)) {
				if (auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(*id)) {
					return cell;
				}
			}
			// Interior cells are all in the data handler's list, and keep their editor IDs.
			for (auto* cell : RE::TESDataHandler::GetSingleton()->interiorCells) {
				const auto* edid = cell ? cell->GetFormEditorID() : nullptr;
				if (edid && EqualsNoCase(edid, a_text)) {
					return cell;
				}
			}
			// Exterior cells by editor ID: the game's editor-ID map, as coc uses it.
			return RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(a_text);
		}

		std::string Name(const RE::TESForm* a_form)
		{
			const auto* edid = a_form->GetFormEditorID();
			const auto* name = a_form->GetName();
			auto        text = edid && *edid ? std::string{ edid } : std::format("{:08X}", a_form->GetFormID());
			if (name && *name) {
				text += std::format(" \"{}\"", name);
			}
			return text;
		}

		// Runs a console command line (cow, coc) as the console would.
		void RunConsole(const std::string& a_line)
		{
			const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::Script>();
			auto*      script = factory ? factory->Create() : nullptr;
			if (!script) {
				Print(std::format("jumpto: couldn't run '{}'", a_line));
				return;
			}
			script->SetCommand(a_line);
			script->CompileAndRun(RE::PlayerCharacter::GetSingleton());
			delete script;
		}

		// ---------- finding the spot ----------

		struct Hit
		{
			RE::NiPoint3   pos;
			float          normalZ{ 0 };
			RE::COL_LAYER  layer{ RE::COL_LAYER::kUnidentified };
		};

		// The first thing a ray hits that the player would collide with (the player itself excluded,
		// since the ray uses the player's own collision group).
		std::optional<Hit> Ray(RE::bhkWorld* a_world, const RE::CFilter& a_filter, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
		{
			const float     scale = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(a_from * scale);
			pick.rayInput.to = RE::hkVector4(a_to * scale);
			pick.rayInput.filterInfo = a_filter;
			{
				const RE::BSReadLockGuard lock{ a_world->worldLock };
				a_world->PickObject(pick);
			}
			if (!pick.rayOutput.HasHit()) {
				return std::nullopt;
			}
			return Hit{ a_from + (a_to - a_from) * pick.rayOutput.hitFraction, pick.rayOutput.normal.quad.m128_f32[2],
				pick.rayOutput.rootCollidable->GetCollisionLayer() };
		}

		// Nothing within reach around the spot at body height: not wedged against a wall, rock or tree.
		bool Open(RE::bhkWorld* a_world, const RE::CFilter& a_filter, const RE::NiPoint3& a_ground)
		{
			constexpr float kDiagonal = 0.7071f;
			constexpr std::array<std::pair<float, float>, 8> kDirections{ { { 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f },
				{ kDiagonal, kDiagonal }, { kDiagonal, -kDiagonal }, { -kDiagonal, kDiagonal }, { -kDiagonal, -kDiagonal } } };
			for (const float height : { 60.0f, 120.0f }) {
				const RE::NiPoint3 from{ a_ground.x, a_ground.y, a_ground.z + height };
				for (const auto& [dx, dy] : kDirections) {
					if (Ray(a_world, a_filter, from, from + RE::NiPoint3{ dx * kClearance, dy * kClearance, 0 })) {
						return false;
					}
				}
			}
			return true;
		}

		std::string_view LayerName(RE::COL_LAYER a_layer)
		{
			switch (a_layer) {
			case RE::COL_LAYER::kTerrain:
				return "the ground";
			case RE::COL_LAYER::kGround:
				return "the ground";
			case RE::COL_LAYER::kStatic:
			case RE::COL_LAYER::kAnimStatic:
				return "a structure";
			case RE::COL_LAYER::kTrees:
				return "a tree";
			default:
				return "an object";
			}
		}

		// Puts the player a few units above the highest ground of the open spot nearest the cell's
		// center: spots on a 128-unit grid, nearest first; at each, the first surface a ray from far
		// above meets (the highest one there) must be walkable, not a tree, and have room around it.
		void PlaceInExterior(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, std::int32_t a_x, std::int32_t a_y)
		{
			auto* world = a_cell->GetbhkWorld();
			if (!world) {
				Print("jumpto: the cell has no collision loaded; staying where the game put you");
				return;
			}
			RE::CFilter filter;
			a_player->GetCollisionFilterInfo(filter);

			const float        minX = static_cast<float>(a_x) * kCellSize;
			const float        minY = static_cast<float>(a_y) * kCellSize;
			const RE::NiPoint3 center{ minX + kCellSize / 2, minY + kCellSize / 2, 0 };
			std::vector<RE::NiPoint3> spots;
			for (float x = minX + kGridStep / 2; x < minX + kCellSize; x += kGridStep) {
				for (float y = minY + kGridStep / 2; y < minY + kCellSize; y += kGridStep) {
					spots.push_back({ x, y, 0 });
				}
			}
			std::ranges::sort(spots, {}, [&](const RE::NiPoint3& a_spot) { return a_spot.GetSquaredDistance(center); });

			std::optional<Hit> chosen;
			std::optional<Hit> nearest;  // fallback: the highest ground of the spot nearest the center
			for (const auto& spot : spots) {
				const auto hit = Ray(world, filter, { spot.x, spot.y, kRayTop }, { spot.x, spot.y, kRayBottom });
				if (!hit) {
					continue;
				}
				if (!nearest) {
					nearest = hit;
				}
				if (hit->layer != RE::COL_LAYER::kTrees && hit->normalZ >= kMinNormalZ && Open(world, filter, hit->pos)) {
					chosen = hit;
					break;
				}
			}
			const bool open = chosen.has_value();
			if (!chosen) {
				chosen = nearest;
			}
			if (!chosen) {
				Print("jumpto: no ground found in the cell; staying where the game put you");
				return;
			}

			auto       pos = chosen->pos;
			const bool water = a_cell->cellFlags.all(RE::TESObjectCELL::Flag::kHasWater) && a_cell->GetExteriorWaterHeight() > pos.z;
			if (water) {
				pos.z = a_cell->GetExteriorWaterHeight();
			}
			pos.z += kAboveGround;
			a_player->SetPosition(pos, true);

			const auto distance = std::hypot(pos.x - center.x, pos.y - center.y);
			Print(std::format("jumpto: placed {:.0f} units from the cell's center, on {} at {:.0f}, {:.0f}, {:.0f}{}",
				distance, water ? "the water" : LayerName(chosen->layer), pos.x, pos.y, pos.z,
				open ? "" : " (no open spot found; this is the highest point nearest the center)"));
		}

		// ---------- the jump, frame by frame ----------

		enum class Phase
		{
			Entering,  // another worldspace: waiting to arrive at its anchor reference (as a boat or door would)
			Loading,   // waiting for the target cell to attach and its objects' collision to load
			Landing,  // placed; god mode until the player touches the ground
		};

		struct Job
		{
			Phase              phase{ Phase::Loading };
			RE::TESWorldSpace* world{ nullptr };  // exterior target
			std::int32_t       x{ 0 };
			std::int32_t       y{ 0 };
			RE::TESObjectCELL* interior{ nullptr };  // interior target
			std::optional<RE::NiPoint3> exact;       // jumpto back: this spot, not the open-spot search
			std::string        cow;  // exteriors: the in-worldspace move, run once the worldspace is entered
			Clock::time_point  lastReport;
			float              heading{ 0 };
			bool               godBefore{ false };
			Clock::time_point  start;
			Clock::time_point  attachedAt;
			bool               attached{ false };
			std::size_t        loaded3D{ 0 };
			Clock::time_point  loaded3DChanged;
			Clock::time_point  placedAt;
			int                groundedFrames{ 0 };
		};

		std::optional<Job> g_job;

		bool AtTarget(const Job& a_job, RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell)
		{
			if (!a_cell) {
				return false;
			}
			if (a_job.interior) {
				return a_cell == a_job.interior;
			}
			const auto* coords = a_cell->GetCoordinates();
			return coords && a_player->GetWorldspace() == a_job.world && coords->cellX == a_job.x && coords->cellY == a_job.y;
		}

		std::size_t Count3D(const RE::TESObjectCELL* a_cell)
		{
			std::size_t count = 0;
			a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				count += a_ref && a_ref->Is3DLoaded();
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return count;
		}

		void Finish(Job& a_job)
		{
			GodMode() = a_job.godBefore;
			Print(a_job.godBefore ? "jumpto: landed (god mode stays on, as it was before)" : "jumpto: landed; god mode off");
			g_job.reset();
		}

		// Once per game frame while a jump is under way (from the player's update; see Install).
		void Tick()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!g_job || !player) {
				return;
			}
			auto&      job = *g_job;
			const auto now = Clock::now();
			auto*      ui = RE::UI::GetSingleton();
			const bool loadingScreen = ui && ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME);

			// While a jump waits, what the game is doing, every 2 seconds (for diagnosing slow or stuck jumps).
			if (job.phase != Phase::Landing && now - job.lastReport >= 2s) {
				job.lastReport = now;
				const auto* cell = player->GetParentCell();
				const auto* world = player->GetWorldspace();
				const auto  pos = player->GetPosition();
				SKSE::log::info("jumpto: waiting ({}, {:.0f} s): world {:08X}, cell {:08X} {}{}{}, loading screen {}, at {:.0f}, {:.0f}, {:.0f}",
					job.phase == Phase::Entering ? "entering" : "loading", std::chrono::duration<double>(now - job.start).count(),
					world ? world->GetFormID() : 0, cell ? cell->GetFormID() : 0, cell && cell->IsInteriorCell() ? "interior" : "exterior",
					cell && cell->IsAttached() ? " attached" : "", cell && cell->GetbhkWorld() ? " collision" : "", loadingScreen ? "open" : "closed",
					pos.x, pos.y, pos.z);
			}

			if (job.phase == Phase::Entering) {
				// Arrived in the worldspace (at the anchor) and the loading screen is gone: now cow, which
				// works from here. (The anchor sits in the worldspace's persistent cell, so the player's
				// cell may not read as attached.)
				const auto* cell = player->GetParentCell();
				if (cell && !cell->IsInteriorCell() && player->GetWorldspace() == job.world && !loadingScreen) {
					if (!job.attached) {
						job.attached = true;
						job.attachedAt = now;
					}
					if (now - job.attachedAt >= kSettle) {
						SKSE::log::info("jumpto: in {}; moving on to cell {},{}", Name(job.world), job.x, job.y);
						SKSE::GetTaskInterface()->AddTask([command = job.cow] { RunConsole(command); });
						job.phase = Phase::Loading;
						job.attached = false;
						job.start = now;
					}
				} else if (now - job.start >= kLoadTimeout) {
					Print(std::format("jumpto: couldn't enter {} within 60 seconds; staying where the game put you", Name(job.world)));
					job.phase = Phase::Landing;
					job.placedAt = now;
				}
			} else if (job.phase == Phase::Loading) {
				auto* cell = player->GetParentCell();
				if (AtTarget(job, player, cell) && cell->IsAttached() && cell->GetbhkWorld()) {
					const auto count = Count3D(cell);
					if (!job.attached || count != job.loaded3D) {
						if (!job.attached) {
							job.attached = true;
							job.attachedAt = now;
						}
						job.loaded3D = count;
						job.loaded3DChanged = now;
					}
					const bool settled = now - job.attachedAt >= kSettle && now - job.loaded3DChanged >= kStable;
					if (settled || now - job.attachedAt >= kSettleMax) {
						if (job.exact) {
							// A little above the saved spot, so the floor's collision is never above the feet.
							player->SetPosition({ job.exact->x, job.exact->y, job.exact->z + 8.0f }, true);
							player->SetHeading(job.heading);
							Print(std::format("jumpto: back at {:.0f}, {:.0f}, {:.0f}", job.exact->x, job.exact->y, job.exact->z));
						} else if (job.interior) {
							Print(std::format("jumpto: in {}", Name(job.interior)));
						} else {
							PlaceInExterior(player, cell, job.x, job.y);
						}
						job.phase = Phase::Landing;
						job.placedAt = now;
					}
				} else if (now - job.start >= kLoadTimeout) {
					Print("jumpto: the cell didn't load within 60 seconds; staying where the game put you");
					job.phase = Phase::Landing;
					job.placedAt = now;
				}
			} else {
				// Swimming counts as landed: in water the player is never on the ground.
				const auto* state = player->AsActorState();
				const bool  down = !player->IsInMidair() || (state && state->IsSwimming());
				job.groundedFrames = down ? job.groundedFrames + 1 : 0;
				if ((job.groundedFrames >= 5 && now - job.placedAt >= 300ms) || now - job.placedAt >= kLandTimeout) {
					Finish(job);
				}
			}
		}

		// PlayerCharacter::Update, once per frame while the game runs (not while it's paused or loading).
		// A task that re-queued itself every time instead ran in a loop inside one frame: the game froze,
		// and a move to another worldspace waited until the loop stopped.
		struct PlayerUpdate
		{
			static void thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				func(a_this, a_delta);
				if (g_job) {
					Tick();
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// Turns god mode on, moves the player (next frame, outside the console's own command), then
		// follows the jump frame by frame.
		void Start(Job a_job, std::function<void()> a_move)
		{
			a_job.godBefore = g_job ? g_job->godBefore : GodMode();  // a jump during a jump keeps the original state
			a_job.start = Clock::now();
			g_job = a_job;
			GodMode() = true;
			SKSE::GetTaskInterface()->AddTask(std::move(a_move));
		}

		// ---------- locations: where am I, saved jumps ----------

		// A form by plugin + local ID, independent of load order ("" plugin: created at runtime).
		Places::FormRef RefOf(const RE::TESForm* a_form)
		{
			Places::FormRef ref;
			const auto*     edid = a_form->GetFormEditorID();
			ref.editorId = edid ? edid : "";
			if (const auto* file = a_form->GetFile(0)) {
				ref.plugin = file->GetFilename();
				ref.localId = a_form->GetFormID() & (file->IsLight() ? 0xFFFu : 0xFFFFFFu);
			} else {
				ref.localId = a_form->GetFormID();
			}
			return ref;
		}

		// The form a reference points at in this game: by plugin + local ID, else by editor ID.
		template <class T>
		T* Resolve(const Places::FormRef& a_ref)
		{
			if (!a_ref.plugin.empty()) {
				if (auto* form = RE::TESDataHandler::GetSingleton()->LookupForm<T>(a_ref.localId, a_ref.plugin)) {
					return form;
				}
			} else if (auto* form = RE::TESForm::LookupByID<T>(a_ref.localId)) {
				return form;
			}
			if (a_ref.editorId.empty()) {
				return nullptr;
			}
			if constexpr (std::is_same_v<T, RE::TESWorldSpace>) {
				return FindWorld(a_ref.editorId);
			} else {
				return FindCell(a_ref.editorId);
			}
		}

		// "00012345 EditorID", or how the reference reads when its form isn't in this game.
		std::string Describe(const RE::TESForm* a_form, const Places::FormRef& a_ref)
		{
			if (a_form) {
				return a_ref.editorId.empty() ? std::format("{:08X}", a_form->GetFormID()) : std::format("{:08X} {}", a_form->GetFormID(), a_ref.editorId);
			}
			return std::format("not in this game: {:06X} in {}{}", a_ref.localId, a_ref.plugin.empty() ? "(created at runtime)" : a_ref.plugin,
				a_ref.editorId.empty() ? "" : " " + a_ref.editorId);
		}

		Places::Place Here(RE::PlayerCharacter* a_player)
		{
			Places::Place place;
			const auto    pos = a_player->GetPosition();
			auto*         cell = a_player->GetParentCell();
			place.x = pos.x;
			place.y = pos.y;
			place.z = pos.z;
			place.angleZ = a_player->GetAngleZ();
			place.interior = cell->IsInteriorCell();
			place.cell = RefOf(cell);
			if (!place.interior) {
				if (const auto* world = a_player->GetWorldspace()) {
					place.world = RefOf(world);
				}
				const auto* coords = cell->GetCoordinates();
				place.cellX = coords ? coords->cellX : static_cast<std::int32_t>(std::floor(pos.x / kCellSize));
				place.cellY = coords ? coords->cellY : static_cast<std::int32_t>(std::floor(pos.y / kCellSize));
			}
			const auto now = std::chrono::zoned_time{ std::chrono::current_zone(), std::chrono::system_clock::now() };
			place.saved = std::format("{:%Y-%m-%d %H:%M}", now);
			return place;
		}

		// whereami's lines: position, cell (X,Y for exteriors), worldspace.
		void PrintPlace(const Places::Place& a_place)
		{
			Print(std::format("  {:.0f}, {:.0f}, {:.0f}", a_place.x, a_place.y, a_place.z));
			if (a_place.interior) {
				Print(std::format("  cell {}", Describe(Resolve<RE::TESObjectCELL>(a_place.cell), a_place.cell)));
				return;
			}
			Print(std::format("  cell {},{}", a_place.cellX, a_place.cellY));
			// An exterior cell's form exists only while loaded; its editor ID and plugin stay known.
			const auto* cell = a_place.cell.plugin.empty() ? nullptr : RE::TESDataHandler::GetSingleton()->LookupForm(a_place.cell.localId, a_place.cell.plugin);
			Print(std::format("  cell {}", cell ? Describe(cell, a_place.cell) :
			                                      std::format("{:06X} in {}{}", a_place.cell.localId, a_place.cell.plugin, a_place.cell.editorId.empty() ? "" : " " + a_place.cell.editorId)));
			Print(std::format("  world {}", Describe(Resolve<RE::TESWorldSpace>(a_place.world), a_place.world)));
		}

		// The player's position, cell and worldspace, and a jumpto line back here.
		void WhereAmI(RE::PlayerCharacter* a_player)
		{
			const auto place = Here(a_player);
			Print("whereami:");
			PrintPlace(place);
			if (place.interior) {
				Print(std::format("  jumpto {:08X}", a_player->GetParentCell()->GetFormID()));
			} else if (const auto* world = a_player->GetWorldspace()) {
				Print(std::format("  jumpto {},{}:{:08X}", place.cellX, place.cellY, world->GetFormID()));
			}
		}

		// Saved jumps, in Documents\My Games\Skyrim Special Edition\SKQEBetterCOC\jumps.json.
		Places::Store* Saved()
		{
			static Places::Store store;
			static bool          loaded = false;
			if (!loaded) {
				const auto logs = SKSE::log::log_directory();
				if (!logs) {
					Print("jumpto: couldn't find the My Games folder for saved jumps");
					return nullptr;
				}
				loaded = true;
				std::string error;
				if (!store.Load(logs->parent_path() / "SKQEBetterCOC" / "jumps.json", error)) {
					Print(std::format("jumpto: {}", error));
				}
			}
			return &store;
		}

		void SaveJump(RE::PlayerCharacter* a_player, std::string_view a_name)
		{
			std::string error;
			const auto  name = Places::ValidName(a_name, error);
			auto*       store = Saved();
			if (!name || !store) {
				Print(std::format("jumpto save <name>: {}", error.empty() ? "saved jumps aren't available" : error));
				return;
			}
			const auto place = Here(a_player);
			const bool replaced = store->Set(*name, place);
			if (!store->Write(error)) {
				Print(std::format("jumpto: saved for this session only: {}", error));
			}
			Print(std::format("jumpto: {} '{}'", replaced ? "replaced" : "saved", *name));
			if ((place.interior ? place.cell.plugin : place.world.plugin).empty()) {
				Print("  note: this cell or worldspace was created at runtime, so after a restart it may not be found again");
			}
		}

		// "WhiterunBanneredMare" for an interior, "5,-3 Tamriel" for an exterior.
		std::string Summary(const Places::Place& a_place)
		{
			if (a_place.interior) {
				return a_place.cell.editorId.empty() ? std::format("cell {:06X} in {}", a_place.cell.localId, a_place.cell.plugin) : a_place.cell.editorId;
			}
			return std::format("{},{} {}", a_place.cellX, a_place.cellY, a_place.world.editorId.empty() ? a_place.world.plugin : a_place.world.editorId);
		}

		void ListJumps(std::string_view a_search)
		{
			auto* store = Saved();
			if (!store) {
				return;
			}
			const auto names = store->Find(a_search);
			if (names.empty()) {
				Print(a_search.empty() ? "jumpto: no saved jumps yet (jumpto save <name>)" : std::format("jumpto: no saved jump has '{}' in its name", a_search));
				return;
			}
			std::size_t width = 0;
			for (const auto& n : names) {
				width = std::max(width, n.size());
			}
			Print(std::format("jumpto: {} saved jump{}", names.size(), names.size() == 1 ? "" : "s"));
			for (const auto& n : names) {
				const auto place = store->Get(n);
				Print(std::format("  {:<{}}  {}", n, width, place ? Summary(*place) : ""));
			}
		}

		void ShowJump(std::string_view a_name)
		{
			auto*      store = Saved();
			const auto place = store ? store->Get(Trim(a_name)) : std::nullopt;
			if (!place) {
				Print(std::format("jumpto: no saved jump is called '{}' (jumpto listjumps)", Trim(a_name)));
				return;
			}
			Print(*store->NameOf(Trim(a_name)));
			PrintPlace(*place);
			Print(std::format("  saved {}", place->saved));
		}

		// Moves the player to an exterior cell with cow, then lets Tick place them.
		// A reference that is always in memory in a worldspace (in its persistent cell), a map marker if
		// there is one. cow alone can't enter a worldspace not entered yet this session (black screen,
		// then back where you were); moving to such a reference first, as a boat or door does, can.
		RE::TESObjectREFR* Anchor(RE::TESWorldSpace* a_world)
		{
			const auto* cell = a_world->persistentCell;
			if (!cell) {
				return nullptr;
			}
			RE::TESObjectREFR* any = nullptr;
			RE::TESObjectREFR* marker = nullptr;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (a_ref && !a_ref->IsDeleted() && !a_ref->IsDisabled()) {
					any = any ? any : a_ref;
					if (a_ref->extraList.HasType(RE::ExtraDataType::kMapMarker)) {
						marker = a_ref;
						return RE::BSContainer::ForEachResult::kStop;
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return marker ? marker : any;
		}

		// Moves the player to an exterior cell with cow. Into another worldspace, it first moves them
		// to that worldspace's anchor reference (Phase::Entering), and runs cow once they're there.
		void GoExterior(Job a_job)
		{
			const auto* edid = a_job.world ? a_job.world->GetFormEditorID() : nullptr;
			if (!edid || !*edid) {
				Print(a_job.world ? std::format("jumpto: worldspace {:08X} has no editor ID, which the game needs to move you there", a_job.world->GetFormID()) :
				                    "jumpto: the worldspace isn't loaded");
				return;
			}
			a_job.cow = std::format("cow {} {} {}", edid, a_job.x, a_job.y);
			Print(std::format("jumpto: going to {} cell {},{}", Name(a_job.world), a_job.x, a_job.y));

			auto*       player = RE::PlayerCharacter::GetSingleton();
			const bool  elsewhere = player->GetParentCell()->IsInteriorCell() || player->GetWorldspace() != a_job.world;
			auto* const anchor = elsewhere ? Anchor(a_job.world) : nullptr;
			if (anchor) {
				SKSE::log::info("jumpto: entering {} at {:08X} first", Name(a_job.world), anchor->GetFormID());
				a_job.phase = Phase::Entering;
				Start(a_job, [anchor] { RE::PlayerCharacter::GetSingleton()->MoveTo(anchor); });
				return;
			}
			Start(a_job, [command = a_job.cow] { RunConsole(command); });
		}

		void GoInterior(Job a_job)
		{
			auto* cell = a_job.interior;
			Print(std::format("jumpto: going to {}", Name(cell)));
			Start(a_job, [cell] {
				if (auto* p = RE::PlayerCharacter::GetSingleton(); p && !p->CenterOnCell(cell)) {
					Print("jumpto: the game couldn't move you into that cell");
				}
			});
		}

		void BackJump(std::string_view a_name)
		{
			auto*      store = Saved();
			const auto place = store ? store->Get(Trim(a_name)) : std::nullopt;
			if (!place) {
				Print(std::format("jumpto: no saved jump is called '{}' (jumpto listjumps)", Trim(a_name)));
				return;
			}
			Job job;
			job.exact = RE::NiPoint3{ place->x, place->y, place->z };
			job.heading = place->angleZ;
			if (place->interior) {
				job.interior = Resolve<RE::TESObjectCELL>(place->cell);
				if (!job.interior) {
					Print(std::format("jumpto: the cell of '{}' isn't in this game ({})", Trim(a_name), Describe(nullptr, place->cell)));
					return;
				}
				GoInterior(job);
				return;
			}
			job.world = Resolve<RE::TESWorldSpace>(place->world);
			if (!job.world) {
				Print(std::format("jumpto: the worldspace of '{}' isn't in this game ({})", Trim(a_name), Describe(nullptr, place->world)));
				return;
			}
			job.x = place->cellX;
			job.y = place->cellY;
			GoExterior(job);
		}

		void Usage()
		{
			Print("jumpto X,Y[:worldspace]      exterior cell X,Y of your worldspace (Tamriel from an interior), or of the one given");
			Print("jumpto <cell>[:worldspace]   a cell by form ID or editor ID, interior or exterior");
			Print("  worldspace: form ID or editor ID, e.g. jumpto 5,-3:DLC2SolstheimWorld");
			Print("jumpto whereami              your position, cell and worldspace, and the jumpto line back here");
			Print("jumpto save <name>           remember where you are     jumpto back <name>   go there again");
			Print("jumpto listjumps [text]      saved jumps (with text in their name)   jumpto showjump <name>   where one is");
			Print("  Lands a few units above the open spot nearest the cell's center, in god mode until you touch the ground.");
		}
	}

	void Command(std::string_view a_args)
	{
		const auto text = Trim(a_args);
		if (text.empty() || text == "?" || EqualsNoCase(text, "help")) {
			Usage();
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->GetParentCell()) {
			Print("jumpto: load a game first");
			return;
		}
		// Sub-commands: the first word, then the rest of the line.
		const auto split = text.find_first_of(" \t");
		const auto word = text.substr(0, split);
		const auto rest = split == std::string_view::npos ? std::string_view{} : Trim(text.substr(split));
		if (EqualsNoCase(word, "whereami") && rest.empty()) {
			WhereAmI(player);
			return;
		}
		if (EqualsNoCase(word, "save")) {
			SaveJump(player, rest);
			return;
		}
		if (EqualsNoCase(word, "back")) {
			BackJump(rest);
			return;
		}
		if (EqualsNoCase(word, "listjumps")) {
			ListJumps(rest);
			return;
		}
		if (EqualsNoCase(word, "showjump")) {
			ShowJump(rest);
			return;
		}

		const auto [where, worldText, hasColon] = Parse::Split(text);
		RE::TESWorldSpace* world = nullptr;
		if (!worldText.empty()) {
			world = FindWorld(worldText);
			if (!world) {
				Print(std::format("jumpto: no worldspace has the form ID or editor ID '{}'", worldText));
				return;
			}
		} else if (hasColon) {
			Print("jumpto: nothing after ':' (a worldspace form ID or editor ID)");
			return;
		}

		Job job;
		if (const auto coords = Parse::Coordinates(where)) {
			// No worldspace given: the one you're in, or Tamriel from an interior.
			auto* current = player->GetParentCell()->IsInteriorCell() ? nullptr : player->GetWorldspace();
			job.world = world ? world : current ? current : RE::TESForm::LookupByID<RE::TESWorldSpace>(kTamriel);
			std::tie(job.x, job.y) = *coords;
		} else {
			auto* cell = where.empty() ? nullptr : FindCell(where);
			if (!cell) {
				Print(std::format("jumpto: '{}' isn't X,Y, and no cell has that form ID or editor ID{}", where,
					Parse::FormId(where) ? " (an exterior cell's form only exists while it's loaded: use its X,Y)" : ""));
				return;
			}
			if (cell->IsInteriorCell()) {
				if (world) {
					Print(std::format("jumpto: {} is an interior; the worldspace is ignored", Name(cell)));
				}
				job.interior = cell;
				GoInterior(job);
				return;
			}
			const auto* cellCoords = cell->GetCoordinates();
			auto*       cellWorld = cell->GetRuntimeData().worldSpace;
			if (!cellCoords || !cellWorld) {
				Print(std::format("jumpto: {} is an exterior cell without coordinates or worldspace", Name(cell)));
				return;
			}
			if (world && world != cellWorld) {
				Print(std::format("jumpto: {} is in {}, not {}", Name(cell), Name(cellWorld), Name(world)));
				return;
			}
			job.world = cellWorld;
			job.x = cellCoords->cellX;
			job.y = cellCoords->cellY;
		}

		GoExterior(job);
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdate::func = vtable.write_vfunc(0xAD, PlayerUpdate::thunk);
		SKSE::log::info("Hooked PlayerCharacter::Update for the jump's frame-by-frame steps");
	}
}
