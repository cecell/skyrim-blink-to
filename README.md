# SKQE Better COC

An SKSE plugin for Skyrim SE/AE that adds the console command `jumpto`: go to any cell by its grid
coordinates, form ID or editor ID, from anywhere, and land on open ground instead of inside a rock.

> **Alpha.** This is a work in progress, shared for anyone who wants to look at it. There is no release yet.
> The repository is called skyrim-blink-to; the mod, its DLL (`SKQEBetterCOC.dll`) and its log still use the
> older name.

```
jumpto 5,-3                          exterior cell 5,-3 of the worldspace you're in (Tamriel from an interior)
jumpto 5,-3:0x3C                     cell 5,-3 of Tamriel, naming it by form ID
jumpto 12,5:DLC2SolstheimWorld       a cell of another worldspace, by editor ID
jumpto whiterun                       a place by its name (also winterhold, raven rock, ... or any map marker's name)
jumpto places [text]                 the built-in places, and map markers matching text
jumpto lydia                         a person by name (also: jumpto npc teldryn sero, jumpto npc cicero --2--, jumpto npcs guard)
jumpto the retching netch            an interior by its displayed name (also: jumpto bee and barb)
jumpto *retching*                    SEARCH (0.5): * is any text, ? one character; one match goes, several give a numbered list
jumpto --3--                         number 3 of the last list (jumpto next | prev for its pages)
jumpto reset <place> | reset all     your own spot for a place gone, the default is back
jumpto DLC2SolstheimWorld            a worldspace alone: Raven Rock (Tamriel: Whiterun's gate, a city: inside its gate)
jumpto WhiterunBanneredMare          a cell by editor ID (here an interior)
jumpto 0x000133C6                    a cell by form ID (here Riverwood's Sleeping Giant Inn)
jumpto whereami                      where you are, and the jumpto line that brings you back
jumpto save <name>                   remember where you are, under a name
jumpto back <name>                   go back to that exact spot, facing the same way
jumpto listjumps [text]              your saved jumps (those with text in their name)
jumpto showjump <name>               where a saved jump is
jumpto deletejump <name>             forget a saved jump (also removejump)
jumpto help                          the syntax in the console
```

`jumpto whereami` prints your position, then for an exterior the cell's grid coordinates, the cell's form ID
and editor ID, and the worldspace's form ID and editor ID; for an interior the cell's form ID and editor ID:

```
whereami: 22592, -10176, -3601
  cell 5,-3
  cell 0000XXXX <cell editor ID, if it has one>
  world 0000003C Tamriel
  jumpto 5,-3:0000003C
```

## Searching

*New in 0.5 and not tried in game yet.* You don't have to remember a whole name or where it is:

```
jumpto *retching*          The Retching Netch (an interior in Raven Rock)
jumpto dinya*              Dinya Balu
jumpto ivarstead inn       the Vilemyr Inn: names that have every word you typed, in any order
jumpto mnzulft             not found, so: "did you mean" Mzulft (close spellings, never an automatic jump)
```

- `*` is any text (also none), `?` is exactly one character, and the whole name must match: `dinya*` starts with,
  `*balu` ends with, `*retching*` contains. Case, spaces, hyphens and apostrophes are ignored, `&` is "and", and a
  leading "The" is optional. At least 2 letters besides the wildcards.
- **What is searched:** places and your own spots for them; your other saved jumps; map markers; interior cells (the
  displayed name **and** the editor ID, read live, so mods and translations work); unique NPCs; worldspaces.
  Exterior cells are not searched by name: the game only has them in memory while they are loaded.
- **One match: you go there. Several: a numbered list**, 20 per page, best match first, each line with its kind and,
  for an interior, where it is (`  1. The Retching Netch  (interior, Raven Rock)`). `jumpto --3--` picks number 3 of the
  last list, whatever kind it was (also `npc` and `npcs` lists), `jumpto <same text> --3--` works too, and `jumpto next` /
  `jumpto prev` turn the pages.
- **Exact names are tried first, as before** (X,Y; your own spot for a place; any saved jump by its exact name;
  a built-in place; a cell by ID or editor ID; a map marker; **an interior by its displayed name**; a person; a worldspace).
  If nothing matches, every typed word must appear in a name, an editor ID or a location (`ivarstead inn`), then close
  spellings are offered, then you get an error that mentions `jumpto *text*`. Regular expressions are not supported; typing
  one (`.*beebarb.*`) gets a hint about `*` and `?`.
