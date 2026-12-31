// Tests of the refimg C++ library. It links the binpazer core alone: no codec library.
// Usage: test_core <testdata directory>
#include "check.hpp"
#include "fixture.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdlib>

using namespace refimg;

namespace {

struct Rng {
	uint64_t state;
	uint64_t next() { return fixture::splitmix64(state++); }
	uint64_t below(uint64_t n) { return next() % n; }
};

bool same_attrs(const std::vector<Attribute> &a, const std::vector<Attribute> &b) {
	if (a.size() != b.size()) return false;
	for (size_t i = 0; i < a.size(); ++i)
		if (a[i].name != b[i].name || a[i].type != b[i].type || a[i].value != b[i].value) return false;
	return true;
}

bool same_image(const Image &a, const Image &b) {
	if (a.width != b.width || a.height != b.height || a.layers.size() != b.layers.size()) return false;
	if (!same_attrs(a.attributes, b.attributes)) return false;
	for (size_t i = 0; i < a.layers.size(); ++i) {
		const Layer &x = a.layers[i], &y = b.layers[i];
		if (x.name != y.name || x.x != y.x || x.y != y.y || x.width != y.width || x.height != y.height) return false;
		if (tile_width(x) != tile_width(y) || tile_height(x) != tile_height(y) || x.planar != y.planar)
			return false;
		if (x.channels.size() != y.channels.size() || !same_attrs(x.attributes, y.attributes)) return false;
		for (size_t c = 0; c < x.channels.size(); ++c) {
			const Channel &p = x.channels[c], &q = y.channels[c];
			if (p.name != q.name || p.type != q.type || p.bits != q.bits || p.srgb != q.srgb || p.fill != q.fill)
				return false;
		}
	}
	return true;
}

void test_bits() {
	Rng                  rng{1};
	std::vector<uint8_t> buf(64), ref(64);
	for (int round = 0; round < 20000; ++round) {
		unsigned n = unsigned(rng.below(64)) + 1;
		uint64_t pos = rng.below(64 * 8 - n);
		uint64_t v = rng.next();
		write_bits(buf.data(), pos, n, v);
		for (unsigned i = 0; i < n; ++i) {
			uint64_t k = pos + i;
			ref[k / 8] = uint8_t((ref[k / 8] & ~(1u << (k % 8))) | (((v >> i) & 1) << (k % 8)));
		}
		if (buf != ref) {
			CHECK(buf == ref);
			return;
		}
		if (read_bits(buf.data(), pos, n) != (v & bit_mask(n))) {
			CHECK_EQ(read_bits(buf.data(), pos, n), v & bit_mask(n));
			return;
		}
	}
	CHECK(buf == ref);

	for (int round = 0; round < 2000; ++round) {
		std::vector<uint8_t> src(40), dst(40), want;
		for (auto &b : src) b = uint8_t(rng.next());
		for (auto &b : dst) b = uint8_t(rng.next());
		uint64_t n = rng.below(200);
		uint64_t sp = rng.below(40 * 8 - n + 1), dp = rng.below(40 * 8 - n + 1);
		if (round % 4 == 0) {
			sp &= ~uint64_t(7);
			dp &= ~uint64_t(7);
			n &= ~uint64_t(7);
		}
		want = dst;
		for (uint64_t i = 0; i < n; ++i) {
			unsigned bit = (src[(sp + i) / 8] >> ((sp + i) % 8)) & 1;
			uint64_t k = dp + i;
			want[k / 8] = uint8_t((want[k / 8] & ~(1u << (k % 8))) | (bit << (k % 8)));
		}
		copy_bits(dst.data(), dp, src.data(), sp, n);
		if (dst != want) {
			CHECK(dst == want);
			return;
		}
	}
	CHECK_EQ(sign_extend(0x1FF, 9), -1);
	CHECK_EQ(sign_extend(0x0FF, 9), 255);
	CHECK_EQ(sign_extend(1, 1), -1);
	CHECK_EQ(sign_extend(~uint64_t(0), 64), -1);
}

Layer random_layer(Rng &rng, bool allow_empty) {
	static const SampleType kTypes[] = {SampleType::Pad,   SampleType::UInt,  SampleType::SInt,  SampleType::UNorm,
	                                    SampleType::SNorm, SampleType::Float, SampleType::UFloat};
	Layer                   l;
	l.x = int32_t(rng.below(41)) - 20;
	l.y = int32_t(rng.below(41)) - 20;
	l.width = uint32_t(rng.below(23)) + (allow_empty ? 0 : 1);
	l.height = uint32_t(rng.below(19)) + (allow_empty ? 0 : 1);
	if (rng.below(3) != 0) {
		l.tile_width = uint32_t(rng.below(9)) + 1;
		l.tile_height = uint32_t(rng.below(9)) + 1;
	}
	l.planar = rng.below(2) == 1;
	l.filter = Filter(rng.below(2));
	size_t nc = size_t(rng.below(6)) + 1;
	for (size_t c = 0; c < nc; ++c) {
		Channel ch;
		ch.type = kTypes[rng.below(7)];
		switch (ch.type) {
		case SampleType::Float:
			ch.bits = uint16_t(16 << rng.below(3));
			break;
		case SampleType::UFloat:
			ch.bits = uint16_t(10 + rng.below(2));
			break;
		case SampleType::SNorm:
			ch.bits = uint16_t(rng.below(63) + 2);
			break;
		default:
			ch.bits = uint16_t(rng.below(64) + 1);
		}
		if (ch.type != SampleType::Pad) {
			ch.name = "c" + std::to_string(c);
			ch.srgb = rng.below(4) == 0;
			if (rng.below(2)) ch.fill = rng.next() & bit_mask(ch.bits);
		}
		l.channels.push_back(ch);
	}
	return l;
}

void test_grid() {
	Rng rng{2};
	for (int round = 0; round < 300; ++round) {
		Layer    l = random_layer(rng, false);
		uint32_t w = l.width, h = l.height;
		Grid     g(l, w, h);
		uint64_t bpp = bits_per_pixel(l);
		if (!l.planar) {
			uint64_t row = (w * bpp + 7) / 8;
			CHECK_EQ(g.size(), row * h);
			uint64_t shift = 0;
			for (size_t c = 0; c < l.channels.size(); ++c) {
				uint32_t px = uint32_t(rng.below(w)), py = uint32_t(rng.below(h));
				CHECK_EQ(g.position(c, px, py), 8 * py * row + px * bpp + shift);
				shift += l.channels[c].bits;
			}
		} else {
			uint64_t start = 0;
			for (size_t c = 0; c < l.channels.size(); ++c) {
				uint64_t row = (uint64_t(w) * l.channels[c].bits + 7) / 8;
				uint32_t px = uint32_t(rng.below(w)), py = uint32_t(rng.below(h));
				CHECK_EQ(g.position(c, px, py), 8 * (start + py * row) + uint64_t(px) * l.channels[c].bits);
				start += row * h;
			}
			CHECK_EQ(g.size(), start);
		}
	}

	Layer l;
	l.width = 10;
	l.height = 9;
	l.tile_width = 4;
	l.tile_height = 4;
	l.channels = {{"a", SampleType::UInt, 8, false, 0}};
	CHECK_EQ(tiles_x(l), 3u);
	CHECK_EQ(tiles_y(l), 3u);
	Rect r = tile_rect(l, 2, 2);
	CHECK_EQ(r.x, 8u);
	CHECK_EQ(r.y, 8u);
	CHECK_EQ(r.width, 2u);
	CHECK_EQ(r.height, 1u);
	l.tile_width = 0;
	l.tile_height = 0;
	CHECK_EQ(tiles_x(l), 1u);
	CHECK_EQ(tile_rect(l, 0, 0).width, 10u);
	l.width = 0;
	CHECK_EQ(tile_width(l), 1u);
	CHECK_EQ(tiles_x(l), 0u);

	// A size that does not fit saturates and does not wrap.
	Layer huge;
	huge.channels.assign(4, Channel{"", SampleType::Pad, 64, false, 0});
	CHECK_EQ(Grid(huge, 0xFFFFFFFFu, 0xFFFFFFFFu).size(), kTooLarge);
	huge.planar = true;
	CHECK_EQ(Grid(huge, 0xFFFFFFFFu, 0xFFFFFFFFu).size(), kTooLarge);
}

void test_values() {
	Channel u8{"", SampleType::UNorm, 8, false, 0};
	CHECK(to_double(u8, 255) == 1.0);
	CHECK(to_double(u8, 0) == 0.0);
	CHECK_EQ(from_double(u8, 1.0), 255u);
	CHECK_EQ(from_double(u8, 0.5), 128u);
	CHECK_EQ(from_double(u8, -3.0), 0u);
	CHECK_EQ(from_double(u8, 7.0), 255u);
	CHECK_EQ(from_double(u8, std::nan("")), 0u);

	Channel u1{"", SampleType::UNorm, 1, false, 0};
	CHECK(to_double(u1, 1) == 1.0);
	CHECK_EQ(from_double(u1, 0.6), 1u);

	Channel u64n{"", SampleType::UNorm, 64, false, 0};
	CHECK(to_double(u64n, ~uint64_t(0)) == 1.0);
	CHECK_EQ(from_double(u64n, 1.0), ~uint64_t(0));
	CHECK_EQ(from_double(u64n, 0.5), uint64_t(1) << 63);

	Channel s8{"", SampleType::SNorm, 8, false, 0};
	CHECK(to_double(s8, 127) == 1.0);
	CHECK(to_double(s8, 0x81) == -1.0);
	CHECK(to_double(s8, 0x80) == -1.0);
	CHECK_EQ(from_double(s8, 1.0), 127u);
	CHECK_EQ(from_double(s8, -1.0), 0x81u);
	CHECK_EQ(from_double(s8, -9.0), 0x81u);
	CHECK_EQ(from_double(s8, 0.0), 0u);

	Channel s64n{"", SampleType::SNorm, 64, false, 0};
	CHECK_EQ(from_double(s64n, 1.0), ~uint64_t(0) >> 1);
	CHECK_EQ(from_double(s64n, -1.0), (uint64_t(1) << 63) + 1);

	Channel ui{"", SampleType::UInt, 12, false, 0};
	CHECK(to_double(ui, 4095) == 4095.0);
	CHECK_EQ(from_double(ui, 4094.5), 4095u);
	CHECK_EQ(from_double(ui, 1e9), 4095u);
	CHECK_EQ(from_double(ui, -1.0), 0u);
	Channel ui64{"", SampleType::UInt, 64, false, 0};
	CHECK_EQ(from_double(ui64, 1e30), ~uint64_t(0));
	CHECK_EQ(from_double(ui64, 4096.0), 4096u);

	Channel si{"", SampleType::SInt, 5, false, 0};
	CHECK(to_double(si, 0x1F) == -1.0);
	CHECK(to_double(si, 0x10) == -16.0);
	CHECK_EQ(from_double(si, -1.0), 0x1Fu);
	CHECK_EQ(from_double(si, -100.0), 0x10u);
	CHECK_EQ(from_double(si, 100.0), 0x0Fu);
	CHECK_EQ(from_double(si, -2.5), 0x1Du);
	Channel si64{"", SampleType::SInt, 64, false, 0};
	CHECK_EQ(from_double(si64, 1e30), ~uint64_t(0) >> 1);
	CHECK_EQ(from_double(si64, -1e30), uint64_t(1) << 63);
	CHECK_EQ(from_double(si64, -2.0), ~uint64_t(0) - 1);

	Channel h{"", SampleType::Float, 16, false, 0};
	CHECK(to_double(h, 0x3C00) == 1.0);
	CHECK(to_double(h, 0xC000) == -2.0);
	CHECK(to_double(h, 0x0001) == std::ldexp(1.0, -24));
	CHECK(to_double(h, 0x7BFF) == 65504.0);
	CHECK(std::isinf(to_double(h, 0x7C00)));
	CHECK(std::isnan(to_double(h, 0x7E00)));
	CHECK_EQ(from_double(h, 1.0), 0x3C00u);
	CHECK_EQ(from_double(h, -2.0), 0xC000u);
	CHECK_EQ(from_double(h, 65504.0), 0x7BFFu);
	CHECK_EQ(from_double(h, 65520.0), 0x7C00u);
	CHECK_EQ(from_double(h, 1e10), 0x7C00u);
	CHECK_EQ(from_double(h, -1e10), 0xFC00u);
	CHECK_EQ(from_double(h, std::ldexp(1.0, -24)), 0x0001u);
	CHECK_EQ(from_double(h, std::ldexp(1.0, -25)), 0x0000u);
	CHECK_EQ(from_double(h, std::ldexp(1.5, -25)), 0x0001u);
	CHECK_EQ(from_double(h, std::ldexp(1.0, -30)), 0x0000u);
	CHECK_EQ(from_double(h, -0.0), 0x8000u);
	CHECK_EQ(from_double(h, std::nan("")) & 0x7E00, 0x7E00u);
	// Ties go to the even mantissa.
	CHECK_EQ(from_double(h, 1.0 + std::ldexp(1.0, -11)), 0x3C00u);
	CHECK_EQ(from_double(h, 1.0 + std::ldexp(3.0, -11)), 0x3C02u);
	// Each finite half value survives a round trip.
	for (uint32_t raw = 0; raw < 0x10000; ++raw) {
		if (((raw >> 10) & 31) == 31) continue;
		if (from_double(h, to_double(h, raw)) != raw) {
			CHECK_EQ(from_double(h, to_double(h, raw)), raw);
			break;
		}
	}

	Channel f32{"", SampleType::Float, 32, false, 0};
	CHECK(to_double(f32, 0x3F800000) == 1.0);
	CHECK_EQ(from_double(f32, -0.5), 0xBF000000u);
	Channel f64{"", SampleType::Float, 64, false, 0};
	CHECK(to_double(f64, 0x3FF8000000000000ull) == 1.5);
	CHECK_EQ(from_double(f64, 1.5), 0x3FF8000000000000ull);

	Channel f11{"", SampleType::UFloat, 11, false, 0};
	Channel f10{"", SampleType::UFloat, 10, false, 0};
	CHECK(to_double(f11, 0x3C0) == 1.0);
	CHECK(to_double(f10, 0x1E0) == 1.0);
	CHECK(to_double(f11, 0x7BF) == 65024.0);
	CHECK(to_double(f10, 0x3DF) == 64512.0);
	CHECK(to_double(f11, 1) == std::ldexp(1.0, -20));
	CHECK(std::isinf(to_double(f11, 0x7C0)));
	CHECK(std::isnan(to_double(f10, 0x3E1)));
	CHECK_EQ(from_double(f11, 1.0), 0x3C0u);
	CHECK_EQ(from_double(f10, 1.0), 0x1E0u);
	CHECK_EQ(from_double(f11, -1.0), 0u);
	CHECK_EQ(from_double(f11, 1e9), 0x7C0u);
	CHECK(std::isnan(to_double(f10, from_double(f10, std::nan("")))));
	for (uint32_t raw = 0; raw < 0x7C0; ++raw) {
		if (from_double(f11, to_double(f11, raw)) != raw) {
			CHECK_EQ(from_double(f11, to_double(f11, raw)), raw);
			break;
		}
	}
	for (uint32_t raw = 0; raw < 0x3E0; ++raw) {
		if (from_double(f10, to_double(f10, raw)) != raw) {
			CHECK_EQ(from_double(f10, to_double(f10, raw)), raw);
			break;
		}
	}

	Channel pad{"", SampleType::Pad, 9, false, 0};
	CHECK(to_double(pad, 77) == 0.0);
	CHECK_EQ(from_double(pad, 5.0), 0u);

	Layer l;
	l.width = 3;
	l.height = 2;
	l.channels = {u8, h};
	Grid                 g(l, 3, 2);
	std::vector<uint8_t> data(size_t(g.size()));
	const double         in[6] = {0.0, 0.25, 0.5, 0.75, 1.0, 2.0};
	pack(l, g, data.data(), 0, in);
	pack(l, g, data.data(), 1, in);
	std::vector<double> a = unpack(l, g, data.data(), 0), b = unpack(l, g, data.data(), 1);
	CHECK(a[4] == 1.0 && a[5] == 1.0 && std::fabs(a[1] - 0.25) < 0.003);
	CHECK(b[1] == 0.25 && b[5] == 2.0);
	std::vector<uint64_t> raw = unpack_raw(g, data.data(), 1);
	CHECK_EQ(raw[4], 0x3C00u);
	raw[0] = 0x7BFF;
	pack_raw(g, data.data(), 1, raw.data());
	CHECK(unpack(l, g, data.data(), 1)[0] == 65504.0);
	CHECK(unpack(l, g, data.data(), 0)[0] == 0.0);
}

void test_example(const std::string &dir) {
	std::vector<uint8_t> file = fixture::write_example();
	CHECK(file == read_file(dir + "/example.refimg"));
	CHECK_EQ(file.size(), 456u);

	Reader r(file.data(), file.size());
	CHECK(r.ok());
	CHECK_EQ(r.image().width, 4u);
	CHECK_EQ(r.image().height, 2u);
	CHECK_EQ(r.image().layers.size(), 1u);
	CHECK(r.image().layers[0].name == "mask");
	CHECK_EQ(r.tile_offset(0, 0, 0), 216u);
	CHECK_EQ(r.directory_offset(), 240u);
	std::vector<uint8_t> data;
	CHECK(r.read_layer(0, data) == Status::Ok);
	CHECK(data == (std::vector<uint8_t>{0x0D, 0x02}));
	const Layer &l = r.image().layers[0];
	Grid         g(l, l.width, l.height);
	const int    want[2][4] = {{1, 0, 1, 1}, {0, 1, 0, 0}};
	for (uint32_t y = 0; y < 2; ++y)
		for (uint32_t x = 0; x < 4; ++x) CHECK_EQ(g.get(data.data(), 0, x, y), uint64_t(want[y][x]));
}

void check_sample(const std::vector<uint8_t> &file, Filter filter, const ReaderOptions &opt = {}) {
	Image want = fixture::sample_image();
	for (Layer &l : want.layers) l.filter = filter;
	Reader r(file.data(), file.size(), opt);
	CHECK(r.ok());
	if (!r.ok()) {
		std::fprintf(stderr, "reader: %s\n", r.error().c_str());
		return;
	}
	CHECK(same_image(r.image(), want));
	for (size_t li = 0; li < want.layers.size(); ++li) {
		std::vector<uint8_t> data;
		CHECK(r.read_layer(li, data) == Status::Ok);
		CHECK(data == fixture::layer_data(want, li));
	}
	const Layer &hdr = want.layers[fixture::kHdrLayer];
	for (uint32_t ty = 0; ty < tiles_y(hdr); ++ty)
		for (uint32_t tx = 0; tx < tiles_x(hdr); ++tx)
			CHECK_EQ(r.tile_offset(fixture::kHdrLayer, tx, ty) == 0, ((tx + ty) & 1) == 1);
	CHECK_EQ(r.tile_offset(fixture::kAliasLayer, 0, 0), r.tile_offset(fixture::kMaskLayer, 0, 0));
	for (size_t li = 0; li < want.layers.size(); ++li)
		for (uint32_t ty = 0; ty < tiles_y(want.layers[li]); ++ty)
			for (uint32_t tx = 0; tx < tiles_x(want.layers[li]); ++tx)
				if (filter != Filter::Auto && r.tile_offset(li, tx, ty) != 0) CHECK(r.tile_filter(li, tx, ty) == filter);
	CHECK(r.tile_offset(fixture::kMaskLayer, 0, 0) != 0);
	CHECK(r.image().attributes[0].as_string() == "refimg sample");
	CHECK(r.image().attributes[1].as_f64() == std::vector<double>{2.2});
	CHECK(r.image().attributes[2].as_u64() == std::vector<uint64_t>{7});
	CHECK(r.image().attributes[3].as_i64() == (std::vector<int64_t>{-3, 4}));
	CHECK(find_layer(r.image(), "hdr") == fixture::kHdrLayer);
	CHECK(!find_layer(r.image(), "nope"));
	CHECK(find_channel(r.image().layers[fixture::kHdrLayer], "id") == size_t(3));
	CHECK(!find_channel(r.image().layers[fixture::kHdrLayer], ""));
}

void test_sample(const std::string &dir) {
	std::vector<uint8_t> plain = fixture::write_sample(0, Filter::None);
	std::vector<uint8_t> stored = fixture::write_sample(binpazer::codec::Stored, Filter::None);
	std::vector<uint8_t> predicted = fixture::write_sample(binpazer::codec::Stored, Filter::Predict);
	CHECK(!plain.empty());
	CHECK(plain == read_file(dir + "/sample.refimg"));
	CHECK(stored == read_file(dir + "/sample-stored.refimg"));
	CHECK(predicted == read_file(dir + "/sample-predict.refimg"));
	CHECK(predicted != stored);
	std::vector<uint8_t> automatic = fixture::write_sample(binpazer::codec::Stored, Filter::Auto);
	CHECK(automatic == read_file(dir + "/sample-auto.refimg"));
	CHECK(automatic != stored && automatic != predicted);
	check_sample(automatic, Filter::Auto);
	check_sample(plain, Filter::None);
	check_sample(stored, Filter::None);
	check_sample(predicted, Filter::Predict);

	// The input can be a pair of callbacks with no known size.
	size_t pos = 0;
	Reader r(
		[&](void *buf, size_t n) {
			n = std::min(n, plain.size() - pos);
			std::memcpy(buf, plain.data() + pos, n);
			pos += n;
			return n;
		},
		[&](uint64_t off) {
			pos = size_t(std::min<uint64_t>(off, plain.size()));
			return true;
		});
	CHECK(r.ok());
	std::vector<uint8_t> data;
	CHECK(r.read_layer(0, data) == Status::Ok);
	CHECK(data == fixture::layer_data(fixture::sample_image(), 0));

	// A writer with no seek callback leaves the file length unknown, and the file still reads.
	Image      img = fixture::sample_image();
	MemoryFile stream;
	Writer     w(stream.writer(), img);
	for (size_t li = 0; li < img.layers.size(); ++li) {
		if (li == fixture::kAliasLayer) {
			CHECK(w.share_tile(fixture::kAliasLayer, 0, 0, fixture::kMaskLayer, 0, 0) == Status::Ok);
			continue;
		}
		std::vector<uint8_t> d = fixture::layer_data(img, li);
		CHECK(w.write_layer(li, d.data(), d.size(), li == fixture::kHdrLayer) == Status::Ok);
	}
	CHECK(w.finish() == Status::Ok);
	CHECK_EQ(stream.bytes.size(), plain.size());
	check_sample(stream.bytes, Filter::None);
}

void test_random_round_trips() {
	Rng rng{3};
	for (int round = 0; round < 120; ++round) {
		Image img;
		img.width = uint32_t(rng.below(50));
		img.height = uint32_t(rng.below(50));
		size_t nl = size_t(rng.below(5));
		for (size_t i = 0; i < nl; ++i) {
			Layer l = random_layer(rng, true);
			l.name = "layer" + std::to_string(i);
			if (rng.below(3) == 0) l.attributes.push_back(Attribute::u64("n", {rng.next(), rng.next()}));
			if (rng.below(3) == 0) l.attributes.push_back(Attribute::string("empty", ""));
			img.layers.push_back(l);
		}
		if (rng.below(2)) img.attributes.push_back(Attribute::bytes("b", {9, 8, 7}));

		std::vector<std::vector<uint8_t>> data(nl);
		std::vector<bool>                 sparse(nl);
		MemoryFile                        file;
		WriterOptions                     opt;
		opt.crc = rng.below(2) == 1;
		opt.codec = rng.below(3) == 0 ? uint16_t(binpazer::codec::Stored) : uint16_t(0);
		Writer w(file.writer(), img, opt, file.seeker());
		CHECK(w.ok());
		for (size_t i = 0; i < nl; ++i) {
			const Layer &l = w.image().layers[i];
			Grid         g(l, l.width, l.height);
			data[i].assign(size_t(g.size()), 0);
			sparse[i] = rng.below(2) == 1;
			for (uint32_t y = 0; y < l.height; ++y) {
				for (uint32_t x = 0; x < l.width; ++x) {
					// Whole tiles of fill give the sparse path absent tiles.
					bool fill = sparse[i] && ((x / tile_width(l) + y / tile_height(l)) % 3 == 0);
					for (size_t c = 0; c < l.channels.size(); ++c) {
						const Channel &ch = l.channels[c];
						uint64_t       v = ch.type == SampleType::Pad ? 0 : rng.next() & bit_mask(ch.bits);
						g.set(data[i].data(), c, x, y, fill ? ch.fill : v);
					}
				}
			}
			if (rng.below(2)) {
				CHECK(w.write_layer(i, data[i].data(), data[i].size(), sparse[i]) == Status::Ok);
			} else {
				for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
					for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
						Rect                 r = tile_rect(l, tx, ty);
						Grid                 tg(l, r.width, r.height);
						std::vector<uint8_t> tile(size_t(tg.size()));
						copy_region(tg, tile.data(), 0, 0, g, data[i].data(), r.x, r.y, r.width, r.height);
						if (sparse[i] && tile == fill_data(l, tg)) continue;
						CHECK(w.write_tile(i, tx, ty, tile.data(), tile.size()) == Status::Ok);
					}
				}
			}
		}
		CHECK(w.finish() == Status::Ok);

