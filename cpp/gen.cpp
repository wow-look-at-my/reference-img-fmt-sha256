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
	ok = save(dir + "/sample.imgpazer", fixture::write_sample(0, imgpazer::Filter::None)) && ok;
	ok = save(dir + "/sample-stored.imgpazer", fixture::write_sample(binpazer::codec::Stored, imgpazer::Filter::None)) && ok;
	ok = save(dir + "/sample-predict.imgpazer", fixture::write_sample(binpazer::codec::Stored, imgpazer::Filter::Predict)) && ok;
	ok = save(dir + "/sample-auto.imgpazer", fixture::write_sample(binpazer::codec::Stored, imgpazer::Filter::Auto)) && ok;
	// The bytes of these depend on the codec library. Other implementations decode them and never compare them.
	imgpazer::Codecs codecs = imgpazer::binpazer_codecs();
	ok = save(dir + "/cpp-deflate.imgpazer", fixture::write_sample(binpazer::codec::Deflate, imgpazer::Filter::Auto, codecs)) && ok;
	ok = save(dir + "/cpp-zstd.imgpazer", fixture::write_sample(binpazer::codec::Zstd, imgpazer::Filter::Auto, codecs)) && ok;
	ok = save(dir + "/cpp-lz4.imgpazer", fixture::write_sample(binpazer::codec::Lz4, imgpazer::Filter::Auto, codecs)) && ok;
	return ok ? 0 : 1;
}
