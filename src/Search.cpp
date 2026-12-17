#include "Search.h"

#include "Names.h"
#include "Parse.h"

#include <unordered_set>

namespace Search
{
	namespace
	{
		constexpr std::size_t kMaxPattern = 128;
		constexpr std::size_t kMaxDistanceLength = 64;

		std::size_t CodePointLength(unsigned char a_lead)
		{
			if (a_lead < 0x80) {
				return 1;
			}
			if ((a_lead >> 5) == 0x6) {
				return 2;
			}
			if ((a_lead >> 4) == 0xE) {
				return 3;
			}
			if ((a_lead >> 3) == 0x1E) {
				return 4;
			}
			return 1;
		}

		bool IsDigit(char a_char)
		{
			return a_char >= '0' && a_char <= '9';
		}

		bool IsUpper(char a_char)
		{
			return a_char >= 'A' && a_char <= 'Z';
		}

		bool IsLower(char a_char)
		{
			return a_char >= 'a' && a_char <= 'z';
		}

		bool IsAlnum(char a_char)
		{
			return IsDigit(a_char) || IsUpper(a_char) || IsLower(a_char);
		}

		bool Contains(const std::string& a_text, const std::string& a_part)
		{
			return !a_part.empty() && a_text.find(a_part) != std::string::npos;
		}

		// Some run of neighbouring words, joined, is the text ("retching" "netch" -> "retchingnetch").
		bool RunEquals(const std::vector<std::string>& a_words, const std::string& a_joined)
		{
			if (a_joined.empty()) {
				return false;
			}
			for (std::size_t first = 0; first < a_words.size(); ++first) {
				std::string joined;
				for (std::size_t last = first; last < a_words.size(); ++last) {
					joined += a_words[last];
					if (joined.size() >= a_joined.size()) {
						if (joined == a_joined) {
							return true;
						}
						break;
					}
				}
			}
			return false;
		}

		// Is a_part one of the words, or the whole?
		bool IsWholeWord(const Item& a_item, const std::string& a_word)
		{
			const auto is = [&](const std::vector<std::string>& a_words) { return std::ranges::find(a_words, a_word) != a_words.end(); };
			return is(Npc::Words(a_item.display)) || is(IdWords(a_item.editorId)) || (a_item.whereSearchable && is(Npc::Words(a_item.where)));
		}

		// 0 the whole name, 1 starts with, 2 whole word(s), 3 contains.
		int CoreQuality(const Item& a_item, const std::string& a_core)
		{
			if (a_core.empty()) {
				return 3;
			}
			const std::array keys{ &a_item.nameKey, &a_item.nameKeyNoThe, &a_item.idKey };
			for (const auto* key : keys) {
				if (!key->empty() && *key == a_core) {
					return 0;
				}
			}
			for (const auto* key : keys) {
				if (!key->empty() && key->starts_with(a_core)) {
					return 1;
				}
			}
			if (RunEquals(Npc::Words(a_item.display), a_core) || RunEquals(IdWords(a_item.editorId), a_core)) {
				return 2;
			}
			return 3;
		}

		struct Scored
		{
			std::size_t index{ 0 };
			int         extra{ 0 };    // edits (close spellings), else 0
			int         quality{ 3 };
		};

		// Best match first, then places, jumps, markers, interiors, people (nearest first), worldspaces, then by name.
		void Order(std::vector<Scored>& a_scored, std::span<const Item> a_items)
		{
			std::ranges::sort(a_scored, [&](const Scored& a_lhs, const Scored& a_rhs) {
				const auto& lhs = a_items[a_lhs.index];
				const auto& rhs = a_items[a_rhs.index];
				const float lhsDistance = lhs.distance >= 0 ? lhs.distance : 1e30f;
				const float rhsDistance = rhs.distance >= 0 ? rhs.distance : 1e30f;
				return std::tie(a_lhs.extra, a_lhs.quality, lhs.kind, lhsDistance, lhs.sortKey, lhs.id, a_lhs.index) <
				       std::tie(a_rhs.extra, a_rhs.quality, rhs.kind, rhsDistance, rhs.sortKey, rhs.id, a_rhs.index);
			});
		}

		Result Finish(std::vector<Scored>& a_scored, std::span<const Item> a_items, std::size_t a_hidden)
		{
			Order(a_scored, a_items);
			Result result;
			result.hidden = a_hidden;
			result.hits.reserve(a_scored.size());
			for (const auto& scored : a_scored) {
				result.hits.push_back(scored.index);
			}
			return result;
		}

