#pragma once

// Saved jumps (jumpto save / back / listjumps / showjump), kept in a JSON file. Forms are stored by
// plugin name + local ID (and editor ID), so a saved jump survives load order changes. Nothing here
// touches the game, so the unit tests can run it.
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
		// Reads a_file (a missing file is an empty store). False with a_error if it can't be read;
		// the store is then empty, and the file isn't overwritten by Write until Load succeeds.
		bool Load(const std::filesystem::path& a_file, std::string& a_error);
		bool Write(std::string& a_error) const;

		// Names are compared ignoring case; the name keeps the case it was saved with.
		// Set returns true when it replaced an existing jump.
		bool                      Set(std::string_view a_name, const Place& a_place);
		std::optional<Place>      Get(std::string_view a_name) const;
		std::optional<std::string> NameOf(std::string_view a_name) const;  // the stored spelling
		bool                      Remove(std::string_view a_name);

		// Saved names containing a_search (ignoring case; "" = all), sorted ignoring case.
		std::vector<std::string> Find(std::string_view a_search) const;

	private:
		std::filesystem::path                         _file;
		bool                                          _readable{ true };
		std::vector<std::pair<std::string, Place>>    _places;
	};

	// A jump name: the rest of the line, trimmed; 1 to 64 printable characters, no ':'.
	std::optional<std::string> ValidName(std::string_view a_text, std::string& a_error);
}
