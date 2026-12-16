// Unit tests for jumpto's argument parsing (no game needed). Run by ctest, or: build\jumpto_tests.exe

#include "Entry.h"
#include "Names.h"
#include "Parse.h"
#include "Places.h"

#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

namespace
{
	int g_failures = 0;
	int g_checks = 0;

	void Check(bool a_ok, std::string_view a_what)
	{
		++g_checks;
		if (!a_ok) {
			++g_failures;
			std::cerr << "FAIL: " << a_what << '\n';
		}
	}
}

int main()
{
	// Form IDs: any case, leading zeros optional, 0x optional.
	for (const auto text : { "3C"sv, "3c"sv, "0000003C"sv, "0x3c"sv, "0x3C"sv, "0X3C"sv, "0x0000003C"sv, " 3C "sv }) {
		Check(Parse::FormId(text) == 0x3Cu, std::format("FormId({}) is 3C", text));
	}
	Check(Parse::FormId("FF000801") == 0xFF000801u, "FormId of a full 8-digit ID");
	for (const auto text : { ""sv, "0x"sv, "123456789"sv, "0x123456789"sv, "G1"sv, "-3C"sv, "+3C"sv, "3C!"sv, "5,-3"sv, "WhiterunExterior01"sv }) {
		Check(!Parse::FormId(text), std::format("FormId({}) is refused", text));
	}

	// Coordinates.
	Check(Parse::Coordinates("5,-3") == std::pair{ 5, -3 }, "5,-3");
	Check(Parse::Coordinates(" -12 , 7 ") == std::pair{ -12, 7 }, "spaces around the numbers");
	Check(Parse::Coordinates("0,0") == std::pair{ 0, 0 }, "0,0");
	for (const auto text : { "5"sv, "5,"sv, ",3"sv, "a,b"sv, "5,-3,1"sv, "1.5,2"sv, "5000,0"sv, "3C"sv }) {
		Check(!Parse::Coordinates(text), std::format("Coordinates({}) is refused", text));
	}

	// where[:world].
	auto t = Parse::Split(" 5,-3 : DLC2SolstheimWorld ");
	Check(t.where == "5,-3" && t.world == "DLC2SolstheimWorld" && t.hasColon, "X,Y:world");
	t = Parse::Split("WhiterunExterior01");
	Check(t.where == "WhiterunExterior01" && t.world.empty() && !t.hasColon, "a cell alone");
	t = Parse::Split("0x3C:");
	Check(t.where == "0x3C" && t.world.empty() && t.hasColon, "a colon with nothing after it");
	t = Parse::Split("1,1:0x0000003C");
	Check(Parse::FormId(t.world) == 0x3Cu, "a worldspace by form ID");

	// Saved jumps: names, store, file round trip.
	{
		std::string error;
		Check(Places::ValidName("  my house ", error) == "my house", "names are trimmed");
		Check(!Places::ValidName("", error) && !Places::ValidName("a:b", error) && !Places::ValidName(std::string(65, 'x'), error), "bad names are refused");

		const auto dir = std::filesystem::temp_directory_path() / "skqe-better-coc-tests";
		std::filesystem::remove_all(dir);
		const auto file = dir / "jumps.json";

		Places::Place inn;
		inn.x = 1.5f;
		inn.y = -2.0f;
		inn.z = 3.0f;
		inn.angleZ = 0.25f;
		inn.interior = true;
		inn.cell = { "Skyrim.esm", 0x0133C6, "RiverwoodSleepingGiantInn" };
		inn.saved = "2026-11-13 18:30";
		Places::Place sea;
		sea.cellX = 5;
		sea.cellY = -3;
		sea.world = { "Dragonborn.esm", 0x000800, "DLC2SolstheimWorld" };
		sea.cell = { "Dragonborn.esm", 0x123, "" };

		Places::Store store;
		Check(store.Load(file, error) && store.Find("").empty(), "a missing file is an empty store");
		Check(!store.Set("Inn", inn) && !store.Set("Open sea", sea), "new names are added");
		Check(store.Set("INN", inn), "a name differing only in case replaces");
		Check(store.NameOf("inn") == "INN", "the stored spelling is the last one saved");
		Check(store.Find("") == std::vector<std::string>{ "INN", "Open sea" }, "Find lists all, sorted ignoring case");
		Check(store.Find("SEA") == std::vector<std::string>{ "Open sea" }, "Find searches ignoring case");
		Check(store.Write(error), std::format("Write ({})", error));

		Places::Store again;
		Check(again.Load(file, error), "the file reads back");
		const auto back = again.Get("inn");
		Check(back && back->interior && back->cell.plugin == "Skyrim.esm" && back->cell.localId == 0x0133C6 && back->cell.editorId == "RiverwoodSleepingGiantInn" &&
				  back->x == 1.5f && back->y == -2.0f && back->z == 3.0f && back->angleZ == 0.25f && back->saved == "2026-11-13 18:30",
			"an interior jump round-trips");
		const auto open = again.Get("open sea");
		Check(open && !open->interior && open->cellX == 5 && open->cellY == -3 && open->world.localId == 0x800 && open->world.editorId == "DLC2SolstheimWorld",
			"an exterior jump round-trips");
		Check(again.Remove("OPEN SEA") && !again.Get("open sea"), "Remove ignores case");

		{
			std::ofstream bad(file, std::ios::trunc);
			bad << "{ not json";
		}
		Places::Store broken;
		Check(!broken.Load(file, error) && !broken.Write(error), "an unreadable file is never overwritten");
		std::filesystem::remove_all(dir);
	}


	// A worldspace given without a cell.
	{
		Check(Parse::IsWorldOnly(Parse::Split(":DLC2SolstheimWorld")), ":world is a worldspace alone");
		Check(Parse::IsWorldOnly(Parse::Split(" : 0x00000800 ")), ":form ID is a worldspace alone");
		Check(!Parse::IsWorldOnly(Parse::Split("DLC2SolstheimWorld")), "a bare word is not decided by the parser (a cell of that name wins)");
		Check(!Parse::IsWorldOnly(Parse::Split("12,5:DLC2SolstheimWorld")), "X,Y:world has a cell");
		Check(!Parse::IsWorldOnly(Parse::Split(":")), "a colon alone is nothing");
		Check(Entry::IsSolstheim("Dragonborn.esm", 0x800) && Entry::IsSolstheim("dragonborn.ESM", 0x000800), "Solstheim is Dragonborn.esm 000800, ignoring case");
		Check(!Entry::IsSolstheim("Skyrim.esm", 0x800) && !Entry::IsSolstheim("Dragonborn.esm", 0x3C), "other worldspaces are not Solstheim");
		Check(Entry::WhichCellMessage("WindhelmWorld") == "jumpto: which cell of WindhelmWorld? Add X,Y, like jumpto 5,-11:WindhelmWorld", "the which-cell message");
		Check(Entry::NoCellMessage("DLC2SolstheimWorld", 200, -5) == "jumpto: DLC2SolstheimWorld has no cell 200,-5", "the no-cell message");
		Check(Entry::OpenCityMessage("Whiterun") == "jumpto: Whiterun is an open city in this game; going to its place in Tamriel", "the open-city message");
	}

	// Grid and heading arithmetic.
	{
		Check(Entry::GridOf(31883.6f) == 7 && Entry::GridOf(33411.35f) == 8, "Raven Rock is in grid 7,8");
		Check(Entry::GridOf(-0.5f) == -1 && Entry::GridOf(0.0f) == 0 && Entry::GridOf(-4096.0f) == -1 && Entry::GridOf(-4096.5f) == -2 && Entry::GridOf(4095.9f) == 0, "GridOf floors");
		Check(std::abs(Entry::WrapHeading(-0.5f) - (2 * Entry::kPi - 0.5f)) < 1e-4f && std::abs(Entry::WrapHeading(7.0f) - (7.0f - 2 * Entry::kPi)) < 1e-4f, "headings wrap into 0 .. 2 pi");
		Check(std::abs(Entry::DegreesToHeading(90.0f) - Entry::kPi / 2) < 1e-4f && std::abs(Entry::kRavenRockHeading - Entry::DegreesToHeading(331.35f)) < 0.01f, "degrees to radians");
	}

	// The game code the direct move relies on: the real bytes of AE 40442 on 1.7.104 and 1.6.1170, and 20460.
	{
		const std::array<std::uint8_t, 0x98> q1704{ 0x48, 0x8b, 0x02, 0x48, 0x89, 0x81, 0x50, 0x06, 0x00, 0x00, 0x48, 0x8b, 0x42, 0x08, 0x48, 0x89, 0x81, 0x58, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x10,
			0x89, 0x81, 0x60, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x14, 0x89, 0x81, 0x64, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x18, 0x89, 0x81, 0x68, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x1c, 0x89, 0x81, 0x6c, 0x06, 0x00, 0x00,
			0x8b, 0x42, 0x20, 0x89, 0x81, 0x70, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x24, 0x89, 0x81, 0x74, 0x06, 0x00, 0x00, 0x48, 0x8b, 0x42, 0x28, 0x48, 0x89, 0x81, 0x78, 0x06, 0x00, 0x00, 0x48, 0x8b, 0x42, 0x30,
			0x48, 0x89, 0x81, 0x80, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x38, 0x89, 0x81, 0x88, 0x06, 0x00, 0x00, 0x8b, 0x42, 0x3c, 0x89, 0x81, 0x8c, 0x06, 0x00, 0x00, 0x0f, 0xb6, 0x42, 0x40, 0x88, 0x81, 0x90, 0x06,
			0x00, 0x00, 0x0f, 0xb6, 0x42, 0x42, 0x88, 0x81, 0x92, 0x06, 0x00, 0x00, 0x0f, 0xb6, 0x42, 0x41, 0x88, 0x81, 0x91, 0x06, 0x00, 0x00, 0xc3, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc };
		Check(Entry::MatchesQueuePrologue(q1704.data(), q1704.size()), "AE 40442 on 1.7.104 matches");
		auto q1611 = q1704;  // 1.6.1170: the same code with every player offset 8 lower
		for (std::size_t i = 0; i + 3 < q1611.size(); ++i) {
			if ((q1611[i] == 0x81) && q1611[i + 2] == 0x06 && q1611[i + 3] == 0x00 && q1611[i - 1] != 0x42) {
				q1611[i + 1] = static_cast<std::uint8_t>(q1611[i + 1] - 8);
			}
		}
		Check(q1611[6] == 0x48 && Entry::MatchesQueuePrologue(q1611.data(), q1611.size()), "AE 40442 on 1.6.1170 matches");
		auto changed = q1704;
		changed[0x79] = 0x93;  // the byte at +0x40 stored at a different offset
		Check(!Entry::MatchesQueuePrologue(changed.data(), changed.size()), "a changed offset is refused");
		auto shifted = q1704;
		shifted[0x1a] = 0x62;  // the dword at +0x10 stored at a different offset
		Check(!Entry::MatchesQueuePrologue(shifted.data(), shifted.size()), "a field stored at the wrong place is refused");
		Check(!Entry::MatchesQueuePrologue(q1704.data(), 40) && !Entry::MatchesQueuePrologue(nullptr, 0), "short or missing code is refused");
		const std::array<std::uint8_t, 24> load{ 0x4c, 0x8b, 0xdc, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x48, 0x49, 0xc7, 0x43, 0xa0, 0xfe };
		Check(Entry::MatchesLoadCellPrologue(load.data(), load.size()), "AE 20460 matches (both versions)");
		auto other = load;
		other[3] = 0x54;
		Check(!Entry::MatchesLoadCellPrologue(other.data(), other.size()), "other code at 20460 is refused");
	}

	// Heights, landing, god mode.
	{
		Check(Entry::QueueHeight(-4590.0f) == -4590.0f, "a move without a known ground is queued at the default land height");
		Check(!Entry::LandingDone(4, 400, 30000) && !Entry::LandingDone(5, 299, 30000) && Entry::LandingDone(5, 300, 30000), "landed: 5 frames and 300 ms");
		Check(!Entry::LandingDone(0, 2999, Entry::kFailedLandLimitMs) && Entry::LandingDone(0, 3000, Entry::kFailedLandLimitMs), "after a failed jump god mode ends within 3 s");
		Check(Entry::kFailedLandLimitMs <= 3000 && Entry::kLandLimitMs == 30000, "the limits");
		Check(Entry::LooksLikeOpenSea(true, 0) && !Entry::LooksLikeOpenSea(true, 3) && !Entry::LooksLikeOpenSea(false, 0), "open sea: on water, no references");
		Check(Entry::FellBelow(-500.0f, 100.0f) && !Entry::FellBelow(-200.0f, 100.0f) && !Entry::FellBelow(100.0f, 100.0f), "falling below a known spot");
	}

	// Tamriel alone: in front of Whiterun's gate.
	{
		const auto vanilla = Entry::TamrielEntrance(std::nullopt, 0);
		Check(!vanilla.live && vanilla.pos.x == 19244 && vanilla.pos.y == -7427 && vanilla.pos.z == -3595 && std::abs(vanilla.heading - Entry::kPi / 2) < 1e-4f, "no door: the vanilla spot, facing the gate (90 degrees)");
		const auto live = Entry::TamrielEntrance(Entry::Vec3{ 19300, -7400, -3600 }, Entry::DegreesToHeading(270.0f));
		Check(live.live && live.pos.x == 19300 && std::abs(live.heading - Entry::kPi / 2) < 1e-3f, "a live marker is used, turned around to face the gate");
		const auto far = Entry::TamrielEntrance(Entry::Vec3{ 19244, -7427 + 1001, -3595 }, 0);
		Check(!far.live && far.pos.x == 19244 && far.pos.y == -7427, "a marker more than 1000 units from vanilla is ignored");
		const auto near = Entry::TamrielEntrance(Entry::Vec3{ 19244, -7427 + 999, -3595 }, 0);
		Check(near.live, "a marker within 1000 units is used");
	}

	// Cities and their gates.
	{
		const auto* whiterun = Entry::CityOfWorld(0x1A26F);
		const auto* solitude = Entry::CityOfName("solitude");
		Check(whiterun && whiterun->name == "Whiterun" && solitude && solitude->world == 0x37EDF && solitude->gateCount == 2 && !Entry::CityOfWorld(0x3C), "the five cities by world and name");
		Check(Entry::Cities().size() == 5 && Entry::CityOfName("Markarth")->gates[0] == 0x1C389 && Entry::CityOfName("Riften")->gates[0] == 0x42284 &&
				  Entry::CityOfName("Windhelm")->gates[0] == 0x55FCB && solitude->gates[0] == 0x1C386 && solitude->gates[1] == 0x101D9E,
			"the gate doors");

		const auto vanillaGate = [](const Entry::City& a_city, Entry::Vec3 a_position) {
			Entry::Gate gate;
			gate.exists = true;
			gate.hasTeleport = true;
			gate.linkResolved = true;
			gate.linkedInCity = true;
			gate.position = a_position;
			gate.outsideMarker = a_city.outside;
			gate.inside = a_city.inside;
			gate.insideHeading = Entry::DegreesToHeading(a_city.insideHeadingDegrees);
			return gate;
		};
		const auto at = [](const Entry::City& a_city) {
			return Entry::Vec3{ a_city.outside.x + 150, a_city.outside.y + 60, a_city.outside.z + 10 };  // a gate stands near its outside marker
		};

		// Vanilla: every city's gate works, and the city isn't open.
		for (const auto& city : Entry::Cities()) {
			std::vector<Entry::Gate> gates;
			for (std::size_t i = 0; i < city.gateCount; ++i) {
				gates.push_back(vanillaGate(city, at(city)));
			}
			Check(!Entry::IsOpenCity(gates, city), std::format("{} is closed in vanilla", city.name));
			const auto arrival = Entry::InsideArrival(gates, city);
			Check(arrival.live && arrival.pos.x == city.inside.x && std::abs(arrival.heading - Entry::DegreesToHeading(city.insideHeadingDegrees)) < 1e-4f, std::format("{}: inside arrival is the gate's marker", city.name));
		}

		// Open Cities Skyrim: the gate keeps its place, has no teleport data (its base object is replaced).
		{
			Entry::Gate gate;
			gate.exists = true;
			gate.position = at(*whiterun);
			const std::vector<Entry::Gate> gates{ gate };
			Check(!Entry::GateWorks(gate, whiterun->outside) && Entry::IsOpenCity(gates, *whiterun), "Open Cities: no teleport data, the city is open");
			const auto arrival = Entry::InsideArrival(gates, *whiterun);
			Check(!arrival.live && arrival.pos.x == 19516 && arrival.pos.y == -7428 && arrival.pos.z == -3640 && std::abs(arrival.heading - Entry::kPi / 2) < 1e-4f, "Open Cities: the vanilla inside numbers are the place in Tamriel");
		}
		// Exterior Cities (SR): the gate keeps its data but sits thousands of units underground.
		for (const float depth : { 2000.0f, 5000.0f, 10000.0f }) {
			auto gate = vanillaGate(*whiterun, at(*whiterun));
			gate.position.z -= depth;
			const std::vector<Entry::Gate> gates{ gate };
			Check(Entry::IsOpenCity(gates, *whiterun), std::format("SR: a gate {:.0f} units underground is open", depth));
			const auto arrival = Entry::InsideArrival(gates, *whiterun);
			Check(arrival.live && arrival.pos.x == 19516, "SR: the live inside marker is still used");
		}
		// The 1000 units limit.
		{
			auto gate = vanillaGate(*whiterun, at(*whiterun));
			gate.position = { whiterun->outside.x, whiterun->outside.y, whiterun->outside.z - 999 };
			Check(Entry::GateWorks(gate, whiterun->outside), "a gate 999 units from the marker works");
			gate.position.z = whiterun->outside.z - 1001;
			Check(!Entry::GateWorks(gate, whiterun->outside), "a gate 1001 units from the marker is open");
		}
		// Gates that are deleted, disabled, missing, or link into the wrong worldspace.
		{
			auto gate = vanillaGate(*whiterun, at(*whiterun));
			auto deleted = gate;
			deleted.deleted = true;
			auto disabled = gate;
			disabled.disabled = true;
			const Entry::Gate missing{};
			auto              wrongWorld = gate;
			wrongWorld.linkedInCity = false;
			auto unresolved = gate;
			unresolved.linkResolved = false;
			unresolved.linkedInCity = false;
			unresolved.outsideMarker.reset();
			Check(Entry::GateWorks(gate, whiterun->outside) && !Entry::GateWorks(deleted, whiterun->outside) && !Entry::GateWorks(disabled, whiterun->outside) &&
					  !Entry::GateWorks(missing, whiterun->outside) && !Entry::GateWorks(wrongWorld, whiterun->outside),
				"deleted, disabled, missing and wrongly linked gates don't work");
			Check(Entry::GateWorks(unresolved, whiterun->outside), "a link not in memory is given the benefit of the doubt (compared with the vanilla marker)");
			unresolved.position.z -= 3000;
			Check(!Entry::GateWorks(unresolved, whiterun->outside), "... unless the gate has been moved away");
		}
		// Solitude: a quest swaps which of the two gates is enabled.
		{
			const auto& city = *solitude;
			const auto  first = vanillaGate(city, at(city));
			auto        second = vanillaGate(city, at(city));
			second.inside = Entry::Vec3{ city.inside.x + 5, city.inside.y, city.inside.z };
			auto off = first;
			off.disabled = true;
			auto offSecond = second;
			offSecond.disabled = true;
			std::vector<Entry::Gate> stateA{ first, offSecond };  // 0x1C386 enabled
			std::vector<Entry::Gate> stateB{ off, second };       // 0x101D9E enabled
			Check(Entry::WorkingGate(stateA, city.outside) == 0u && Entry::WorkingGate(stateB, city.outside) == 1u, "Solitude: the enabled gate is the one that works");
			Check(!Entry::IsOpenCity(stateA, city) && !Entry::IsOpenCity(stateB, city), "Solitude is closed in both gate states");
			Check(Entry::InsideArrival(stateA, city).pos.x == city.inside.x && Entry::InsideArrival(stateB, city).pos.x == city.inside.x + 5, "Solitude: the enabled gate's marker is taken");
			std::vector<Entry::Gate> both{ off, offSecond };
			Check(Entry::IsOpenCity(both, city), "Solitude with both gates disabled is open");
			auto buried = first;
			buried.position.z -= 4000;
			auto buriedSecond = second;
			buriedSecond.position.z -= 4000;
			Check(Entry::IsOpenCity(std::vector<Entry::Gate>{ buried, buriedSecond }, city), "Solitude with both gates moved underground (SR) is open");
			Check(Entry::IsOpenCity(std::vector<Entry::Gate>{}, city), "no gate at all: open");
		}
	}

	// Saved jumps: deleting, malformed entries skipped and kept.
	{
		const auto dir = std::filesystem::temp_directory_path() / "skqe-better-coc-tests2";
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
		std::filesystem::create_directories(dir, ec);
		const auto file = dir / "jumps.json";

		const auto writeText = [&](const std::string& a_text) {
			std::ofstream out(file, std::ios::binary | std::ios::trunc);
			out << a_text;
		};
		const auto readJson = [&] {
			std::ifstream in(file, std::ios::binary);
			return nlohmann::json::parse(in);
		};

		writeText(R"({ "version": 1, "jumps": {
			"Good": { "position": [1, 2, 3], "heading": 0.5, "interior": true, "cell": { "plugin": "Skyrim.esm", "localId": "0133C6", "editorId": "Inn" }, "saved": "2026-11-13 18:30" },
			"No position": { "heading": 1.0, "interior": true, "cell": { "plugin": "Skyrim.esm", "localId": "0133C6", "editorId": "Inn" } },
			"A number": 42,
			"Bad heading": { "position": [1, 2, 3], "heading": "north", "interior": true, "cell": { "plugin": "Skyrim.esm", "localId": "1", "editorId": "" } },
			"Short position": { "position": [1, 2], "interior": true, "cell": { "plugin": "Skyrim.esm", "localId": "1", "editorId": "" } },
			"Exterior without world": { "position": [1, 2, 3], "interior": false, "cell": { "plugin": "Skyrim.esm", "localId": "1", "editorId": "" } }
		} })");
		const auto original = readJson();

		std::string  error;
		Places::Store store;
		Check(store.Load(file, error) && store.Readable(), std::format("a file with bad entries still loads ({})", error));
		Check(store.Find("") == std::vector<std::string>{ "Good" }, "only the good entry is listed");
		Check(store.Get("good").has_value() && !store.Get("A number") && !store.Get("no position"), "bad entries are not jumps");
		Check(store.SkippedCount() == 5 && store.Problems().size() == 5, "every bad entry is reported");
		const auto problems = store.Problems();
		Check(std::ranges::any_of(problems, [](const std::string& a_line) { return a_line.starts_with("'No position': "); }) &&
				  std::ranges::any_of(problems, [](const std::string& a_line) { return a_line.starts_with("'A number': "); }),
			"each report names the entry and says why");

		// Saving another jump writes the bad entries back untouched.
		Places::Place spot;
		spot.interior = true;
		spot.cell = { "Skyrim.esm", 0x1, "Somewhere" };
		store.Set("New", spot);
		Check(store.Write(error), std::format("Write with bad entries ({})", error));
		auto after = readJson();
		bool same = after["jumps"].size() == 7;
		for (const char* name : { "No position", "A number", "Bad heading", "Short position", "Exterior without world" }) {
			same = same && after["jumps"].contains(name) && after["jumps"][name] == original["jumps"][name];
		}
		Check(same, "the bad entries are written back unchanged");
		Check(after["jumps"].contains("Good") && after["jumps"].contains("New"), "the good entries are written too");

		// Reload: the same state again.
		Places::Store again;
		Check(again.Load(file, error) && again.SkippedCount() == 5 && again.Find("") == std::vector<std::string>{ "Good", "New" }, "reloading gives the same split");

		// Saving under a bad entry's name replaces it; deleting that name removes it.
		again.Set("no position", spot);
		Check(again.SkippedCount() == 4 && again.Problems().size() == 4 && again.Get("NO POSITION").has_value(), "saving over a bad entry replaces it");
		Check(again.Write(error), "Write after replacing");
		Check(!readJson()["jumps"]["no position"].is_null() && !readJson()["jumps"].contains("No position"), "the replaced entry is the new jump");
		Check(again.Remove("a NUMBER") && again.SkippedCount() == 3, "removing a bad entry's name removes it (ignoring case)");
		Check(!again.Remove("a number"), "removing it twice finds nothing");
		Check(again.Write(error) && !readJson()["jumps"].contains("A number") && readJson()["jumps"].contains("Bad heading"), "the removed entry is gone from the file, the others stay");

		// deletejump on a good jump.
		Check(again.Remove("GOOD") && !again.Get("good"), "deletejump removes a good jump ignoring case");
		Check(again.Write(error) && !readJson()["jumps"].contains("Good"), "... and the file loses it");
		Check(!again.Remove("never saved"), "an unknown name is not removed");

		// A file that isn't JSON, or has no "jumps" object: never overwritten, and the message is honest.
		for (const std::string text : { std::string{ "{ not json" }, std::string{ "[1, 2]" }, std::string{ R"({ "jumps": [1] })" }, std::string{ R"({ "version": 1 })" } }) {
			writeText(text);
			Places::Store broken;
			error.clear();
			const bool loaded = broken.Load(file, error);
			Check(!loaded && !broken.Readable(), std::format("'{}' is unusable", text));
			Check(error.find("this session") != std::string::npos || error.find("until you quit the game") != std::string::npos, "the message says saved jumps last for this session only");
			broken.Set("Temp", spot);
			std::string writeError;
			Check(!broken.Write(writeError) && broken.Get("temp").has_value(), "a jump can be saved for the session but the file isn't touched");
			std::ifstream in(file, std::ios::binary);
			const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			Check(content == text, "the file is unchanged");
		}
		std::filesystem::remove_all(dir, ec);
	}


	// Places by their real names.
	{
		Check(Names::Normalize("Shor's Stone") == "shorsstone" && Names::Normalize("shors stone") == "shorsstone" && Names::Normalize("SHORS-STONE") == "shorsstone", "names ignore case, spaces, hyphens and apostrophes");
		Check(Names::Normalize("Shor\xE2\x80\x99s Stone") == "shorsstone" && Names::Normalize("Raven-Rock") == "ravenrock" && Names::Normalize("  Dragon_Bridge ") == "dragonbridge", "curly apostrophes, hyphens, underscores");
		Check(Names::Normalize("").empty() && Names::Normalize(" - ' ").empty(), "nothing left is empty");

		const auto defaults = Names::Defaults();
		Check(defaults.size() == 21, "21 built-in places");
		std::vector<std::string> keys;
		for (const auto& place : defaults) {
			keys.push_back(Names::Normalize(place.name));
		}
		std::ranges::sort(keys);
		Check(std::ranges::adjacent_find(keys) == keys.end(), "place names are unique");
		for (const auto name : { "whiterun"sv, "Solitude"sv, "WINDHELM"sv, "riften"sv, "Markarth"sv }) {
			const auto* place = Names::FindDefault(name);
			Check(place && place->group == Names::Group::kCity && Names::CityOf(*place), std::format("{} is a city", name));
		}
		for (const auto name : { "winterhold"sv, "dawnstar"sv, "falkreath"sv, "morthal"sv, "riverwood"sv, "rorikstead"sv, "ivarstead"sv, "dragon bridge"sv, "karthwasten"sv, "shors stone"sv, "kynesgrove"sv, "helgen"sv,
				 "college of winterhold"sv, "raven rock"sv, "skaal village"sv, "tel mithryn"sv }) {
			const auto* place = Names::FindDefault(name);
			Check(place && place->group == Names::Group::kTown && !Names::CityOf(*place) && place->target != 0, std::format("{} is a town with a fast travel target", name));
		}
		Check(Names::FindDefault("Raven-Rock") && Names::FindDefault("Raven-Rock")->plugin == "Dragonborn.esm" && Names::FindDefault("Raven-Rock")->world == 0x800, "Raven-Rock is in Dragonborn, worldspace 000800");
		Check(Names::FindDefault("Raven-Rock")->position.x == Entry::kRavenRockPosition.x && Names::FindDefault("Raven-Rock")->heading == Entry::kRavenRockHeading, "Raven Rock uses the same numbers as Solstheim alone");
		Check(Names::FindDefault("Winterhold")->target == 0x09F289 && Names::FindDefault("Winterhold")->position.x == 109883.578125f && std::abs(Names::FindDefault("Winterhold")->heading - 0.2312f) < 1e-3f, "Winterhold's vanilla numbers");
		Check(Names::FindDefault("tel mithryn")->target == 0x01D75F && Names::FindDefault("skaal village")->target == 0x01DFBF, "the Solstheim places");
		Check(!Names::FindDefault("") && !Names::FindDefault("bleak falls barrow") && !Names::FindDefault("whiterunexterior01") && !Names::FindDefault("white"), "other text is not a place");
		Check(Names::Defaults()[0].name == "Whiterun" && Names::Defaults()[4].name == "Markarth" && Names::Defaults()[5].group == Names::Group::kTown, "cities first");

		// Overrides: a saved jump named like a place.
		const std::vector<std::string> saved{ "My house", "Raven Rock", "whiterun", "Bleak Falls Barrow" };
		Check(Names::FindOverride(saved, "raven-rock") == "Raven Rock" && Names::FindOverride(saved, "WHITERUN") == "whiterun", "an override is found ignoring case, spaces and hyphens");
		Check(!Names::FindOverride(saved, "Riften") && !Names::FindOverride(saved, "") && !Names::FindOverride(saved, "my  hou"), "no override for other names");
		const auto overrides = Names::Overrides(saved, [](const std::string& a_key) { return Names::FindDefault(a_key) != nullptr || a_key == "bleakfallsbarrow"; });
		Check(overrides == std::vector<std::string>{ "Raven Rock", "whiterun", "Bleak Falls Barrow" }, "reset all touches only overrides of places, never other saved jumps");

		// The order of reading an argument.
		{
			std::string trace;
			const auto  step = [&](const char* a_name, bool a_result) {
				return [&trace, a_name, a_result] {
					trace += a_name;
					return a_result;
				};
			};
			auto order = [&](bool a_coords, bool o, bool d, bool c, bool m, bool w) {
				trace.clear();
				return Names::Decide(a_coords, step("o", o), step("d", d), step("c", c), step("m", m), step("w", w));
			};
			Check(order(true, true, true, true, true, true) == Names::Target::kCoordinates && trace.empty(), "X,Y first, nothing else is looked at");
			Check(order(false, true, true, true, true, true) == Names::Target::kOverride && trace == "o", "your override before the default place");
			Check(order(false, false, true, true, true, true) == Names::Target::kDefault && trace == "od", "a default place before a cell");
			Check(order(false, false, false, true, true, true) == Names::Target::kCell && trace == "odc", "a cell before a map marker");
			Check(order(false, false, false, false, true, true) == Names::Target::kMarker && trace == "odcm", "a map marker before a worldspace");
			Check(order(false, false, false, false, false, true) == Names::Target::kWorld && trace == "odcmw", "a worldspace alone last");
			Check(order(false, false, false, false, false, false) == Names::Target::kNothing, "nothing");
		}

		// reset all: list first, do it only if it is the very next command.
		{
			using Action = Names::ResetConfirm::Action;
			Names::ResetConfirm confirm;
			Check(confirm.OnCommand(false) == Action::kNone && !confirm.Armed(), "an ordinary command does nothing");
			Check(confirm.OnCommand(true) == Action::kList && confirm.Armed(), "the first reset all only lists");
			Check(confirm.OnCommand(true) == Action::kDo && !confirm.Armed(), "the very next reset all does it");
			Check(confirm.OnCommand(true) == Action::kList, "and a third asks again");
			Check(confirm.OnCommand(false) == Action::kNone && !confirm.Armed() && confirm.OnCommand(true) == Action::kList, "another command in between cancels");
			confirm.Cancel();
			Check(!confirm.Armed() && confirm.OnCommand(true) == Action::kList, "nothing to list: no confirmation is pending");
		}

		// Messages.
		Check(Names::SavedOverrideMessage("whiterun", false) == "jumpto: saved 'whiterun' (used instead of the default; 'jumpto reset whiterun' brings the default back)", "the save message");
		Check(Names::UsingOwnMessage("whiterun") == "jumpto: using your own 'whiterun'" && Names::BackToDefaultMessage("whiterun") == "jumpto: 'whiterun' is back to the default" &&
				  Names::AlreadyDefaultMessage("whiterun") == "jumpto: 'whiterun' already uses the default", "using, reset and already-default messages");
		Check(Names::NotAPlaceMessage("my house").find("deletejump") != std::string::npos && Names::DefaultAgainMessage("whiterun").find("default") != std::string::npos, "not-a-place and delete messages");
		Check(Names::PluginNotLoadedMessage("Raven Rock", "Dragonborn.esm") == "jumpto: Raven Rock is in Dragonborn.esm, which isn't loaded", "plugin not loaded");
	}

	std::cout << std::format("{} checks, {} failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
