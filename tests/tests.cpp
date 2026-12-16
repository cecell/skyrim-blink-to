// Unit tests for jumpto's argument parsing (no game needed). Run by ctest, or: build\jumpto_tests.exe

#include "Parse.h"
#include "Places.h"

#include <format>
#include <fstream>
#include <iostream>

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

	std::cout << std::format("{} checks, {} failed\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