- **Test cells** (judged by their names: "Quick Test Cell", "Creation Club Cell", holding cells, cells without a name) are
  left out of searches and lists, counted on a last line (`  3 test cells not shown`); they still work by editor ID.
- Patterns also work in `jumpto npc <pattern>` and `jumpto npcs <pattern>` (people only), `jumpto places <pattern>` and
  `jumpto listjumps <pattern>`.

## Syntax

```
jumpto X,Y[:worldspace]
jumpto <cell form ID or editor ID>[:worldspace]
```

- `X,Y` are the exterior cell's grid coordinates, as the console's `cow` and the map show them.
- Form IDs can be written `3C`, `0000003C`, `0x3c` or `0x0000003C`.
- The worldspace (form ID or editor ID) is optional. Without it, `X,Y` is in the worldspace you're in, or in
  Tamriel when you're in an interior. A cell given by form ID or editor ID is always taken in its own
  worldspace.
- It works from anywhere, interiors included.
- A worldspace without a cell (`jumpto DLC2SolstheimWorld`, `jumpto :Tamriel`, `jumpto WhiterunWorld`) takes
  you to its natural place:
  - Solstheim: Raven Rock (the position and heading of the Raven Rock fast travel marker, as the game has it).
  - Tamriel: in front of Whiterun's gate, facing it.
  - Whiterun, Solitude, Windhelm, Riften, Markarth (`WhiterunWorld` and so on): just inside the city's gate.
  - Any other worldspace, mods included: its entrance, found from a load door that leads into it. If none
    is found you get `jumpto: which cell of <world>? Add X,Y, like jumpto 5,-11:<world>`.
  A cell with the same editor ID as your text wins over a worldspace.
- Before an exterior jump the mod asks the game whether the worldspace has a cell at those coordinates. If it
  has none: `jumpto: <worldspace> has no cell <x>,<y>`, and nothing happens.

## Places by name

`jumpto whiterun`, `jumpto winterhold`, `jumpto shors stone`, `jumpto raven rock`: names are matched ignoring
case, spaces, hyphens and apostrophes.

- **Cities** (Whiterun, Solitude, Windhelm, Riften, Markarth): just inside the city's gate, exactly what the city
  worldspace alone does (live gate data, open-cities fallback).
- **Towns and villages:** Winterhold, Dawnstar, Falkreath, Morthal, Riverwood, Rorikstead, Ivarstead, Dragon
  Bridge, Karthwasten, Shor's Stone, Kynesgrove, Helgen, College of Winterhold, and on Solstheim Raven Rock,
  Skaal Village and Tel Mithryn: the position and heading of the map marker's fast travel target, read from the
  game as it is now, with the vanilla numbers built in as a fallback. If a place's plugin isn't loaded the
  console says so.
- **Any map marker** by the name the map shows (`jumpto bleak falls barrow`), read live, so mods and translated
  games work. Its fast travel target is used, or the marker itself (with the open-spot check) if it has none.
  With several markers of one name: the one in your worldspace, else Tamriel, else the lowest form ID; the
  others are listed.
- **Order for `jumpto <text>`:** X,Y; your own spot for a place; one of your saved jumps by its exact name; a built-in
  place; a cell by form ID or editor ID; a map marker by name; an interior by its displayed name; a person; a worldspace
  alone; then the search (see Searching). A place therefore wins over a cell with the same editor ID
  (vanilla has three: `Riverwood`, `Whiterun`, `Kynesgrove`); the form ID still reaches the cell.
- **Your own spot:** `jumpto save whiterun` stores your own Whiterun as a normal saved jump; `jumpto whiterun` and
  `jumpto back whiterun` then use it (`jumpto: using your own 'whiterun'`). An older saved jump that already has
  a place's name counts as an override. The defaults are never written to your file.
- **Back to the default:** `jumpto reset whiterun`, or `jumpto deletejump whiterun`. `jumpto reset all` reverts
  every overridden place and no other saved jump; it lists them first and does it when you run it again as the
  very next jumpto command.
- `jumpto places [text]` lists the places (`(yours)` marks overrides) and, with text, matching map markers (at
  most 40). `jumpto listjumps` marks overrides too.

Places are new in 0.3. Cities, towns and map markers have been tried in game on 1.7.104.

## People by name

