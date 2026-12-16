#pragma once

// Console command: jumpto <where>[:<worldspace>]
//
//   jumpto 5,-3                 exterior cell X,Y of your worldspace (Tamriel from an interior)
//   jumpto 12,5:DLC2SolstheimWorld   ... of another worldspace (editor ID or form ID)
//   jumpto 000133C6             a cell by form ID (interior or exterior)
//   jumpto WhiterunBanneredMare a cell by editor ID
//
// Works from anywhere, interiors included. In an exterior the player lands a few units above the
// highest ground of the open spot nearest the cell's center; an interior uses the game's own
// center-on-cell spot (as coc does). God mode is on from the jump until the player touches the
// ground, then back to what it was.
//
//   jumpto DLC2SolstheimWorld   a worldspace alone: Raven Rock, Whiterun's gate, inside a city's gate, an entrance
namespace Jump
{
	// a_args: everything after "jumpto".
	void Command(std::string_view a_args);

	// At plugin load: the per-frame hook a jump runs on.
	void Install();

	// A save is about to load or a new game starts: ends a jump under way and puts god mode back to
	// what it was, so it can never leak into another save.
	void OnGameChange();

	// At kDataLoaded: starts reading the placed actors of the load order in the background (for jumpto npc).
	void OnDataLoaded();
}