		Reader r(file.bytes.data(), file.bytes.size());
		CHECK(r.ok());
		if (!r.ok()) {
			std::fprintf(stderr, "round %d: %s\n", round, r.error().c_str());
			return;
		}
		CHECK(same_image(r.image(), w.image()));
		for (size_t i = 0; i < nl; ++i) {
			std::vector<uint8_t> got;
			CHECK(r.read_layer(i, got) == Status::Ok);
			if (got != data[i]) {
				CHECK(got == data[i]);
				return;
			}
		}
	}
}

void test_writer_errors() {
	Image img;
	img.layers.resize(1);
	Layer &l = img.layers[0];
	l.name = "a";
	l.width = 4;
	l.height = 4;
	l.tile_width = 2;
	l.tile_height = 2;
	l.channels = {{"v", SampleType::UInt, 8, false, 0}};

	auto bad = [](Image broken) {
		MemoryFile f;
		Writer     w(f.writer(), std::move(broken));
		CHECK(w.status() == Status::Invalid);
		CHECK(!w.error().empty());
		CHECK(f.bytes.empty());
		uint8_t byte = 0;
		CHECK(w.write_tile(0, 0, 0, &byte, 1) == Status::Invalid);
		CHECK(w.finish() == Status::Invalid);
	};
	{
		Image b = img;
		b.layers[0].channels.clear();
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels[0].bits = 65;
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels[0] = {"v", SampleType::Float, 24, false, 0};
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels[0] = {"v", SampleType::SNorm, 1, false, 0};
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels[0] = {"v", SampleType::UFloat, 12, false, 0};
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels[0].fill = 0x100;
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels.push_back({"", SampleType::Pad, 4, false, 1});
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].channels.push_back(b.layers[0].channels[0]);
		bad(b);
	}
	{
		Image b = img;
		b.layers.push_back(b.layers[0]);
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].name = "\xff";
		bad(b);
	}
	{
		Image b = img;
		b.attributes = {Attribute::u64("k", {1}), Attribute::string("k", "v")};
		bad(b);
	}
	{
		Image b = img;
		b.layers[0].attributes = {Attribute{"k", attr::F64, {1, 2, 3}}};
		bad(b);
	}
	{
		// One tile of this layer needs more bytes than a block holds.
		Image b = img;
		b.layers[0].width = 0x10000;
		b.layers[0].height = 0x10000;
		b.layers[0].tile_width = 0;
		b.layers[0].tile_height = 0;
		bad(b);
	}

	MemoryFile f;
	Writer     w(f.writer(), img, {}, f.seeker());
	CHECK(w.ok());
	const uint8_t tile[4] = {1, 2, 3, 4};
	CHECK(w.write_tile(0, 0, 0, tile, 3) == Status::Invalid);
	CHECK(w.write_tile(0, 2, 0, tile, 4) == Status::Invalid);
	CHECK(w.write_tile(1, 0, 0, tile, 4) == Status::Invalid);
	CHECK(w.write_tile(0, 0, 0, tile, 4) == Status::Ok);
	CHECK(w.write_tile(0, 0, 0, tile, 4) == Status::Invalid);
	CHECK(w.share_tile(0, 1, 0, 0, 1, 1) == Status::Invalid);
	CHECK(w.share_tile(0, 0, 0, 0, 0, 0) == Status::Invalid);
	CHECK(w.share_tile(0, 1, 0, 0, 0, 0) == Status::Ok);
	CHECK(w.write_layer(0, tile, 4) == Status::Invalid);
	CHECK(w.write_layer(3, tile, 4) == Status::Invalid);
	CHECK(w.ok());
	CHECK(w.finish() == Status::Ok);
	CHECK(w.finish() == Status::Invalid);
	CHECK(w.write_tile(0, 1, 1, tile, 4) == Status::Invalid);
	Reader r(f.bytes.data(), f.bytes.size());
	CHECK(r.ok());
	CHECK_EQ(r.tile_offset(0, 1, 0), r.tile_offset(0, 0, 0));
	CHECK_EQ(r.tile_offset(0, 0, 1), 0u);
	std::vector<uint8_t> got;
	CHECK(r.read_layer(0, got) == Status::Ok);
	CHECK(got == (std::vector<uint8_t>{1, 2, 1, 2, 3, 4, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0}));
	CHECK(r.read_tile(0, 2, 0, got) == Status::Invalid);
	CHECK(r.read_layer(1, got) == Status::Invalid);

	// A codec with no hook is an error, not a tile that is silently not compressed.
	MemoryFile    f2;
	WriterOptions opt;
	opt.codec = binpazer::codec::Zstd;
	Writer w2(f2.writer(), img, opt, f2.seeker());
	CHECK(w2.write_tile(0, 0, 0, tile, 4) == Status::Codec);
	CHECK(w2.finish() == Status::Codec);

	// An output that refuses bytes stops the writer.
	Writer w3([](const void *, size_t) { return size_t(0); }, img);
	CHECK(w3.status() == Status::Io);
}

