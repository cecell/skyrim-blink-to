#pragma once

// Text parsing for jumpto, kept apart from the game so the unit tests can run it.
namespace Parse
{
	std::string_view Trim(std::string_view a_text);
	bool             EqualsNoCase(std::string_view a_lhs, std::string_view a_rhs);

	// A form ID: 1 to 8 hex digits, any case, with or without 0x: 3C, 0000003C, 0x3c, 0x0000003C.
	std::optional<std::uint32_t> FormId(std::string_view a_text);

	// Exterior cell coordinates "X,Y" (spaces allowed around the comma), each -1000 to 1000.
	std::optional<std::pair<std::int32_t, std::int32_t>> Coordinates(std::string_view a_text);

	// "where[:world]": the part before the first ':' and the part after it (trimmed). a_hasColon
	// tells "5,-3" from "5,-3:" (a colon with nothing after it).
	struct Target
	{
		std::string_view where;
		std::string_view world;
		bool             hasColon{ false };
	};
	Target Split(std::string_view a_args);

	// ":world" or "world:" style input where only a worldspace is named: nothing before the colon.
	bool IsWorldOnly(const Target& a_target);
}
