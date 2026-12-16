# Third-party notices

This plugin is licensed under the GNU General Public License v3.0 ([`LICENSE`](LICENSE)). It is built
with the libraries below, whose authors keep their copyright and whose terms still apply to them. Each
library's full licence text is in its repository, linked below.

| Library | Source | Licence |
|---|---|---|
| CommonLibSSE-NG | <https://github.com/alandtse/CommonLibSSE-NG> | GPL-3.0-or-later with its Modding Exception; parts under MIT and the hde64 licence |
| DirectXMath | <https://github.com/microsoft/DirectXMath> | MIT |
| DirectXTK | <https://github.com/microsoft/DirectXTK> | MIT |
| {fmt} | <https://github.com/fmtlib/fmt> | MIT |
| JSON for Modern C++ | <https://github.com/nlohmann/json> | MIT |
| rapidcsv | <https://github.com/d99kris/rapidcsv> | BSD-3-Clause |
| simpleini | <https://github.com/brofield/simpleini> | MIT |
| spdlog | <https://github.com/gabime/spdlog> | MIT |
| toml11 | <https://github.com/ToruNiina/toml11> | MIT |
| Xbyak | <https://github.com/herumi/xbyak> | BSD-3-Clause |
| skqe (Skyrim Query Engine) 0.98, commit a4a20bf | <https://github.com/cecell/skyrim-query-engine> | GPL-3.0 |
| bsa-reader (used by skqe) | <https://github.com/cecell/bsa-reader> | GPL-3.0 |
| beth-asset-metadata (used by skqe) | <https://github.com/cecell/beth-asset-metadata> | GPL-3.0 |
| SQLite (in skqe's `third_party`) | <https://www.sqlite.org> | Public domain |

## skqe, and what it brings

Since version 0.4 the DLL reads plugin files itself, with skqe linked in as a library, to find where the
placed actors (ACHR records) of your load order stand. It only reads; it never writes to the Data folder.
skqe in turn includes or derives from:

- **xEdit (TES5Edit / SSEEdit)**, by ElminsterAU, Hlp, Zilav and Sharlikran, <https://github.com/TES5Edit/TES5Edit>,
  Mozilla Public License 2.0: skqe's catalogue of subrecord names and layouts comes from xEdit's definitions.
  The DLL carries two patterns of that catalogue (the base NPC and the position of a placed actor) as text.
  No xEdit source file is included.
- **puff**, by Mark Adler (the inflate in skqe, altered from `contrib/puff/puff.c` of zlib), zlib licence:
  "This software is provided 'as-is', without any express or implied warranty." Copyright (C) 2002-2013 Mark Adler.

The full texts and the exact file list are in skqe's own `THIRD_PARTY_NOTICES.md` and `LICENSES` folder.