// Builds a file around a hand-made directory payload. `tile` is the payload of one tile block at a known offset.
struct RawFile {
	std::vector<uint8_t> bytes;
	uint64_t             tile_at = 0;
};

RawFile raw_file(const std::function<std::vector<uint8_t>(uint64_t tile_at)> &directory,
                 const std::vector<uint8_t> &tile, uint16_t dir_flags = binpazer::flag::Critical,
                 uint16_t tile_flags = binpazer::flag::Critical, int directories = 1) {
	MemoryFile       f;
	binpazer::Writer w(f.writer(), kWriterGuid, "raw",
	                   {{kDirectoryTypeId, kDirectoryGuid, "ImageDirectory"}, {kTileTypeId, kTileGuid, "ImageTile"}},
	                   f.seeker());
	RawFile out;
	out.tile_at = w.offset();
	w.block(kTileTypeId, tile_flags, tile);
	for (int i = 0; i < directories; ++i) w.block(kDirectoryTypeId, dir_flags, directory(out.tile_at));
	w.write_index();
	w.end();
	out.bytes = f.bytes;
	return out;
}

Image small_image() {
	Image img;
	img.width = 2;
	img.height = 2;
	Layer l;
	l.name = "L";
	l.width = 2;
	l.height = 2;
	l.channels = {{"a", SampleType::UInt, 8, false, 0}, {"b", SampleType::UInt, 8, false, 0}};
	l.attributes = {Attribute::string("note", "hi")};
	img.layers = {l};
	img.attributes = {Attribute::u64("n", {5})};
	return img;
}

