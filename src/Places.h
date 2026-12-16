#pragma once

// Saved jumps (jumpto save / back / listjumps / showjump), kept in a JSON file. Forms are stored by
// plugin name + local ID (and editor ID), so a saved jump survives load order changes. Nothing here
// touches the game, so the unit tests can run it.
#include <nlohmann/json.hpp>

namespace Places
{
	// A form, independent of load order.
	struct FormRef
	{
		std::string   plugin;  // the plugin that defines it ("" for a form created at runtime)
		std::uint32_t localId{ 0 };
		std::string   editorId;
	};

	struct Place
	{
		float        x{ 0 };
		float        y{ 0 };
		float        z{ 0 };
		float        angleZ{ 0 };  // heading, radians
		bool         interior{ false };
		FormRef      cell;
		FormRef      world;  // exteriors only
		std::int32_t cellX{ 0 };  // exteriors only
		std::int32_t cellY{ 0 };
		std::string  saved;  // when, local time "2026-11-13 18:30"
	};

	class Store
	{
	public:
		// Reads a_file (a missing file is an empty store). False with a_error if the file isn't
		// usable JSON of the expected shape; the store is then empty and Write never overwrites the
		// file (jumps saved meanwhile last for this session only). One malformed entry doesn't make
		// the file unreadable: the good entries load, the bad one is skipped (see Problems) and its
		// raw JSON is kept and written back by Write unchanged.
		bool Load(const std::filesystem::path& a_file, std::string& a_error);
		bool Write(std::string& a_error) const;

		// Names are compared ignoring case; the name keeps the case it was saved with.
		// Set returns true when it replaced an existing jump.
		bool                      Set(std::string_view a_name, const Place& a_place);
		std::optional<Place>      Get(std::string_view a_name) const;
		std::optional<std::string> NameOf(std::string_view a_name) const;  // the stored spelling
		// Removes a saved jump, or a skipped malformed entry of that name. False if there is none.
		bool                      Remove(std::string_view a_name);

		// One line per skipped entry: "'name': why". Filled by Load.
		std::vector<std::string>        Problems() const;
		std::size_t                     SkippedCount() const { return _skipped.size(); }
		bool                            Readable() const { return _readable; }

		// Saved names containing a_search (ignoring case; "" = all), sorted ignoring case.
		std::vector<std::string> Find(std::string_view a_search) const;

	private:
		bool                                          DropSkipped(const std::string& a_lowerName);
		std::filesystem::path                         _file;
		bool                                          _readable{ true };
		std::vector<std::pair<std::string, Place>>    _places;
		struct Skipped
		{
			std::string    name;
			nlohmann::json raw;  // as read
			std::string    why;
		};
		std::vector<Skipped>                          _skipped;  // malformed entries, kept as read
	};

	// A jump name: the rest of the line, trimmed; 1 to 64 printable characters, no ':'.
	std::optional<std::string> ValidName(std::string_view a_text, std::string& a_error);
}
