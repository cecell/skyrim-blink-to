#pragma once

// Reads console lines before the game's script compiler parses them, so `jumpto 5,-3:Tamriel` can use
// commas and colons the game's parser rejects. Every other line goes on to the game untouched. Same
// call site and chaining as WhichPlugin's and DisableNPC's hooks (and Console Command Extender's):
// each hook passes on what it doesn't own.
namespace ConsoleHook
{
	// kPostPostLoad. Returns false (and logs why) if the call site doesn't look as expected.
	bool Install();
}