Status open_status(const std::vector<uint8_t> &bytes) {
	Reader r(bytes.data(), bytes.size());
	return r.status();
}

void test_reader_errors() {
	Image                      img = small_image();
	const std::vector<uint8_t> tile = {1, 2, 3, 4, 5, 6, 7, 8};
	auto                       good = [&](uint64_t at) { return *build_directory(img, {{at}}); };
	using Patch = std::function<void(std::vector<uint8_t> &)>;
	auto patched = [&](const Patch &patch) {
		return raw_file(
				   [&](uint64_t at) {
					   std::vector<uint8_t> d = good(at);
					   patch(d);
					   return d;
				   },
				   tile)
			.bytes;
	};
	auto u32at = [](std::vector<uint8_t> &d, size_t at, uint32_t v) { detail::put_u32(d, at, v); };

	RawFile ok = raw_file(good, tile);
	{
		Reader r(ok.bytes.data(), ok.bytes.size());
		CHECK(r.ok());
		std::vector<uint8_t> got;
		CHECK(r.read_tile(0, 0, 0, got) == Status::Ok);
		CHECK(got == tile);
	}

	// Offsets of the records of small_image() in its directory payload.
	const size_t layer = 40, file_attr = 96, chan = 112, layer_attr = 160;

	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, 0, 2); })) == Status::Version);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, 2, 9); })) == Status::Ok);
	CHECK(open_status(patched([&](auto &d) { d.resize(39); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, 32, 48); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, 34, 28); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, 36, 8); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, 16, 1000000); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, 20, 42); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, 20, 0xFFFFFFF0); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, 24, 0x10000000); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 24, 0); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 28, 0); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 32, 0); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 32, 65536); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 32, 60000); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 40, 4); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 16, 0xFFFFFFFF); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 52, 2); })) == Status::Ok);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer + 52, 1); })) == Status::Ok);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, chan + 4, 7); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, chan + 6, 0); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u16(d, chan + 6, 65); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, chan + 16, 0x100); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, file_attr + 12, 7); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, file_attr + 8, 4); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer_attr + 12, 0x7FFFFFFF); })) == Status::Format);
	// The second channel takes the name of the first one.
	CHECK(open_status(patched([&](auto &d) { u32at(d, chan + 24, detail::get_u32(d.data() + chan)); })) == Status::Format);
	// The regions of arrays overlap: the layer attributes sit on the channel records.
	CHECK(open_status(patched([&](auto &d) {
			  u32at(d, layer + 48, chan);
			  u32at(d, layer + 44, 3);
		  })) == Status::Format);

	size_t name_at = detail::get_u32(good(8).data() + layer);
	CHECK(name_at != 0);
	CHECK(open_status(patched([&](auto &d) { d[name_at + 4] = 0xFF; })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { d[name_at + 5] = 1; })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, name_at, 0xFFFFFF00); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer, 2); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer, uint32_t(d.size()) & ~3u); })) == Status::Format);
	// A name offset of a value of zero is the empty name.
	CHECK(open_status(patched([&](auto &d) { u32at(d, layer, 0); })) == Status::Ok);
	// The fill of a pad channel is ignored.
	{
		std::vector<uint8_t> f = patched([&](auto &d) {
			detail::put_u16(d, chan + 4, 0);
			detail::put_u64(d, chan + 16, 0x55);
		});
		Reader r(f.data(), f.size());
		CHECK(r.ok());
		CHECK(r.ok() && r.image().layers[0].channels[0].fill == 0);
	}
	// An attribute with an unknown type stays as bytes.
	{
		std::vector<uint8_t> f = patched([&](auto &d) { u32at(d, layer_attr + 4, 77); });
		Reader               r(f.data(), f.size());
		CHECK(r.ok());
		CHECK(r.ok() && r.image().layers[0].attributes[0].type == 77 && r.image().layers[0].attributes[0].value.size() == 2);
	}

	size_t tiles_at = detail::get_u32(good(8).data() + layer + 40);
	auto   tile_status = [&](const std::vector<uint8_t> &bytes) {
        Reader r(bytes.data(), bytes.size());
        if (!r.ok()) return r.status();
        std::vector<uint8_t> got;
        Status               first = r.read_tile(0, 0, 0, got);
        // A failed tile read leaves the reader usable.
        CHECK(r.ok());
        CHECK(r.read_tile(0, 0, 0, got) == first);
        return first;
	};
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, 12); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, 1); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, detail::get_u64(d.data() + tiles_at) | 3); })) == Status::Format);
	CHECK(tile_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, detail::get_u64(d.data() + tiles_at) | 1); })) == Status::Format);
	CHECK(tile_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, detail::get_u64(d.data() + tiles_at) | 2); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, 1 << 20); })) == Status::Format);
	CHECK(open_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, uint64_t(1) << 60); })) == Status::Format);
	// The entry names the directory block and not a tile block.
	CHECK(tile_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, detail::get_u64(d.data() + tiles_at) + 16); })) ==
	      Status::Format);
	// The entry names the Block Type Table.
	CHECK(tile_status(patched([&](auto &d) { detail::put_u64(d, tiles_at, 80); })) == Status::Format);
	CHECK(tile_status(raw_file(good, {1, 2, 3}).bytes) == Status::Format);
	CHECK(tile_status(raw_file(good, std::vector<uint8_t>(4096, 0), binpazer::flag::Critical,
	                           binpazer::flag::Critical | binpazer::flag::LargeMode)
	                      .bytes) == Status::Format);
	// An absent tile reads as the fill.
	{
		Image filled = img;
		filled.layers[0].channels[1].fill = 0xEE;
		RawFile              f = raw_file([&](uint64_t) { return *build_directory(filled, {{0}}); }, tile);
		Reader               r(f.bytes.data(), f.bytes.size());
		std::vector<uint8_t> got;
		CHECK(r.read_tile(0, 0, 0, got) == Status::Ok);
		CHECK(got == (std::vector<uint8_t>{0, 0xEE, 0, 0xEE, 0, 0xEE, 0, 0xEE}));
	}

	CHECK(open_status(raw_file(good, tile, binpazer::flag::Critical, binpazer::flag::Critical, 2).bytes) == Status::Format);
	CHECK(open_status(raw_file(good, tile, binpazer::flag::Critical, binpazer::flag::Critical, 0).bytes) == Status::Format);
	CHECK(open_status(raw_file(good, tile, binpazer::flag::Critical | binpazer::flag::Compressed).bytes) == Status::Format);

	// A checksum error is reported as one.
	{
		RawFile f = raw_file(good, tile, binpazer::flag::Critical | binpazer::flag::HasCrc,
		                     binpazer::flag::Critical | binpazer::flag::HasCrc);
		CHECK(tile_status(f.bytes) == Status::Ok);
		std::vector<uint8_t> broken = f.bytes;
		broken[size_t(f.tile_at) + 9] ^= 0x40;
		CHECK(tile_status(broken) == Status::Crc);
		broken = f.bytes;
		broken[broken.size() - 16 - 48 - 60] ^= 0x01;
		CHECK(open_status(broken) == Status::Crc);
	}

	// Stored tiles with a bad envelope.
	{
		auto stored_file = [&](uint64_t claimed, std::vector<uint8_t> body, uint16_t codec) {
			MemoryFile       f;
			binpazer::Writer w(f.writer(), kWriterGuid, "raw",
			                   {{kDirectoryTypeId, kDirectoryGuid, "ImageDirectory"}, {kTileTypeId, kTileGuid, "ImageTile"}},
			                   f.seeker());
			uint64_t at = w.offset();
			w.compressed_block(kTileTypeId, binpazer::flag::Critical, codec, body.data(), body.size(), claimed);
			w.block(kDirectoryTypeId, binpazer::flag::Critical, good(at));
			w.write_index();
			w.end();
			return f.bytes;
		};
		CHECK(tile_status(stored_file(8, tile, binpazer::codec::Stored)) == Status::Ok);
		CHECK(tile_status(stored_file(9, tile, binpazer::codec::Stored)) == Status::Format);
		CHECK(tile_status(stored_file(8, {1, 2, 3}, binpazer::codec::Stored)) == Status::Format);
		CHECK(tile_status(stored_file(8, tile, binpazer::codec::Zstd)) == Status::Codec);
		ReaderOptions opt;
		opt.codecs.decompress = [](const binpazer::Compression &, const void *, void *, uint64_t) { return false; };
		std::vector<uint8_t> f = stored_file(8, tile, binpazer::codec::Zstd);
		Reader               r(f.data(), f.size(), opt);
		std::vector<uint8_t> got;
		CHECK(r.read_tile(0, 0, 0, got) == Status::Format);
	}

	// Files that are not images.
	CHECK(open_status({}) == Status::Io);
	CHECK(open_status(std::vector<uint8_t>(600, 0x41)) == Status::NotImage);
	{
		MemoryFile       f;
		binpazer::Writer w(f.writer(), kWriterGuid, "raw", {{1, binpazer::block_type_table_guid(), "x"}}, f.seeker());
		w.write_index();
		w.end();
		CHECK(open_status(f.bytes) == Status::NotImage);
		MemoryFile       g;
		binpazer::Writer w2(g.writer(), kWriterGuid, "raw", {{1, kDirectoryGuid, "ImageDirectory"}}, g.seeker());
		w2.write_index();
		w2.end();
		CHECK(open_status(g.bytes) == Status::Format);
		MemoryFile       a;
		binpazer::Writer w3(binpazer::appendable, a.writer(), kWriterGuid, "raw",
		                    {{kDirectoryTypeId, kDirectoryGuid, "ImageDirectory"}, {kTileTypeId, kTileGuid, "ImageTile"}},
		                    a.seeker());
		w3.end();
		CHECK(open_status(a.bytes) == Status::Format);
	}
	Reader no_seek([](void *, size_t) { return size_t(0); }, {});
	CHECK(no_seek.status() == Status::Invalid);

	// The allocation limit holds for the directory, a tile and a layer.
	{
		Image big;
		Layer l;
		l.name = "big";
		l.width = 60000;
		l.height = 60000;
		l.tile_width = 30000;
		l.tile_height = 30000;
		l.channels = {{"v", SampleType::UInt, 1, false, 1}};
		big.layers = {l};
		MemoryFile f;
		Writer     w(f.writer(), big, {}, f.seeker());
		CHECK(w.finish() == Status::Ok);
		ReaderOptions opt;
		opt.max_alloc = 1 << 20;
		Reader r(f.bytes.data(), f.bytes.size(), opt);
		CHECK(r.ok());
		std::vector<uint8_t> got;
		CHECK(r.read_tile(0, 0, 0, got) == Status::Limit);
		CHECK(r.read_layer(0, got) == Status::Limit);
		opt.max_alloc = 64;
		Reader tiny(f.bytes.data(), f.bytes.size(), opt);
		CHECK(tiny.status() == Status::Limit);
	}
}

