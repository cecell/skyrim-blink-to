#pragma once

// The placed actors (ACHR records) of the plugins in the load order, read with skqe (the user's plugin
// reader, linked in; nothing here parses plugin bytes). Only the winning override of each placement is kept;
// a deleted one is gone. Game-free: the game side turns the keys into runtime form IDs on the main thread.
namespace PlacedActors
{
	// A form as a plugin and the ID inside it (skqe's "Owner.esm:012EB7").
	struct FormKey
	{
		std::string   owner;  // the plugin that defines it, as written
		std::uint32_t local{ 0 };
		bool          operator==(const FormKey&) const = default;
	};
	std::optional<FormKey> ParseKey(std::string_view a_skqeText);

	struct Placed
	{
		FormKey                 ref;
		FormKey                 base;       // the NPC (or leveled NPC) it places
		float                   x{ 0 };
		float                   y{ 0 };
		float                   z{ 0 };
		bool                    persistent{ false };  // record flag 0x400
		bool                    disabled{ false };    // record flag 0x800: starts disabled
		FormKey                 cell;
		std::optional<FormKey>  world;      // the worldspace of an exterior cell; none for an interior
		std::string             plugin;     // the plugin whose record won
	};

	struct File
	{
		std::string           name;
		std::filesystem::path path;
	};

	struct Result
	{
		std::vector<Placed>      placed;
		std::size_t              filesRead{ 0 };
		std::size_t              filesWithout{ 0 };  // opened, no ACHR records
		std::size_t              filesFailed{ 0 };
		std::size_t              records{ 0 };       // ACHR records seen, overrides included
		std::size_t              deleted{ 0 };       // placements deleted by the winner
		std::size_t              unreadable{ 0 };    // records without a base or position, or with no cell
		double                   milliseconds{ 0 };
		std::vector<std::string> notes;
	};

	// Reads the files in load order (a later file's record overrides an earlier one's). a_cancel is polled
	// between files. Never throws.
	Result Scan(std::span<const File> a_files, const std::atomic<bool>* a_cancel);

	// The same for plugins already in memory (tests): name and bytes.
	struct MemoryFile
	{
		std::string          name;
		std::vector<uint8_t> bytes;
	};
	Result ScanMemory(std::span<const MemoryFile> a_files);
}
