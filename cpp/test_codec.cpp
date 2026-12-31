// Tests of compressed tiles. This binary links binpazer_codec.c and its libraries.
#include "check.hpp"
#include "content.hpp"
#include "fixture.hpp"
#include "gbuffer.hpp"

using namespace refimg;

int main(int argc, char **argv) {
	std::string dir = argc > 1 ? argv[1] : "../testdata";
	Image          want = fixture::sample_image();
	const uint16_t codecs[] = {binpazer::codec::Stored, binpazer::codec::Deflate, binpazer::codec::Zstd,
	                           binpazer::codec::Lz4};
	for (uint16_t codec : codecs) {
		std::vector<uint8_t> file = fixture::write_sample(codec, Filter::Auto, binpazer_codecs());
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

	// The files that the Go library wrote with each codec decode here. A file that is absent fails.
	for (const char *name : {"go-deflate", "go-zstd", "go-lz4"}) {
		std::vector<uint8_t> file = read_file(dir + "/" + name + ".refimg");
		CHECK(!file.empty());
		ReaderOptions opt;
		opt.codecs = binpazer_codecs();
		Reader r(file.data(), file.size(), opt);
		CHECK(r.ok());
		if (!r.ok()) continue;
		CHECK_EQ(r.image().layers.size(), want.layers.size());
		for (size_t li = 0; li < want.layers.size() && li < r.image().layers.size(); ++li) {
			std::vector<uint8_t> data;
			CHECK(r.read_layer(li, data) == Status::Ok);
			CHECK(data == fixture::layer_data(want, li));
		}
	}

	// The predict filter must earn its place: with it, zstd gives a smaller file
	// than zstd alone.
	{
		size_t alone = 0, predicted = 0;
		std::vector<content::Case> all = content::cases(256);
		size_t                     noisy = all.size();
		for (content::Case &g : gbuffer::cases(320, 180)) all.push_back(std::move(g));
		for (size_t i = 0; i < all.size(); ++i) {
			const content::Case &c = all[i];
			size_t size[2] = {0, 0};
			for (int with = 0; with < 2; ++with) {
				Image one;
				one.width = c.layer.width;
				one.height = c.layer.height;
				one.layers = {c.layer};
				one.layers[0].filter = with ? Filter::Auto : Filter::None;
				MemoryFile    out;
				WriterOptions wo;
				wo.codec = binpazer::codec::Zstd;
				wo.codecs = binpazer_codecs();
				Writer cw(out.writer(), one, wo, out.seeker());
				CHECK(cw.write_layer(0, c.data.data(), c.data.size()) == Status::Ok);
				CHECK(cw.finish() == Status::Ok);
				ReaderOptions ro;
				ro.codecs = binpazer_codecs();
				Reader               cr(out.bytes.data(), out.bytes.size(), ro);
				std::vector<uint8_t> back;
				CHECK(cr.read_layer(0, back) == Status::Ok);
				CHECK(back == c.data);
				size[with] = out.bytes.size();
			}
			// A writer keeps the smaller block of each tile, so the filter never costs space.
			CHECK(size[1] <= size[0]);
			if (i >= noisy) continue;
			alone += size[0];
			predicted += size[1];
		}
		CHECK(predicted * 10 < alone * 7);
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

	// Filter::Rans works both without any codec and inside a binpazer Compression Envelope.
	for (uint16_t codec : {uint16_t(0), uint16_t(binpazer::codec::Stored), uint16_t(binpazer::codec::Zstd)}) {
		std::vector<uint8_t> rf = fixture::write_sample(codec, Filter::Rans, binpazer_codecs());
		CHECK(!rf.empty());
		ReaderOptions ro;
		ro.codecs = binpazer_codecs();
		Reader rr(rf.data(), rf.size(), ro);
		CHECK(rr.ok());
		if (!rr.ok()) continue;
		for (size_t li = 0; li < want.layers.size(); ++li) {
			std::vector<uint8_t> back;
			CHECK(rr.read_layer(li, back) == Status::Ok);
			CHECK(back == fixture::layer_data(want, li));
		}
	}

	return finish_tests("refimg codecs");
}