// The predict filter, written again from SPEC.md with no short path. `force` selects a predictor, or the lowest cost.
std::vector<uint8_t> naive_predict(const Layer &l, const Grid &g, const uint8_t *data, int force) {
	uint32_t             w = g.width(), h = g.height();
	std::vector<uint8_t> out;
	for (size_t ci = 0; ci < l.channels.size(); ++ci) {
		const Channel &ch = l.channels[ci];
		if (ch.type == SampleType::Pad) continue;
		unsigned              n = ch.bits, full = n / 8, rem = n % 8;
		uint64_t              mask = bit_mask(n), top = uint64_t(1) << (n - 1);
		std::vector<uint64_t> key(size_t(w) * h);
		for (uint32_t y = 0; y < h; ++y) {
			for (uint32_t x = 0; x < w; ++x) {
				uint64_t raw = g.get(data, ci, x, y);
				if (ch.type == SampleType::Float) raw = (raw & top) ? (raw ^ mask) : (raw | top);
				if (ch.type == SampleType::SInt || ch.type == SampleType::SNorm) raw ^= top;
				key[size_t(y) * w + x] = raw;
			}
		}
		auto coded_with = [&](int p) {
			std::vector<uint64_t> coded(key.size());
			for (uint32_t y = 0; y < h; ++y) {
				for (uint32_t x = 0; x < w; ++x) {
					uint64_t a = 0, b = 0, c = 0;
					if (y == 0 && x > 0) a = b = c = key[x - 1];
					if (y > 0 && x == 0) a = b = c = key[size_t(y - 1) * w];
					if (y > 0 && x > 0) {
						a = key[size_t(y) * w + x - 1];
						b = key[size_t(y - 1) * w + x];
						c = key[size_t(y - 1) * w + x - 1];
					}
					uint64_t pred = 0;
					if (p == 1) pred = a;
					if (p == 2) pred = b;
					if (p == 3) {
						if (c >= std::max(a, b))
							pred = std::min(a, b);
						else if (c <= std::min(a, b))
							pred = std::max(a, b);
						else
							pred = (a + b - c) & mask;
					}
					int64_t s = sign_extend((key[size_t(y) * w + x] - pred) & mask, n);
					coded[size_t(y) * w + x] = (s >= 0 ? uint64_t(s) * 2 : (uint64_t(0) - uint64_t(s)) * 2 - 1) & mask;
				}
			}
			return coded;
		};
		// Each row takes its own predictor.
		std::vector<uint64_t> all[4] = {coded_with(0), coded_with(1), coded_with(2), coded_with(3)};
		std::vector<uint64_t> coded(key.size());
		for (uint32_t y = 0; y < h; ++y) {
			int best = force;
			if (best < 0) {
				uint64_t best_cost = ~uint64_t(0);
				for (int p = 0; p < 4; ++p) {
					uint64_t cost = 0;
					for (uint32_t x = 0; x < w; ++x)
						for (uint64_t v = all[p][size_t(y) * w + x]; v; v >>= 1) ++cost;
					if (cost < best_cost) {
						best_cost = cost;
						best = p;
					}
				}
			}
			out.push_back(uint8_t(best));
			for (uint32_t x = 0; x < w; ++x) coded[size_t(y) * w + x] = all[best][size_t(y) * w + x];
		}
		for (unsigned k = 0; k < full; ++k)
			for (uint64_t v : coded) out.push_back(uint8_t(v >> (8 * k)));
		if (rem) {
			size_t row_bytes = (size_t(w) * rem + 7) / 8;
			for (uint32_t y = 0; y < h; ++y) {
				std::vector<uint8_t> row(row_bytes);
				for (uint32_t x = 0; x < w; ++x)
					for (unsigned i = 0; i < rem; ++i)
						if ((coded[size_t(y) * w + x] >> (8 * full + i)) & 1) row[(x * rem + i) / 8] |= uint8_t(1u << ((x * rem + i) % 8));
				out.insert(out.end(), row.begin(), row.end());
			}
		}
	}
	return out;
}

