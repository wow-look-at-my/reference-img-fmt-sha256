// The recipe of the shared fixtures in testdata/. The Go tests and the GPU tests
// build the same images, so a change here changes every implementation.
#ifndef IMGPAZER_FIXTURE_HPP
#define IMGPAZER_FIXTURE_HPP

#include "imgpazer.hpp"

namespace fixture {

inline uint64_t splitmix64(uint64_t x) {
	x += 0x9E3779B97F4A7C15ull;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
	return x ^ (x >> 31);
}

// The raw sample of a fixture pixel.
inline uint64_t sample(const imgpazer::Channel &c, size_t layer, size_t channel, uint32_t x, uint32_t y) {
	if (c.type == imgpazer::SampleType::Pad) return 0;
	uint64_t key = (uint64_t(layer) << 48) | (uint64_t(channel) << 32) | (uint64_t(y) << 16) | x;
	return splitmix64(key) & imgpazer::bit_mask(c.bits);
}

inline imgpazer::Image sample_image() {
	using namespace imgpazer;
	using T = SampleType;
	Image img;
	img.width = 16;
	img.height = 12;
	img.attributes = {
		Attribute::string("title", "imgpazer sample"),
		Attribute::f64("gamma", {2.2}),
		Attribute::u64("frame", {7}),
		Attribute::i64("offset", {-3, 4}),
		Attribute::bytes("blob", {1, 2, 3, 4, 5}),
	};

	Layer color;
	color.name = "color";
	color.width = 16;
	color.height = 12;
	color.tile_width = 8;
	color.tile_height = 8;
	color.channels = {
		{"R", T::UNorm, 8, true, 0},
		{"G", T::UNorm, 8, true, 0},
		{"B", T::UNorm, 8, true, 0},
		{"A", T::UNorm, 8, false, 0},
	};
	color.attributes = {Attribute::string("space", "sRGB")};

	Layer depth;
	depth.name = "depth";
	depth.width = 16;
	depth.height = 12;
	depth.channels = {{"Z", T::Float, 32, false, 0}};

	Layer mask;
	mask.name = "mask";
	mask.x = 4;
	mask.y = 2;
	mask.width = 7;
	mask.height = 5;
	mask.channels = {{"m", T::UInt, 1, false, 0}};

	Layer packed;
	packed.name = "packed";
	packed.x = -2;
	packed.y = -1;
	packed.width = 5;
	packed.height = 3;
	packed.channels = {
		{"B", T::UNorm, 5, false, 0},
		{"G", T::UNorm, 6, false, 0},
		{"R", T::UNorm, 5, false, 0},
	};

	Layer hdr;
	hdr.name = "hdr";
	hdr.x = 1;
	hdr.y = 1;
	hdr.width = 10;
	hdr.height = 9;
	hdr.tile_width = 4;
	hdr.tile_height = 4;
	hdr.planar = true;
	hdr.channels = {
		{"R", T::Float, 16, false, 0x3C00},
		{"G", T::Float, 16, false, 0},
		{"B", T::Float, 16, false, 0},
		{"id", T::UInt, 12, false, 0xABC},
		{"", T::Pad, 4, false, 0},
	};

	Layer wide;
	wide.name = "wide";
	wide.width = 3;
	wide.height = 2;
	wide.channels = {
		{"u", T::UInt, 64, false, 0},
		{"s", T::SInt, 33, false, 0},
		{"d", T::Float, 64, false, 0},
		{"n", T::SNorm, 7, false, 0},
		{"f11", T::UFloat, 11, false, 0},
		{"f10", T::UFloat, 10, false, 0},
		{"b", T::UInt, 1, false, 0},
	};

	Layer empty;
	empty.name = "empty";
	empty.channels = {{"x", T::UInt, 8, false, 0}};

	Layer alias = mask;
	alias.name = "alias";
	alias.x = 0;
	alias.y = 0;

	// Most of each pixel is unused, so the predict filter gives the smaller tile with any codec.
	Layer padded;
	padded.name = "padded";
	padded.width = 6;
	padded.height = 4;
	padded.channels = {{"v", T::UInt, 12, false, 0}, {"", T::Pad, 20, false, 0}};

	img.layers = {color, depth, mask, packed, hdr, wide, empty, alias, padded};
	return img;
}

inline constexpr size_t kHdrLayer = 4;
inline constexpr size_t kMaskLayer = 2;
inline constexpr size_t kAliasLayer = 7;

// The packed data of a whole fixture layer. In `hdr`, each tile with an odd tx + ty holds only the fill.
inline std::vector<uint8_t> layer_data(const imgpazer::Image &img, size_t li) {
	using namespace imgpazer;
	const Layer         &l = img.layers[li];
	size_t               src = li == kAliasLayer ? kMaskLayer : li;
	Grid                 g(l, l.width, l.height);
	std::vector<uint8_t> data(size_t(g.size()));
	for (uint32_t y = 0; y < l.height; ++y) {
		for (uint32_t x = 0; x < l.width; ++x) {
			bool fill = li == kHdrLayer && ((x / imgpazer::tile_width(l) + y / imgpazer::tile_height(l)) & 1);
			for (size_t c = 0; c < l.channels.size(); ++c)
				g.set(data.data(), c, x, y, fill ? l.channels[c].fill : sample(l.channels[c], src, c, x, y));
		}
	}
	return data;
}

// Writes the sample file.
inline std::vector<uint8_t> write_sample(uint16_t codec, imgpazer::Filter filter, imgpazer::Codecs codecs = {}) {
	using namespace imgpazer;
	Image img = sample_image();
	for (Layer &l : img.layers) l.filter = filter;
	MemoryFile    file;
	WriterOptions opt;
	opt.codec = codec;
	opt.codecs = std::move(codecs);
	Writer w(file.writer(), img, opt, file.seeker());
	for (size_t li = 0; li < img.layers.size(); ++li) {
		if (li == kAliasLayer) {
			w.share_tile(li, 0, 0, kMaskLayer, 0, 0);
			continue;
		}
		std::vector<uint8_t> data = layer_data(img, li);
		w.write_layer(li, data.data(), data.size(), li == kHdrLayer);
	}
	w.finish();
	if (!w.ok()) return {};
	return file.bytes;
}

// Writes the file of the Example section of SPEC.md.
inline std::vector<uint8_t> write_example() {
	using namespace imgpazer;
	Image img;
	img.width = 4;
	img.height = 2;
	Layer mask;
	mask.name = "mask";
	mask.width = 4;
	mask.height = 2;
	mask.channels = {{"m", SampleType::UInt, 1, false, 0}};
	img.layers = {mask};
	MemoryFile    file;
	WriterOptions opt;
	opt.crc = false;
	Writer        w(file.writer(), img, opt, file.seeker());
	const uint8_t tile[2] = {0x0D, 0x02};
	w.write_tile(0, 0, 0, tile, sizeof tile);
	w.finish();
	if (!w.ok()) return {};
	return file.bytes;
}

} // namespace fixture

#endif // IMGPAZER_FIXTURE_HPP
