#include "Npc.h"

#include "Names.h"
#include "Parse.h"

namespace Npc
{
	namespace
	{
		bool WordChar(unsigned char a_char)
		{
			return std::isalnum(a_char) != 0 || a_char >= 0x80;
		}

		bool Apostrophe(std::string_view a_text, std::size_t a_at, std::size_t& a_length)
		{
			if (a_text[a_at] == '\'') {
				a_length = 1;
				return true;
			}
			if (static_cast<unsigned char>(a_text[a_at]) == 0xE2 && a_at + 2 < a_text.size() && static_cast<unsigned char>(a_text[a_at + 1]) == 0x80 &&
				(static_cast<unsigned char>(a_text[a_at + 2]) == 0x98 || static_cast<unsigned char>(a_text[a_at + 2]) == 0x99)) {
				a_length = 3;
				return true;
			}
			return false;
		}

		std::optional<std::size_t> SelectorNumber(std::string_view a_word)
		{
			if (a_word.size() < 5 || !a_word.starts_with("--") || !a_word.ends_with("--")) {
				return std::nullopt;
			}
			const auto digits = a_word.substr(2, a_word.size() - 4);
			std::size_t value = 0;
			const auto  result = std::from_chars(digits.data(), digits.data() + digits.size(), value);
			if (result.ec != std::errc{} || result.ptr != digits.data() + digits.size() || value == 0) {
				return std::nullopt;
			}
			return value;
		}
	}