void test_predict() {
	// The key of a sample grows with its value.
	Channel f32{"", SampleType::Float, 32, false, 0}, s9{"", SampleType::SInt, 9, false, 0};
	const double ascending[] = {-INFINITY, -1e30, -2.5, -1.0, -1e-30, -0.0, 0.0, 1e-30, 1.0, 2.5, 1e30, INFINITY};
	for (size_t i = 0; i + 1 < sizeof ascending / sizeof ascending[0]; ++i) {
		uint64_t lo = detail::order_key(f32.type, 32, from_double(f32, ascending[i]));
		uint64_t hi = detail::order_key(f32.type, 32, from_double(f32, ascending[i + 1]));
		CHECK(lo < hi);
		CHECK_EQ(detail::order_raw(f32.type, 32, lo), from_double(f32, ascending[i]));
	}
	for (int v = -256; v < 255; ++v) {
		uint64_t lo = detail::order_key(s9.type, 9, from_double(s9, v)), hi = detail::order_key(s9.type, 9, from_double(s9, v + 1));
		CHECK(lo < hi);
		CHECK_EQ(detail::order_raw(s9.type, 9, lo), from_double(s9, v));
	}

	// The filter equals the naive one for each kind of content, and each predictor decodes.
	Rng  rng{5};
	bool chosen[4] = {false, false, false, false};
	for (int round = 0; round < 240; ++round) {
		Layer l = random_layer(rng, false);
		l.filter = Filter::Predict;
		Grid                 g(l, l.width, l.height);
		std::vector<uint8_t> data(size_t(g.size()));
		int                  mode = round % 4;
		for (uint32_t y = 0; y < l.height; ++y) {
			for (uint32_t x = 0; x < l.width; ++x) {
				for (size_t c = 0; c < l.channels.size(); ++c) {
					const Channel &ch = l.channels[c];
					if (ch.type == SampleType::Pad) continue;
					// Noise, then a ramp along each axis, then a plane with a step in it.
					uint64_t v = rng.next();
					if (mode == 1) v = uint64_t(x) * 3 + (y * 7919u) % 5;
					if (mode == 2) v = uint64_t(y) * 5 + (x * 104729u) % 3;
					if (mode == 3) v = uint64_t(x) * 2 + uint64_t(y) * 3 + (x > l.width / 2 ? 40 : 0);
					g.set(data.data(), c, x, y, v & bit_mask(ch.bits));
				}
			}
		}
		std::vector<uint8_t> enc = predict_encode(l, g, data.data());
		CHECK_EQ(enc.size(), predict_size(l, l.width, l.height));
		if (enc != naive_predict(l, g, data.data(), -1)) {
			CHECK(!"predict_encode differs from the naive filter");
			return;
		}
		if (l.channels[0].type != SampleType::Pad)
			for (uint32_t y = 0; y < l.height; ++y) chosen[enc[y] & 3] = true;
		for (int p = 0; p < 4; ++p) {
			std::vector<uint8_t> forced = naive_predict(l, g, data.data(), p), back(data.size());
			if (!predict_decode(l, g, forced.data(), forced.size(), back.data()) || back != data) {
				CHECK(!"predict_decode does not invert a predictor");
				return;
			}
		}
		std::vector<uint8_t> back(data.size());
		CHECK(!predict_decode(l, g, enc.data(), enc.size() - 1, back.data()));
		if (!enc.empty()) {
			enc[0] = 4;
			CHECK(!predict_decode(l, g, enc.data(), enc.size(), back.data()));
		}
	}
	CHECK(chosen[0] && chosen[1] && chosen[2] && chosen[3]);

	// A file with a predictor outside the list is refused at the tile, and a wrong filtered length too.
	Image img;
	Layer l;
	l.name = "p";
	l.width = 4;
	l.height = 3;
	l.channels = {{"v", SampleType::UInt, 12, false, 0}, {"", SampleType::Pad, 4, false, 0}};
	img.layers = {l};
	MemoryFile    f;
	WriterOptions opt;
	opt.crc = false;
	opt.codec = binpazer::codec::Stored;
	Writer               w(f.writer(), img, opt, f.seeker());
	std::vector<uint8_t> data(size_t(Grid(l, 4, 3).size()), 0xFF);
	CHECK(w.write_layer(0, data.data(), data.size()) == Status::Ok);
	CHECK(w.finish() == Status::Ok);
	{
		Reader               r(f.bytes.data(), f.bytes.size());
		CHECK(r.tile_filter(0, 0, 0) == Filter::Predict);
		std::vector<uint8_t> got;
		CHECK(r.read_layer(0, got) == Status::Ok);
		for (size_t i = 0; i < got.size(); i += 2) CHECK(got[i] == 0xFF && got[i + 1] == 0x0F);
		std::vector<uint8_t> bad = f.bytes;
		bad[size_t(r.tile_offset(0, 0, 0)) + 8 + 16] = 9;
		Reader broken(bad.data(), bad.size());
		CHECK(broken.read_layer(0, got) == Status::Format);
	}

	// Auto gives no filter when the tiles get no codec, and a layer can ask for one all the same.
	Image two = img;
	two.layers.push_back(l);
	two.layers[1].name = "q";
	two.layers[1].filter = Filter::Predict;
	MemoryFile g2;
	Writer     w2(g2.writer(), two, {}, g2.seeker());
	CHECK(w2.write_layer(0, data.data(), data.size()) == Status::Ok);
	CHECK(w2.write_layer(1, data.data(), data.size()) == Status::Ok);
	CHECK(w2.share_tile(1, 0, 0, 0, 0, 0) == Status::Invalid);
	CHECK(w2.finish() == Status::Ok);
	CHECK(w2.tile_filter(0, 0, 0) == Filter::None);
	CHECK(w2.tile_filter(1, 0, 0) == Filter::Predict);
	Reader               r2(g2.bytes.data(), g2.bytes.size());
	std::vector<uint8_t> plain, filtered;
	CHECK(r2.read_layer(0, plain) == Status::Ok);
	CHECK(r2.read_layer(1, filtered) == Status::Ok);
	CHECK(plain == data);
	CHECK(filtered.size() == data.size() && filtered[0] == 0xFF && filtered[1] == 0x0F);

	// A layer with no pixels and a huge extent costs no time.
	Image thin;
	Layer t;
	t.name = "thin";
	t.height = 0xFFFFFFFFu;
	t.tile_height = 1;
	t.channels = {{"v", SampleType::UInt, 8, false, 0}};
	thin.layers = {t};
	MemoryFile tf;
	Writer     tw(tf.writer(), thin, {}, tf.seeker());
	CHECK(tw.write_layer(0, nullptr, 0) == Status::Ok);
	CHECK(tw.finish() == Status::Ok);
	Reader               tr(tf.bytes.data(), tf.bytes.size());
	std::vector<uint8_t> none;
	CHECK(tr.read_layer(0, none) == Status::Ok);
	CHECK(none.empty());
}

