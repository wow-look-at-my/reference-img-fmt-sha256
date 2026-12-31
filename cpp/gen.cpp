// Writes the shared fixtures. Usage: gen <directory>
#include "fixture.hpp"

#include <cstdio>
#include <string>

static bool save(const std::string &path, const std::vector<uint8_t> &bytes) {
	if (bytes.empty()) {
		std::fprintf(stderr, "gen: the writer failed for %s\n", path.c_str());
		return false;
	}
	std::FILE *f = std::fopen(path.c_str(), "wb");
	if (!f) {
		std::fprintf(stderr, "gen: cannot open %s\n", path.c_str());
		return false;
	}
	bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
	ok = std::fclose(f) == 0 && ok;
	if (!ok) std::fprintf(stderr, "gen: cannot write %s\n", path.c_str());
	return ok;
}

int main(int argc, char **argv) {
	if (argc != 2) {
		std::fprintf(stderr, "usage: gen <directory>\n");
		return 2;
	}
	std::string dir = argv[1];
	bool        ok = save(dir + "/example.imgpazer", fixture::write_example());
	ok = save(dir + "/sample.imgpazer", fixture::write_sample(0)) && ok;
	ok = save(dir + "/sample-stored.imgpazer", fixture::write_sample(binpazer::codec::Stored)) && ok;
	return ok ? 0 : 1;
}
