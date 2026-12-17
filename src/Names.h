#pragma once

#include "Entry.h"

// Places by their real names (jumpto whiterun, jumpto raven rock): name matching, the built-in place
// table, the order in which jumpto reads its argument, and the logic of overriding and resetting a
// place. Nothing here touches the game, so the unit tests can run it. Jump.cpp reads the live game data.
namespace Names
{
	// A name compared ignoring case, spaces, hyphens, underscores and apostrophes (also the curly ones):
	// "Shor's Stone", "shors stone" and "SHORS-STONE" are the same. '&' is read as "and" ("Bee & Barb").
	std::string Normalize(std::string_view a_text);

	enum class Group
	{
		kCity,  // the five walled cities: just inside the gate (live gate data, open-cities fallback)
		kTown,  // towns, villages and other places: the map marker's fast travel target
	};

	struct DefaultPlace
	{
		std::string_view name;
		Group            group;
		std::string_view plugin;      // the plugin of the fast travel target and of the worldspace
		std::uint32_t    target;      // its form ID inside the plugin (0 for a city)
		std::uint32_t    world;       // the worldspace's form ID inside the plugin
		Entry::Vec3      position;    // vanilla numbers, used if the reference is missing
		float            heading;     // radians
	};

	// All built-in places, cities first, in the order `jumpto places` lists them.
	std::span<const DefaultPlace> Defaults();
	// The place whose name matches (see Normalize), or null.
	const DefaultPlace* FindDefault(std::string_view a_text);
	// The city of a city place (Entry::City), or null.
	const Entry::City* CityOf(const DefaultPlace& a_place);

	// ---------- overriding ----------

	// A saved jump is an override of a place when its name matches the place's name. Returns the saved
	// name (as stored) that matches a_text, or nullopt. The first match in a_savedNames wins.
	std::optional<std::string> FindOverride(std::span<const std::string> a_savedNames, std::string_view a_text);

	// The saved names that are overrides of a place: those whose normalized name satisfies a_isPlace.
	std::vector<std::string> Overrides(std::span<const std::string> a_savedNames, const std::function<bool(const std::string&)>& a_isPlace);

	// ---------- the order jumpto reads its argument in ----------

	enum class Target
	{
		kCoordinates,  // X,Y
		kOverride,     // the user's own saved jump under a default place's name
		kSaved,        // any other saved jump, by its exact name
		kDefault,      // a built-in place
		kCell,         // a cell by form ID or editor ID
		kMarker,       // a map marker by its displayed name
		kInterior,     // an interior cell by its displayed name
		kPerson,       // a person by name
		kWorld,        // a worldspace alone
		kNothing,
	};

	// The conditions are evaluated in this order and only as far as needed:
	// X,Y; override of a default place; default place; cell; map marker; worldspace.
	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_world);

	// The same with a person by name between the map markers and the worldspace.
	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_person,
		const std::function<bool()>& a_world);

	// 0.5: the same with a saved jump (by its exact name) after the own spots for places, and an interior by its
	// displayed name after the map markers: X,Y; own spot for a place; saved jump; built-in place; cell by ID;
	// map marker; interior by name; person; worldspace.
	Target Decide(bool a_coordinates, const std::function<bool()>& a_override, const std::function<bool()>& a_saved, const std::function<bool()>& a_defaultPlace,
		const std::function<bool()>& a_cell, const std::function<bool()>& a_marker, const std::function<bool()>& a_interior, const std::function<bool()>& a_person,
		const std::function<bool()>& a_world);

	// ---------- jumpto reset all ----------

	// "reset all" deletes the user's saved spots, so its first run only lists them and the very next
	// jumpto command, if it is "reset all" again, does it. Any other command (or no command) cancels.
	class ResetConfirm
	{
	public:
		enum class Action
		{
			kNone,  // not "reset all"
			kList,  // first run: list what would be removed and ask
			kDo,    // second run, straight after: do it
		};
		// Call once for every jumpto command, before running it.
		Action OnCommand(bool a_isResetAll);
		// A first run that found nothing to list needs no confirmation.
		void Cancel() { _armed = false; }
		bool Armed() const { return _armed; }

	private:
		bool _armed{ false };
	};

	// ---------- texts ----------

	std::string SavedOverrideMessage(std::string_view a_name, bool a_replaced);
	std::string UsingOwnMessage(std::string_view a_name);
	std::string BackToDefaultMessage(std::string_view a_name);
	std::string AlreadyDefaultMessage(std::string_view a_name);
	std::string NotAPlaceMessage(std::string_view a_name);
	std::string DefaultAgainMessage(std::string_view a_name);
	std::string PluginNotLoadedMessage(std::string_view a_place, std::string_view a_plugin);
}