// No prefix of a file and no single damaged byte makes the reader read out of bounds. The sanitizer build proves it.
void test_damage() {
	for (int crc = 0; crc < 2; ++crc) {
		Image         img = fixture::sample_image();
		MemoryFile    file;
		WriterOptions opt;
		opt.crc = crc == 1;
		// The second round has the predict filter in a `stored` envelope.
		opt.codec = crc == 1 ? uint16_t(binpazer::codec::Stored) : uint16_t(0);
		Writer w(file.writer(), img, opt, file.seeker());
		for (size_t li = 0; li < img.layers.size(); ++li) {
			if (li == fixture::kAliasLayer) continue;
			std::vector<uint8_t> d = fixture::layer_data(img, li);
			w.write_layer(li, d.data(), d.size(), li == fixture::kHdrLayer);
		}
		CHECK(w.finish() == Status::Ok);
		const std::vector<uint8_t> &good = file.bytes;
		ReaderOptions               ropt;
		ropt.max_alloc = 1 << 16;
		auto read_all = [&](const std::vector<uint8_t> &bytes) {
			Reader r(bytes.data(), bytes.size(), ropt);
			if (!r.ok()) return false;
			bool                 all = true;
			std::vector<uint8_t> out;
			for (size_t li = 0; li < r.image().layers.size(); ++li) all = (r.read_layer(li, out) == Status::Ok) && all;
			return all;
		};
		CHECK(read_all(good));
		for (size_t n = 0; n < good.size(); ++n) {
			std::vector<uint8_t> cut(good.begin(), good.begin() + n);
			if (read_all(cut)) {
				CHECK(!"a truncated file read without an error");
				break;
			}
		}
		Rng    rng{uint64_t(4 + crc)};
		size_t survived = 0;
		for (int round = 0; round < 6000; ++round) {
			std::vector<uint8_t> bad = good;
			size_t               at = size_t(rng.below(bad.size()));
			bad[at] ^= uint8_t(1u << rng.below(8));
			if (read_all(bad)) ++survived;
		}
		// With a CRC on each block, only damage outside the checked bytes goes unseen.
		if (crc == 1) CHECK(survived < 1500);
	}
}