		// The typed words, lower case; "the" is dropped when other words are there.
		std::vector<std::string> TypedWords(std::string_view a_text)
		{
			auto words = Npc::Words(a_text);
			if (words.size() > 1) {
				std::erase(words, "the");
			}
			return words;
		}
	}

	void Prepare(Item& a_item)
	{
		a_item.nameKey = Names::Normalize(a_item.display);
		a_item.nameKeyNoThe = KeyNoThe(a_item.display);
		a_item.idKey = Names::Normalize(a_item.editorId);
		a_item.whereKey = a_item.whereSearchable ? Names::Normalize(a_item.where) : std::string{};
		a_item.sortKey = Names::Normalize(a_item.Shown());
	}

	Item Make(Kind a_kind, std::string a_display, std::string a_editorId, std::string a_where, bool a_whereSearchable)
	{
		Item item;
		item.kind = a_kind;
		item.display = std::move(a_display);
		item.editorId = std::move(a_editorId);
		item.where = std::move(a_where);
		item.whereSearchable = a_whereSearchable;
		Prepare(item);
		return item;
	}

	std::string KeyNoThe(std::string_view a_text)
	{
		auto text = Parse::Trim(a_text);
		if (text.size() > 4 && (text[0] == 'T' || text[0] == 't') && (text[1] == 'H' || text[1] == 'h') && (text[2] == 'E' || text[2] == 'e') &&
			(text[3] == ' ' || text[3] == '\t' || text[3] == '-' || text[3] == '_')) {
			if (const auto rest = Parse::Trim(text.substr(4)); !rest.empty()) {
				text = rest;
			}
		}
		return Names::Normalize(text);
	}

	std::vector<std::string> IdWords(std::string_view a_editorId)
	{
		std::vector<std::string> words;
		std::string              current;
		const auto               flush = [&] {
            if (!current.empty()) {
                words.push_back(std::move(current));
                current.clear();
            }
		};
		for (std::size_t i = 0; i < a_editorId.size(); ++i) {
			const char c = a_editorId[i];
			if (!IsAlnum(c)) {
				flush();
				continue;
			}
			if (!current.empty()) {
				const char prev = a_editorId[i - 1];
				const bool next = i + 1 < a_editorId.size();
				if (IsDigit(c) != IsDigit(prev) || (IsUpper(c) && IsLower(prev)) || (IsUpper(c) && IsUpper(prev) && next && IsLower(a_editorId[i + 1]))) {
					flush();
				}
			}
			current.push_back(IsUpper(c) ? static_cast<char>(c - 'A' + 'a') : c);
		}
		flush();
		return words;
	}

	bool IsTestCell(std::string_view a_display, std::string_view a_editorId)
	{
		const auto name = Names::Normalize(a_display);
		if (name.empty()) {
			return true;
		}
		for (const auto* part : { "testcell", "holdingcell", "creationclubcell", "voicecell", "mainmenucell", "unownedcell", "markerstorageunit", "warehousebookshelves", "warehouseambushes" }) {
			if (name.find(part) != std::string::npos) {
				return true;
			}
		}
		// The editor ID: a word "test" (TestTony, XTestGrantInt, DLC1DBTest), Warehouse... (not WindhelmWarehouse), ...OLD.
		const auto words = IdWords(a_editorId);
		if (words.empty()) {
			return false;
		}
		if (std::ranges::any_of(words, [](const std::string& a_word) { return a_word == "test" || a_word == "testing"; })) {
			return true;
		}
		const std::size_t first = words.size() > 2 && words[0] == "dlc" && IsDigit(words[1].front()) ? 2 : 0;
		return words[first] == "warehouse" || words.back() == "old" || Names::Normalize(a_editorId).starts_with("e3demo");
	}

	bool HasWildcard(std::string_view a_text)
	{
		return a_text.find_first_of("*?") != std::string_view::npos;
	}

	Pattern MakePattern(std::string_view a_text)
	{
		Pattern pattern;
		for (const char c : Names::Normalize(a_text)) {
			if (c == '*' && !pattern.text.empty() && pattern.text.back() == '*') {
				continue;
			}
			if (pattern.text.size() >= kMaxPattern) {
				break;
			}
			pattern.text.push_back(c);
			if (c != '*' && c != '?') {
				pattern.core.push_back(c);
				++pattern.literal;
			}
		}
		return pattern;
	}

	std::size_t LiteralCount(std::string_view a_text)
	{
		return MakePattern(a_text).literal;
	}

