#include "Parse.h"

namespace Parse
{
	std::string_view Trim(std::string_view a_text)
	{
		const auto first = a_text.find_first_not_of(" \t");
		if (first == std::string_view::npos) {
			return {};
		}
		return a_text.substr(first, a_text.find_last_not_of(" \t") - first + 1);
	}

	bool EqualsNoCase(std::string_view a_lhs, std::string_view a_rhs)
	{
		return a_lhs.size() == a_rhs.size() &&
		       std::ranges::equal(a_lhs, a_rhs, [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
	}

	std::optional<std::uint32_t> FormId(std::string_view a_text)
	{
		a_text = Trim(a_text);
		if (a_text.size() > 2 && (a_text.starts_with("0x") || a_text.starts_with("0X"))) {
			a_text.remove_prefix(2);
		}
		if (a_text.empty() || a_text.size() > 8 || !std::ranges::all_of(a_text, [](unsigned char c) { return std::isxdigit(c) != 0; })) {
			return std::nullopt;
		}
		std::uint32_t id = 0;
		std::from_chars(a_text.data(), a_text.data() + a_text.size(), id, 16);
		return id;
	}

	std::optional<std::pair<std::int32_t, std::int32_t>> Coordinates(std::string_view a_text)
	{
		const auto comma = a_text.find(',');
		if (comma == std::string_view::npos) {
			return std::nullopt;
		}
		const auto number = [](std::string_view a_part) -> std::optional<std::int32_t> {
			a_part = Trim(a_part);
			std::int32_t value = 0;
			const auto [end, ec] = std::from_chars(a_part.data(), a_part.data() + a_part.size(), value);
			if (a_part.empty() || ec != std::errc{} || end != a_part.data() + a_part.size() || value < -1000 || value > 1000) {
				return std::nullopt;
			}
			return value;
		};
		const auto x = number(a_text.substr(0, comma));
		const auto y = number(a_text.substr(comma + 1));
		if (!x || !y) {
			return std::nullopt;
		}
		return std::pair{ *x, *y };
	}

	Target Split(std::string_view a_args)
	{
		const auto text = Trim(a_args);
		const auto colon = text.find(':');
		if (colon == std::string_view::npos) {
			return { text, {}, false };
		}
		return { Trim(text.substr(0, colon)), Trim(text.substr(colon + 1)), true };
	}

	bool IsWorldOnly(const Target& a_target)
	{
		return a_target.where.empty() && !a_target.world.empty();
	}
}
