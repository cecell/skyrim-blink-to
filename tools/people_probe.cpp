// Reads the placed actors of the plugins listed on the command line (in load order, file names inside the Data folder)
// with the same code as the DLL, prints the counts and the time, and writes one line per winning placement to a TSV.
//   people_probe <Data folder> <out.tsv> <plugin> [<plugin> ...]
#include "PlacedActors.h"

#include <fstream>
#include <iostream>

int main(int argc, char** argv)
{
	if (argc < 4) {
		std::cerr << "usage: people_probe <Data folder> <out.tsv> <plugin> [<plugin> ...]\n";
		return 2;
	}
	std::vector<PlacedActors::File> files;
	for (int i = 3; i < argc; ++i) {
		files.push_back({ argv[i], std::filesystem::path(argv[1]) / argv[i] });
	}
	const auto result = PlacedActors::Scan(files, nullptr);
	std::ofstream out(argv[2]);
	std::size_t   persistent = 0;
	std::size_t   disabled = 0;
	std::size_t   interior = 0;
	for (const auto& placed : result.placed) {
		persistent += placed.persistent;
		disabled += placed.disabled;
		interior += !placed.world.has_value();
		out << std::format("{}:{:06X}\t{}:{:06X}\t{}\t{}\t{}\t{}:{:06X}\t{}\t{}\t{}\n", placed.ref.owner, placed.ref.local, placed.base.owner, placed.base.local, placed.x, placed.y, placed.z,
			placed.cell.owner, placed.cell.local, placed.world ? std::format("{}:{:06X}", placed.world->owner, placed.world->local) : "-", placed.persistent, placed.disabled);
	}
	std::cout << std::format("files read {}, without ACHR {}, failed {}; ACHR records {}, deleted by the winner {}, unreadable {}; placements kept {} ({} persistent, {} start disabled, {} in interiors); {:.0f} ms\n",
		result.filesRead, result.filesWithout, result.filesFailed, result.records, result.deleted, result.unreadable, result.placed.size(), persistent, disabled, interior, result.milliseconds);
	for (const auto& note : result.notes) {
		std::cout << "note: " << note << '\n';
	}
	return 0;
}