	bool WildMatch(std::string_view a_pattern, std::string_view a_text)
	{
		constexpr auto npos = std::string_view::npos;
		std::size_t    p = 0;
		std::size_t    t = 0;
		std::size_t    star = npos;
		std::size_t    mark = 0;
		const auto     step = [&](std::size_t a_at) { return std::min(CodePointLength(static_cast<unsigned char>(a_text[a_at])), a_text.size() - a_at); };
		while (t < a_text.size()) {
			if (p < a_pattern.size() && a_pattern[p] == '*') {
				star = p++;
				mark = t;
			} else if (p < a_pattern.size() && a_pattern[p] == '?') {
				++p;
				t += step(t);
			} else if (p < a_pattern.size() && a_pattern[p] == a_text[t]) {
				++p;
				++t;
			} else if (star != npos) {
				p = star + 1;
				mark += step(mark);
				t = mark;
			} else {
				return false;
			}
		}
		while (p < a_pattern.size() && a_pattern[p] == '*') {
			++p;
		}
		return p == a_pattern.size();
	}

	int EditDistance(std::string_view a_lhs, std::string_view a_rhs, int a_max)
	{
		const auto n = a_lhs.size();
		const auto m = a_rhs.size();
		if (n > kMaxDistanceLength || m > kMaxDistanceLength || static_cast<int>(n > m ? n - m : m - n) > a_max) {
			return a_max + 1;
		}
		std::vector<int> prev2(m + 1, 0);
		std::vector<int> prev(m + 1, 0);
		std::vector<int> row(m + 1, 0);
		for (std::size_t j = 0; j <= m; ++j) {
			prev[j] = static_cast<int>(j);
		}
		for (std::size_t i = 1; i <= n; ++i) {
			row[0] = static_cast<int>(i);
			for (std::size_t j = 1; j <= m; ++j) {
				const int cost = a_lhs[i - 1] == a_rhs[j - 1] ? 0 : 1;
				row[j] = std::min({ prev[j] + 1, row[j - 1] + 1, prev[j - 1] + cost });
				if (i > 1 && j > 1 && a_lhs[i - 1] == a_rhs[j - 2] && a_lhs[i - 2] == a_rhs[j - 1]) {
					row[j] = std::min(row[j], prev2[j - 2] + 1);
				}
			}
			prev2 = prev;
			prev = row;
		}
		return std::min(prev[m], a_max + 1);
	}

	int Tolerance(std::size_t a_length)
	{
		return a_length < 4 ? 0 : a_length <= 5 ? 1 : 2;
	}

	Result ByPattern(std::span<const Item> a_items, const Pattern& a_pattern, unsigned a_kinds)
	{
		std::vector<Scored> scored;
		std::size_t         hidden = 0;
		for (std::size_t i = 0; i < a_items.size(); ++i) {
			const auto& item = a_items[i];
			if (!(a_kinds & Bit(item.kind))) {
				continue;
			}
			const bool match = (!item.nameKey.empty() && (WildMatch(a_pattern.text, item.nameKey) || WildMatch(a_pattern.text, item.nameKeyNoThe))) ||
			                   (!item.idKey.empty() && WildMatch(a_pattern.text, item.idKey));
			if (!match) {
				continue;
			}
			if (item.hidden) {
				++hidden;
				continue;
			}
			scored.push_back({ i, 0, CoreQuality(item, a_pattern.core) });
		}
		return Finish(scored, a_items, hidden);
	}

	Result ByWords(std::span<const Item> a_items, std::string_view a_text, unsigned a_kinds)
	{
		const auto          words = TypedWords(a_text);
		std::vector<Scored> scored;
		std::size_t         hidden = 0;
		if (words.empty()) {
			return {};
		}
		for (std::size_t i = 0; i < a_items.size(); ++i) {
			const auto& item = a_items[i];
			if (!(a_kinds & Bit(item.kind))) {
				continue;
			}
			const bool all = std::ranges::all_of(words, [&](const std::string& a_word) {
				return Contains(item.nameKey, a_word) || Contains(item.idKey, a_word) || (item.whereSearchable && Contains(item.whereKey, a_word));
			});
			if (!all) {
				continue;
			}
			if (item.hidden) {
				++hidden;
				continue;
			}
			const bool whole = std::ranges::all_of(words, [&](const std::string& a_word) { return IsWholeWord(item, a_word); });
			scored.push_back({ i, 0, whole ? 2 : 3 });
		}
		return Finish(scored, a_items, hidden);
	}