`jumpto lydia`, `jumpto teldryn sero`, `jumpto npc ulfric`: you arrive about 120 units in front of them, facing
them, on the floor with a clear line and room for your body (other directions, then 200 units, if blocked). The
person is never moved, enabled or changed.

- **Names** are the ones the game shows (so translations work), matched ignoring case, spaces, hyphens and
  apostrophes: the whole name first, else the typed words as whole words of the name, else as the beginnings of
  words. The first level with a match is used. An eight-digit form ID (the reference or the NPC) works too.
- **Where they are:** every actor in memory (current cell and position, which wins) merged with the placed
  actors (ACHR) of the load order that aren't in memory (a temporary actor's form doesn't exist until its cell
  loads, which covers Teldryn Sero, Argis the Bulwark and hundreds more). The plugins are read once, on a worker
  thread started when the game's data has loaded, with [skqe](https://github.com/cecell/skyrim-query-engine),
  linked into the DLL: the winning override of each placement only, a deleted one is gone. The base game takes
  under a second, a big load order a few seconds. Leveled placements only appear while loaded.
- **Several matches:** one enabled, living, unique actor (Cicero, Ulfric: the active one) is taken directly.
  Otherwise a numbered list of up to 20, nearest first, with place, distance, `(dead)` and `(disabled)`;
  `jumpto npc <name> --N--` picks one.
- **Arriving:** in the same loaded cell you are moved beside them without loading; elsewhere the cell loads, the
  actor is looked up by form ID and their real position is used; if they aren't there you stay at the placed spot
  (`isn't here now; this is where they're placed`). A dead person: you go to the body. A disabled one or one in a
  holding cell: no jump, unless you add `force`.
- **Unique NPCs only:** the NPC record must have the unique flag, so guards, bandits and the like are left out. A few
  named characters don't have it in the game's own data (Illia, for one), so they can't be found by name either.
- **`jumpto npcs [text]`** lists them (those matching the text, which may have `*` and `?`), 20 per page, `jumpto next` /
  `jumpto prev`; since 0.5 the lists are the shared list of Searching (`jumpto --3--` picks).
- **Order for `jumpto <text>`:** see Searching and Places by name above.

People are new in 0.4 and have been tried in game on 1.7.104. The reading of the plugins was checked against a
database of the five base plugins: all 12,850 placed actors, with positions, flags and cells, agree.

## Saved jumps

`jumpto save <name>` keeps your position, heading, cell and worldspace under a name (up to 64 characters,
any case, no `:`); saving the same name again replaces it. `jumpto back <name>` takes you to that exact spot,
not to an open spot near the cell's center. `jumpto showjump <name>` prints the same details as `whereami`,
and `jumpto listjumps` lists them all, or only those whose name contains the text you give.
`jumpto deletejump <name>` (or `removejump`) removes one and writes the file.

They're saved in `Documents\My Games\Skyrim Special Edition\SKQEBetterCOC\jumps.json`, shared by all your
characters. Cells and worldspaces are stored by plugin name and the form's ID within that plugin, so a saved
jump still works after you change your load order. If its plugin is gone, the jump says so instead of taking
you somewhere else.

One damaged entry doesn't spoil the file. The good entries load, a bad one is skipped with a message that
names it and says why, and its raw JSON is kept and written back unchanged the next time the file is saved,
so nothing is lost. Saving or deleting a jump with that name replaces or removes it. Only a file that isn't
JSON at all (or has no `jumps` object) is left alone completely: jumps you save then last until you quit the
game, and the message says so. Editing the file by hand is now only needed in that case.

## How you get there

- **Interior:** the game's own `coc` move.
- **Exterior, from an interior or another worldspace (or to a known spot such as `back`, Raven Rock or a gate):**
  the mod hands the game one complete destination (worldspace, position, heading) through the function the
  game's load doors and fast travel use. The game does one normal loading screen, including into a worldspace
  you haven't entered yet this session. No marker is visited first and `cow` isn't needed. This needs game
  1.6.1130 or later and is only used if the game's code is what the mod expects; otherwise (and on Special
  Edition) the older way is used: move to a marker in the target worldspace, wait, then `cow`.
- **Exterior, inside the worldspace you are in:** the game's `cow`.
- **Height:** the terrain's height isn't known before the load, so the move asks for the worldspace's default
  land height (at or below any ground). The game raises a player queued below loaded terrain to the terrain
  plus 32 units, so you end up on the ground or the sea floor; the mod then moves you to the open spot.
  A known spot (`back`, a marker) is asked for 8 units higher, and if you fall below it while it loads you are
  put back (at most 4 times).
