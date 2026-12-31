// The recipe of the shared fixtures in testdata/. The Go tests and the GPU tests
// build the same images, so a change here changes every implementation.
#ifndef REFIMG_FIXTURE_HPP
#define REFIMG_FIXTURE_HPP

#include "refimg.hpp"

namespace fixture {

inline uint64_t splitmix64(uint64_t x) {
	x += 0x9E3779B97F4A7C15ull;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
	return x ^ (x >> 31);
}

// The raw sample of a fixture pixel.
inline uint64_t sample(const refimg::Channel &c, size_t layer, size_t channel, uint32_t x, uint32_t y) {
	if (c.type == refimg::SampleType::Pad) return 0;
	uint64_t key = (uint64_t(layer) << 48) | (uint64_t(channel) << 32) | (uint64_t(y) << 16) | x;
	return splitmix64(key) & refimg::bit_mask(c.bits);
}

inline refimg::Image sample_image() {
	using namespace refimg;
	using T = SampleType;
	Image img;
	img.width = 16;
	img.height = 12;
	img.attributes = {
		Attribute::string("title", "refimg sample"),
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
inline std::vector<uint8_t> layer_data(const refimg::Image &img, size_t li) {
	using namespace refimg;
	const Layer         &l = img.layers[li];
	size_t               src = li == kAliasLayer ? kMaskLayer : li;
	Grid                 g(l, l.width, l.height);
	std::vector<uint8_t> data(size_t(g.size()));
	for (uint32_t y = 0; y < l.height; ++y) {
		for (uint32_t x = 0; x < l.width; ++x) {
			bool fill = li == kHdrLayer && ((x / refimg::tile_width(l) + y / refimg::tile_height(l)) & 1);
			for (size_t c = 0; c < l.channels.size(); ++c)
				g.set(data.data(), c, x, y, fill ? l.channels[c].fill : sample(l.channels[c], src, c, x, y));
		}
	}
	return data;
}

// Writes the sample file.
inline std::vector<uint8_t> write_sample(uint16_t codec, refimg::Filter filter, refimg::Codecs codecs = {}) {
	using namespace refimg;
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
	using namespace refimg;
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

// A layer with several rANS blocks in a tile, blocks at each edge, and samples of each width.
inline refimg::Image blocks_image() {
	using namespace refimg;
	using T = SampleType;
	Image img;
	Layer l;
	l.name = "blocks";
	l.width = 150;
	l.height = 100;
	l.tile_width = 136;
	l.tile_height = 70;
	l.filter = Filter::Rans;
	l.channels = {{"a", T::UNorm, 8, false, 0}, {"z", T::Float, 32, false, 0}, {"s", T::SInt, 12, false, 0},
	              {"", T::Pad, 3, false, 0},    {"w", T::UInt, 64, false, 7},  {"h", T::Float, 16, false, 0},
	              {"m", T::UInt, 1, false, 0},  {"n", T::SNorm, 33, false, 0}};
	img.width = l.width;
	img.height = l.height;
	img.layers = {l};
	return img;
}

// The raw sample of a channel of the blocks layer: a ramp with some noise, made from integers alone.
inline uint64_t blocks_sample(const refimg::Channel &c, size_t channel, uint32_t x, uint32_t y) {
	if (c.type == refimg::SampleType::Pad) return 0;
	uint64_t noise = splitmix64((uint64_t(channel) << 32) | (uint64_t(y) << 16) | x);
	uint64_t ramp = uint64_t(x) * (channel + 2) + uint64_t(y) * 3 + (noise & 3);
	// A few samples take each bit from the noise, so each token and each count of raw bits occurs.
	uint64_t v = (noise >> 8) % 29 == 0 ? splitmix64(noise) : ramp << (c.bits / 3);
	return v & refimg::bit_mask(c.bits);
}

inline std::vector<uint8_t> blocks_data(const refimg::Image &img) {
	using namespace refimg;
	const Layer         &l = img.layers[0];
	Grid                 g(l, l.width, l.height);
	std::vector<uint8_t> data(size_t(g.size()));
	for (uint32_t y = 0; y < l.height; ++y)
		for (uint32_t x = 0; x < l.width; ++x)
			for (size_t c = 0; c < l.channels.size(); ++c) g.set(data.data(), c, x, y, blocks_sample(l.channels[c], c, x, y));
	return data;
}

// The blocks image with each tile under the rANS filter.
inline std::vector<uint8_t> write_blocks() {
	using namespace refimg;
	Image                img = blocks_image();
	std::vector<uint8_t> data = blocks_data(img);
	MemoryFile           file;
	Writer               w(file.writer(), img, {}, file.seeker());
	w.write_layer(0, data.data(), data.size());
	w.finish();
	if (!w.ok()) return {};
	return file.bytes;
}

} // namespace fixture

#endif // REFIMG_FIXTURE_HPP
