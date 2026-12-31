// Tests of compressed tiles. This binary links binpazer_codec.c and its libraries.
#include "check.hpp"
#include "fixture.hpp"

using namespace imgpazer;

int main() {
	Image          want = fixture::sample_image();
	const uint16_t codecs[] = {binpazer::codec::Stored, binpazer::codec::Deflate, binpazer::codec::Zstd,
	                           binpazer::codec::Lz4};
	for (uint16_t codec : codecs) {
		std::vector<uint8_t> file = fixture::write_sample(codec, Filter::Predict, binpazer_codecs());
		CHECK(!file.empty());
		ReaderOptions opt;
		opt.codecs = binpazer_codecs();
		Reader r(file.data(), file.size(), opt);
		CHECK(r.ok());
		if (!r.ok()) continue;
		for (size_t li = 0; li < want.layers.size(); ++li) {
			std::vector<uint8_t> data;
			CHECK(r.read_layer(li, data) == Status::Ok);
			CHECK(data == fixture::layer_data(want, li));
		}
		// A reader with no hooks reads `stored` and reports every other codec.
		Reader               bare(file.data(), file.size());
		std::vector<uint8_t> data;
		Status               s = bare.read_layer(0, data);
		CHECK(s == (codec == binpazer::codec::Stored ? Status::Ok : Status::Codec));
	}

	// A layer of one value compresses to less than its plain size.
	Image img;
	Layer l;
	l.name = "flat";
	l.width = 256;
	l.height = 256;
	l.channels = {{"v", SampleType::UInt, 16, false, 0}};
	img.layers = {l};
	std::vector<uint8_t> flat(256 * 256 * 2, 0x11);
	MemoryFile           f;
	WriterOptions        opt;
	opt.codec = binpazer::codec::Zstd;
	opt.codecs = binpazer_codecs();
	Writer w(f.writer(), img, opt, f.seeker());
	CHECK(w.write_layer(0, flat.data(), flat.size()) == Status::Ok);
	CHECK(w.finish() == Status::Ok);
	CHECK(f.bytes.size() < flat.size() / 4);

	// Damage in a compressed tile is an error and not wrong pixels.
	ReaderOptions ropt;
	ropt.codecs = binpazer_codecs();
	std::vector<uint8_t> bad = f.bytes;
	Reader               probe(bad.data(), bad.size(), ropt);
	uint64_t             at = probe.tile_offset(0, 0, 0);
	bad[size_t(at) + 8 + 16 + 4] ^= 0xFF;
	Reader               r(bad.data(), bad.size(), ropt);
	std::vector<uint8_t> data;
	CHECK(r.read_layer(0, data) == Status::Crc);

	return finish_tests("imgpazer codecs");
}