void test_rans() {
	// 1. Round-trip every sample type and widths 1..64, planar & interleaved, edge sizes & multi-block tiles.
	Rng rng{42};
	for (int round = 0; round < 120; ++round) {
		Layer l = random_layer(rng, false);
		l.filter = Filter::Rans;
		// Mix tiny, odd, exact-16, and multi-block sizes.
		if (round % 5 == 0) {
			l.width = 1;
			l.height = 1;
		} else if (round % 5 == 1) {
			l.width = 17;
			l.height = 13;
		} else if (round % 5 == 2) {
			l.width = 35;
			l.height = 33;
		}
		l.tile_width = l.width;
		l.tile_height = l.height;
		Grid                 g(l, l.width, l.height);
		std::vector<uint8_t> data(size_t(g.size()), 0);
		int                  mode = round % 5;
		for (uint32_t y = 0; y < l.height; ++y) {
			for (uint32_t x = 0; x < l.width; ++x) {
				uint64_t base = uint64_t(x) * 3 + uint64_t(y) * 5;
				for (size_t c = 0; c < l.channels.size(); ++c) {
					const Channel &ch = l.channels[c];
					if (ch.type == SampleType::Pad) continue;
					uint64_t v = 0;
					if (mode == 0) v = 0;                                       // all-uncoded blocks
					else if (mode == 1) v = 0x5555555555555555ull;              // constant non-zero
					else if (mode == 2) v = base + uint64_t(c) * 2;             // smooth + cross-channel correlated
					else if (mode == 3) v = (x > l.width / 2 ? base * 7 : 12);  // mixed coded / uncoded blocks
					else v = rng.next();                                        // full random noise
					g.set(data.data(), c, x, y, v & bit_mask(ch.bits));
				}
			}
		}
		std::vector<uint8_t> enc = rans_encode(l, g, data.data());
		std::vector<uint8_t> back(data.size(), 0);
		CHECK(rans_decode(l, g, enc.data(), enc.size(), back.data()));
		CHECK(back == data);

		// Truncation, bad flags, trailing byte must fail cleanly.
		if (!enc.empty()) {
			std::vector<uint8_t> out(data.size(), 0);
			CHECK(!rans_decode(l, g, enc.data(), enc.size() - 1, out.data()));
			std::vector<uint8_t> bad = enc;
			bad[0] = 1;
			CHECK(!rans_decode(l, g, bad.data(), bad.size(), out.data()));
			bad = enc;
			bad.push_back(0);
			CHECK(!rans_decode(l, g, bad.data(), bad.size(), out.data()));
		}
	}

	// 2. Explicit coverage of all GPU/scientific channel types (1b, 5/6/5, 10b unorm/ufloat, 11b ufloat, 16f, s16, f32, f64)
	//    via Writer/Reader with NO external codec (codec == 0), verifying version_minor == 1 and compression ratio.
	{
		Image img;
		img.width = 48;
		img.height = 40;

		Layer rgba;
		rgba.name = "hdr";
		rgba.width = 48;
		rgba.height = 40;
		rgba.tile_width = 32;
		rgba.tile_height = 32;
		rgba.filter = Filter::Rans;
		rgba.channels = {
			{"R", SampleType::Float, 16, false, 0},
			{"G", SampleType::Float, 16, false, 0},
			{"B", SampleType::Float, 16, false, 0},
			{"A", SampleType::Float, 16, false, from_double({"", SampleType::Float, 16, false, 0}, 1.0)},
		};

		Layer mixed;
		mixed.name = "mixed";
		mixed.width = 48;
		mixed.height = 40;
		mixed.planar = true;
		mixed.filter = Filter::Rans;
		mixed.channels = {
			{"mask", SampleType::UInt, 1, false, 0},
			{"p", SampleType::Pad, 7, false, 0},
			{"u10", SampleType::UNorm, 10, false, 0},
			{"uf10", SampleType::UFloat, 10, false, 0},
			{"uf11", SampleType::UFloat, 11, false, 0},
			{"s16", SampleType::SInt, 16, false, 0},
			{"depth", SampleType::Float, 32, false, 0},
			{"d64", SampleType::Float, 64, false, 0},
			{"u48", SampleType::UInt, 48, false, 0},
		};

		Layer pad_only;
		pad_only.name = "pads";
		pad_only.width = 12;
		pad_only.height = 9;
		pad_only.filter = Filter::Rans;
		pad_only.channels = {{"", SampleType::Pad, 8, false, 0}};

		// Compatible layer (planar vs interleaved, same non-pad channels) for share_tile.
		Layer rgba_planar = rgba;
		rgba_planar.name = "hdr_planar";
		rgba_planar.planar = true;

		// Incompatible layer (different bit width) for share_tile rejection.
		Layer wrong = rgba;
		wrong.name = "wrong";
		wrong.channels[0].bits = 32;

		img.layers = {rgba, mixed, pad_only, rgba_planar, wrong};

		Grid                 g0(rgba, rgba.width, rgba.height);
		std::vector<uint8_t> d0(size_t(g0.size()), 0);
		for (uint32_t y = 0; y < rgba.height; ++y) {
			for (uint32_t x = 0; x < rgba.width; ++x) {
				double base = 0.05 + 0.01 * double(x) + 0.008 * double(y);
				g0.set(d0.data(), 0, x, y, from_double(rgba.channels[0], base));
				g0.set(d0.data(), 1, x, y, from_double(rgba.channels[1], base * 1.05 + 0.01));
				g0.set(d0.data(), 2, x, y, from_double(rgba.channels[2], base * 0.95 + 0.02));
				g0.set(d0.data(), 3, x, y, from_double(rgba.channels[3], 1.0));
			}
		}

		Grid                 g1(mixed, mixed.width, mixed.height);
		std::vector<uint8_t> d1(size_t(g1.size()), 0);
		for (uint32_t y = 0; y < mixed.height; ++y) {
			for (uint32_t x = 0; x < mixed.width; ++x) {
				g1.set(d1.data(), 0, x, y, ((x / 4 + y / 4) & 1));
				g1.set(d1.data(), 2, x, y, (x * 13 + y * 7) & 1023u);
				g1.set(d1.data(), 3, x, y, from_double(mixed.channels[3], 0.1 * double(x + 1)));
				g1.set(d1.data(), 4, x, y, from_double(mixed.channels[4], 0.2 * double(y + 1)));
				g1.set(d1.data(), 5, x, y, uint64_t(int64_t(int(x) * 40 - int(y) * 30 - 500)) & 0xFFFFu);
				g1.set(d1.data(), 6, x, y, from_double(mixed.channels[6], 0.01 * double(x) + 0.005 * double(y) - 1.5));
				g1.set(d1.data(), 7, x, y, from_double(mixed.channels[7], double(x) * 0.125 - double(y) * 0.25));
				g1.set(d1.data(), 8, x, y, (uint64_t(x) << 20) + uint64_t(y) * 1000u);
			}
		}

		Grid                 g2(pad_only, pad_only.width, pad_only.height);
		std::vector<uint8_t> d2(size_t(g2.size()), 0);

		MemoryFile f;
		Writer     w(f.writer(), img, {}, f.seeker());
		CHECK(w.write_layer(0, d0.data(), d0.size()) == Status::Ok);
		CHECK(w.write_layer(1, d1.data(), d1.size()) == Status::Ok);
		CHECK(w.write_layer(2, d2.data(), d2.size()) == Status::Ok);
		// Share every tile of rgba into rgba_planar (planar vs interleaved with same non-pad channels).
		for (uint32_t ty = 0; ty < tiles_y(w.image().layers[0]); ++ty)
			for (uint32_t tx = 0; tx < tiles_x(w.image().layers[0]); ++tx)
				CHECK(w.share_tile(3, tx, ty, 0, tx, ty) == Status::Ok);
		// Reject incompatible share_tile (different channel width or different tile size).
		CHECK(w.share_tile(4, 0, 0, 0, 0, 0) == Status::Invalid);
		CHECK(w.share_tile(3, 1, 0, 0, 0, 0) == Status::Invalid);
		CHECK(w.finish() == Status::Ok);

		Reader r(f.bytes.data(), f.bytes.size());
		CHECK(r.ok());
		// Directory version_minor must be 1 because Filter::Rans tiles were written.
		CHECK_EQ(detail::get_u16(f.bytes.data() + size_t(r.directory_offset()) + 2), kVersionMinorRans);
		CHECK(r.tile_filter(0, 0, 0) == Filter::Rans);
		CHECK(r.tile_filter(1, 0, 0) == Filter::Rans);
		CHECK(r.tile_filter(2, 0, 0) == Filter::Rans);
		CHECK(r.tile_filter(3, 0, 0) == Filter::Rans);

		std::vector<uint8_t> out0, out1, out2, out3;
		CHECK(r.read_layer(0, out0) == Status::Ok && out0 == d0);
		CHECK(r.read_layer(1, out1) == Status::Ok && out1 == d1);
		CHECK(r.read_layer(2, out2) == Status::Ok && out2 == d2);
		CHECK(r.read_layer(3, out3) == Status::Ok);
		// Verify planar shared layer decoded the exact same samples as interleaved layer 0.
		Grid g3(rgba_planar, rgba_planar.width, rgba_planar.height);
		for (uint32_t y = 0; y < rgba.height; ++y)
			for (uint32_t x = 0; x < rgba.width; ++x)
				for (size_t c = 0; c < 4; ++c) CHECK_EQ(g3.get(out3.data(), c, x, y), g0.get(d0.data(), c, x, y));

		// Smooth HDR+G-buffer data must compress well without any external codec!
		CHECK(f.bytes.size() < (d0.size() + d1.size()) / 2);

		// max_alloc rejects a rans tile whose working memory exceeds the limit, leaving reader usable.
		ReaderOptions lim;
		lim.max_alloc = 100 * 1024; // smaller than mixed's 9-plane table working memory (9 * 64 KiB)
		Reader               rl(f.bytes.data(), f.bytes.size(), lim);
		std::vector<uint8_t> tmp;
		CHECK(rl.ok());
		CHECK(rl.read_tile(1, 0, 0, tmp) == Status::Limit);
		CHECK(rl.read_tile(2, 0, 0, tmp) == Status::Ok);
	}

	// 3. Fuzz damaged Filter::Rans payloads (no CRC) so every corrupt input fails safely without OOB reads.
	{
		Image img;
		Layer l;
		l.name = "fuzz";
		l.width = 20;
		l.height = 18;
		l.filter = Filter::Rans;
		l.channels = {{"R", SampleType::Float, 16, false, 0}, {"G", SampleType::Float, 16, false, 0}};
		img.layers = {l};
		Grid                 g(l, l.width, l.height);
		std::vector<uint8_t> data(size_t(g.size()), 0);
		for (uint32_t y = 0; y < l.height; ++y)
			for (uint32_t x = 0; x < l.width; ++x) {
				g.set(data.data(), 0, x, y, from_double(l.channels[0], 0.1 * double(x) + 0.05 * double(y)));
				g.set(data.data(), 1, x, y, from_double(l.channels[1], 0.1 * double(x) + 0.07 * double(y)));
			}
		MemoryFile    f;
		WriterOptions opt;
		opt.crc = false;
		Writer w(f.writer(), img, opt, f.seeker());
		CHECK(w.write_layer(0, data.data(), data.size()) == Status::Ok);
		CHECK(w.finish() == Status::Ok);
		std::vector<uint8_t> enc = rans_encode(l, g, data.data());
		std::vector<uint8_t> out(data.size(), 0);
		for (size_t i = 0; i < enc.size(); ++i) {
			std::vector<uint8_t> bad = enc;
			bad[i] ^= 0x55;
			(void)rans_decode(l, g, bad.data(), bad.size(), out.data());
		}
		// Corrupt payload inside file and ensure reader rejects or recovers cleanly.
		Reader               probe(f.bytes.data(), f.bytes.size());
		uint64_t             off = probe.tile_offset(0, 0, 0);
		std::vector<uint8_t> bad_file = f.bytes;
		bad_file[size_t(off) + 8] = 0x7F; // bad flags byte
		Reader               rb(bad_file.data(), bad_file.size());
		std::vector<uint8_t> got;
		CHECK(rb.read_tile(0, 0, 0, got) == Status::Format);
		CHECK(rb.ok());
	}
}

} // namespace

int main(int argc, char **argv) {
	std::string dir = argc > 1 ? argv[1] : "../testdata";
	test_bits();
	test_grid();
	test_values();
	test_example(dir);
	test_sample(dir);
	test_random_round_trips();
	test_writer_errors();
	test_reader_errors();
	test_predict();
	test_rans();
	test_damage();
	return finish_tests("refimg core");
}