	Result ByCloseSpelling(std::span<const Item> a_items, std::string_view a_text, unsigned a_kinds)
	{
		const auto typed = Names::Normalize(a_text);
		const auto typedNoThe = KeyNoThe(a_text);
		const int  tolerance = Tolerance(typed.size());
		if (tolerance == 0) {
			return {};
		}
		const bool          oneWord = Npc::Words(a_text).size() == 1;
		std::vector<Scored> scored;
		for (std::size_t i = 0; i < a_items.size(); ++i) {
			const auto& item = a_items[i];
			if (!(a_kinds & Bit(item.kind)) || item.hidden) {
				continue;
			}
			int  best = tolerance + 2;  // more than any match
			bool exact = false;  // the whole name is the text: nothing to correct
			const auto consider = [&](const std::string& a_name, int a_penalty) {
				if (a_name.empty()) {
					return;
				}
				const int distance = std::min(EditDistance(typed, a_name, tolerance), EditDistance(typedNoThe, a_name, tolerance));
				if (distance == 0 && a_penalty == 0) {
					exact = true;
				} else if (distance >= 1 && distance <= tolerance) {
					best = std::min(best, distance + a_penalty);
				}
			};
			consider(item.nameKey, 0);
			consider(item.nameKeyNoThe, 0);
			consider(item.idKey, 0);
			if (oneWord) {
				// One misspelt word of a longer name ranks after a misspelt whole name.
				for (const auto& word : Npc::Words(item.display)) {
					consider(word, 1);
				}
				for (const auto& word : IdWords(item.editorId)) {
					consider(word, 1);
				}
			}
			if (!exact && best <= tolerance + 1) {
				scored.push_back({ i, best, 3 });
			}
		}
		return Finish(scored, a_items, 0);
	}

	std::vector<std::size_t> ByExactName(std::span<const Item> a_items, std::string_view a_text, Kind a_kind)
	{
		const auto typed = Names::Normalize(a_text);
		const auto typedNoThe = KeyNoThe(a_text);
		std::vector<std::size_t> hits;
		if (typed.empty()) {
			return hits;
		}
		for (std::size_t i = 0; i < a_items.size(); ++i) {
			const auto& item = a_items[i];
			if (item.kind != a_kind || item.hidden || item.display.empty()) {
				continue;
			}
			if (item.nameKey == typed || item.nameKeyNoThe == typedNoThe) {
				hits.push_back(i);
			}
		}
		std::ranges::sort(hits, [&](std::size_t a_lhs, std::size_t a_rhs) {
			return std::tie(a_items[a_lhs].sortKey, a_items[a_lhs].id, a_lhs) < std::tie(a_items[a_rhs].sortKey, a_items[a_rhs].id, a_rhs);
		});
		return hits;
	}

	void Merge(std::vector<Item>& a_items)
	{
		std::unordered_set<std::string> seen;
		std::erase_if(a_items, [&](const Item& a_item) { return !a_item.mergeKey.empty() && !seen.insert(a_item.mergeKey).second; });
	}

	bool LooksLikeRegex(std::string_view a_text)
	{
		if (a_text.find_first_of("^$\\()[]{}|+") != std::string_view::npos) {
			return true;
		}
		for (std::size_t i = 0; i + 1 < a_text.size(); ++i) {
			if (a_text[i] == '.' && (a_text[i + 1] == '*' || a_text[i + 1] == '+' || a_text[i + 1] == '?')) {
				return true;
			}
		}
		return false;
	}

