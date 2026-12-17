#include "Jump.h"

#include "Entry.h"
#include "Names.h"
#include "Npc.h"
#include "Parse.h"
#include "PlacedActors.h"
#include "Places.h"
#include "Search.h"

#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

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
		constexpr float      kNearRange = 600.0f;      // a search around a known point looks this far above and below it
		constexpr float      kMinNormalZ = 0.7f;       // walkable: up to about 45 degrees
		constexpr float      kClearance = 70.0f;       // room around the spot at body height
		constexpr auto       kSettle = 1500ms;         // after the cell attaches, for objects' collision to load
		constexpr auto       kStable = 500ms;          // and no new 3D loaded for this long
		constexpr auto       kSettleMax = 8s;
		constexpr auto       kLoadTimeout = 60s;        // the old way in (a marker first, then cow)
		constexpr auto       kDirectLoadTimeout = 30s;  // the direct move: the game loads synchronously, so this is a safety net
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

		// The editor ID, else the form ID: how the messages name a worldspace.
		std::string ShortName(const RE::TESForm* a_form)
		{
			const auto* edid = a_form->GetFormEditorID();
			return edid && *edid ? std::string{ edid } : std::format("{:08X}", a_form->GetFormID());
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

		// ---------- the direct move: one complete destination handed to the game ----------
		//
		// The game's own movers (doors, fast travel, Papyrus MoveTo on the player) all build a
		// PLAYER_TARGET_LOC and give it to AE ID 40442, which stores it; next frame the game processes
		// it (AE 40438) with one loading screen, into a worldspace that isn't loaded yet too. Verified
		// by disassembly on 1.6.1170 and 1.7.104 (same IDs): the Papyrus mover (AE 56626) is the
		// template for a destination with no door.

		using QueueFn = void(RE::PlayerCharacter*, RE::PLAYER_TARGET_LOC*);
		using LoadCellFn = RE::TESObjectCELL*(RE::TESWorldSpace*, std::int32_t, std::int32_t);

		struct DirectApi
		{
			bool                ok{ false };
			QueueFn*            queue{ nullptr };
			LoadCellFn*         loadCell{ nullptr };
			const RE::RefHandle* nullHandle{ nullptr };
		};

		bool CodeMatches(std::uintptr_t a_address, bool (*a_matcher)(const std::uint8_t*, std::size_t), std::string_view a_what)
		{
			constexpr std::size_t size = 0x98;
			if (!a_matcher(reinterpret_cast<const std::uint8_t*>(a_address), size)) {
				SKSE::log::warn("jumpto: the code of {} at {:X} isn't what was checked", a_what, a_address);
				return false;
			}
			return true;
		}

		const DirectApi& Direct()
		{
			static const DirectApi api = [] {
				DirectApi result;
				if (REL::Module::get().version() < SKSE::RUNTIME_SSE_1_6_1130) {
					SKSE::log::info("jumpto: direct moves need game 1.6.1130 or later (this is {}); other worldspaces are entered by a marker first, then cow",
						REL::Module::get().version().string());
					return result;
				}
				const auto queue = REL::Relocation<std::uintptr_t>{ REL::ID(40442) }.address();
				const auto loadCell = REL::Relocation<std::uintptr_t>{ REL::ID(20460) }.address();
				if (!CodeMatches(queue, Entry::MatchesQueuePrologue, "the player's queued move (AE 40442)") ||
					!CodeMatches(loadCell, Entry::MatchesLoadCellPrologue, "the exterior cell loader (AE 20460)")) {
					SKSE::log::info("jumpto: direct moves are off; other worldspaces are entered by a marker first, then cow");
					return result;
				}
				result.queue = reinterpret_cast<QueueFn*>(queue);
				result.loadCell = reinterpret_cast<LoadCellFn*>(loadCell);
				result.nullHandle = reinterpret_cast<const RE::RefHandle*>(REL::Relocation<std::uintptr_t>{ REL::ID(400312) }.address());
				result.ok = true;
				SKSE::log::info("jumpto: direct moves are on (AE 40442 at {:X}, 20460 at {:X})", queue, loadCell);
				return result;
			}();
			return api;
		}

		// The bracket the game puts around loading an exterior cell from a running game (cow does too).
		class MasterFileLoadPause
		{
		public:
			MasterFileLoadPause()
			{
				if (auto* player = RE::PlayerCharacter::GetSingleton(); player && player->GetParentCell()) {
					if (auto* tes = RE::TES::GetSingleton()) {
						_tes = tes;
						_tes->CancelMasterFileLoads();
					}
				}
			}
			~MasterFileLoadPause()
			{
				if (_tes) {
					_tes->ResumeMasterFileLoads();
				}
			}
			MasterFileLoadPause(const MasterFileLoadPause&) = delete;
			MasterFileLoadPause& operator=(const MasterFileLoadPause&) = delete;

		private:
			RE::TES* _tes{ nullptr };
		};

		// Does the worldspace have a CELL record at this grid? nullopt: can't tell (no direct API).
		// The game's get-or-load: a grid with no record gives null and creates nothing.
		std::optional<bool> CellExists(RE::TESWorldSpace* a_world, std::int32_t a_x, std::int32_t a_y)
		{
			const auto& api = Direct();
			if (!api.ok) {
				return std::nullopt;
			}
			const MasterFileLoadPause pause;
			return api.loadCell(a_world, a_x, a_y) != nullptr;
		}

		// The default land height of the worldspace (its parent's, if it takes the parent's land data).
		float DefaultLandHeight(const RE::TESWorldSpace* a_world)
		{
			while (a_world->parentWorld && a_world->parentUseFlags.any(RE::TESWorldSpace::ParentUseFlag::kUseLandData)) {
				a_world = a_world->parentWorld;
			}
			const auto height = a_world->defaultLandHeight;
			return std::isfinite(height) ? height : -27000.0f;
		}

		// Hands the game one complete destination: an exterior (a_world) or an interior, the position and
		// heading. What it needs, as the game's own callers set it (AE 56626, fast travel 22612, doors 17924):
		//   isValid = true            (40438 does nothing for an invalid one)
		//   arrivalFunc = null        (40438 tests it; a door sets its arrival function, Papyrus and fast travel don't)
		//   fastTravelMarker, furnitureRef = the game's null handle (a null one skips the marker branch)
		//   resetWeather = true       (as fast travel and Papyrus; passed on to the move)
		//   allowAutoSave = false     (only read when a fast travel marker is set, for a notification)
		// Interior: ProcessLists::updateActorsInPlayerCell, as the door code does for an interior destination.
		bool QueueMove(RE::TESWorldSpace* a_world, RE::TESObjectCELL* a_interior, const RE::NiPoint3& a_pos, float a_heading)
		{
			const auto& api = Direct();
			auto*       player = RE::PlayerCharacter::GetSingleton();
			if (!api.ok || !player) {
				return false;
			}
			RE::PLAYER_TARGET_LOC loc{};
			loc.world = a_interior ? nullptr : a_world;
			loc.interior = a_interior;
			loc.location = a_pos;
			loc.angle = { 0.0f, 0.0f, a_heading };
			loc.arrivalFunc = nullptr;
			loc.arrivalFuncData = 0;
			loc.furnitureRef = *api.nullHandle;
			loc.fastTravelMarker = *api.nullHandle;
			loc.resetWeather = true;
			loc.allowAutoSave = false;
			loc.isValid = true;
			if (a_interior) {
				if (auto* lists = RE::ProcessLists::GetSingleton()) {
					lists->updateActorsInPlayerCell = true;
				}
			}
			api.queue(player, &loc);
			return true;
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

		std::size_t CountReferences(const RE::TESObjectCELL* a_cell)
		{
			std::size_t count = 0;
			a_cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				count += a_ref != nullptr;
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return count;
		}

		// The surface under a spot: the first a ray meets coming down from far above (the highest one
		// there), or, around a known height, the first within kNearRange of it (so a roof or a cliff above
		// isn't taken for the ground), falling back to the whole column.
		std::optional<Hit> Surface(RE::bhkWorld* a_world, const RE::CFilter& a_filter, float a_x, float a_y, std::optional<float> a_aroundZ)
		{
			if (a_aroundZ) {
				if (const auto hit = Ray(a_world, a_filter, { a_x, a_y, *a_aroundZ + kNearRange }, { a_x, a_y, *a_aroundZ - kNearRange })) {
					return hit;
				}
			}
			return Ray(a_world, a_filter, { a_x, a_y, kRayTop }, { a_x, a_y, kRayBottom });
		}

		// Puts the player a few units above the highest ground of the open spot nearest a_center (the
		// cell's center, or a known point with a_aroundZ): spots on a 128-unit grid inside the cell,
		// nearest first; at each, the surface must be walkable, not a tree, and have room around it.
		void PlaceInExterior(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, float a_minX, float a_minY, const RE::NiPoint3& a_center,
			std::optional<float> a_aroundZ)
		{
			auto* world = a_cell->GetbhkWorld();
			if (!world) {
				Print("jumpto: the cell has no collision loaded; staying where the game put you");
				return;
			}
			RE::CFilter filter;
			a_player->GetCollisionFilterInfo(filter);

			std::vector<RE::NiPoint3> spots;
			for (float x = a_minX + kGridStep / 2; x < a_minX + kCellSize; x += kGridStep) {
				for (float y = a_minY + kGridStep / 2; y < a_minY + kCellSize; y += kGridStep) {
					spots.push_back({ x, y, 0 });
				}
			}
			std::ranges::sort(spots, {}, [&](const RE::NiPoint3& a_spot) { return std::hypot(a_spot.x - a_center.x, a_spot.y - a_center.y); });

			std::optional<Hit> chosen;
			std::optional<Hit> nearest;  // fallback: the highest ground of the spot nearest the center
			for (const auto& spot : spots) {
				const auto hit = Surface(world, filter, spot.x, spot.y, a_aroundZ);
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
			const bool hasWater = a_cell->cellFlags.all(RE::TESObjectCELL::Flag::kHasWater);
			if (!chosen) {
				// No collision to stand on (a cell with no land): open water is still somewhere to land.
				if (hasWater) {
					const RE::NiPoint3 pos{ a_center.x, a_center.y, a_cell->GetExteriorWaterHeight() + kAboveGround };
					a_player->SetPosition(pos, true);
					Print(std::format("jumpto: no ground in this cell; placed on the water at {:.0f}, {:.0f}, {:.0f}", pos.x, pos.y, pos.z));
					if (Entry::LooksLikeOpenSea(true, CountReferences(a_cell))) {
						Print("jumpto: this looks like open sea");
					}
					return;
				}
				Print("jumpto: no ground found in the cell; staying where the game put you");
				return;
			}

			auto       pos = chosen->pos;
			const bool water = hasWater && a_cell->GetExteriorWaterHeight() > pos.z;
			if (water) {
				pos.z = a_cell->GetExteriorWaterHeight();
			}
			pos.z += kAboveGround;
			a_player->SetPosition(pos, true);

			const auto distance = std::hypot(pos.x - a_center.x, pos.y - a_center.y);
			Print(std::format("jumpto: placed {:.0f} units from the {}, on {} at {:.0f}, {:.0f}, {:.0f}{}", distance,
				a_aroundZ ? "spot" : "cell's center", water ? "the water" : LayerName(chosen->layer), pos.x, pos.y, pos.z,
				open ? "" : " (no open spot found; this is the highest point nearest the center)"));
			if (water && Entry::LooksLikeOpenSea(true, CountReferences(a_cell))) {
				Print("jumpto: this looks like open sea");
			}
		}

		// A known point (a marker, a saved spot in a city the open-cities mod rebuilt): used as it is if
		// it stands on walkable ground with room above and around it; if it is buried or blocked, the
		// nearest open spot to THAT point. Returns false only when there is no collision to check.
		bool PlaceAtPoint(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_point)
		{
			auto* world = a_cell->GetbhkWorld();
			if (!world) {
				return false;
			}
			RE::CFilter filter;
			a_player->GetCollisionFilterInfo(filter);
			const auto ground = Ray(world, filter, { a_point.x, a_point.y, a_point.z + 150.0f }, { a_point.x, a_point.y, a_point.z - 300.0f });
			const bool standing = ground && ground->normalZ >= kMinNormalZ && std::abs(ground->pos.z - a_point.z) <= 120.0f;
			const bool headroom = standing && !Ray(world, filter, { a_point.x, a_point.y, ground->pos.z + 10.0f }, { a_point.x, a_point.y, ground->pos.z + 200.0f });
			if (standing && headroom && Open(world, filter, ground->pos)) {
				a_player->SetPosition({ a_point.x, a_point.y, std::max(a_point.z, ground->pos.z) + Entry::kAboveSavedSpot }, true);
				Print(std::format("jumpto: at {:.0f}, {:.0f}, {:.0f}", a_point.x, a_point.y, a_point.z));
				return true;
			}
			Print("jumpto: that spot is buried or blocked here; looking for the nearest open spot to it");
			const auto* coords = a_cell->GetCoordinates();
			const float minX = coords ? static_cast<float>(coords->cellX) * kCellSize : static_cast<float>(Entry::GridOf(a_point.x)) * kCellSize;
			const float minY = coords ? static_cast<float>(coords->cellY) * kCellSize : static_cast<float>(Entry::GridOf(a_point.y)) * kCellSize;
			PlaceInExterior(a_player, a_cell, minX, minY, a_point, a_point.z);
			return true;
		}

		// A spot beside a person, facing them: 120 units in front of them (the way they face), then the other
		// directions around them, then the same at 200. The floor there must be walkable and at their height,
		// the line from them to the spot clear, and there must be body room (nothing within reach around it,
		// and headroom). Returns false if no direction works.
		bool PlaceBeside(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_target, float a_targetHeading, std::string_view a_name)
		{
			auto* world = a_cell->GetbhkWorld();
			if (!world) {
				return false;
			}
			RE::CFilter filter;
			a_player->GetCollisionFilterInfo(filter);
			constexpr float kStep = Entry::kPi / 4;
			constexpr std::array<float, 8> kTurns{ 0.0f, 1.0f, -1.0f, 2.0f, -2.0f, 3.0f, -3.0f, 4.0f };
			for (const float distance : { 120.0f, 200.0f }) {
				for (const float turn : kTurns) {
					const float       angle = a_targetHeading + turn * kStep;
					const float       dx = std::sin(angle);
					const float       dy = std::cos(angle);
					const RE::NiPoint3 spot{ a_target.x + dx * distance, a_target.y + dy * distance, a_target.z };
					const auto        ground = Ray(world, filter, { spot.x, spot.y, a_target.z + 150.0f }, { spot.x, spot.y, a_target.z - 250.0f });
					if (!ground || ground->normalZ < kMinNormalZ || std::abs(ground->pos.z - a_target.z) > 150.0f) {
						continue;
					}
					// A clear line at chest height from just outside the person to the spot.
					const RE::NiPoint3 from{ a_target.x + dx * 40.0f, a_target.y + dy * 40.0f, a_target.z + 100.0f };
					if (Ray(world, filter, from, { spot.x, spot.y, a_target.z + 100.0f })) {
						continue;
					}
					if (Ray(world, filter, { spot.x, spot.y, ground->pos.z + 10.0f }, { spot.x, spot.y, ground->pos.z + 130.0f }) || !Open(world, filter, ground->pos)) {
						continue;
					}
					const RE::NiPoint3 pos{ spot.x, spot.y, ground->pos.z + 16.0f };
					a_player->SetPosition(pos, true);
					a_player->SetHeading(Entry::WrapHeading(std::atan2(a_target.x - spot.x, a_target.y - spot.y)));
					Print(std::format("jumpto: beside {} ({:.0f} units away, at {:.0f}, {:.0f}, {:.0f})", a_name, distance, pos.x, pos.y, pos.z));
					return true;
				}
			}
			return false;
		}

		// Whether the person is really around the spot that was loaded. Indoors: in that cell. Outdoors
		// they may have walked into a neighbouring grid cell, so the same worldspace, loaded and near.
		bool IsHere(RE::TESObjectREFR* a_ref, const RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_spot)
		{
			if (a_cell->IsInteriorCell()) {
				return a_ref->GetParentCell() == a_cell;
			}
			return a_ref->GetWorldspace() == a_cell->GetRuntimeData().worldSpace && a_ref->Is3DLoaded() &&
			       a_ref->GetPosition().GetDistance(a_spot) < kCellSize * 1.5f;
		}

		// The cell has loaded: look the actor up by form ID and stand beside where they really are now; if they
		// aren't in this cell any more (moved, replaced, cleaned up), stay at the placed spot.
		void PlaceBesidePerson(RE::PlayerCharacter* a_player, RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_placed, RE::FormID a_ref, const std::string& a_name)
		{
			auto*        ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref);
			RE::NiPoint3 pos = a_placed;
			float        heading = 0;
			bool         here = false;
			if (ref && !ref->IsDeleted() && !ref->IsDisabled() && IsHere(ref, a_cell, a_placed)) {
				pos = ref->GetPosition();
				heading = ref->GetAngleZ();
				here = true;
			}
			if (!here) {
				Print(Npc::NotHereMessage(a_name));
				PlaceAtPoint(a_player, a_cell, pos);
				return;
			}
			if (!PlaceBeside(a_player, a_cell, pos, heading, a_name)) {
				Print(std::format("jumpto: no clear spot beside {}; looking for the nearest open spot", a_name));
				PlaceAtPoint(a_player, a_cell, pos);
			}
		}

		// ---------- the jump, frame by frame ----------

		enum class Phase
		{
			Entering,  // another worldspace, old way: waiting to arrive at its anchor reference (as a boat or door would)
			Loading,   // waiting for the target cell to attach and its objects' collision to load
			Landing,  // placed; god mode until the player touches the ground
		};

		// Where the player was when the jump started: where a jump that fails to arrive returns to.
		struct Origin
		{
			RE::TESWorldSpace* world{ nullptr };
			RE::TESObjectCELL* interior{ nullptr };
			RE::NiPoint3       pos;
			float              heading{ 0 };
		};

		struct Job
		{
			Phase              phase{ Phase::Loading };
			RE::TESWorldSpace* world{ nullptr };  // exterior target
			std::int32_t       x{ 0 };
			std::int32_t       y{ 0 };
			RE::TESObjectCELL* interior{ nullptr };  // interior target
			std::optional<RE::NiPoint3> exact;       // jumpto back, a marker: this spot, not the open-spot search
			bool               nearPoint{ false };   // exact is checked first; buried or blocked: the nearest open spot to it
			bool               direct{ false };      // moved with the direct queue (so a failed jump can return)
			bool               returning{ false };   // this is the way back after a failed jump
			std::optional<Origin> origin;
			std::string        cow;  // the old way: the in-worldspace move, run once the worldspace is entered
			Clock::duration    loadTimeout{ kLoadTimeout };
			std::int64_t       landLimitMs{ Entry::kLandLimitMs };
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
			int                corrections{ 0 };
			Clock::time_point  lastCorrection;
			RE::FormID         personRef{ 0 };  // jumpto npc: the actor to stand beside once the cell has loaded
			std::string        personName;
		};

		struct Marker
		{
			std::string        name;    // as displayed
			std::string        key;     // normalized
			RE::TESObjectREFR* ref{ nullptr };     // the map marker
			RE::TESObjectREFR* target{ nullptr };  // its fast travel target (linked ref without keyword), if any
			RE::TESWorldSpace* world{ nullptr };
		};
		std::vector<Marker> g_markers;  // every map marker in the worldspaces' persistent cells, by its displayed name
		bool                g_markersBuilt = false;
		Names::ResetConfirm g_reset;

		std::optional<Job> g_job;
		unsigned           g_epoch = 0;  // changes when a save is loaded or a new game starts: queued moves of the old one are dropped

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

		// Runs a queued move on the main thread, unless a save was loaded since.
		void QueueTask(unsigned a_epoch, std::function<void()> a_move)
		{
			SKSE::GetTaskInterface()->AddTask([a_epoch, move = std::move(a_move)] {
				if (a_epoch == g_epoch) {
					move();
				}
			});
		}

		// The jump didn't arrive: back to where it started with the same direct move (once), else stay.
		void TimedOut(Job& a_job, Clock::time_point a_now, const std::string& a_what)
		{
			if (a_job.direct && !a_job.returning && a_job.origin && Direct().ok) {
				Print(std::format("jumpto: {}; taking you back to where you started", a_what));
				const auto origin = *a_job.origin;
				Job        back;
				back.phase = Phase::Loading;
				back.world = origin.world;
				back.interior = origin.interior;
				back.x = Entry::GridOf(origin.pos.x);
				back.y = Entry::GridOf(origin.pos.y);
				back.exact = origin.pos;
				back.heading = origin.heading;
				back.direct = true;
				back.returning = true;
				back.loadTimeout = kDirectLoadTimeout;
				back.godBefore = a_job.godBefore;
				back.start = a_now;
				a_job = back;
				QueueTask(g_epoch, [origin] {
					QueueMove(origin.world, origin.interior, { origin.pos.x, origin.pos.y, origin.pos.z + Entry::kAboveSavedSpot }, origin.heading);
				});
				return;
			}
			Print(std::format("jumpto: {}{}; staying where the game put you", a_what, a_job.returning ? " (and couldn't take you back either)" : ""));
			a_job.phase = Phase::Landing;
			a_job.placedAt = a_now;
			a_job.landLimitMs = Entry::kFailedLandLimitMs;  // god mode isn't held longer than this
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
						QueueTask(g_epoch, [command = job.cow] { RunConsole(command); });
						job.phase = Phase::Loading;
						job.attached = false;
						job.start = now;
					}
				} else if (now - job.start >= job.loadTimeout) {
					TimedOut(job, now, std::format("couldn't enter {} within {} seconds", Name(job.world), std::chrono::duration_cast<std::chrono::seconds>(job.loadTimeout).count()));
				}
			} else if (job.phase == Phase::Loading) {
				auto* cell = player->GetParentCell();
				const bool arrived = AtTarget(job, player, cell);
				// A known spot whose floor's collision isn't loaded yet: the player may fall through. Put them
				// back (a few times, at most every 400 ms; never a hold every frame).
				if (job.exact && arrived && Entry::FellBelow(player->GetPosition().z, job.exact->z) && job.corrections < 4 && now - job.lastCorrection >= 400ms) {
					job.lastCorrection = now;
					++job.corrections;
					SKSE::log::info("jumpto: fell below the spot while it loads; put back ({})", job.corrections);
					player->SetPosition({ job.exact->x, job.exact->y, job.exact->z + Entry::kAboveSavedSpot }, true);
				}
				if (arrived && cell->IsAttached() && cell->GetbhkWorld()) {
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
						if (job.personRef) {
							PlaceBesidePerson(player, cell, job.exact ? *job.exact : player->GetPosition(), job.personRef, job.personName);
						} else if (job.exact && job.nearPoint && !job.interior) {
							if (!PlaceAtPoint(player, cell, *job.exact)) {
								Print("jumpto: the cell has no collision loaded; staying where the game put you");
							}
							player->SetHeading(job.heading);
						} else if (job.exact) {
							// A little above the saved spot, so the floor's collision is never above the feet.
							player->SetPosition({ job.exact->x, job.exact->y, job.exact->z + Entry::kAboveSavedSpot }, true);
							player->SetHeading(job.heading);
							Print(std::format("jumpto: {} {:.0f}, {:.0f}, {:.0f}", job.returning ? "back where you started:" : "at", job.exact->x, job.exact->y, job.exact->z));
						} else if (job.interior) {
							Print(std::format("jumpto: in {}", Name(job.interior)));
						} else {
							const float minX = static_cast<float>(job.x) * kCellSize;
							const float minY = static_cast<float>(job.y) * kCellSize;
							PlaceInExterior(player, cell, minX, minY, { minX + kCellSize / 2, minY + kCellSize / 2, 0 }, std::nullopt);
						}
						job.phase = Phase::Landing;
						job.placedAt = now;
					}
				} else if (now - job.start >= job.loadTimeout) {
					TimedOut(job, now, std::format("the cell didn't load within {} seconds", std::chrono::duration_cast<std::chrono::seconds>(job.loadTimeout).count()));
				}
			} else {
				// Swimming counts as landed: in water the player is never on the ground.
				const auto* state = player->AsActorState();
				const bool  down = !player->IsInMidair() || (state && state->IsSwimming());
				job.groundedFrames = down ? job.groundedFrames + 1 : 0;
				const auto sincePlaced = std::chrono::duration_cast<std::chrono::milliseconds>(now - job.placedAt).count();
				if (Entry::LandingDone(job.groundedFrames, sincePlaced, job.landLimitMs)) {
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
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!a_job.origin) {
				if (g_job && g_job->origin) {
					a_job.origin = g_job->origin;  // a jump during a jump returns to where the first one started
				} else if (auto* cell = player->GetParentCell()) {
					Origin origin;
					origin.interior = cell->IsInteriorCell() ? cell : nullptr;
					origin.world = origin.interior ? nullptr : player->GetWorldspace();
					origin.pos = player->GetPosition();
					origin.heading = player->GetAngleZ();
					if (origin.interior || origin.world) {
						a_job.origin = origin;
					}
				}
			}
			a_job.godBefore = g_job ? g_job->godBefore : GodMode();  // a jump during a jump keeps the original state
			a_job.start = Clock::now();
			g_job = a_job;
			GodMode() = true;
			QueueTask(g_epoch, std::move(a_move));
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
				for (const auto& problem : store.Problems()) {
					Print(std::format("jumpto: skipped saved jump {} (it stays in jumps.json as it is)", problem));
				}
			}
			return &store;
		}

		// Every map marker with a displayed name, read live from the worldspaces' persistent cells (so
		// mods and translated games work too). Built on first use, dropped when a game is loaded.
		const std::vector<Marker>& Markers()
		{
			if (g_markersBuilt) {
				return g_markers;
			}
			g_markers.clear();
			g_markersBuilt = true;
			for (auto* world : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESWorldSpace>()) {
				if (!world || !world->persistentCell) {
					continue;
				}
				world->persistentCell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
					if (!a_ref || a_ref->IsDeleted()) {
						return RE::BSContainer::ForEachResult::kContinue;
					}
					const auto* extra = a_ref->extraList.GetByType<RE::ExtraMapMarker>();
					const char* name = extra && extra->mapData ? extra->mapData->locationName.GetFullName() : nullptr;
					if (name && *name) {
						g_markers.push_back({ name, Names::Normalize(name), a_ref, a_ref->extraList.GetLinkedRef(nullptr), world });
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			SKSE::log::info("jumpto: {} map markers with a name", g_markers.size());
			return g_markers;
		}

		// A name that is a place: a built-in one or a map marker's.
		bool IsPlaceKey(const std::string& a_key)
		{
			if (Names::FindDefault(a_key)) {
				return true;
			}
			const auto& markers = Markers();
			return std::ranges::any_of(markers, [&](const Marker& a_marker) { return a_marker.key == a_key; });
		}

		std::vector<std::string> SavedNames()
		{
			auto* store = Saved();
			return store ? store->Find("") : std::vector<std::string>{};
		}

		// The markers with this name: the one in the player's worldspace, else Tamriel, else the lowest
		// form ID; the others are listed.
		const Marker* PickMarker(std::string_view a_text)
		{
			const auto key = Names::Normalize(a_text);
			if (key.empty()) {
				return nullptr;
			}
			std::vector<const Marker*> same;
			for (const auto& marker : Markers()) {
				if (marker.key == key) {
					same.push_back(&marker);
				}
			}
			if (same.empty()) {
				return nullptr;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* here = player && player->GetParentCell() && !player->GetParentCell()->IsInteriorCell() ? player->GetWorldspace() : nullptr;
			const auto rank = [&](const Marker* a_marker) {
				return std::pair{ a_marker->world == here ? 0 : a_marker->world->GetFormID() == kTamriel ? 1 : 2, a_marker->ref->GetFormID() };
			};
			std::ranges::sort(same, [&](const Marker* a_lhs, const Marker* a_rhs) { return rank(a_lhs) < rank(a_rhs); });
			for (std::size_t i = 1; i < same.size(); ++i) {
				Print(std::format("jumpto: there is also a marker called '{}' in {} ({:08X})", same[i]->name, ShortName(same[i]->world), same[i]->ref->GetFormID()));
			}
			return same.front();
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
			if (IsPlaceKey(Names::Normalize(*name))) {
				Print(Names::SavedOverrideMessage(*name, replaced));
			} else {
				Print(std::format("jumpto: {} '{}'", replaced ? "replaced" : "saved", *name));
			}
			if ((place.interior ? place.cell.plugin : place.world.plugin).empty()) {
				Print("  note: this cell or worldspace was created at runtime, so after a restart it may not be found again");
			}
		}

		void DeleteJump(std::string_view a_name)
		{
			const auto name = Trim(a_name);
			auto*      store = Saved();
			if (name.empty()) {
				Print("jumpto deletejump <name>: needs a name (jumpto listjumps)");
				return;
			}
			auto stored = store ? store->NameOf(name) : std::nullopt;
			if (store && !stored) {
				// Spelled differently from how it was saved ("raven-rock" for "Raven Rock"): the override of a place.
				if (const auto own = Names::FindOverride(SavedNames(), name); own && IsPlaceKey(Names::Normalize(*own))) {
					stored = own;
				}
			}
			const bool wasOverride = stored && IsPlaceKey(Names::Normalize(*stored));
			if (!store || !store->Remove(stored ? std::string_view{ *stored } : name)) {
				Print(std::format("jumpto: no saved jump is called '{}' (jumpto listjumps)", name));
				return;
			}
			std::string error;
			if (!store->Write(error)) {
				Print(std::format("jumpto: deleted for this session only: {}", error));
			}
			Print(std::format("jumpto: deleted '{}'", stored ? *stored : std::string{ name }));
			if (wasOverride) {
				Print(Names::DefaultAgainMessage(*stored));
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

		// The saved names containing the text, or (with * or ?) matching the pattern, sorted ignoring case.
		std::vector<std::string> SavedMatching(const Places::Store& a_store, std::string_view a_search)
		{
			if (!Search::HasWildcard(a_search)) {
				return a_store.Find(a_search);
			}
			const auto               pattern = Search::MakePattern(a_search);
			std::vector<std::string> names;
			for (const auto& name : a_store.Find("")) {
				if (Search::WildMatch(pattern.text, Names::Normalize(name)) || Search::WildMatch(pattern.text, Search::KeyNoThe(name))) {
					names.push_back(name);
				}
			}
			return names;
		}

		void ListJumps(std::string_view a_search)
		{
			auto* store = Saved();
			if (!store) {
				return;
			}
			if (Search::HasWildcard(a_search) && Search::LiteralCount(a_search) < 2) {
				Print(Search::TooShortMessage(Trim(a_search)));
				return;
			}
			const auto names = SavedMatching(*store, a_search);
			if (names.empty()) {
				Print(a_search.empty() ? "jumpto: no saved jumps yet (jumpto save <name>)" : std::format("jumpto: no saved jump has '{}' in its name", a_search));
			} else {
				std::size_t width = 0;
				for (const auto& n : names) {
					width = std::max(width, n.size());
				}
				Print(std::format("jumpto: {} saved jump{}", names.size(), names.size() == 1 ? "" : "s"));
				for (const auto& n : names) {
					const auto place = store->Get(n);
					Print(std::format("  {:<{}}  {}{}", n, width, place ? Summary(*place) : "", IsPlaceKey(Names::Normalize(n)) ? "  (your own spot for this place; jumpto reset " + n + ")" : ""));
				}
			}
			if (const auto skipped = store->SkippedCount()) {
				Print(std::format("  ({} entr{} in jumps.json couldn't be read and {} kept as it is; see the log)", skipped, skipped == 1 ? "y" : "ies", skipped == 1 ? "is" : "are"));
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

		// ---------- the places a worldspace given alone means ----------

		RE::TESObjectREFR* RefOfLocal(std::uint32_t a_localId)
		{
			return RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectREFR>(a_localId, "Skyrim.esm");
		}

		// A door's teleport data (where it takes you) and the door it links to, if that is in memory.
		struct DoorLink
		{
			const RE::DoorTeleportData*      data{ nullptr };
			RE::NiPointer<RE::TESObjectREFR> linked;
		};

		DoorLink LinkOf(RE::TESObjectREFR* a_door)
		{
			DoorLink link;
			const auto* extra = a_door ? a_door->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
			if (!extra || !extra->teleportData || !extra->teleportData->linkedDoor) {
				return link;
			}
			link.data = extra->teleportData;
			RE::TESObjectREFR::LookupByHandle(extra->teleportData->linkedDoor.native_handle(), link.linked);
			return link;
		}

		// One city gate door as the game has it now (Entry decides what it means).
		Entry::Gate ReadGate(std::uint32_t a_localId, const RE::TESWorldSpace* a_cityWorld)
		{
			Entry::Gate gate;
			auto*       door = RefOfLocal(a_localId);
			if (!door) {
				return gate;
			}
			gate.exists = true;
			gate.deleted = door->IsDeleted();
			gate.disabled = door->IsDisabled();
			const auto pos = door->GetPosition();
			gate.position = { pos.x, pos.y, pos.z };
			const auto link = LinkOf(door);
			if (link.data) {
				gate.hasTeleport = true;
				gate.inside = Entry::Vec3{ link.data->position.x, link.data->position.y, link.data->position.z };
				gate.insideHeading = link.data->rotation.z;
				if (link.linked) {
					gate.linkResolved = true;
					gate.linkedInCity = link.linked->GetWorldspace() == a_cityWorld;
					if (const auto back = LinkOf(link.linked.get()); back.data) {
						gate.outsideMarker = Entry::Vec3{ back.data->position.x, back.data->position.y, back.data->position.z };
					}
				}
			}
			SKSE::log::info("jumpto: gate {:06X}: exists, deleted {}, disabled {}, teleport data {}, link {}{}, at {:.0f}, {:.0f}, {:.0f}", a_localId, gate.deleted, gate.disabled,
				gate.hasTeleport, gate.linkResolved ? "in memory" : "not in memory", gate.linkResolved ? (gate.linkedInCity ? " in the city" : " NOT in the city") : "", pos.x, pos.y, pos.z);
			return gate;
		}

		std::vector<Entry::Gate> ReadGates(const Entry::City& a_city, const RE::TESWorldSpace* a_cityWorld)
		{
			std::vector<Entry::Gate> gates;
			for (std::size_t i = 0; i < a_city.gateCount; ++i) {
				gates.push_back(ReadGate(a_city.gates[i], a_cityWorld));
			}
			return gates;
		}

		const Entry::City* CityOf(const RE::TESWorldSpace* a_world)
		{
			return a_world && a_world->GetFormID() <= 0x00FFFFFF ? Entry::CityOfWorld(a_world->GetFormID()) : nullptr;
		}

		RE::TESWorldSpace* Tamriel()
		{
			return RE::TESForm::LookupByID<RE::TESWorldSpace>(kTamriel);
		}

		// Tamriel alone: in front of Whiterun's gate, facing it (the city-side door's outside arrival marker).
		Entry::Arrival WhiterunGate()
		{
			std::optional<Entry::Vec3> marker;
			float                      heading = 0;
			if (auto* door = RefOfLocal(Entry::kWhiterunCityDoor); door && !door->IsDeleted()) {
				if (const auto link = LinkOf(door); link.data) {
					marker = Entry::Vec3{ link.data->position.x, link.data->position.y, link.data->position.z };
					heading = link.data->rotation.z;
				}
			}
			return Entry::TamrielEntrance(marker, heading);
		}

		// Any other worldspace: a load door elsewhere (another worldspace's persistent cell first, then a
		// loaded interior) whose linked door stands in this worldspace's persistent cell; its teleport data
		// is where it puts you in this worldspace. Enabled doors first, then the lowest form ID.
		std::optional<Entry::Arrival> FindEntrance(RE::TESWorldSpace* a_world)
		{
			const auto* persistent = a_world->persistentCell;
			if (!persistent) {
				return std::nullopt;
			}
			struct Candidate
			{
				bool           fromWorld{ false };
				bool           enabled{ false };
				RE::FormID     id{ 0 };
				Entry::Arrival arrival;
			};
			std::vector<Candidate> found;
			const auto consider = [&](RE::TESObjectREFR* a_ref, bool a_fromWorld) {
				if (!a_ref || a_ref->IsDeleted()) {
					return;
				}
				const auto link = LinkOf(a_ref);
				if (!link.data || !link.linked || link.linked->GetParentCell() != persistent) {
					return;
				}
				found.push_back({ a_fromWorld, !a_ref->IsDisabled(), a_ref->GetFormID(),
					{ { link.data->position.x, link.data->position.y, link.data->position.z }, Entry::WrapHeading(link.data->rotation.z), true } });
			};
			auto* handler = RE::TESDataHandler::GetSingleton();
			for (auto* other : handler->GetFormArray<RE::TESWorldSpace>()) {
				if (other && other != a_world && other->persistentCell) {
					other->persistentCell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
						consider(a_ref, true);
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
			}
			// This worldspace's own persistent doors: the doors they link to, where those are in memory.
			persistent->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				if (const auto link = LinkOf(a_ref); link.linked && link.linked->GetParentCell() != persistent) {
					const auto* parent = link.linked->GetParentCell();
					consider(link.linked.get(), parent && !parent->IsInteriorCell());
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (auto* cell : handler->interiorCells) {
				if (cell) {
					cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
						consider(a_ref, false);
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
			}
			if (found.empty()) {
				return std::nullopt;
			}
			std::ranges::sort(found, [](const Candidate& a_lhs, const Candidate& a_rhs) {
				return std::tuple{ !a_lhs.enabled, !a_lhs.fromWorld, a_lhs.id } < std::tuple{ !a_rhs.enabled, !a_rhs.fromWorld, a_rhs.id };
			});
			SKSE::log::info("jumpto: entrance of {}: door {:08X} ({} candidate door{})", Name(a_world), found.front().id, found.size(), found.size() == 1 ? "" : "s");
			return found.front().arrival;
		}

		struct Alone
		{
			Entry::Arrival arrival;
			std::string    what;
		};

		// What a worldspace given without a cell means: Raven Rock for Solstheim, Whiterun's gate for Tamriel, just
		// inside the gate for a city, else its entrance. Nothing: the caller asks for a cell.
		std::optional<Alone> AloneSpot(RE::TESWorldSpace* a_world)
		{
			const auto* file = a_world->GetFile(0);
			if (file && Entry::IsSolstheim(file->GetFilename(), a_world->GetFormID() & 0xFFFFFFu)) {
				Entry::Arrival arrival{ Entry::kRavenRockPosition, Entry::kRavenRockHeading, false };
				if (auto* marker = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectREFR>(Entry::kRavenRockMarker, "Dragonborn.esm")) {
					const auto pos = marker->GetPosition();
					arrival = { { pos.x, pos.y, pos.z }, Entry::WrapHeading(marker->GetAngleZ()), true };
				}
				Print("jumpto: no cell given; going to Raven Rock");
				return Alone{ arrival, "Raven Rock" };
			}
			if (a_world->GetFormID() == kTamriel) {
				Print("jumpto: no cell given; going in front of Whiterun's gate");
				return Alone{ WhiterunGate(), "Whiterun's gate" };
			}
			if (const auto* city = CityOf(a_world)) {
				const auto gates = ReadGates(*city, a_world);
				Print(std::format("jumpto: no cell given; going just inside the gate of {}", city->name));
				return Alone{ Entry::InsideArrival(gates, *city), std::string{ city->name } };
			}
			if (const auto entrance = FindEntrance(a_world)) {
				Print(std::format("jumpto: no cell given; going to the entrance of {}", ShortName(a_world)));
				return Alone{ *entrance, "the entrance" };
			}
			return std::nullopt;
		}

		// A city whose Tamriel gate no longer works (Open Cities Skyrim, Exterior Cities) has its place in
		// Tamriel: the same coordinates. Moves the job there.
		void ApplyOpenCity(Job& a_job)
		{
			const auto* city = CityOf(a_job.world);
			if (!city) {
				return;
			}
			const auto gates = ReadGates(*city, a_job.world);
			if (!Entry::IsOpenCity(gates, *city)) {
				return;
			}
			auto* tamriel = Tamriel();
			if (!tamriel) {
				return;
			}
			Print(Entry::OpenCityMessage(city->name));
			a_job.world = tamriel;
			a_job.nearPoint = a_job.exact.has_value();  // the mod may have changed the ground: check the point
		}

		// ---------- going there ----------

		// A reference that is always in memory in a worldspace (in its persistent cell), a map marker if
		// there is one. cow alone can't enter a worldspace not entered yet this session (black screen,
		// then back where you were); moving to such a reference first, as a boat or door does, can.
		// The old way in, kept for game versions the direct move isn't verified on.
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

		// Moves the player to an exterior cell. With the direct move (AE 1.6.1130 and later): one complete
		// destination handed to the game, from an interior, another worldspace, or to a known spot. Otherwise
		// cow, which into another worldspace first moves them to that worldspace's anchor reference
		// (Phase::Entering) and runs cow once they're there.
		void GoExterior(Job a_job)
		{
			if (!a_job.world) {
				Print("jumpto: the worldspace isn't loaded");
				return;
			}
			ApplyOpenCity(a_job);
			if (a_job.exact) {
				a_job.x = Entry::GridOf(a_job.exact->x);
				a_job.y = Entry::GridOf(a_job.exact->y);
			}
			const auto world = ShortName(a_job.world);
			if (const auto exists = CellExists(a_job.world, a_job.x, a_job.y); exists && !*exists) {
				Print(Entry::NoCellMessage(world, a_job.x, a_job.y));
				return;
			}
			Print(std::format("jumpto: going to {} cell {},{}", Name(a_job.world), a_job.x, a_job.y));

			auto*       player = RE::PlayerCharacter::GetSingleton();
			const bool  elsewhere = player->GetParentCell()->IsInteriorCell() || player->GetWorldspace() != a_job.world;
			const auto* edid = a_job.world->GetFormEditorID();
			const bool  hasEditorId = edid && *edid;

			if (Direct().ok && (elsewhere || a_job.exact || !hasEditorId)) {
				a_job.direct = true;
				a_job.loadTimeout = kDirectLoadTimeout;
				RE::NiPoint3 pos;
				if (a_job.exact) {
					pos = { a_job.exact->x, a_job.exact->y, a_job.exact->z + Entry::kAboveSavedSpot };
				} else {
					pos = { (static_cast<float>(a_job.x) + 0.5f) * kCellSize, (static_cast<float>(a_job.y) + 0.5f) * kCellSize,
						Entry::QueueHeight(DefaultLandHeight(a_job.world)) };
					a_job.heading = player->GetAngleZ();
				}
				const auto heading = a_job.exact ? a_job.heading : player->GetAngleZ();
				auto*      target = a_job.world;
				SKSE::log::info("jumpto: direct move to {} at {:.0f}, {:.0f}, {:.0f}", Name(target), pos.x, pos.y, pos.z);
				Start(a_job, [target, pos, heading] { QueueMove(target, nullptr, pos, heading); });
				return;
			}

			if (!hasEditorId) {
				Print(std::format("jumpto: worldspace {:08X} has no editor ID, which the game needs to move you there", a_job.world->GetFormID()));
				return;
			}
			a_job.cow = std::format("cow {} {} {}", edid, a_job.x, a_job.y);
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

		// ---------- places by name ----------

		void GoMarker(const Marker& a_marker)
		{
			Job job;
			job.world = a_marker.world;
			const auto* from = a_marker.target ? a_marker.target : a_marker.ref;
			const auto  pos = from->GetPosition();
			job.exact = RE::NiPoint3{ pos.x, pos.y, pos.z };
			job.heading = from->GetAngleZ();
			job.nearPoint = a_marker.target == nullptr;  // no fast travel target: the marker itself, checked for room
			Print(std::format("jumpto: going to {} ({})", a_marker.name, a_marker.target ? "its fast travel target" : "the marker itself"));
			GoExterior(job);
		}

		// A built-in place: a city is just inside its gate (as the city worldspace alone), another place is
		// the map marker's fast travel target, read live, else the vanilla numbers.
		void GoDefault(const Names::DefaultPlace& a_place)
		{
			auto* handler = RE::TESDataHandler::GetSingleton();
			Job   job;
			if (const auto* city = Names::CityOf(a_place)) {
				job.world = RE::TESForm::LookupByID<RE::TESWorldSpace>(city->world);
				if (!job.world) {
					Print(Names::PluginNotLoadedMessage(a_place.name, a_place.plugin));
					return;
				}
				const auto arrival = Entry::InsideArrival(ReadGates(*city, job.world), *city);
				job.exact = RE::NiPoint3{ arrival.pos.x, arrival.pos.y, arrival.pos.z };
				job.heading = arrival.heading;
				Print(std::format("jumpto: going to {} (just inside its gate)", a_place.name));
				GoExterior(job);
				return;
			}
			if (!handler->LookupModByName(a_place.plugin)) {
				Print(Names::PluginNotLoadedMessage(a_place.name, a_place.plugin));
				return;
			}
			job.world = handler->LookupForm<RE::TESWorldSpace>(a_place.world, a_place.plugin);
			if (!job.world) {
				Print(std::format("jumpto: the worldspace of {} isn't in {}", a_place.name, a_place.plugin));
				return;
			}
			Entry::Vec3 pos = a_place.position;
			float       heading = a_place.heading;
			if (auto* target = handler->LookupForm<RE::TESObjectREFR>(a_place.target, a_place.plugin); target && !target->IsDeleted()) {
				const auto live = target->GetPosition();
				pos = { live.x, live.y, live.z };
				heading = Entry::WrapHeading(target->GetAngleZ());
			} else {
				SKSE::log::info("jumpto: {}: the fast travel target {:06X} isn't in memory; using the vanilla numbers", a_place.name, a_place.target);
			}
			job.exact = RE::NiPoint3{ pos.x, pos.y, pos.z };
			job.heading = heading;
			Print(std::format("jumpto: going to {}", a_place.name));
			GoExterior(job);
		}

		void BackJump(std::string_view a_name);

		// The user's own saved jump under a place's name.
		void UseOverride(const std::string& a_stored)
		{
			Print(Names::UsingOwnMessage(a_stored));
			BackJump(a_stored);
		}

		void ListPlaces(std::string_view a_text)
		{
			const auto names = SavedNames();
			const auto mine = [&](std::string_view a_name) { return Names::FindOverride(names, a_name).has_value(); };
			const auto key = Names::Normalize(a_text);
			const auto line = [&](Names::Group a_group, std::string_view a_title) {
				std::string text;
				for (const auto& place : Names::Defaults()) {
					if (place.group != a_group || (!key.empty() && Names::Normalize(place.name).find(key) == std::string::npos)) {
						continue;
					}
					text += std::format("{}{}{}", text.empty() ? "" : ", ", place.name, mine(place.name) ? " (yours)" : "");
				}
				if (!text.empty()) {
					Print(std::format("  {}: {}", a_title, text));
				}
				return !text.empty();
			};
			Print("jumpto: places (any map marker name works too, e.g. jumpto bleak falls barrow)");
			const bool cities = line(Names::Group::kCity, "Cities");
			const bool towns = line(Names::Group::kTown, "Towns and villages");
			if (key.empty()) {
				return;
			}
			std::vector<const Marker*> matching;
			for (const auto& marker : Markers()) {
				if (marker.key.find(key) != std::string::npos) {
					matching.push_back(&marker);
				}
			}
			std::ranges::sort(matching, {}, [](const Marker* a_marker) { return a_marker->key; });
			constexpr std::size_t kMost = 40;
			if (!matching.empty()) {
				Print(std::format("  Map markers with '{}' in the name: {}", a_text, matching.size()));
			}
			for (std::size_t i = 0; i < matching.size() && i < kMost; ++i) {
				Print(std::format("    {}{}  ({})", matching[i]->name, mine(matching[i]->name) ? " (yours)" : "", ShortName(matching[i]->world)));
			}
			if (matching.size() > kMost) {
				Print(std::format("    ... and {} more (type more of the name)", matching.size() - kMost));
			}
			if (!cities && !towns && matching.empty()) {
				Print(std::format("jumpto: no place has '{}' in its name", a_text));
			}
		}

		void ResetOne(std::string_view a_name)
		{
			const auto name = Trim(a_name);
			auto*      store = Saved();
			if (name.empty()) {
				Print("jumpto reset <place>: needs a place name (or 'all'); jumpto places lists them");
				return;
			}
			const auto stored = Names::FindOverride(SavedNames(), name);
			const bool known = Names::FindDefault(name) != nullptr || (Names::Normalize(name).size() > 0 && IsPlaceKey(Names::Normalize(name)));
			if (stored && known && store && store->Remove(*stored)) {
				std::string error;
				if (!store->Write(error)) {
					Print(std::format("jumpto: reset for this session only: {}", error));
				}
				Print(Names::BackToDefaultMessage(name));
				return;
			}
			Print(known ? Names::AlreadyDefaultMessage(name) : Names::NotAPlaceMessage(name));
		}

		// The saved jumps that are overrides of a place.
		std::vector<std::string> OverriddenPlaces()
		{
			return Names::Overrides(SavedNames(), [](const std::string& a_key) { return IsPlaceKey(a_key); });
		}

		void ResetAll(Names::ResetConfirm::Action a_action)
		{
			const auto overrides = OverriddenPlaces();
			if (overrides.empty()) {
				g_reset.Cancel();
				Print("jumpto: no place has your own spot; every place uses its default");
				return;
			}
			std::string list;
			for (const auto& name : overrides) {
				list += std::format("{}'{}'", list.empty() ? "" : ", ", name);
			}
			if (a_action == Names::ResetConfirm::Action::kList) {
				Print(std::format("jumpto: reset all would delete your own spots for: {}", list));
				Print("jumpto: run 'jumpto reset all' again, as the very next jumpto command, to do it (your other saved jumps are not touched)");
				return;
			}
			auto*       store = Saved();
			std::size_t removed = 0;
			for (const auto& name : overrides) {
				removed += store && store->Remove(name);
			}
			std::string error;
			if (store && !store->Write(error)) {
				Print(std::format("jumpto: reset for this session only: {}", error));
			}
			Print(std::format("jumpto: {} place{} back to the default: {}", removed, removed == 1 ? " is" : "s are", list));
		}

		void BackJump(std::string_view a_name)
		{
			auto*      store = Saved();
			auto       place = store ? store->Get(Trim(a_name)) : std::nullopt;
			if (!place && store) {
				// Spelled differently from how it was saved ("raven-rock" for "Raven Rock"): an override of a place.
				if (const auto stored = Names::FindOverride(SavedNames(), a_name); stored && IsPlaceKey(Names::Normalize(*stored))) {
					place = store->Get(*stored);
				}
			}
			if (!place) {
				// No saved jump of that name: a place by its name is its default.
				if (const auto* def = Names::FindDefault(a_name)) {
					GoDefault(*def);
					return;
				}
				if (const auto* marker = PickMarker(a_name)) {
					GoMarker(*marker);
					return;
				}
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

		// A worldspace given without a cell.
		void WorldAlone(RE::TESWorldSpace* a_world, std::string_view a_typed)
		{
			const auto spot = AloneSpot(a_world);
			if (!spot) {
				const auto label = a_world->GetFormEditorID() && *a_world->GetFormEditorID() ? ShortName(a_world) : std::string{ a_typed };
				Print(Entry::WhichCellMessage(label));
				return;
			}
			Job job;
			job.world = a_world;
			job.exact = RE::NiPoint3{ spot->arrival.pos.x, spot->arrival.pos.y, spot->arrival.pos.z };
			job.heading = spot->arrival.heading;
			GoExterior(job);
		}

		// ---------- people by name ----------
		//
		// The index has two sources merged by the reference's form ID. LIVE: every actor reference in memory, with
		// its base's current name and its current cell and position; it wins, since NPCs walk around, follow you or
		// are moved by mods and quests. PLUGINS: the placed actors (ACHR) of the load order that are not in memory
		// (a temporary actor's form doesn't exist until its cell loads), read once in the background with skqe;
		// the name comes from the live NPC record, so translations work. Leveled placements have no name until
		// they are loaded, so they appear only through the live part.

		struct ScanState
		{
			std::atomic<bool>                            started{ false };
			std::atomic<bool>                            done{ false };
			std::shared_ptr<const PlacedActors::Result>  result;  // set before done
			std::mutex                                   mutex;
		};
		ScanState g_scan;

		struct Person
		{
			RE::FormID         ref{ 0 };
			RE::FormID         base{ 0 };
			std::string        name;
			bool               live{ false };
			bool               interior{ false };
			RE::TESObjectCELL* cell{ nullptr };   // an interior's cell; the loaded cell of a live actor
			RE::TESWorldSpace* world{ nullptr };  // an exterior's worldspace
			RE::NiPoint3       pos;
			bool               disabled{ false };
			bool               dead{ false };
			bool               unique{ false };
			std::string        place;
		};

		std::string CellText(const RE::TESObjectCELL* a_cell)
		{
			if (!a_cell) {
				return {};
			}
			const auto* name = a_cell->GetName();
			if (name && *name) {
				return name;
			}
			const auto* edid = a_cell->GetFormEditorID();
			return edid && *edid ? std::string{ edid } : std::format("cell {:08X}", a_cell->GetFormID());
		}

		std::string PlaceText(const RE::TESObjectCELL* a_interior, const RE::TESWorldSpace* a_world, const RE::NiPoint3& a_pos, const char* a_location)
		{
			if (a_interior) {
				return CellText(a_interior);
			}
			auto text = std::format("{} {},{}", a_world ? ShortName(a_world) : std::string{ "?" }, Entry::GridOf(a_pos.x), Entry::GridOf(a_pos.y));
			if (a_location && *a_location) {
				text = std::format("{} ({})", a_location, text);
			}
			return text;
		}

		// The runtime form ID of a plugin's form (0 if the plugin isn't loaded).
		class IdMaker
		{
		public:
			RE::FormID operator()(const PlacedActors::FormKey& a_key)
			{
				auto it = _files.find(a_key.owner);
				if (it == _files.end()) {
					const auto* file = RE::TESDataHandler::GetSingleton()->LookupModByName(a_key.owner);
					it = _files.emplace(a_key.owner, file && file->compileIndex != 0xFF ? file : nullptr).first;
				}
				const auto* file = it->second;
				if (!file) {
					return 0;
				}
				return file->IsLight() ? (0xFE000000u | (static_cast<std::uint32_t>(file->GetSmallFileCompileIndex()) << 12) | (a_key.local & 0xFFFu)) :
				                         (static_cast<std::uint32_t>(file->compileIndex) << 24) | (a_key.local & 0xFFFFFFu);
			}

		private:
			std::unordered_map<std::string, const RE::TESFile*> _files;
		};

		// At kDataLoaded: the load order, and a worker that reads the placed actors of every plugin.
		void StartPlacedScan()
		{
			if (g_scan.started.exchange(true)) {
				return;
			}
			std::vector<PlacedActors::File> files;
			std::error_code                 ec;
			const auto                      data = std::filesystem::absolute(std::filesystem::path("Data"), ec);
			for (const auto* file : RE::TESDataHandler::GetSingleton()->files) {
				if (file && file->compileIndex != 0xFF) {
					const std::string name{ file->GetFilename() };
					files.push_back({ name, data / name });
				}
			}
			SKSE::log::info("jumpto: reading the placed actors of {} plugins in the background", files.size());
			std::thread([files = std::move(files)] {
				auto result = std::make_shared<PlacedActors::Result>(PlacedActors::Scan(files, nullptr));
				SKSE::log::info("jumpto: placed actors read in {:.0f} ms: {} placements kept ({} ACHR records in {} plugins, {} plugins without, {} failed, {} deleted by the winner, {} unreadable)",
					result->milliseconds, result->placed.size(), result->records, result->filesRead, result->filesWithout, result->filesFailed, result->deleted, result->unreadable);
				for (const auto& note : result->notes) {
					SKSE::log::warn("jumpto: {}", note);
				}
				{
					const std::lock_guard lock{ g_scan.mutex };
					g_scan.result = std::move(result);
				}
				g_scan.done = true;
			}).detach();
		}

		float DistanceTo(RE::PlayerCharacter* a_player, const Person& a_person)
		{
			const auto* here = a_player->GetParentCell();
			if (!here) {
				return -1.0f;
			}
			const bool inInterior = here->IsInteriorCell();
			if (a_person.interior ? !(inInterior && a_person.cell == here) : (inInterior || a_player->GetWorldspace() != a_person.world)) {
				return -1.0f;
			}
			const auto pos = a_player->GetPosition();
			return std::sqrt((pos.x - a_person.pos.x) * (pos.x - a_person.pos.x) + (pos.y - a_person.pos.y) * (pos.y - a_person.pos.y) +
			                 (pos.z - a_person.pos.z) * (pos.z - a_person.pos.z));
		}

		// Everyone with the unique flag: the actors in memory, then the placed actors from the plugins that
		// aren't. a_others: the names of the NPCs left out because they aren't unique (guards, bandits ...).
		std::vector<Person> BuildPeople(std::set<std::string>* a_others = nullptr)
		{
			std::vector<Person>        people;
			std::unordered_set<RE::FormID> seen;
			// Only collect under the form map's lock. Everything below may look forms up, which takes that
			// lock again: while another thread waits to write, that would never return.
			std::vector<RE::Actor*> actors;
			{
				auto [map, lock] = RE::TESForm::GetAllForms();
				const RE::BSReadLockGuard guard{ lock };
				if (map) {
					for (const auto& [id, form] : *map) {
						if (form && form->Is(RE::FormType::ActorCharacter)) {
							actors.push_back(static_cast<RE::Actor*>(form));
						}
					}
				}
			}
			{
				for (auto* actor : actors) {
					if (actor->IsPlayerRef() || actor->IsDeleted()) {
						continue;
					}
					const auto* base = actor->GetActorBase();
					const char* name = base ? base->GetName() : nullptr;
					auto*       cell = actor->GetParentCell();
					if (!name || !*name || !cell) {
						continue;
					}
					if (!base->IsUnique()) {
						if (a_others) {
							a_others->insert(name);
						}
						continue;
					}
					Person person;
					person.ref = actor->GetFormID();
					person.base = base->GetFormID();
					person.name = name;
					person.live = true;
					person.interior = cell->IsInteriorCell();
					person.cell = cell;
					person.world = person.interior ? nullptr : cell->GetRuntimeData().worldSpace;
					if (!person.interior && !person.world) {
						continue;
					}
					person.pos = actor->GetPosition();
					person.disabled = actor->IsDisabled();
					person.dead = actor->IsDead();
					person.unique = base->IsUnique();
					const auto* location = actor->GetCurrentLocation();
					person.place = PlaceText(person.interior ? cell : nullptr, person.world, person.pos, location ? location->GetName() : nullptr);
					seen.insert(person.ref);
					people.push_back(std::move(person));
				}
			}
			std::shared_ptr<const PlacedActors::Result> placed;
			if (g_scan.done) {
				const std::lock_guard lock{ g_scan.mutex };
				placed = g_scan.result;
			} else if (g_scan.started) {
				Print("jumpto: the plugins are still being read for people who aren't in memory; using the actors in memory for now");
			}
			if (placed) {
				IdMaker ids;
				for (const auto& entry : placed->placed) {
					const auto ref = ids(entry.ref);
					if (!ref || seen.contains(ref)) {
						continue;
					}
					auto* base = RE::TESForm::LookupByID<RE::TESNPC>(ids(entry.base));
					const char* name = base ? base->GetName() : nullptr;
					if (!name || !*name) {
						continue;  // a leveled actor (no name until it is loaded), or not an NPC
					}
					if (!base->IsUnique()) {
						if (a_others) {
							a_others->insert(name);
						}
						continue;
					}
					Person person;
					person.ref = ref;
					person.base = base->GetFormID();
					person.name = name;
					person.pos = { entry.x, entry.y, entry.z };
					person.disabled = entry.disabled;
					person.unique = base->IsUnique();
					if (entry.world) {
						person.world = RE::TESForm::LookupByID<RE::TESWorldSpace>(ids(*entry.world));
						if (!person.world) {
							continue;
						}
					} else {
						person.interior = true;
						person.cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(ids(entry.cell));
						if (!person.cell) {
							continue;
						}
					}
					person.place = PlaceText(person.interior ? person.cell : nullptr, person.world, person.pos, nullptr);
					people.push_back(std::move(person));
				}
			}
			return people;
		}

		Npc::Candidate CandidateOf(RE::PlayerCharacter* a_player, const Person& a_person)
		{
			Npc::Candidate candidate;
			candidate.id = a_person.ref;
			candidate.base = a_person.base;
			candidate.name = a_person.name;
			candidate.place = a_person.place;
			candidate.enabled = !a_person.disabled;
			candidate.alive = !a_person.dead;
			candidate.unique = a_person.unique;
			candidate.distance = DistanceTo(a_player, a_person);
			return candidate;
		}

		// An interior with no way to stand in it: a holding cell (an actor parked while a quest needs them).
		bool IsHoldingCell(const Person& a_person)
		{
			if (!a_person.interior || !a_person.cell) {
				return false;
			}
			std::string text = CellText(a_person.cell);
			if (const auto* edid = a_person.cell->GetFormEditorID(); edid && *edid) {
				text += edid;
			}
			return Names::Normalize(text).find("holdingcell") != std::string::npos;
		}

		void GoPerson(RE::PlayerCharacter* a_player, const Person& a_person, bool a_force)
		{
			if (!a_force) {
				if (a_person.disabled) {
					Print(Npc::NotInWorldMessage(a_person.name, "disabled"));
					return;
				}
				if (IsHoldingCell(a_person)) {
					Print(Npc::NotInWorldMessage(a_person.name, "in a holding cell"));
					return;
				}
			}
			Print(std::format("jumpto: {}{} is in {}", a_person.name, a_person.dead ? " (dead; going to the body)" : "", a_person.place));
			Job job;
			job.personRef = a_person.ref;
			job.personName = a_person.name;
			job.exact = a_person.pos;
			job.world = a_person.world;
			job.interior = a_person.interior ? a_person.cell : nullptr;
			job.x = Entry::GridOf(a_person.pos.x);
			job.y = Entry::GridOf(a_person.pos.y);
			if (a_person.live && a_person.cell && a_person.cell == a_player->GetParentCell()) {
				// Already in this loaded cell: just move beside them, no loading.
				Start(job, [] {});
				if (g_job) {
					const auto now = Clock::now();
					g_job->attached = true;
					g_job->attachedAt = now - 2s;
					g_job->loaded3D = Count3D(a_person.cell);
					g_job->loaded3DChanged = now - 1s;
				}
				return;
			}
			if (a_person.interior) {
				GoInterior(job);
			} else {
				GoExterior(job);
			}
		}

		// ---------- searching by part of a name (0.5) ----------
		//
		// One index of everything jumpto can go to (places, saved jumps, map markers, interiors, unique people, worldspaces),
		// as Search::Items; the matching, ranking and paging are game-free (Search.cpp). Interiors are read live from
		// the data handler (display name, editor ID, location) once per game; the rest is read when a search runs.
		// A test cell (Search::IsTestCell, by its names) is left out of every search and only counted.

		using PeoplePtr = std::shared_ptr<std::vector<Person>>;

		struct InteriorInfo
		{
			RE::FormID  id{ 0 };
			std::string name;      // the display name; may be empty
			std::string editorId;
			std::string where;     // the cell's location's name, else its parent's; never the cell's own name
		};
		std::vector<Search::Item> g_interiorItems;  // one per interior, prepared
		bool                      g_interiorsBuilt = false;

		// The name of the cell's location, or its parent's, that isn't the cell's own name ("Raven Rock" for The Retching Netch).
		std::string LocationOf(const RE::TESObjectCELL* a_cell, const std::string& a_ownKey)
		{
			// Read from the cell's own extra data (what the game's GetLocation reads too), not through the game's function.
			const auto* extra = a_cell->extraList.GetByType<RE::ExtraLocation>();
			const auto* location = extra ? extra->location : nullptr;
			for (int depth = 0; location && depth < 8; ++depth, location = location->parentLoc) {
				const char* name = location->GetName();
				if (name && *name && Search::KeyNoThe(name) != a_ownKey) {
					return name;
				}
			}
			return {};
		}

		const std::vector<Search::Item>& InteriorItems()
		{
			if (g_interiorsBuilt) {
				return g_interiorItems;
			}
			const auto started = Clock::now();
			g_interiorsBuilt = true;
			g_interiorItems.clear();
			for (auto* cell : RE::TESDataHandler::GetSingleton()->interiorCells) {
				if (!cell || cell->IsDeleted()) {
					continue;
				}
				const char* name = cell->GetName();
				const char* edid = cell->GetFormEditorID();
				std::string display = name ? name : "";
				std::string editorId = edid ? edid : "";
				if (display.empty() && editorId.empty()) {
					continue;
				}
				auto       where = LocationOf(cell, Search::KeyNoThe(display));
				const bool testCell = Search::IsTestCell(display, editorId);
				auto item = Search::Make(Search::Kind::kInterior, std::move(display), std::move(editorId), std::move(where), true);
				item.id = cell->GetFormID();
				item.hidden = testCell;
				item.mergeKey = std::format("c:{:08X}", item.id);
				g_interiorItems.push_back(std::move(item));
			}
			const auto withLocation = std::ranges::count_if(g_interiorItems, [](const Search::Item& a_item) { return !a_item.where.empty(); });
			const auto testCells = std::ranges::count_if(g_interiorItems, [](const Search::Item& a_item) { return a_item.hidden; });
			SKSE::log::info("jumpto: {} interior cells indexed in {:.1f} ms, {} with a location name, {} test cells hidden", g_interiorItems.size(), std::chrono::duration<double, std::milli>(Clock::now() - started).count(), withLocation, testCells);
			return g_interiorItems;
		}

		std::string WorldLabel(const RE::TESWorldSpace* a_world)
		{
			const char* name = a_world->GetName();
			return name && *name ? std::string{ name } : ShortName(a_world);
		}

		// Everything of the kinds asked for. People are read once and kept in a_people.
		std::vector<Search::Item> BuildItems(RE::PlayerCharacter* a_player, unsigned a_kinds, PeoplePtr& a_people)
		{
			using Search::Kind;
			std::vector<Search::Item> items;
			const auto                names = SavedNames();
			if (a_kinds & Search::Bit(Kind::kPlace)) {
				const auto defaults = Names::Defaults();
				for (std::size_t i = 0; i < defaults.size(); ++i) {
					auto item = Search::Make(Kind::kPlace, std::string{ defaults[i].name });
					item.mergeKey = "k:" + Names::Normalize(defaults[i].name);
					item.mine = Names::FindOverride(names, defaults[i].name).has_value();
					item.index = i;
					items.push_back(std::move(item));
				}
			}
			if (a_kinds & Search::Bit(Kind::kJump)) {
				for (const auto& name : names) {
					const auto key = Names::Normalize(name);
					if (key.empty() || IsPlaceKey(key)) {
						continue;  // the own spot of a place is part of that place
					}
					auto item = Search::Make(Kind::kJump, name);
					item.mergeKey = "j:" + key;
					items.push_back(std::move(item));
				}
			}
			if (a_kinds & Search::Bit(Kind::kMarker)) {
				const auto& markers = Markers();
				for (std::size_t i = 0; i < markers.size(); ++i) {
					if (Names::FindDefault(markers[i].name)) {
						continue;  // a built-in place and its own map marker are one entry
					}
					auto item = Search::Make(Kind::kMarker, markers[i].name, "", WorldLabel(markers[i].world));
					item.mergeKey = std::format("m:{}:{:08X}", markers[i].key, markers[i].world->GetFormID());
					item.id = markers[i].ref->GetFormID();
					item.index = i;
					items.push_back(std::move(item));
				}
			}
			if (a_kinds & Search::Bit(Kind::kInterior)) {
				const auto& interiors = InteriorItems();
				items.insert(items.end(), interiors.begin(), interiors.end());
			}
			if (a_kinds & Search::Bit(Kind::kPerson)) {
				if (!a_people) {
					a_people = std::make_shared<std::vector<Person>>(BuildPeople());
				}
				// One entry per person: the reference that is enabled and alive, else the first.
				std::unordered_map<RE::FormID, std::size_t> best;
				const auto score = [&](const Person& a_person) { return (a_person.disabled ? 0 : 2) + (a_person.dead ? 0 : 1); };
				for (std::size_t i = 0; i < a_people->size(); ++i) {
					const auto& person = (*a_people)[i];
					if (const auto it = best.find(person.base); it == best.end() || score(person) > score((*a_people)[it->second])) {
						best[person.base] = i;
					}
				}
				std::vector<std::size_t> chosen;
				chosen.reserve(best.size());
				for (const auto& [base, index] : best) {
					chosen.push_back(index);
				}
				std::ranges::sort(chosen);
				for (const auto index : chosen) {
					const auto& person = (*a_people)[index];
					auto        item = Search::Make(Kind::kPerson, person.name, "", person.place, true);
					item.disabled = person.disabled;
					item.dead = person.dead;
					item.distance = DistanceTo(a_player, person);
					item.id = person.ref;
					item.index = index;
					items.push_back(std::move(item));
				}
			}
			if (a_kinds & Search::Bit(Kind::kWorld)) {
				for (auto* world : RE::TESDataHandler::GetSingleton()->GetFormArray<RE::TESWorldSpace>()) {
					if (!world) {
						continue;
					}
					const char* name = world->GetName();
					const char* edid = world->GetFormEditorID();
					if ((!name || !*name) && (!edid || !*edid)) {
						continue;
					}
					if (name && Names::FindDefault(name)) {
						continue;  // Whiterun's worldspace is Whiterun
					}
					auto item = Search::Make(Kind::kWorld, name ? name : "", edid ? edid : "");
					item.id = world->GetFormID();
					item.mergeKey = std::format("w:{:08X}", item.id);
					items.push_back(std::move(item));
				}
			}
			Search::Merge(items);
			return items;
		}

		// Goes where an entry of a list or of a search result leads.
		void GoItem(RE::PlayerCharacter* a_player, const Search::Item& a_item, const PeoplePtr& a_people, bool a_force)
		{
			switch (a_item.kind) {
			case Search::Kind::kPlace:
				if (const auto* place = Names::FindDefault(a_item.display)) {
					if (const auto own = Names::FindOverride(SavedNames(), a_item.display)) {
						UseOverride(*own);
					} else {
						GoDefault(*place);
					}
					return;
				}
				break;
			case Search::Kind::kJump:
				BackJump(a_item.display);
				return;
			case Search::Kind::kMarker:
				for (const auto& marker : Markers()) {
					if (marker.ref->GetFormID() == a_item.id) {
						if (const auto own = Names::FindOverride(SavedNames(), marker.name)) {
							UseOverride(*own);
						} else {
							GoMarker(marker);
						}
						return;
					}
				}
				break;
			case Search::Kind::kInterior:
				if (auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(a_item.id)) {
					Job job;
					job.interior = cell;
					GoInterior(job);
					return;
				}
				break;
			case Search::Kind::kPerson:
				if (a_people && a_item.index < a_people->size()) {
					GoPerson(a_player, (*a_people)[a_item.index], a_force);
					return;
				}
				break;
			case Search::Kind::kWorld:
				if (auto* world = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_item.id)) {
					WorldAlone(world, a_item.Shown());
					return;
				}
				break;
			}
			Print(std::format("jumpto: '{}' isn't in this game any more; search again", a_item.Shown()));
		}

		Search::List g_list;         // the last list shown, whatever kind
		PeoplePtr    g_listPeople;   // what its person entries point into

		void PrintList()
		{
			for (const auto& line : g_list.Lines()) {
				Print(line);
			}
		}

		void ShowList(std::string_view a_text, std::string a_title, std::vector<Search::Item> a_items, std::size_t a_hidden, const PeoplePtr& a_people)
		{
			g_list.Set(a_text, std::move(a_title), std::move(a_items), a_hidden);
			g_listPeople = a_people;
			PrintList();
		}

		// jumpto --N--, jumpto <text> --N-- with the list shown last.
		void PickFromList(RE::PlayerCharacter* a_player, std::size_t a_number, bool a_force)
		{
			if (!g_list.Open()) {
				Print(Search::NoListMessage());
				return;
			}
			const auto* item = g_list.At(a_number);
			if (!item) {
				Print(Search::NumberRangeMessage(a_number, g_list.Items().size()));
				return;
			}
			const auto copy = *item;  // going may change nothing here, but a copy costs nothing
			GoItem(a_player, copy, g_listPeople, a_force);
		}

		// jumpto next | prev
		void TurnPage(Npc::Nav a_nav)
		{
			if (!g_list.Open()) {
				Print("jumpto: there is no list yet; search first, like jumpto *netch*");
				return;
			}
			a_nav == Npc::Nav::kNext ? g_list.Next() : g_list.Prev();
			PrintList();
		}

		// What a search found: a number picks from it; one match goes there; several are listed (a_goIfOne false: always listed).
		void Offer(RE::PlayerCharacter* a_player, std::string_view a_text, std::string a_title, std::vector<Search::Item> a_items, std::size_t a_hidden, const PeoplePtr& a_people,
			std::optional<std::size_t> a_number, bool a_force, bool a_goIfOne = true)
		{
			if (a_number) {
				if (*a_number == 0 || *a_number > a_items.size()) {
					Print(Search::NumberRangeMessage(*a_number, a_items.size()));
					return;
				}
				GoItem(a_player, a_items[*a_number - 1], a_people, a_force);
				return;
			}
			if (a_items.size() == 1 && a_goIfOne) {
				GoItem(a_player, a_items.front(), a_people, a_force);
				return;
			}
			ShowList(a_text, std::move(a_title), std::move(a_items), a_hidden, a_people);
		}

		std::vector<Search::Item> Pick(const std::vector<Search::Item>& a_items, const std::vector<std::size_t>& a_hits)
		{
			std::vector<Search::Item> picked;
			picked.reserve(a_hits.size());
			for (const auto index : a_hits) {
				picked.push_back(a_items[index]);
			}
			return picked;
		}

		void LogSearch(std::string_view a_what, std::string_view a_text, std::size_t a_indexed, std::size_t a_found, std::size_t a_hidden, Clock::time_point a_started)
		{
			SKSE::log::info("jumpto: {} '{}': {} found of {} indexed, {} test cells left out, {:.1f} ms", a_what, a_text, a_found, a_indexed, a_hidden,
				std::chrono::duration<double, std::milli>(Clock::now() - a_started).count());
		}

		// A pattern with * or ? over the kinds asked for: one match goes, several are listed.
		void WildcardSearch(RE::PlayerCharacter* a_player, std::string_view a_text, unsigned a_kinds, std::optional<std::size_t> a_number, bool a_force, PeoplePtr a_people = nullptr)
		{
			const auto started = Clock::now();
			const auto pattern = Search::MakePattern(a_text);
			if (pattern.literal < 2) {
				Print(Search::TooShortMessage(a_text));
				return;
			}
			const auto items = BuildItems(a_player, a_kinds, a_people);
			const auto result = Search::ByPattern(items, pattern, a_kinds);
			LogSearch("pattern", a_text, items.size(), result.hits.size(), result.hidden, started);
			if (result.hits.empty()) {
				Print(Search::PatternNoMatchMessage(a_text, result.hidden));
				if (Search::LooksLikeRegex(a_text)) {
					Print(Search::RegexHint(a_text));
				}
				return;
			}
			const auto count = result.hits.size();
			Offer(a_player, a_text, std::format("{} match{} for '{}'", count, count == 1 ? "" : "es", a_text), Pick(items, result.hits), result.hidden, a_people, a_number, a_force);
		}

		// Nothing had the exact name. Every typed word in a name, an editor ID or a location; then close spellings; then the error.
		void NothingMatched(RE::PlayerCharacter* a_player, std::string_view a_text, PeoplePtr a_people, bool a_notUnique, std::optional<std::size_t> a_number, bool a_force)
		{
			const auto started = Clock::now();
			const auto items = BuildItems(a_player, Search::kAllKinds, a_people);
			const auto words = Search::ByWords(items, a_text);
			if (!words.hits.empty()) {
				LogSearch("words", a_text, items.size(), words.hits.size(), words.hidden, started);
				const auto count = words.hits.size();
				Offer(a_player, a_text, std::format("{} match{} for '{}'", count, count == 1 ? "" : "es", a_text), Pick(items, words.hits), words.hidden, a_people, a_number, a_force);
				return;
			}
			if (a_notUnique) {
				Print(Npc::NotUniqueMessage(a_text));
				return;
			}
			const auto close = Search::ByCloseSpelling(items, a_text);
			LogSearch("close spellings of", a_text, items.size(), close.hits.size(), words.hidden, started);
			if (!close.hits.empty()) {
				// Never an automatic jump: always a list (a number still picks).
				Offer(a_player, a_text, Search::DidYouMeanTitle(a_text), Pick(items, close.hits), 0, a_people, a_number, a_force, false);
				return;
			}
			Print(Search::NoMatchMessage(a_text, words.hidden));
			if (Search::LooksLikeRegex(a_text)) {
				Print(Search::RegexHint(a_text));
			}
		}

		// jumpto places <pattern>: places and map markers that match, as a list.
		void PlacesSearch(RE::PlayerCharacter* a_player, std::string_view a_text)
		{
			const auto pattern = Search::MakePattern(a_text);
			if (pattern.literal < 2) {
				Print(Search::TooShortMessage(a_text));
				return;
			}
			constexpr unsigned kinds = Search::Bit(Search::Kind::kPlace) | Search::Bit(Search::Kind::kMarker);
			PeoplePtr          none;
			const auto         items = BuildItems(a_player, kinds, none);
			const auto         result = Search::ByPattern(items, pattern, kinds);
			if (result.hits.empty()) {
				Print(std::format("jumpto: no place or map marker matches '{}'", a_text));
				return;
			}
			ShowList(a_text, std::format("{} places and map markers match '{}'", result.hits.size(), a_text), Pick(items, result.hits), 0, nullptr);
		}

		// Finds the people for a typed name or form ID, ranked.
		struct Found
		{
			PeoplePtr                   people;
			std::vector<Npc::Candidate> sorted;
			std::unordered_map<RE::FormID, std::size_t> byId;  // into people
			bool                        notUnique{ false };     // nobody, but NPCs without the unique flag match
		};

		Found FindPeople(RE::PlayerCharacter* a_player, const Npc::Query& a_query)
		{
			Found found;
			std::set<std::string> others;
			found.people = std::make_shared<std::vector<Person>>(BuildPeople(&others));
			const auto&              people = *found.people;
			std::vector<std::size_t> hits;
			if (a_query.formId) {
				for (std::size_t i = 0; i < people.size(); ++i) {
					if (people[i].ref == *a_query.formId || people[i].base == *a_query.formId) {
						hits.push_back(i);
					}
				}
			} else {
				std::vector<std::string> names;
				names.reserve(people.size());
				for (const auto& person : people) {
					names.push_back(person.name);
				}
				hits = Npc::Match(names, a_query.text).indices;
			}
			for (const auto i : hits) {
				found.sorted.push_back(CandidateOf(a_player, people[i]));
				found.byId[people[i].ref] = i;
			}
			Npc::SortForList(found.sorted);
			if (hits.empty()) {
				if (a_query.formId) {
					auto*       form = RE::TESForm::LookupByID(*a_query.formId);
					const auto* actor = form ? form->As<RE::Actor>() : nullptr;
					const auto* base = actor ? actor->GetActorBase() : form ? form->As<RE::TESNPC>() : nullptr;
					found.notUnique = base && !base->IsUnique();
				} else {
					const std::vector<std::string> names{ others.begin(), others.end() };
					found.notUnique = !Npc::Match(names, a_query.text).indices.empty();
				}
			}
			return found;
		}

		// "jumpto npc <name>" and "jumpto <name>" once nothing else has that name: one enabled, living, unique person
		// is taken directly; otherwise the list, nearest first; --N-- picks.
		void GoPeople(RE::PlayerCharacter* a_player, const Npc::Query& a_query, Found& a_found)
		{
			const auto&               sorted = a_found.sorted;
			std::vector<Search::Item> items;
			for (const auto& candidate : sorted) {
				const auto  index = a_found.byId.at(candidate.id);
				const auto& person = (*a_found.people)[index];
				auto        item = Search::Make(Search::Kind::kPerson, person.name, "", person.place, true);
				item.disabled = !candidate.enabled;
				item.dead = !candidate.alive;
				item.distance = candidate.distance;
				item.id = person.ref;
				item.index = index;
				items.push_back(std::move(item));
			}
			if (a_query.number) {
				// The list as it was last shown for this name, else a fresh one.
				if (g_list.Open() && g_list.Key() == Names::Normalize(a_query.text)) {
					PickFromList(a_player, *a_query.number, a_query.force);
					return;
				}
				Offer(a_player, a_query.text, {}, std::move(items), 0, a_found.people, a_query.number, a_query.force);
				return;
			}
			if (const auto pick = Npc::AutoPick(sorted)) {
				GoItem(a_player, items[*pick], a_found.people, a_query.force);
				return;
			}
			const auto count = items.size();
			ShowList(a_query.text, std::format("{} people match '{}'", count, a_query.text), std::move(items), 0, a_found.people);
		}

		void PersonCommand(RE::PlayerCharacter* a_player, std::string_view a_rest)
		{
			const auto query = Npc::ParseQuery(a_rest);
			if (query.text.empty()) {
				if (query.number) {
					PickFromList(a_player, *query.number, query.force);
					return;
				}
				Print("jumpto npc <name> [--N--] [force]    go to a unique NPC by name or form ID; jumpto npcs [text] lists them; * and ? work in the name");
				return;
			}
			if (Search::HasWildcard(query.text)) {
				WildcardSearch(a_player, query.text, Search::Bit(Search::Kind::kPerson), query.number, query.force);
				return;
			}
			auto found = FindPeople(a_player, query);
			if (found.sorted.empty()) {
				Print(found.notUnique ? Npc::NotUniqueMessage(query.text) : Npc::NoOneMessage(query.text));
				return;
			}
			GoPeople(a_player, query, found);
		}

		// jumpto npcs [text] | next | prev
		void ListPeople(RE::PlayerCharacter* a_player, std::string_view a_rest)
		{
			const auto args = Npc::ParseListArgs(a_rest);
			if (args.nav != Npc::Nav::kNone) {
				TurnPage(args.nav);
				return;
			}
			const bool wildcard = Search::HasWildcard(args.text);
			if (wildcard && Search::LiteralCount(args.text) < 2) {
				Print(Search::TooShortMessage(args.text));
				return;
			}
			std::set<std::string> others;
			auto                  people = std::make_shared<std::vector<Person>>(BuildPeople(&others));
			std::vector<std::size_t> hits;
			if (args.text.empty()) {
				for (std::size_t i = 0; i < people->size(); ++i) {
					hits.push_back(i);
				}
			} else if (wildcard) {
				const auto pattern = Search::MakePattern(args.text);
				for (std::size_t i = 0; i < people->size(); ++i) {
					const auto& name = (*people)[i].name;
					if (Search::WildMatch(pattern.text, Names::Normalize(name)) || Search::WildMatch(pattern.text, Search::KeyNoThe(name))) {
						hits.push_back(i);
					}
				}
			} else {
				std::vector<std::string> names;
				names.reserve(people->size());
				for (const auto& person : *people) {
					names.push_back(person.name);
				}
				hits = Npc::Match(names, args.text).indices;
			}
			if (hits.empty()) {
				const std::vector<std::string> otherNames{ others.begin(), others.end() };
				const bool                     notUnique = !args.text.empty() && !wildcard && !Npc::Match(otherNames, args.text).indices.empty();
				Print(notUnique ? Npc::NotUniqueMessage(args.text) : Npc::NoOneMessage(args.text));
				return;
			}
			// One line per person: the reference that is enabled and alive if there is one.
			std::unordered_map<RE::FormID, std::size_t> best;
			const auto score = [&](const Person& a_person) { return (a_person.disabled ? 0 : 2) + (a_person.dead ? 0 : 1); };
			for (const auto i : hits) {
				if (const auto it = best.find((*people)[i].base); it == best.end() || score((*people)[i]) > score((*people)[it->second])) {
					best[(*people)[i].base] = i;
				}
			}
			std::vector<Search::Item> items;
			for (const auto& [base, i] : best) {
				const auto& person = (*people)[i];
				auto        item = Search::Make(Search::Kind::kPerson, person.name, "", person.place, true);
				item.disabled = person.disabled;
				item.dead = person.dead;
				item.id = person.ref;
				item.index = i;
				items.push_back(std::move(item));
			}
			std::ranges::sort(items, [](const Search::Item& a_lhs, const Search::Item& a_rhs) { return std::tie(a_lhs.sortKey, a_lhs.id) < std::tie(a_rhs.sortKey, a_rhs.id); });
			const auto count = items.size();
			ShowList(args.text, args.text.empty() ? std::format("{} unique people", count) : std::format("{} people matching '{}'", count, args.text), std::move(items), 0, people);
		}

		void Usage()
		{
			Print("jumpto X,Y[:worldspace]      exterior cell X,Y of your worldspace (Tamriel from an interior), or of the one given");
			Print("jumpto <cell>[:worldspace]   a cell by form ID or editor ID, interior or exterior");
			Print("  worldspace: form ID or editor ID, e.g. jumpto 12,5:DLC2SolstheimWorld");
			Print("jumpto <worldspace>          a worldspace alone: Solstheim = Raven Rock, Tamriel = Whiterun's gate, a city = inside its gate,");
			Print("                             any other = its entrance (jumpto :DLC2SolstheimWorld works too)");
			Print("jumpto <place>               a place by its name: whiterun, winterhold, raven rock, ... or any map marker's name");
			Print("jumpto <interior>            an interior by its name (the retching netch, bee and barb) or editor ID");
			Print("jumpto places [text]         the built-in places (and map markers matching text)");
			Print("jumpto <person>              a person by name: lydia, ulfric, teldryn sero (jumpto npc <name> [--N--] [force])");
			Print("jumpto npcs [text]           list unique NPCs (those matching text); jumpto next / prev for more pages");
			Print("jumpto *text*                SEARCH (new in 0.5): * is any text, ? is one character; every name above is searched:");
			Print("                             places, your jumps, map markers, interiors (name and editor ID), unique people, worldspaces");
			Print("                             jumpto *retching*, jumpto dinya*   one match: you go there; several: a numbered list");
			Print("jumpto --3--                 picks number 3 of the last list (also jumpto <same text> --3--);  jumpto next | prev  turn its pages");
			Print("                             without stars, a name that isn't exact is searched by its words (jumpto ivarstead inn), then by close spellings");
			Print("jumpto whereami              your position, cell and worldspace, and the jumpto line back here");
			Print("jumpto save <name>           remember where you are     jumpto back <name>   go there again");
			Print("jumpto listjumps [text]      saved jumps (with text in their name)   jumpto showjump <name>   where one is");
			Print("jumpto deletejump <name>     forget a saved jump (also removejump)");
			Print("  jumpto save whiterun = your own Whiterun instead of the default;  jumpto reset whiterun | reset all  = the default again");
			Print("  Lands a few units above the open spot nearest the cell's center, in god mode until you touch the ground.");
		}
	}

	void Command(std::string_view a_args)
	{
		const auto text = Trim(a_args);
		// "reset all" asks to be run twice in a row: every jumpto command goes through this.
		const auto firstSplit = text.find_first_of(" \t");
		const bool isResetAll = EqualsNoCase(text.substr(0, firstSplit), "reset") && firstSplit != std::string_view::npos && EqualsNoCase(Trim(text.substr(firstSplit)), "all");
		const auto resetAction = g_reset.OnCommand(isResetAll);
		if (text.empty() || text == "?" || EqualsNoCase(text, "help")) {
			Usage();
			return;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->GetParentCell()) {
			Print("jumpto: load a game first");
			return;
		}
		// With a list open, "next" and "prev" turn its pages (a place called that can't be reached meanwhile).
		if (g_list.Open()) {
			if (const auto nav = Npc::ParseListArgs(text).nav; nav != Npc::Nav::kNone) {
				TurnPage(nav);
				return;
			}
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
		if (EqualsNoCase(word, "deletejump") || EqualsNoCase(word, "removejump")) {
			DeleteJump(rest);
			return;
		}
		if (EqualsNoCase(word, "places")) {
			if (Search::HasWildcard(rest)) {
				PlacesSearch(player, rest);
			} else {
				ListPlaces(rest);
			}
			return;
		}
		if (EqualsNoCase(word, "npc")) {
			PersonCommand(player, rest);
			return;
		}
		if (EqualsNoCase(word, "npcs")) {
			ListPeople(player, rest);
			return;
		}
		if (EqualsNoCase(word, "reset")) {
			if (isResetAll) {
				ResetAll(resetAction);
			} else {
				ResetOne(rest);
			}
			return;
		}

		const auto target = Parse::Split(text);
		const auto [where, worldText, hasColon] = target;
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
		if (Parse::IsWorldOnly(target)) {
			WorldAlone(world, worldText);
			return;
		}

		Job job;
		if (const auto coords = Parse::Coordinates(where)) {
			// No worldspace given: the one you're in, or Tamriel from an interior.
			auto* current = player->GetParentCell()->IsInteriorCell() ? nullptr : player->GetWorldspace();
			job.world = world ? world : current ? current : Tamriel();
			std::tie(job.x, job.y) = *coords;
		} else {
			RE::TESObjectCELL* cell = nullptr;
			if (!hasColon && !where.empty()) {
				// X,Y was tried above. A number from the last list; a pattern with * or ?; then, in this order: your
				// own spot for a place, any saved jump, a built-in place, a cell by form ID or editor ID, a map marker
				// by its displayed name, an interior by its displayed name, a person, a worldspace alone. Then the search.
				const auto personQuery = Npc::ParseQuery(where);
				if (personQuery.number) {
					if (personQuery.text.empty() || (g_list.Open() && g_list.Key() == Names::Normalize(personQuery.text))) {
						PickFromList(player, *personQuery.number, personQuery.force);
						return;
					}
				}
				// A trailing --N-- or "force" belongs to the search, not to the name.
				const std::string_view name = (personQuery.number || personQuery.force) && !personQuery.text.empty() ? std::string_view{ personQuery.text } : where;
				if (Search::HasWildcard(name)) {
					WildcardSearch(player, name, Search::kAllKinds, personQuery.number, personQuery.force);
					return;
				}
				const auto                 names = SavedNames();
				const Names::DefaultPlace* place = nullptr;
				const Marker*              marker = nullptr;
				RE::TESWorldSpace*         alone = nullptr;
				std::optional<std::string> own;
				std::optional<std::string> saved;
				std::optional<Found>       people;
				std::vector<Search::Item>  interiors;
				const auto kind = Names::Decide(
					false,
					[&] {
						place = Names::FindDefault(name);
						own = place ? Names::FindOverride(names, name) : std::nullopt;
						return own.has_value();
					},
					[&] {
						saved = Names::FindOverride(names, name);
						return saved.has_value();
					},
					[&] { return place != nullptr; },
					[&] {
						cell = FindCell(name);
						return cell != nullptr;
					},
					[&] {
						marker = PickMarker(name);
						return marker != nullptr;
					},
					[&] {
						// An interior called that; a test cell doesn't count.
						const auto& all = InteriorItems();
						interiors = Pick(all, Search::ByExactName(all, name, Search::Kind::kInterior));
						return !interiors.empty();
					},
					[&] {
						// Not an exact name of anything else: a person?
						people = FindPeople(player, personQuery);
						return !people->sorted.empty();
					},
					[&] {
						alone = FindWorld(name);
						return alone != nullptr;
					});
				switch (kind) {
				case Names::Target::kOverride:
					UseOverride(*own);
					return;
				case Names::Target::kSaved:
					BackJump(*saved);
					return;
				case Names::Target::kDefault:
					GoDefault(*place);
					return;
				case Names::Target::kMarker:
					GoMarker(*marker);
					return;
				case Names::Target::kInterior:
				{
					// The title first: as an argument it could be made after the list has been moved away.
					auto title = std::format("{} interiors are called '{}'", interiors.size(), name);
					Offer(player, name, std::move(title), std::move(interiors), 0, nullptr, personQuery.number, personQuery.force);
					return;
				}
				case Names::Target::kPerson:
					GoPeople(player, personQuery, *people);
					return;
				case Names::Target::kWorld:
					WorldAlone(alone, name);
					return;
				case Names::Target::kCell:
					break;
				default:
					NothingMatched(player, name, people ? people->people : nullptr, people && people->notUnique, personQuery.number, personQuery.force);
					return;
				}
			} else {
				cell = where.empty() ? nullptr : FindCell(where);
				if (!cell) {
					Print(std::format("jumpto: '{}' isn't X,Y, and no cell has that form ID or editor ID{}", where,
						Parse::FormId(where) ? " (an exterior cell's form only exists while it's loaded: use its X,Y)" : ""));
					return;
				}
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

	// A save is about to load, or a new game starts: a jump under way ends, with god mode as it was.
	void OnDataLoaded()
	{
		StartPlacedScan();
	}

	void OnGameChange()
	{
		++g_epoch;
		g_list.Clear();
		g_listPeople.reset();
		g_interiorItems.clear();  // the forms of the old game are gone
		g_interiorsBuilt = false;
		g_markers.clear();  // the forms of the old game are gone
		g_markersBuilt = false;
		if (g_job) {
			GodMode() = g_job->godBefore;
			SKSE::log::info("jumpto: a game was loaded or started during a jump; the jump is dropped and god mode is back to {}", g_job->godBefore ? "on" : "off");
			g_job.reset();
		}
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> vtable{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdate::func = vtable.write_vfunc(0xAD, PlayerUpdate::thunk);
		SKSE::log::info("Hooked PlayerCharacter::Update for the jump's frame-by-frame steps");
	}
}