- **If the cell doesn't load within 30 seconds** (60 on the older way) the mod says so and takes you back to
  where you started, with the same kind of move, once. If that fails too you stay where the game put you.
- **Open sea:** every grid square of Solstheim from -64 to 127 has a cell, sea included, so a jump like
  `5,-3:DLC2SolstheimWorld` loads and puts you on the water (the cell's water height, else the worldspace's
  default). If you were placed on water in a cell with no objects at all the console adds
  `jumpto: this looks like open sea`.

## Open cities mods

Open Cities Skyrim and SR Exterior Cities put a city into Tamriel and leave its city worldspace as an empty
leftover. The mod decides per city from the live state of the city's gate door in Tamriel, not from plugin
names: a gate works only if it exists, isn't deleted or disabled, has teleport data whose linked door stands in
the city worldspace, and is within 1000 units of the outside arrival marker. If no gate of the city works, the
city is open, and every way of naming its worldspace (alone, `X,Y:WhiterunWorld`, a cell in it, `back` to a
spot saved there) goes to the same position in Tamriel (`jumpto: <city> is an open city in this game; going
to its place in Tamriel`). The spot is checked after the cell has loaded: if it is buried or blocked, you are
put on the nearest open spot to that point. A jump saved in Tamriel with such a mod, used after removing the
mod, lands in the hollow distant city; that isn't fixed. **Neither mod has been tested in game.**

## Where you land

- **Exterior cells:** a few units above the highest point of the open spot nearest the cell's center. Spots
  are tried outward from the center; a spot counts as open when the surface there is flat enough to stand
  on, isn't a tree, and has room around it at body height. If the spot is under water, you land on the
  water. If the cell has no open spot, you land on the highest point nearest its center.
- **Interiors:** where the game's own `coc` would put you.
- **God mode** is on from the jump until you touch the ground, then goes back to what it was. If you already
  had `tgm` on, it stays on. After a failed jump it ends as soon as you are safely on the ground or swimming,
  and within 3 seconds in any case. Loading a save or starting a new game during a jump drops the jump and
  puts god mode back, so it never carries into another save.

The console shows where you landed and how far from the cell's center. The same lines go to
`Documents\My Games\Skyrim Special Edition\SKSE\SKQEBetterCOC.log`.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)

Version 0.4 has been tried in game on Skyrim 1.7.104: jumps to another worldspace not yet visited in the session
(Raven Rock), cities and towns by name, map markers, and people by name. **Search (0.5) has not been tried in game yet.** On 1.6.1170 the game code it uses was
checked (the same Address Library IDs and code), but only version 0.1 has been played there. Not tried in game
yet: the open cities handling (neither open cities mod has been tested), the way back after a failed jump, and the
open sea landing. The DLL also targets other SE and AE versions, untested; where the direct method isn't available
the older way is used. VR isn't supported.

## Limits

- An exterior cell's form only exists in memory while that cell is loaded, so a distant exterior cell can't
  be found by form ID. Use its `X,Y` (or its editor ID) instead.
- Searching for an open spot in a cell crowded with rocks or buildings can cause a short hitch.
- A worldspace's grid goes far beyond its land: Solstheim's covers 192 by 192 cells of sea around a small
  island. Those sea cells exist and load; a grid square with no cell at all is refused before the jump.
  (Version 0.1 gave a black screen there.)
- The way back after a failed jump is only used with the direct method.

## Installing

Install the zip with a mod manager, or copy `SKSE/Plugins/SKQEBetterCOC.dll` into the game's `Data` folder.
There is no plugin file, so it doesn't use a load order slot.

## Building

MSVC 14.44, CMake, Ninja and vcpkg, from a `vcvars64.bat -vcvars_ver=14.44` prompt:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DVCPKG_HOST_TRIPLET=x64-windows-static-md ^
  -DVCPKG_OVERLAY_TRIPLETS=triplets
cmake --build build
ctest --test-dir build
```

CommonLibSSE-NG and skqe (with the libraries skqe uses) are downloaded at the commits pinned in `CMakeLists.txt`. Set `COMMONLIB_DIR` to use a local
checkout instead. `jumpto_tests` checks the argument parsing, saved jumps, gate decisions and the other game-free logic without the game.

## License

[GPL-3.0](LICENSE). Third-party components are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
