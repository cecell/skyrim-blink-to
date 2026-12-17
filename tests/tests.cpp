// Unit tests for jumpto's argument parsing (no game needed). Run by ctest, or: build\jumpto_tests.exe

#include "Entry.h"
#include "Names.h"
#include "Npc.h"
#include "PlacedActors.h"
#include "Parse.h"
#include "Places.h"
#include "Search.h"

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

	// A tiny plugin built in memory (the bytes of a TES4 header, groups and records), to check the placed-actor reader.
	using Bytes = std::vector<std::uint8_t>;

	void Put32(Bytes& a_out, std::uint32_t a_value)
	{
		for (int i = 0; i < 4; ++i) {
			a_out.push_back(static_cast<std::uint8_t>(a_value >> (8 * i)));
		}
	}

	void Put16(Bytes& a_out, std::uint16_t a_value)
	{
		a_out.push_back(static_cast<std::uint8_t>(a_value));
		a_out.push_back(static_cast<std::uint8_t>(a_value >> 8));
	}

	void PutText(Bytes& a_out, std::string_view a_text)
	{
		a_out.insert(a_out.end(), a_text.begin(), a_text.end());
	}

	Bytes Sub(std::string_view a_sig, const Bytes& a_data)
	{
		Bytes out;
		PutText(out, a_sig);
		Put16(out, static_cast<std::uint16_t>(a_data.size()));
		out.insert(out.end(), a_data.begin(), a_data.end());
		return out;
	}

	Bytes Rec(std::string_view a_type, std::uint32_t a_flags, std::uint32_t a_id, const Bytes& a_subs)
	{
		Bytes out;
		PutText(out, a_type);
		Put32(out, static_cast<std::uint32_t>(a_subs.size()));
		Put32(out, a_flags);
		Put32(out, a_id);
		Put32(out, 0);
		Put16(out, 44);
		Put16(out, 0);
		out.insert(out.end(), a_subs.begin(), a_subs.end());
		return out;
	}

	Bytes Grup(std::uint32_t a_label, std::uint32_t a_type, const Bytes& a_content)
	{
		Bytes out;
		PutText(out, "GRUP");
		Put32(out, static_cast<std::uint32_t>(24 + a_content.size()));
		Put32(out, a_label);
		Put32(out, a_type);
		Put32(out, 0);
		Put32(out, 0);
		out.insert(out.end(), a_content.begin(), a_content.end());
		return out;
	}

	std::uint32_t Label(std::string_view a_text)
	{
		return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a_text[0])) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(a_text[1])) << 8) |
		       (static_cast<std::uint32_t>(static_cast<std::uint8_t>(a_text[2])) << 16) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(a_text[3])) << 24);
	}

	Bytes Cat(std::initializer_list<Bytes> a_parts)
	{
		Bytes out;
		for (const auto& part : a_parts) {
			out.insert(out.end(), part.begin(), part.end());
		}
		return out;
	}

	Bytes Header(const std::vector<std::string>& a_masters)
	{
		Bytes hedr;
		Put32(hedr, 0x3F800000);  // 1.0
		Put32(hedr, 0);
		Put32(hedr, 0x800);
		Bytes subs = Sub("HEDR", hedr);
		for (const auto& master : a_masters) {
			Bytes name(master.begin(), master.end());
			name.push_back(0);
			subs = Cat({ subs, Sub("MAST", name), Sub("DATA", Bytes(8, 0)) });
		}
		return Rec("TES4", 1, 0, subs);
	}

	// An ACHR: base NAME, position DATA.
	Bytes Achr(std::uint32_t a_flags, std::uint32_t a_id, std::uint32_t a_base, float a_x, float a_y, float a_z)
	{
		Bytes name;
		Put32(name, a_base);
		Bytes data;
		for (const float value : { a_x, a_y, a_z, 0.0f, 0.0f, 0.0f }) {
			std::uint32_t bits;
			std::memcpy(&bits, &value, 4);
			Put32(data, bits);
		}
		return Rec("ACHR", a_flags, a_id, Cat({ Sub("NAME", name), Sub("DATA", data) }));
	}

	// An interior cell with its placed actors (persistent ones in a type 8 group, temporary in type 9).
	Bytes InteriorCell(std::uint32_t a_cell, const Bytes& a_persistent, const Bytes& a_temporary)
	{
		Bytes children;
		if (!a_persistent.empty()) {
			children = Cat({ children, Grup(a_cell, 8, a_persistent) });
		}
		if (!a_temporary.empty()) {
			children = Cat({ children, Grup(a_cell, 9, a_temporary) });
		}
		const auto cell = Cat({ Rec("CELL", 0, a_cell, Sub("DATA", Bytes(2, 1))), Grup(a_cell, 6, children) });
		return Grup(Label("CELL"), 0, Grup(3, 2, Grup(0, 3, cell)));
	}

	// A worldspace with one exterior cell at a grid and its placed actors.
	Bytes ExteriorCell(std::uint32_t a_world, std::uint32_t a_cell, const Bytes& a_temporary)
	{
		const auto cell = Cat({ Rec("CELL", 0, a_cell, Sub("DATA", Bytes(2, 0))), Grup(a_cell, 6, Grup(a_cell, 9, a_temporary)) });
		const auto world = Cat({ Rec("WRLD", 0, a_world, Bytes{}), Grup(a_world, 1, Grup(0, 4, Grup(0, 5, cell))) });
		return Grup(Label("WRLD"), 0, world);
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


	// People by name: matching, ranking, selectors, paging.
	{
		using Npc::Level;
		Check(Npc::Words("Shor's Stone, Jarl") == std::vector<std::string>{ "shors", "stone", "jarl" } && Npc::Words("Argis the Bulwark") == std::vector<std::string>{ "argis", "the", "bulwark" }, "words of a name");
		Check(Npc::Words("Kodlak Whitemane").size() == 2 && Npc::Words(" - ").empty() && Npc::Words("Jon-Battle Born") == std::vector<std::string>{ "jon", "battle", "born" }, "words split at hyphens and spaces");
		Check(Npc::MatchLevel("Teldryn Sero", "teldryn sero") == Level::kExact && Npc::MatchLevel("Teldryn Sero", "TELDRYN-SERO") == Level::kExact, "exact name");
		Check(Npc::MatchLevel("Teldryn Sero", "teldryn") == Level::kWords && Npc::MatchLevel("Ulfric Stormcloak", "ulfric") == Level::kWords && Npc::MatchLevel("Ulfric Stormcloak", "stormcloak ulfric") == Level::kWords, "whole words");
		Check(Npc::MatchLevel("Teldryn Sero", "teld") == Level::kPrefix && Npc::MatchLevel("Ulfric Stormcloak", "ulf storm") == Level::kPrefix, "the beginning of words");
		Check(Npc::MatchLevel("Teldryn Sero", "dryn") == Level::kNone && Npc::MatchLevel("Teldryn Sero", "") == Level::kNone && Npc::MatchLevel("Teldryn Sero", "sero teldryn x") == Level::kNone, "no match in the middle of a word, empty, or an extra word");
		const std::vector<std::string> names{ "Lydia", "Lydia the Brave", "Ulfric Stormcloak", "Bandit", "Bandit Chief", "Cicero", "Cicero" };
		const auto lydia = Npc::Match(names, "lydia");
		Check(lydia.level == Level::kExact && lydia.indices == std::vector<std::size_t>{ 0 }, "an exact name beats longer names with the same word");
		const auto bandits = Npc::Match(names, "bandit");
		Check(bandits.level == Level::kExact && bandits.indices == std::vector<std::size_t>{ 3 }, "Bandit is exact");
		const auto stormcloak = Npc::Match(names, "storm");
		Check(stormcloak.level == Level::kPrefix && stormcloak.indices == std::vector<std::size_t>{ 2 }, "a prefix when nothing is exact or whole");
		const auto brave = Npc::Match(names, "brave");
		Check(brave.level == Level::kWords && brave.indices == std::vector<std::size_t>{ 1 }, "a whole word of a longer name");
		Check(Npc::Match(names, "nobody").indices.empty() && Npc::Match(names, "nobody").level == Level::kNone, "no match");
		Check(Npc::Match(names, "cicero").indices == std::vector<std::size_t>{ 5, 6 }, "two with the same name");

		// Ranking: an enabled, living, unique actor beats the rest.
		const auto person = [](std::uint32_t a_id, std::string a_name, bool a_enabled, bool a_alive, bool a_unique, float a_distance) {
			Npc::Candidate candidate;
			candidate.id = a_id;
			candidate.base = 1;
			candidate.name = std::move(a_name);
			candidate.enabled = a_enabled;
			candidate.alive = a_alive;
			candidate.unique = a_unique;
			candidate.distance = a_distance;
			return candidate;
		};
		std::vector<Npc::Candidate> cicero{ person(1, "Cicero", false, true, true, -1), person(2, "Cicero", true, true, true, -1), person(3, "Cicero", false, true, true, -1) };
		Check(Npc::AutoPick(cicero) == 1u, "Cicero: the one enabled actor of three");
		std::vector<Npc::Candidate> ulfric{ person(1, "Ulfric", true, true, true, 500), person(2, "Ulfric", true, false, true, 100), person(3, "Ulfric", false, true, true, -1), person(4, "Ulfric", true, true, true, -1) };
		Check(!Npc::AutoPick(ulfric).has_value(), "two enabled living unique actors: ask");
		ulfric[3].enabled = false;
		Check(Npc::AutoPick(ulfric) == 0u, "one enabled, living, unique actor wins over a dead one and a disabled one");
		Check(Npc::AutoPick(std::vector<Npc::Candidate>{ person(1, "Bandit", true, true, false, -1) }) == 0u, "a single actor is taken, unique or not");
		Check(!Npc::AutoPick(std::vector<Npc::Candidate>{ person(1, "Bandit", true, true, false, -1), person(2, "Bandit", true, true, false, -1) }).has_value(), "a crowd of non-unique actors: ask");
		Check(Npc::AutoPick(std::vector<Npc::Candidate>{ person(1, "Dead", true, false, true, -1) }) == 0u, "a single dead actor is taken");
		Check(!Npc::AutoPick(std::vector<Npc::Candidate>{}).has_value(), "no candidates");
		std::vector<Npc::Candidate> crowd{ person(5, "Bandit", true, true, false, -1), person(3, "Bandit", true, true, false, 300), person(4, "Bandit", false, true, false, 100), person(2, "Bandit", true, true, false, -1) };
		Npc::SortForList(crowd);
		Check(crowd[0].id == 4 && crowd[1].id == 3 && crowd[2].id == 2 && crowd[3].id == 5, "nearest first, then the others by form ID");
		std::vector<Npc::Candidate> mixed{ person(9, "Zed", true, true, false, -1), person(8, "Amy", true, true, false, -1), person(7, "Bob", true, true, true, -1) };
		Npc::SortForList(mixed);
		Check(mixed[0].id == 7 && mixed[1].id == 8 && mixed[2].id == 9, "without distances: the preferred actor first, then by name");

		// What the user typed.
		auto q = Npc::ParseQuery("cicero --2--");
		Check(q.text == "cicero" && q.number == 2u && !q.force && !q.formId, "a number selector");
		q = Npc::ParseQuery("Teldryn Sero force");
		Check(q.text == "Teldryn Sero" && q.force, "force");
		q = Npc::ParseQuery("bandit --12-- force");
		Check(q.text == "bandit" && q.number == 12u && q.force, "selectors in any order");
		q = Npc::ParseQuery("bandit force --3--");
		Check(q.text == "bandit" && q.number == 3u && q.force, "selectors in the other order");
		q = Npc::ParseQuery("lydia --0--");
		Check(q.text == "lydia --0--" && !q.number, "--0-- is not a selector");
		q = Npc::ParseQuery("a --x-- b");
		Check(q.text == "a --x-- b", "text with dashes in it stays");
		q = Npc::ParseQuery("0x000A2C92");
		Check(q.formId == 0x000A2C92u && q.text == "0x000A2C92", "a form ID with 0x");
		q = Npc::ParseQuery("000A2C92 force");
		Check(q.formId == 0x000A2C92u && q.force, "a form ID with eight digits");
		q = Npc::ParseQuery("A2C92");
		Check(!q.formId && q.text == "A2C92", "fewer than eight digits is a name");
		q = Npc::ParseQuery("force");
		Check(q.text.empty() && q.force, "only a selector leaves no name");

		// Paging.
		Npc::Pager pager;
		pager.Reset(45);
		Check(pager.Pages() == 3 && pager.Page() == 0 && pager.First() == 0 && pager.End() == 20 && pager.HasNext() && !pager.HasPrev(), "45 items: 3 pages of 20");
		pager.Next();
		pager.Next();
		Check(pager.Page() == 2 && pager.First() == 40 && pager.End() == 45 && !pager.HasNext() && pager.HasPrev(), "the last page is short");
		pager.Next();
		Check(pager.Page() == 2, "next on the last page stays");
		pager.Prev();
		pager.Prev();
		pager.Prev();
		Check(pager.Page() == 0, "prev on the first page stays");
		pager.Reset(20);
		Check(pager.Pages() == 1 && pager.End() == 20 && !pager.HasNext(), "exactly one page");
		pager.Reset(0);
		Check(pager.Pages() == 1 && pager.End() == 0, "empty list");
		Check(Npc::ParseListArgs("next").nav == Npc::Nav::kNext && Npc::ParseListArgs(" PREV ").nav == Npc::Nav::kPrev && Npc::ParseListArgs("previous").nav == Npc::Nav::kPrev, "next and prev");
		Check(Npc::ParseListArgs("jarl").nav == Npc::Nav::kNone && Npc::ParseListArgs("jarl").text == "jarl" && Npc::ParseListArgs("").text.empty(), "text, or nothing");

		// Texts.
		auto line = person(1, "Cicero", false, false, true, 240.4f);
		line.place = "Dawnstar";
		Check(Npc::ListLine(3, line) == "  3. Cicero  Dawnstar  240 units  (dead)  (disabled)", "a list line");
		Check(Npc::ListLine(1, person(1, "Lydia", true, true, true, -1)) == "  1. Lydia", "a plain list line");
		Check(Npc::ChooseHeader(3, "cicero") == "jumpto: 3 people match 'cicero'; pick one with 'jumpto npc cicero --N--'", "the choose header");
		Check(Npc::NotUniqueMessage("bandit") == "jumpto: 'bandit' only matches NPCs that aren't flagged unique (like guards and bandits); jumpto goes to unique NPCs", "the not-unique message");
		Check(Npc::MoreLine(115) == "  ... and 115 more (type more of the name)", "the more line");
		Check(Npc::NotInWorldMessage("Argis the Bulwark", "disabled") == "jumpto: Argis the Bulwark isn't in the world right now (disabled); 'jumpto npc Argis the Bulwark force' goes to their spot anyway", "the disabled message");
		Check(Npc::NotHereMessage("Lydia") == "jumpto: Lydia isn't here now; this is where they're placed", "the not-here message");
	}

	// The placed-actor reader, on small plugins built in memory.
	{
		// A.esm: interior cell 0x800 with a persistent actor 0x801 and a temporary one 0x802 that starts disabled;
		// a worldspace 0x810 with an exterior cell 0x811 and a temporary actor 0x812.
		const Bytes a = Cat({ Header({}),
			InteriorCell(0x800, Achr(0x400, 0x801, 0x900, 1, 2, 3), Achr(0x800, 0x802, 0x901, 4, 5, 6)),
			ExteriorCell(0x810, 0x811, Achr(0, 0x812, 0x902, 4100, 8200, 50)) });
		// B.esp (master A.esm): moves 0x801, deletes 0x802, places a new actor 0x800 of its own in the same cell.
		const Bytes b = Cat({ Header({ "A.esm" }),
			InteriorCell(0x00000800, Achr(0x400, 0x00000801, 0x00000900, 10, 20, 30), Cat({ Achr(0x20, 0x00000802, 0x00000901, 0, 0, 0), Achr(0, 0x01000800, 0x00000903, 7, 8, 9) })) });
		const std::vector<PlacedActors::MemoryFile> files{ { "A.esm", a }, { "B.esp", b } };
		const auto result = PlacedActors::ScanMemory(files);
		Check(result.filesRead == 2 && result.filesFailed == 0 && result.records == 6, std::format("two plugins, six ACHR records ({} read, {} failed, {} records; {})", result.filesRead, result.filesFailed, result.records,
												  result.notes.empty() ? "" : result.notes.front()));
		Check(result.deleted == 1 && result.unreadable == 0 && result.placed.size() == 3, std::format("the winner deletes one; three placements remain ({}, {} unreadable)", result.placed.size(), result.unreadable));
		const auto find = [&](std::uint32_t a_local, std::string_view a_owner) -> const PlacedActors::Placed* {
			for (const auto& placed : result.placed) {
				if (placed.ref.local == a_local && placed.ref.owner == a_owner) {
					return &placed;
				}
			}
			return nullptr;
		};
		const auto* moved = find(0x801, "A.esm");
		Check(moved && moved->x == 10 && moved->y == 20 && moved->z == 30 && moved->plugin == "B.esp" && moved->persistent && !moved->disabled, "the later plugin's override wins");
		Check(moved && !moved->world && moved->cell.local == 0x800 && moved->cell.owner == "A.esm" && moved->base.local == 0x900 && moved->base.owner == "A.esm", "an interior placement: cell and base as master forms, no worldspace");
		Check(!find(0x802, "A.esm"), "a deleted placement is gone");
		const auto* own = find(0x800, "B.esp");
		Check(own && own->x == 7 && own->y == 8 && own->z == 9 && own->base.local == 0x903 && own->base.owner == "A.esm" && !own->persistent, "a new placement of the later plugin");
		const auto* outside = find(0x812, "A.esm");
		Check(outside && outside->x == 4100 && outside->y == 8200 && outside->world && outside->world->local == 0x810 && outside->world->owner == "A.esm" && outside->cell.local == 0x811, "an exterior placement knows its worldspace from the cell's group");
		const auto only = PlacedActors::ScanMemory(std::vector<PlacedActors::MemoryFile>{ { "A.esm", a } });
		Check(only.placed.size() == 3 && find(0x802, "A.esm") == nullptr, "without B the first plugin's records stand");
		const auto bad = PlacedActors::ScanMemory(std::vector<PlacedActors::MemoryFile>{ { "Bad.esp", Bytes(10, 0) } });
		Check(bad.filesFailed == 1 && bad.placed.empty(), "an unreadable file is counted, not fatal");
		const auto key = PlacedActors::ParseKey("Skyrim.esm:012EB7");
		Check(key && key->owner == "Skyrim.esm" && key->local == 0x12EB7 && !PlacedActors::ParseKey("None") && !PlacedActors::ParseKey("Skyrim.esm:") && !PlacedActors::ParseKey(":12"), "skqe's form text");
	}


	// ---------- search (0.5) ----------
	{
		using Search::Kind;
		const auto make = [](Kind a_kind, const char* a_display, const char* a_editorId = "", const char* a_where = "", bool a_searchable = false) {
			return Search::Make(a_kind, a_display, a_editorId, a_where, a_searchable);
		};
		std::vector<Search::Item> world;
		const auto add = [&](Search::Item a_item) -> std::size_t {
			world.push_back(std::move(a_item));
			return world.size() - 1;
		};
		const auto iWhiterun = add(make(Kind::kPlace, "Whiterun"));
		add(make(Kind::kPlace, "Riften"));
		const auto iRavenRock = add(make(Kind::kPlace, "Raven Rock"));
		const auto iShors = add(make(Kind::kPlace, "Shor's Stone"));
		const auto iIvarstead = add(make(Kind::kPlace, "Ivarstead"));
		const auto iMyHouse = add(make(Kind::kJump, "My House"));
		const auto iMzulftMarker = add(make(Kind::kMarker, "Mzulft", "", "Skyrim"));
		const auto iBleakMarker = add(make(Kind::kMarker, "Bleak Falls Barrow", "", "Skyrim"));
		const auto iNetch = add(make(Kind::kInterior, "The Retching Netch", "DLC2RRTheRetchingNetch", "Raven Rock", true));
		const auto iBeeBarb = add(make(Kind::kInterior, "The Bee and Barb", "RiftenBeeandBarb", "Riften", true));
		const auto iVilemyr = add(make(Kind::kInterior, "Vilemyr Inn", "IvarsteadVilemyrInn", "Ivarstead", true));
		const auto iHaelga = add(make(Kind::kInterior, "Haelga's Bunkhouse", "RiftenHaelgasBunkhouse", "Riften", true));
		const auto iMzulftInterior = add(make(Kind::kInterior, "Mzulft", "DweMzulftExterior", "", true));
		const auto iHall1 = add(make(Kind::kInterior, "Hall of the Dead", "WhiterunHallofTheDead", "Whiterun", true));
		const auto iHall2 = add(make(Kind::kInterior, "Hall of the Dead", "RiftenHallofTheDead", "Riften", true));
		const auto iBarracks = add(make(Kind::kInterior, "Whiterun Barracks", "WhiterunBarracks", "Whiterun", true));
		auto       test1 = make(Kind::kInterior, "Quick Test Cell", "DLC1DBTest");
		test1.hidden = true;
		auto test2 = make(Kind::kInterior, "Creation Club Cell", "ccPlaceholder01Interior01");
		test2.hidden = true;
		add(test1);
		add(test2);
		const auto iDinya = add(make(Kind::kPerson, "Dinya Balu", "", "Temple of Mara", true));
		const auto iLydia = add(make(Kind::kPerson, "Lydia", "", "Breezehome", true));
		add(make(Kind::kPerson, "Lydian Strongarm", "", "Whiterun", true));
		const auto iSolstheim = add(make(Kind::kWorld, "Solstheim", "DLC2SolstheimWorld"));
		add(make(Kind::kWorld, "Skyrim", "Tamriel"));
		const std::span<const Search::Item> all{ world };
		const auto has = [](const Search::Result& a_result, std::size_t a_index) { return std::ranges::find(a_result.hits, a_index) != a_result.hits.end(); };
		const auto byPattern = [&](std::string_view a_text, unsigned a_kinds = Search::kAllKinds) { return Search::ByPattern(all, Search::MakePattern(a_text), a_kinds); };

		// Normalizing: & is "and", a leading "the" is optional.
		Check(Names::Normalize("Bee & Barb") == "beeandbarb" && Names::Normalize("The Bee and Barb") == "thebeeandbarb", "& reads as and");
		Check(Search::KeyNoThe("The Bee & Barb") == "beeandbarb" && Search::KeyNoThe("the retching netch") == "retchingnetch", "KeyNoThe drops the leading the");
		Check(Search::KeyNoThe("Theatre") == "theatre" && Search::KeyNoThe("The") == "the" && Search::KeyNoThe("Thelma") == "thelma", "a word that only starts with the keeps it");
		Check(Search::KeyNoThe("Hall of the Dead") == "hallofthedead", "the inside a name stays");

		// Splitting editor IDs into words.
		Check(Search::IdWords("IvarsteadVilemyrInn") == std::vector<std::string>{ "ivarstead", "vilemyr", "inn" }, "an editor ID in camel case");
		Check(Search::IdWords("DLC2RRTheRetchingNetch") == std::vector<std::string>{ "dlc", "2", "rr", "the", "retching", "netch" }, "an editor ID with an acronym and a digit");
		Check(Search::IdWords("WhiterunHallofTheDead") == std::vector<std::string>{ "whiterun", "hallof", "the", "dead" }, "lower case words stay joined");
		Check(Search::IdWords("Riverwood_Sleeping-Giant Inn") == std::vector<std::string>{ "riverwood", "sleeping", "giant", "inn" }, "separators split");
		Check(Search::IdWords("").empty(), "no editor ID, no words");

		// Wildcard matching.
		Check(Search::WildMatch("dinya*", "dinyabalu") && Search::WildMatch("*balu", "dinyabalu") && Search::WildMatch("*nya*", "dinyabalu") && Search::WildMatch("d?nya*", "dinyabalu"), "star and question mark");
		Check(!Search::WildMatch("dinya", "dinyabalu") && !Search::WildMatch("dinya?", "dinyabalu") && !Search::WildMatch("balu*", "dinyabalu"), "the whole name must match");
		Check(Search::WildMatch("*", "x") && Search::WildMatch("*", "") && !Search::WildMatch("?", "") && Search::WildMatch("?", "x") && !Search::WildMatch("?", "xy"), "lone wildcards");
		Check(Search::WildMatch("a*b*c", "aXXbYYc") && !Search::WildMatch("a*b*c", "aXXbYY") && Search::WildMatch("a**b", "ab"), "several stars");
		Check(Search::WildMatch("n?lmaer", "n\xC3\xA9lmaer") && !Search::WildMatch("n??lmaer", "n\xC3\xA9lmaer"), "a question mark is one character, not one byte");
		Check(Search::HasWildcard("a*") && Search::HasWildcard("?a") && !Search::HasWildcard("whiterun"), "wildcards are noticed");
		const std::string many(200, 'a');
		const auto        started = std::chrono::steady_clock::now();
		bool              slow = false;
		for (int i = 0; i < 2000; ++i) {
			slow |= Search::WildMatch("*a*a*a*a*a*a*a*a*b", many);
		}
		const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		Check(!slow && elapsed < 2000.0, std::format("a pathological pattern is not exponential ({:.0f} ms for 2000 matches)", elapsed));
		Check(Search::MakePattern("*a*a*a*a*").text == "*a*a*a*a*" && Search::MakePattern("a***b").text == "a*b" && Search::MakePattern(std::string(500, '?')).text.size() == 128, "a pattern is tidied and capped");

		// Test cells, judged by their names (checked against every interior of the base game).
		{
			using Pair = std::pair<const char*, const char*>;
			for (const auto& [name, id] : { Pair{ "Apocrypha", "DLC2POIBookLevel03" }, Pair{ "Azura's Star Interior", "AzurasStarInterior01" }, Pair{ "Bromjunaar Sanctuary", "LabyrinthianPriestSanctuary" },
					 Pair{ "Cave", "DLC1zSoulCairn01" }, Pair{ "Dark Chasm", "SoulCairnZcell01" }, Pair{ "Shalidor's Maze", "LabyrinthianMaze" }, Pair{ "Obscured Passage", "CidhnaMine03" },
					 Pair{ "Dreamworld", "vampireDreamworld01" }, Pair{ "Warehouse", "WindhelmWarehouse" }, Pair{ "Riften Warehouse", "RiftenWarehouse" }, Pair{ "Pelagius Wing", "OLDBluePalaceWing01" },
					 Pair{ "The Retching Netch", "DLC2RRTheRetchingNetch" }, Pair{ "Some Mod's House", "" } }) {
				Check(!Search::IsTestCell(name, id), std::format("'{}' ({}) is a real place", name, id));
			}
			for (const auto& [name, id] : { Pair{ "Quick Test Cell", "VampireDungeon01" }, Pair{ "Creation Club Cell", "ccPlaceholder04Interior01" }, Pair{ "Bleak Falls Barrow", "E3demoBleakFallsBarrow" },
					 Pair{ "holding cell", "Elsweyr" }, Pair{ "", "WICourierCell" }, Pair{ "Swindler's Den", "TestBrieDLC" }, Pair{ "Swindler's Den", "TESTRyanJDLC" }, Pair{ "Magic Visuals Test Hall", "XTestGrantInt" },
					 Pair{ "Its baaaaaack", "testFalmer" }, Pair{ "Hoarfrost Grotto", "HoarfrostGrottoOLD" }, Pair{ "Warehouse Traps", "WarehouseTraps" }, Pair{ "DLC2 WarehouseSpiders", "DLC2WarehouseSpiders" },
					 Pair{ "Warehouse Bookshelves", "WEMerchantChests" }, Pair{ "Main Menu Cell", "MainMenuCell" } }) {
				Check(Search::IsTestCell(name, id), std::format("'{}' ({}) is a test cell", name, id));
			}
		}

		// How many letters a pattern has.
		Check(Search::LiteralCount("*") == 0 && Search::LiteralCount("?") == 0 && Search::LiteralCount("*a*") == 1 && Search::LiteralCount("*ab*") == 2 && Search::LiteralCount("d?*") == 1 && Search::LiteralCount("*Bee & Barb*") == 10,
			"letters of a pattern");

		// The inputs of the user's log, one by one.
		{
			const auto r = byPattern("*retching*");
			Check(r.hits == std::vector<std::size_t>{ iNetch }, "*retching* finds the Retching Netch");
			Check(byPattern("retching*").hits == std::vector<std::size_t>{ iNetch }, "retching* finds it, though its name starts with The");
			Check(byPattern("the*netch").hits == std::vector<std::size_t>{ iNetch } && byPattern("*netch").hits == std::vector<std::size_t>{ iNetch }, "the*netch and *netch");
			Check(byPattern("*RETCHING NETCH*").hits == std::vector<std::size_t>{ iNetch }, "case and spaces are ignored");
			const auto dinya = byPattern("dinya*");
			Check(dinya.hits == std::vector<std::size_t>{ iDinya }, "dinya* matches Dinya Balu");
			Check(byPattern("*balu").hits == std::vector<std::size_t>{ iDinya } && byPattern("din?a*").hits == std::vector<std::size_t>{ iDinya }, "*balu and din?a*");
			Check(byPattern("*bee & barb*").hits == std::vector<std::size_t>{ iBeeBarb } && byPattern("*beeandbarb*").hits == std::vector<std::size_t>{ iBeeBarb }, "the Bee and Barb by & or and");
			Check(byPattern(".*beebarb.*").hits.empty() && byPattern("*beebarb*").hits.empty(), "a regular expression finds nothing, and beebarb is not in any name");
			Check(Search::LooksLikeRegex(".*beebarb.*") && Search::LooksLikeRegex("^whiterun$") && Search::LooksLikeRegex("(a|b)") && !Search::LooksLikeRegex("*beebarb*") && !Search::LooksLikeRegex("Shor's Stone") && !Search::LooksLikeRegex("St. Jiub"),
				"regex characters are noticed");
			Check(Search::StarSuggestion(".*beebarb.*") == "*beebarb*" && Search::StarSuggestion("^whiterun$") == "*whiterun*" && Search::StarSuggestion("a.+b") == "a*b" && Search::StarSuggestion("^$").empty(), "the suggestion in stars");
			Check(Search::RegexHint(".*beebarb.*") == "jumpto: jumpto doesn't read regular expressions: * stands for any text and ? for exactly one character, so try jumpto *beebarb*", "the regex hint");
		}

		// Apostrophes and hyphens.
		Check(byPattern("haelgas*").hits == std::vector<std::size_t>{ iHaelga } && byPattern("*haelga's*").hits == std::vector<std::size_t>{ iHaelga }, "Haelga's Bunkhouse with and without the apostrophe");
		Check(byPattern("shor*").hits == std::vector<std::size_t>{ iShors } && byPattern("shor's st*").hits == std::vector<std::size_t>{ iShors } && byPattern("*shors stone").hits == std::vector<std::size_t>{ iShors }, "Shor's Stone");
		Check(byPattern("shors?stone").hits.empty() && byPattern("shor?*").hits == std::vector<std::size_t>{ iShors }, "spaces are gone, so ? has nothing to match between the words");
		Check(Search::ByExactName(all, "haelga's bunkhouse", Kind::kInterior) == std::vector<std::size_t>{ iHaelga } && Search::ByExactName(all, "HAELGAS BUNKHOUSE", Kind::kInterior).size() == 1, "an exact name with an apostrophe");

		// Exact interior names: the leading "the" is optional on both sides, several are all returned.
		for (const auto text : { "The Retching Netch"sv, "the retching netch"sv, "retching netch"sv, "Retching-Netch"sv, "RETCHINGNETCH"sv }) {
			Check(Search::ByExactName(all, text, Kind::kInterior) == std::vector<std::size_t>{ iNetch }, std::format("exact interior name '{}'", text));
		}
		Check(Search::ByExactName(all, "bee and barb", Kind::kInterior) == std::vector<std::size_t>{ iBeeBarb } && Search::ByExactName(all, "bee & barb", Kind::kInterior) == std::vector<std::size_t>{ iBeeBarb } &&
		          Search::ByExactName(all, "the bee & barb", Kind::kInterior) == std::vector<std::size_t>{ iBeeBarb },
			"bee and barb, bee & barb");
		Check(Search::ByExactName(all, "Hall of the Dead", Kind::kInterior).size() == 2 && Search::ByExactName(all, "hall of dead", Kind::kInterior).empty(), "interiors with one name are all returned");
		Check(Search::ByExactName(all, "quick test cell", Kind::kInterior).empty() && Search::ByExactName(all, "retching", Kind::kInterior).empty(), "a test cell is not an exact name; a part of a name is not either");
		Check(Search::ByExactName(all, "retching netch", Kind::kMarker).empty(), "the kind counts");

		// Words in any order, over the display name, the editor ID and the location.
		{
			const auto ivarstead = Search::ByWords(all, "ivarstead inn");
			Check(ivarstead.hits == std::vector<std::size_t>{ iVilemyr }, "ivarstead inn finds the Vilemyr Inn by its editor ID and location");
			Check(Search::ByWords(all, "inn ivarstead").hits == std::vector<std::size_t>{ iVilemyr }, "in any order");
			Check(Search::ByWords(all, "riften bee").hits == std::vector<std::size_t>{ iBeeBarb }, "riften bee: a word of the location and a word of the name");
			Check(Search::ByWords(all, "retching").hits == std::vector<std::size_t>{ iNetch }, "retching");
			Check(Search::ByWords(all, "the retching netch").hits == std::vector<std::size_t>{ iNetch } && Search::ByWords(all, "retching the").hits == std::vector<std::size_t>{ iNetch }, "the is not required");
			Check(Search::ByWords(all, "dinya temple").hits == std::vector<std::size_t>{ iDinya }, "a person by the place they are in");
			Check(Search::ByWords(all, "vilemyr inn").hits == std::vector<std::size_t>{ iVilemyr }, "the display name");
			Check(Search::ByWords(all, "raven inn").hits.empty(), "every word must be there");
			Check(Search::ByWords(all, "unkn").hits.empty() && Search::ByWords(all, "").hits.empty(), "nothing typed, nothing found");
			Check(Search::ByWords(all, "test cell").hits.empty() && Search::ByWords(all, "test cell").hidden == 1, "a test cell is counted, not listed");
			const auto netch = Search::ByWords(all, "netch");
			Check(has(netch, iNetch), "a word inside the display name");
			const auto lydia = Search::ByWords(all, "lyd");
			Check(lydia.hits.size() == 2, "a word inside a longer one (a prefix too)");
		}

		// Ranking: exact, starts with, whole word, contains; then the kind; then the name.
		{
			const auto r = Search::ByWords(all, "whiterun");
			Check(r.hits.size() >= 3 && r.hits[0] == iWhiterun, "the place named Whiterun comes before cells in Whiterun");
			const auto stead = byPattern("*stead*");
			Check(stead.hits == std::vector<std::size_t>{ iIvarstead, iVilemyr }, "by kind after quality: the place, then the interior whose editor ID has it");
			const auto hall = byPattern("hall*");
			Check(hall.hits == std::vector<std::size_t>{ iHall1, iHall2 }, "the same name twice: both, in the order of the index");
			const auto starts = byPattern("*whiterun*");
			Check(starts.hits.front() == iWhiterun, "an exact name comes first");
			Check(starts.hits.size() == 3 && has(starts, iBarracks) && has(starts, iHall1), "names and editor IDs that start with it follow");
			const auto mz = byPattern("mzulft*");
			Check(mz.hits == std::vector<std::size_t>{ iMzulftMarker, iMzulftInterior }, "a marker comes before an interior of the same name");
		}

		// Kinds and test cells.
		{
			const auto onlyPeople = byPattern("*a*", Search::Bit(Kind::kPerson));
			Check(std::ranges::all_of(onlyPeople.hits, [&](std::size_t a_i) { return world[a_i].kind == Kind::kPerson; }) && has(onlyPeople, iDinya) && has(onlyPeople, iLydia), "only the kinds asked for");
			const auto cells = byPattern("*cell*");
			Check(cells.hits.empty() && cells.hidden == 2, "*cell* matches only the two test cells, which are counted, not listed");
			Check(byPattern("quick*").hidden == 1 && byPattern("*DLC1DBTest*").hidden == 1, "a test cell matches by name and by editor ID");
			Check(byPattern("*solstheim*").hits == std::vector<std::size_t>{ iSolstheim } && byPattern("dlc2sol*").hits == std::vector<std::size_t>{ iSolstheim }, "worldspaces by display name and editor ID");
			Check(byPattern("*raven*").hits.front() == iRavenRock, "a place first");
			Check(Search::ByPattern(all, Search::MakePattern("*my*house*")).hits == std::vector<std::size_t>{ iMyHouse }, "saved jumps");
		}

		// Close spellings.
		{
			const auto mz = Search::ByCloseSpelling(all, "mnzulft");
			Check(mz.hits == std::vector<std::size_t>{ iMzulftMarker, iMzulftInterior }, "mnzulft is Mzulft, the marker first");
			Check(Search::ByCloseSpelling(all, "retchin netch").hits == std::vector<std::size_t>{ iNetch }, "a letter missing in a two-word name");
			Check(Search::ByCloseSpelling(all, "whiterunn").hits.front() == iWhiterun && Search::ByCloseSpelling(all, "whiturun").hits.front() == iWhiterun, "one and two edits");
			Check(Search::ByCloseSpelling(all, "whitarunnn").hits.empty(), "three edits are too many");
			Check(Search::ByCloseSpelling(all, "lydai").hits.front() == iLydia, "two letters swapped are one edit");
			Check(Search::ByCloseSpelling(all, "xyz").hits.empty() && Search::ByCloseSpelling(all, "lyd").hits.empty(), "below 4 letters nothing is guessed");
			Check(Search::ByCloseSpelling(all, "quick tset cell").hits.empty() && Search::ByCloseSpelling(all, "quick tset cell").hidden == 0, "test cells are never suggested");
			Check(Search::ByCloseSpelling(all, "bleak fals barrow").hits == std::vector<std::size_t>{ iBleakMarker }, "a typo in the middle");
			Check(Search::ByCloseSpelling(all, "mzulft").hits.empty(), "the exact spelling is not a typo");
		}
		{
			// A misspelt whole name ranks before a misspelt word of a longer name; the right spelling is never a typo.
			std::vector<Search::Item> mz{ make(Kind::kInterior, "Mzulft Aedrome", "MzulftAedrome", "Mzulft", true), make(Kind::kInterior, "Dwarven Storeroom", "MzulftStoreroom", "Mzulft", true),
				make(Kind::kMarker, "Mzulft", "", "Skyrim"), make(Kind::kInterior, "Mzulft", "MzulftExterior", "Eastmarch", true) };
			const auto close = Search::ByCloseSpelling(mz, "mnzulft");
			Check(close.hits == std::vector<std::size_t>{ 2, 3, 1, 0 }, "whole names first (marker before interior), then the longer names");
			Check(Search::ByCloseSpelling(mz, "mzulft").hits.empty(), "a word typed right is not a typo");
			Check(Search::ByCloseSpelling(mz, "mzulfts").hits == std::vector<std::size_t>{ 2, 3, 1, 0 }, "a letter too many");
		}
		Check(Search::EditDistance("kitten", "sitting", 5) == 3 && Search::EditDistance("abc", "abc", 2) == 0 && Search::EditDistance("ab", "ba", 2) == 1 && Search::EditDistance("abcdef", "uvwxyz", 2) == 3 && Search::EditDistance("a", "abcdef", 2) == 3,
			"edit distance, with the bound");
		Check(Search::Tolerance(3) == 0 && Search::Tolerance(4) == 1 && Search::Tolerance(5) == 1 && Search::Tolerance(6) == 2 && Search::Tolerance(30) == 2, "how far a spelling may be off");

		// Merging duplicates.
		{
			std::vector<Search::Item> items;
			auto                      place = make(Kind::kPlace, "Riften");
			place.mergeKey = "k:riften";
			auto marker = make(Kind::kMarker, "Riften", "", "Skyrim");
			marker.mergeKey = "k:riften";
			auto cell = make(Kind::kInterior, "Riften", "RiftenInterior");
			cell.mergeKey = "c:1";
			auto marker2 = make(Kind::kMarker, "Mzulft", "", "Skyrim");
			marker2.mergeKey = "m:mzulft:3C";
			auto marker3 = marker2;
			items = { place, marker, cell, marker2, marker3, make(Kind::kPerson, "Cicero") };
			Search::Merge(items);
			Check(items.size() == 4 && items[0].kind == Kind::kPlace && items[1].kind == Kind::kInterior && items[2].display == "Mzulft" && items[3].display == "Cicero",
				"a place and its own marker are one; a marker and an interior of one name stay; items without a key stay");
		}

		// Texts.
		{
			auto netch = world[iNetch];
			Check(Search::ListLine(3, netch) == "  3. The Retching Netch  (interior, Raven Rock)", "an interior line");
			Check(Search::ListLine(4, world[iDinya]) == "  4. Dinya Balu  (person, Temple of Mara)", "a person line");
			Check(Search::ListLine(1, world[iMzulftMarker]) == "  1. Mzulft  (map marker, Skyrim)", "a marker line");
			Check(Search::ListLine(2, world[iWhiterun]) == "  2. Whiterun  (place)" && Search::ListLine(5, world[iMyHouse]) == "  5. My House  (your jump)" && Search::ListLine(6, world[iSolstheim]) == "  6. Solstheim  (worldspace)",
				"place, jump and worldspace lines");
			auto mine = world[iWhiterun];
			mine.mine = true;
			Check(Search::ListLine(1, mine) == "  1. Whiterun  (place, yours)", "your own spot for a place");
			auto gone = world[iDinya];
			gone.disabled = true;
			gone.dead = true;
			Check(Search::ListLine(1, gone) == "  1. Dinya Balu  (person, Temple of Mara)  (dead)  (disabled)", "dead and disabled people are marked");
			auto nameless = make(Kind::kInterior, "", "WarehouseMapMarkers");
			Check(Search::ListLine(1, nameless) == "  1. WarehouseMapMarkers  (interior)", "no display name: the editor ID");
			Check(Search::ListHeader("3 matches for '*netch*'", 0, 1) == "jumpto: 3 matches for '*netch*'; pick one with 'jumpto --N--'", "the header");
			Check(Search::ListHeader("45 matches for '*a*'", 1, 3) == "jumpto: 45 matches for '*a*', page 2 of 3; pick one with 'jumpto --N--', 'jumpto next' and 'jumpto prev' turn the pages", "the header of a long list");
			Check(Search::HiddenLine(1) == "  1 test cell not shown" && Search::HiddenLine(26) == "  26 test cells not shown", "the hidden line");
			Check(Search::TooShortMessage("*") == "jumpto: '*' is too short to search; give at least 2 letters of the name, like jumpto *netch*", "too short");
			Check(Search::NoMatchMessage("zzz", 0).find("jumpto *zzz*") != std::string::npos && Search::NoMatchMessage("zzz", 3).find("3 test cells not shown") != std::string::npos, "nothing matches: it mentions the stars");
			Check(Search::ListHeader(Search::DidYouMeanTitle("mnzulft"), 0, 1) == "jumpto: nothing is called 'mnzulft'. Did you mean one of these; pick one with 'jumpto --N--'", "did you mean");
			Check(Search::PatternNoMatchMessage(".*beebarb.*", 0) == "jumpto: nothing matches '.*beebarb.*'" && Search::PatternNoMatchMessage("*cell*", 2).find("2 test cells not shown") != std::string::npos, "a pattern that matches nothing");
			Check(Search::NumberRangeMessage(7, 5) == "jumpto: there is no number 7; the list has 5", "a number out of range");
		}

		// The list: paging, picking by number.
		{
			std::vector<Search::Item> items;
			for (int i = 0; i < 45; ++i) {
				items.push_back(make(Kind::kPerson, std::format("Guard {}", i).c_str(), "", "Whiterun"));
				items.back().id = static_cast<std::uint32_t>(100 + i);
			}
			Search::List list;
			Check(!list.Open() && list.At(1) == nullptr, "no list yet");
			list.Set("*guard*", "45 matches for '*guard*'", items, 3);
			Check(list.Open() && list.Pages() == 3 && list.Key() == "*guard*", "a list of 45 has 3 pages");
			auto lines = list.Lines();
			Check(lines.size() == 1 + 20 + 1 && lines[1] == "  1. Guard 0  (person, Whiterun)" && lines[20] == "  20. Guard 19  (person, Whiterun)" && lines.back() == "  3 test cells not shown", "page one: header, 20 lines, hidden line");
			list.Next();
			lines = list.Lines();
			Check(lines[1] == "  21. Guard 20  (person, Whiterun)" && lines.size() == 22, "numbers continue on the next page");
			list.Next();
			list.Next();
			lines = list.Lines();
			Check(list.Page() == 2 && lines.size() == 1 + 5 + 1 && lines[1] == "  41. Guard 40  (person, Whiterun)", "the last page is short; next stays on it");
			list.Prev();
			list.Prev();
			list.Prev();
			Check(list.Page() == 0, "prev stops at the first page");
			Check(list.At(1)->id == 100 && list.At(45)->id == 144 && list.At(46) == nullptr && list.At(0) == nullptr, "numbers pick from the whole list, not the page");
			list.Clear();
			Check(!list.Open() && list.Lines().size() == 1, "a cleared list");
		}

		// The order jumpto reads a name in.
		{
			std::string order;
			const auto  step = [&](const char* a_name, bool a_result) { return std::function<bool()>{ [&order, a_name, a_result] { order += a_name; return a_result; } }; };
			const auto  decide = [&](bool a_override, bool a_saved, bool a_place, bool a_cell, bool a_marker, bool a_interior, bool a_person, bool a_world) {
                order.clear();
                return Names::Decide(false, step("o", a_override), step("s", a_saved), step("p", a_place), step("c", a_cell), step("m", a_marker), step("i", a_interior), step("n", a_person), step("w", a_world));
			};
			Check(decide(true, true, true, true, true, true, true, true) == Names::Target::kOverride && order == "o", "your own spot for a place first");
			Check(decide(false, true, true, true, true, true, true, true) == Names::Target::kSaved && order == "os", "then any saved jump, before the built-in places");
			Check(decide(false, false, false, false, false, true, true, true) == Names::Target::kInterior && order == "ospcmi", "an interior's display name after the cell, marker and place");
			Check(decide(false, false, false, false, true, true, true, true) == Names::Target::kMarker && order == "ospcm", "a marker before an interior of the same name");
			Check(decide(false, false, false, false, false, false, true, true) == Names::Target::kPerson && order == "ospcmin", "then a person");
			Check(decide(false, false, false, false, false, false, false, true) == Names::Target::kWorld && order == "ospcminw", "then a worldspace");
			Check(decide(false, false, false, false, false, false, false, false) == Names::Target::kNothing, "nothing");
			Check(Names::Decide(true, step("o", true), step("s", true), step("p", true), step("c", true), step("m", true), step("i", true), step("n", true), step("w", true)) == Names::Target::kCoordinates, "X,Y wins");
		}
	}

	std::cout << std::format("{} checks, {} failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
