#pragma once

#include "Npc.h"

// Searching by part of a name (jumpto *retching*, jumpto ivarstead inn): wildcards, typed words, close
// spellings, ranking, merging and the one shared list with its paging. Nothing here touches the game, so
// the unit tests can run it. Jump.cpp reads the live game data into Items.
namespace Search
{
	enum class Kind
	{
		kPlace,     // a built-in place (and the user's own spot for it)
		kJump,      // another saved jump
		kMarker,    // a map marker
		kInterior,  // an interior cell
		kPerson,    // a unique NPC
		kWorld,     // a worldspace
	};
	constexpr unsigned Bit(Kind a_kind)
	{
		return 1u << static_cast<unsigned>(a_kind);
	}
	constexpr unsigned kAllKinds = 0x3F;

	// One thing jumpto can go to, as the search sees it.
	struct Item
	{
		Kind          kind{ Kind::kPlace };
		std::string   display;   // the name the game shows ("The Retching Netch"); may be empty
		std::string   editorId;  // "DLC2RRTheRetchingNetch"; may be empty
		std::string   where;     // the second part of the bracket: "Raven Rock", "Skyrim", "Temple of Mara"
		bool          whereSearchable{ false };  // typed words may also match `where` (the location name)
		std::string   mergeKey;  // items with the same non-empty key are one (the first stays)
		bool          hidden{ false };    // a test cell: counted, never listed
		bool          disabled{ false };
		bool          dead{ false };
		bool          mine{ false };      // a place the user has their own spot for
		float         distance{ -1 };     // people: to the player when known
		std::uint32_t id{ 0 };            // the caller's: a form ID
		std::size_t   index{ 0 };         // the caller's: an index

		// Filled by Prepare.
		std::string nameKey;       // Names::Normalize of the display name
		std::string nameKeyNoThe;  // the same without a leading word "the"
		std::string idKey;         // Names::Normalize of the editor ID
		std::string whereKey;
		std::string sortKey;

		const std::string& Shown() const { return display.empty() ? editorId : display; }
	};
	void Prepare(Item& a_item);
	// An Item with Prepare done.
	Item Make(Kind a_kind, std::string a_display, std::string a_editorId = {}, std::string a_where = {}, bool a_whereSearchable = false);

	// ---------- text ----------

	// Names::Normalize with a leading word "the" dropped: "The Bee & Barb" and "bee and barb" are "beeandbarb".
	std::string KeyNoThe(std::string_view a_text);
	// An editor ID in words, lower case: IvarsteadVilemyrInn -> ivarstead vilemyr inn, DLC2RRTheRetchingNetch ->
	// dlc 2 rr the retching netch.
	std::vector<std::string> IdWords(std::string_view a_editorId);

	// An interior nobody is meant to visit: a test, holding or storage cell, or a Creation Club placeholder. Judged by its
	// names only: many real interiors (Apocrypha, the Soul Cairn's, Azura's Star) have no load door, and a cell's doors
	// may not be in memory before it is loaded. A cell without a display name counts too.
	bool IsTestCell(std::string_view a_display, std::string_view a_editorId);

	// ---------- wildcards ----------

	// '*' (any text, also none) or '?' (one character) in the text.
	bool HasWildcard(std::string_view a_text);
	struct Pattern
	{
		std::string text;         // normalized, wildcards kept, runs of '*' made one
		std::string core;         // without the wildcards
		std::size_t literal{ 0 }; // the characters that aren't wildcards
	};
	Pattern MakePattern(std::string_view a_text);
	// The characters that aren't wildcards, after normalizing ("*a*" has 1).
	std::size_t LiteralCount(std::string_view a_text);
	// The whole text must match the pattern. Both are normalized. Never worse than pattern x text steps.
	bool WildMatch(std::string_view a_pattern, std::string_view a_text);

	// ---------- close spellings ----------

	// Damerau-Levenshtein (a swap of neighbours is one edit), or a_max + 1 when it is more than a_max.
	int EditDistance(std::string_view a_lhs, std::string_view a_rhs, int a_max);
	// How many edits a typed text of this many (normalized) characters may be off: 0 below 4, 1 for 4-5, 2 above.
	int Tolerance(std::size_t a_length);

	// ---------- searching ----------

	struct Result
	{
		std::vector<std::size_t> hits;  // into the items, best first
		std::size_t              hidden{ 0 };  // test cells that matched and are not in hits
	};
	// Items matched by a pattern in the display name or editor ID.
	Result ByPattern(std::span<const Item> a_items, const Pattern& a_pattern, unsigned a_kinds = kAllKinds);
	// Every typed word appears in the display name, the editor ID or (where searchable) the location, any order.
	Result ByWords(std::span<const Item> a_items, std::string_view a_text, unsigned a_kinds = kAllKinds);
	// Names a few edits from the text, nearest first. Never contains hidden items.
	Result ByCloseSpelling(std::span<const Item> a_items, std::string_view a_text, unsigned a_kinds = kAllKinds);
	// The visible items of a kind whose display name is the text (a leading "the" is optional on both sides).
	std::vector<std::size_t> ByExactName(std::span<const Item> a_items, std::string_view a_text, Kind a_kind);

	// Removes the items whose merge key was already seen.
	void Merge(std::vector<Item>& a_items);

	// ---------- regular expressions typed by mistake ----------

	bool        LooksLikeRegex(std::string_view a_text);
	std::string StarSuggestion(std::string_view a_text);  // ".*beebarb.*" -> "*beebarb*"

	// ---------- the list ----------

	constexpr std::size_t kPageSize = Npc::kPageSize;

	class List
	{
	public:
		// a_title: what the header says about the list: "3 matches for '*netch*'", "45 unique people", ...
		void Set(std::string_view a_text, std::string a_title, std::vector<Item> a_items, std::size_t a_hidden);
		void Clear();
		bool Open() const { return !_items.empty(); }
		const std::string& Key() const { return _key; }
		const std::vector<Item>& Items() const { return _items; }
		// The 1-based number as printed, or null.
		const Item* At(std::size_t a_number) const;
		void        Next() { _pager.Next(); }
		void        Prev() { _pager.Prev(); }
		std::size_t Page() const { return _pager.Page(); }
		std::size_t Pages() const { return _pager.Pages(); }
		// The header, the page's lines, and the last line about hidden test cells.
		std::vector<std::string> Lines() const;

	private:
		std::string       _key;
		std::string       _title;
		std::vector<Item> _items;
		std::size_t       _hidden{ 0 };
		Npc::Pager        _pager;
	};

	// ---------- texts ----------

	std::string KindLabel(const Item& a_item);  // "interior, Raven Rock"
	// "  3. The Retching Netch  (interior, Raven Rock)"
	std::string ListLine(std::size_t a_number, const Item& a_item);
	std::string ListHeader(std::string_view a_title, std::size_t a_page, std::size_t a_pages);
	std::string HiddenLine(std::size_t a_hidden);
	std::string TooShortMessage(std::string_view a_text);
	// Nothing at all for a name typed without stars (it points at the stars).
	std::string NoMatchMessage(std::string_view a_text, std::size_t a_hidden);
	// Nothing for a pattern.
	std::string PatternNoMatchMessage(std::string_view a_text, std::size_t a_hidden);
	std::string RegexHint(std::string_view a_text);
	// The title of a list of close spellings.
	std::string DidYouMeanTitle(std::string_view a_text);
	std::string NumberRangeMessage(std::size_t a_number, std::size_t a_count);
	std::string NoListMessage();
}