	std::vector<std::string> Words(std::string_view a_text)
	{
		std::vector<std::string> words;
		std::string              current;
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			std::size_t length = 0;
			if (Apostrophe(a_text, i, length)) {
				i += length - 1;
				continue;
			}
			const auto c = static_cast<unsigned char>(a_text[i]);
			if (WordChar(c)) {
				current.push_back(static_cast<char>(c >= 0x80 ? c : std::tolower(c)));
			} else if (!current.empty()) {
				words.push_back(std::move(current));
				current.clear();
			}
		}
		if (!current.empty()) {
			words.push_back(std::move(current));
		}
		return words;
	}

	Level MatchLevel(std::string_view a_name, std::string_view a_query)
	{
		const auto query = Words(a_query);
		if (query.empty()) {
			return Level::kNone;
		}
		if (Names::Normalize(a_name) == Names::Normalize(a_query)) {
			return Level::kExact;
		}
		const auto name = Words(a_name);
		const auto every = [&](auto&& a_test) {
			return std::ranges::all_of(query, [&](const std::string& a_word) { return std::ranges::any_of(name, [&](const std::string& a_part) { return a_test(a_part, a_word); }); });
		};
		if (every([](const std::string& a_part, const std::string& a_word) { return a_part == a_word; })) {
			return Level::kWords;
		}
		if (every([](const std::string& a_part, const std::string& a_word) { return a_part.starts_with(a_word); })) {
			return Level::kPrefix;
		}
		return Level::kNone;
	}

	Matches Match(std::span<const std::string> a_names, std::string_view a_query)
	{
		std::vector<Level> levels;
		levels.reserve(a_names.size());
		Level best = Level::kNone;
		for (const auto& name : a_names) {
			const auto level = MatchLevel(name, a_query);
			levels.push_back(level);
			if (level != Level::kNone && (best == Level::kNone || level < best)) {
				best = level;  // kExact < kWords < kPrefix
			}
		}
		Matches result;
		result.level = best;
		if (best != Level::kNone) {
			for (std::size_t i = 0; i < levels.size(); ++i) {
				if (levels[i] == best) {
					result.indices.push_back(i);
				}
			}
		}
		return result;
	}

	bool Preferred(const Candidate& a_candidate)
	{
		return a_candidate.enabled && a_candidate.alive && a_candidate.unique;
	}

	void SortForList(std::vector<Candidate>& a_candidates)
	{
		std::ranges::sort(a_candidates, [](const Candidate& a_lhs, const Candidate& a_rhs) {
			const bool lhsKnown = a_lhs.distance >= 0;
			const bool rhsKnown = a_rhs.distance >= 0;
			if (lhsKnown != rhsKnown) {
				return lhsKnown;
			}
			if (lhsKnown && a_lhs.distance != a_rhs.distance) {
				return a_lhs.distance < a_rhs.distance;
			}
			if (Preferred(a_lhs) != Preferred(a_rhs)) {
				return Preferred(a_lhs);
			}
			if (a_lhs.name != a_rhs.name) {
				return a_lhs.name < a_rhs.name;
			}
			return a_lhs.id < a_rhs.id;
		});
	}

	std::optional<std::size_t> AutoPick(std::span<const Candidate> a_candidates)
	{
		if (a_candidates.size() == 1) {
			return 0;
		}
		std::optional<std::size_t> only;
		for (std::size_t i = 0; i < a_candidates.size(); ++i) {
			if (Preferred(a_candidates[i])) {
				if (only) {
					return std::nullopt;
				}
				only = i;
			}
		}
		return only;
	}

	Query ParseQuery(std::string_view a_text)
	{
		Query query;
		auto  rest = Parse::Trim(a_text);
		// The selectors are the last words.
		for (;;) {
			const auto space = rest.find_last_of(" \t");
			const auto last = space == std::string_view::npos ? rest : rest.substr(space + 1);
			if (last.empty()) {
				break;
			}
			if (const auto number = SelectorNumber(last)) {
				query.number = number;
			} else if (Parse::EqualsNoCase(last, "force")) {
				query.force = true;
			} else {
				break;
			}
			rest = space == std::string_view::npos ? std::string_view{} : Parse::Trim(rest.substr(0, space));
		}
		query.text = std::string{ rest };
		// A form ID: exactly 8 hex digits (with or without 0x).
		auto digits = rest;
		if (digits.size() > 2 && (digits.starts_with("0x") || digits.starts_with("0X"))) {
			digits.remove_prefix(2);
		}
		if (digits.size() == 8) {
			if (const auto id = Parse::FormId(digits)) {
				query.formId = *id;
			}
		}
		return query;
	}

	ListArgs ParseListArgs(std::string_view a_text)
	{
		const auto text = Parse::Trim(a_text);
		if (Parse::EqualsNoCase(text, "next")) {
			return { {}, Nav::kNext };
		}
		if (Parse::EqualsNoCase(text, "prev") || Parse::EqualsNoCase(text, "previous")) {
			return { {}, Nav::kPrev };
		}
		return { std::string{ text }, Nav::kNone };
	}

	void Pager::Reset(std::size_t a_total)
	{
		_total = a_total;
		_page = 0;
	}

	std::size_t Pager::Pages() const
	{
		return _total == 0 ? 1 : (_total + kPageSize - 1) / kPageSize;
	}

	void Pager::Next()
	{
		if (HasNext()) {
			++_page;
		}
	}

	void Pager::Prev()
	{
		if (HasPrev()) {
			--_page;
		}
	}

	std::string ListLine(std::size_t a_number, const Candidate& a_candidate)
	{
		std::string line = std::format("  {}. {}", a_number, a_candidate.name);
		if (!a_candidate.place.empty()) {
			line += std::format("  {}", a_candidate.place);
		}
		if (a_candidate.distance >= 0) {
			line += std::format("  {:.0f} units", a_candidate.distance);
		}
		if (!a_candidate.alive) {
			line += "  (dead)";
		}
		if (!a_candidate.enabled) {
			line += "  (disabled)";
		}
		return line;
	}

	std::string ChooseHeader(std::size_t a_count, std::string_view a_text)
	{
		return std::format("jumpto: {} people match '{}'; pick one with 'jumpto npc {} --N--'", a_count, a_text, a_text);
	}

	std::string MoreLine(std::size_t a_more)
	{
		return std::format("  ... and {} more (type more of the name)", a_more);
	}

	std::string PageHeader(const Pager& a_pager, std::string_view a_what)
	{
		return std::format("jumpto: {} {}, page {} of {}{}{}", a_pager.Total(), a_what, a_pager.Page() + 1, a_pager.Pages(), a_pager.HasNext() ? " (jumpto npcs next)" : "",
			a_pager.HasPrev() ? " (jumpto npcs prev)" : "");
	}

	std::string NotInWorldMessage(std::string_view a_name, std::string_view a_why)
	{
		return std::format("jumpto: {} isn't in the world right now ({}); 'jumpto npc {} force' goes to their spot anyway", a_name, a_why, a_name);
	}

	std::string NotHereMessage(std::string_view a_name)
	{
		return std::format("jumpto: {} isn't here now; this is where they're placed", a_name);
	}

	std::string NotUniqueMessage(std::string_view a_text)
	{
		return std::format("jumpto: '{}' only matches NPCs that aren't flagged unique (like guards and bandits); jumpto goes to unique NPCs", a_text);
	}

	std::string NoOneMessage(std::string_view a_text)
	{
		return std::format("jumpto: nobody is called '{}' (jumpto npcs {} lists matching people)", a_text, a_text);
	}

	std::string NumberRangeMessage(std::size_t a_number, std::size_t a_count)
	{
		return std::format("jumpto: there is no number {}; {} people match", a_number, a_count);
	}
}
