#pragma once

// People by name (jumpto npc <name>, jumpto npcs): matching, ranking, the selector, paging and the
// texts. Nothing here touches the game, so the unit tests can run it.
namespace Npc
{
	// ---------- matching ----------

	// The words of a name, lower case: split at anything that is not a letter or digit (spaces, hyphens,
	// commas), apostrophes dropped ("Shor's" is "shors"). Bytes of UTF-8 letters stay in their word.
	std::vector<std::string> Words(std::string_view a_text);

	enum class Level
	{
		kNone,
		kExact,   // the whole name (ignoring case, spaces, hyphens, apostrophes)
		kWords,   // every typed word is a whole word of the name ("lydia", "ulfric", "teldryn sero")
		kPrefix,  // every typed word begins a word of the name ("teld", "ulf stormc")
	};
	Level MatchLevel(std::string_view a_name, std::string_view a_query);

	struct Matches
	{
		Level                    level{ Level::kNone };
		std::vector<std::size_t> indices;  // into the names, at the best level any name reached
	};
	// The first level (exact, words, prefix) at which any name matches decides; only the names that match
	// at that level are returned.
	Matches Match(std::span<const std::string> a_names, std::string_view a_query);

	// ---------- candidates and ranking ----------

	struct Candidate
	{
		std::uint32_t id{ 0 };    // the reference's form ID
		std::uint32_t base{ 0 };  // the NPC's form ID
		std::string   name;
		std::string   place;      // the cell or location, as text
		bool          enabled{ true };
		bool          alive{ true };
		bool          unique{ false };  // a unique NPC (not "Bandit")
		float         distance{ -1 };   // to the player when in the same worldspace or cell, else -1
	};

	// An enabled, living, unique actor.
	bool Preferred(const Candidate& a_candidate);
	// The order of the list: those with a known distance first, nearest first; then the rest, the
	// preferred ones first, then by name and form ID.
	void SortForList(std::vector<Candidate>& a_candidates);
	// The one to go to without asking: the only candidate, or the only preferred one. Needs the list sorted
	// or not; returns an index into a_candidates.
	std::optional<std::size_t> AutoPick(std::span<const Candidate> a_candidates);

	// ---------- what the user typed ----------

	struct Query
	{
		std::string                text;        // the name, selectors removed
		std::optional<std::size_t> number;      // --N--
		bool                       nearest{ false };
		bool                       force{ false };
		std::optional<std::uint32_t> formId;    // exactly 8 hex digits (a reference or a base)
	};
	// "lydia", "cicero --2--", "bandit nearest", "teldryn sero force", "0x00013BBF". The selectors are the
	// last words: --N--, nearest, force (any order).
	Query ParseQuery(std::string_view a_text);

	// ---------- paging (jumpto npcs) ----------

	constexpr std::size_t kPageSize = 20;
	constexpr std::size_t kListMax = 20;

	enum class Nav
	{
		kNone,
		kNext,
		kPrev,
	};
	struct ListArgs
	{
		std::string text;
		Nav         nav{ Nav::kNone };
	};
	// "", "house", "next", "prev" / "previous".
	ListArgs ParseListArgs(std::string_view a_text);

	class Pager
	{
	public:
		void        Reset(std::size_t a_total);
		void        Next();
		void        Prev();
		std::size_t Page() const { return _page; }  // from 0
		std::size_t Pages() const;
		std::size_t Total() const { return _total; }
		std::size_t First() const { return _page * kPageSize; }                      // index of the first item
		std::size_t End() const { return std::min(_total, First() + kPageSize); }  // one past the last
		bool        HasNext() const { return _page + 1 < Pages(); }
		bool        HasPrev() const { return _page > 0; }

	private:
		std::size_t _total{ 0 };
		std::size_t _page{ 0 };
	};

	// ---------- texts ----------

	// "  3. Cicero  Dawnstar (Tamriel 8,-14)  120 units  (dead) (disabled)"
	std::string ListLine(std::size_t a_number, const Candidate& a_candidate);
	std::string ChooseHeader(std::size_t a_count, std::string_view a_text);
	std::string MoreLine(std::size_t a_more);
	std::string PageHeader(const Pager& a_pager, std::string_view a_what);
	std::string NotInWorldMessage(std::string_view a_name, std::string_view a_why);
	std::string NotHereMessage(std::string_view a_name);
	std::string NoOneMessage(std::string_view a_text);
	std::string NumberRangeMessage(std::size_t a_number, std::size_t a_count);
}
