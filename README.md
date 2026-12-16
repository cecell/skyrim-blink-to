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
jumpto WhiterunBanneredMare          a cell by editor ID (here an interior)
jumpto 0x000133C6                    a cell by form ID (here Riverwood's Sleeping Giant Inn)
jumpto whereami                      where you are, and the jumpto line that brings you back
jumpto save <name>                   remember where you are, under a name
jumpto back <name>                   go back to that exact spot, facing the same way
jumpto listjumps [text]              your saved jumps (those with text in their name)
jumpto showjump <name>               where a saved jump is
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

## Saved jumps

`jumpto save <name>` keeps your position, heading, cell and worldspace under a name (up to 64 characters,
any case, no `:`); saving the same name again replaces it. `jumpto back <name>` takes you to that exact spot,
not to an open spot near the cell's center. `jumpto showjump <name>` prints the same details as `whereami`,
and `jumpto listjumps` lists them all, or only those whose name contains the text you give.

They're saved in `Documents\My Games\Skyrim Special Edition\SKQEBetterCOC\jumps.json`, shared by all your
characters. Cells and worldspaces are stored by plugin name and the form's ID within that plugin, so a saved
jump still works after you change your load order. If its plugin is gone, the jump says so instead of taking
you somewhere else.

## Where you land

- **Exterior cells:** a few units above the highest point of the open spot nearest the cell's center. Spots
  are tried outward from the center; a spot counts as open when the surface there is flat enough to stand
  on, isn't a tree, and has room around it at body height. If the spot is under water, you land on the
  water. If the cell has no open spot, you land on the highest point nearest its center.
- **Interiors:** where the game's own `coc` would put you.
- **God mode** is on from the jump until you touch the ground, then goes back to what it was. If you already
  had `tgm` on, it stays on.

The console shows where you landed and how far from the cell's center. The same lines go to
`Documents\My Games\Skyrim Special Edition\SKSE\SKQEBetterCOC.log`.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)

Developed and tested on Skyrim 1.6.1170. On 1.7.104 it loads and its hooks install, but the jumps
haven't been tested there. The DLL also targets other SE and AE versions, untested. VR isn't supported.

## Limits

- An exterior cell's form only exists in memory while that cell is loaded, so a distant exterior cell can't
  be found by form ID. Use its `X,Y` (or its editor ID) instead.
- Searching for an open spot in a cell crowded with rocks or buildings can cause a short hitch.
- A worldspace's grid goes far beyond its land: Solstheim's covers 192 by 192 cells of sea around a small
  island. Jumping to open sea far from land gives a black screen, and the game may move you back to where
  you came from.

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

CommonLibSSE-NG is downloaded at the commit pinned in `CMakeLists.txt`. Set `COMMONLIB_DIR` to use a local
checkout instead. `jumpto_tests` checks the argument parsing without the game.

## License

[GPL-3.0](LICENSE). Third-party components are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