	std::string StarSuggestion(std::string_view a_text)
	{
		std::string out;
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const char c = a_text[i];
			if (c == '.' && i + 1 < a_text.size() && (a_text[i + 1] == '*' || a_text[i + 1] == '+' || a_text[i + 1] == '?')) {
				continue;
			}
			if (std::string_view{ "^$\\()[]{}|" }.find(c) != std::string_view::npos) {
				continue;
			}
			if (c == '+') {
				out.push_back('*');
				continue;
			}
			if (c == '*' && !out.empty() && out.back() == '*') {
				continue;
			}
			out.push_back(c);
		}
		out = std::string{ Parse::Trim(out) };
		if (out.empty() || out == "*") {
			return {};
		}
		if (!HasWildcard(out)) {
			out = "*" + out + "*";
		}
		return out;
	}

	void List::Set(std::string_view a_text, std::string a_title, std::vector<Item> a_items, std::size_t a_hidden)
	{
		_key = Names::Normalize(a_text);
		_title = std::move(a_title);
		_items = std::move(a_items);
		_hidden = a_hidden;
		_pager.Reset(_items.size());
	}

	void List::Clear()
	{
		_key.clear();
		_title.clear();
		_items.clear();
		_hidden = 0;
		_pager.Reset(0);
	}

	const Item* List::At(std::size_t a_number) const
	{
		return a_number >= 1 && a_number <= _items.size() ? &_items[a_number - 1] : nullptr;
	}

	std::vector<std::string> List::Lines() const
	{
		std::vector<std::string> lines;
		lines.push_back(ListHeader(_title, _pager.Page(), _pager.Pages()));
		for (auto i = _pager.First(); i < _pager.End(); ++i) {
			lines.push_back(ListLine(i + 1, _items[i]));
		}
		if (_hidden > 0) {
			lines.push_back(HiddenLine(_hidden));
		}
		return lines;
	}

	std::string KindLabel(const Item& a_item)
	{
		std::string_view label;
		switch (a_item.kind) {
		case Kind::kPlace:
			label = "place";
			break;
		case Kind::kJump:
			label = "your jump";
			break;
		case Kind::kMarker:
			label = "map marker";
			break;
		case Kind::kInterior:
			label = "interior";
			break;
		case Kind::kPerson:
			label = "person";
			break;
		case Kind::kWorld:
			label = "worldspace";
			break;
		}
		std::string text{ label };
		if (!a_item.where.empty()) {
			text += ", " + a_item.where;
		}
		if (a_item.kind == Kind::kPlace && a_item.mine) {
			text += ", yours";
		}
		return text;
	}

	std::string ListLine(std::size_t a_number, const Item& a_item)
	{
		auto line = std::format("  {}. {}  ({})", a_number, a_item.Shown(), KindLabel(a_item));
		if (a_item.dead) {
			line += "  (dead)";
		}
		if (a_item.disabled) {
			line += "  (disabled)";
		}
		return line;
	}

	std::string ListHeader(std::string_view a_title, std::size_t a_page, std::size_t a_pages)
	{
		if (a_pages <= 1) {
			return std::format("jumpto: {}; pick one with 'jumpto --N--'", a_title);
		}
		return std::format("jumpto: {}, page {} of {}; pick one with 'jumpto --N--', 'jumpto next' and 'jumpto prev' turn the pages", a_title, a_page + 1, a_pages);
	}

	std::string HiddenLine(std::size_t a_hidden)
	{
		return std::format("  {} test cell{} not shown", a_hidden, a_hidden == 1 ? "" : "s");
	}

	std::string TooShortMessage(std::string_view a_text)
	{
		return std::format("jumpto: '{}' is too short to search; give at least 2 letters of the name, like jumpto *netch*", a_text);
	}

	std::string NoMatchMessage(std::string_view a_text, std::size_t a_hidden)
	{
		auto text = std::format("jumpto: nothing matches '{}' (not X,Y, a place, a map marker, a cell, a person or a worldspace). To search for part of a name put stars around it: jumpto *{}*",
			a_text, Parse::Trim(a_text));
		if (a_hidden > 0) {
			text += std::format(" ({} test cell{} not shown; they work by editor ID)", a_hidden, a_hidden == 1 ? "" : "s");
		}
		return text;
	}

	std::string PatternNoMatchMessage(std::string_view a_text, std::size_t a_hidden)
	{
		auto text = std::format("jumpto: nothing matches '{}'", a_text);
		if (a_hidden > 0) {
			text += std::format(" ({} test cell{} not shown; they work by editor ID)", a_hidden, a_hidden == 1 ? "" : "s");
		}
		return text;
	}

	std::string RegexHint(std::string_view a_text)
	{
		const auto suggestion = StarSuggestion(a_text);
		return std::format("jumpto: jumpto doesn't read regular expressions: * stands for any text and ? for exactly one character{}",
			suggestion.empty() ? std::string{} : std::format(", so try jumpto {}", suggestion));
	}

	std::string DidYouMeanTitle(std::string_view a_text)
	{
		return std::format("nothing is called '{}'. Did you mean one of these", a_text);
	}

	std::string NumberRangeMessage(std::size_t a_number, std::size_t a_count)
	{
		return std::format("jumpto: there is no number {}; the list has {}", a_number, a_count);
	}

	std::string NoListMessage()
	{
		return "jumpto: there is no list to pick from; search first, like jumpto *netch*";
	}
}
