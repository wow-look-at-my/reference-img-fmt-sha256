// imgpazer -- a layered image format on the binpazer container. See SPEC.md.
// It links the binpazer C core (binpazer.c) and does no file IO: the caller
// gives the read, write and seek callbacks.
#ifndef IMGPAZER_HPP
#define IMGPAZER_HPP

#include "binpazer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace imgpazer {

inline constexpr uint16_t kVersionMajor = 1;
inline constexpr uint16_t kVersionMinor = 0;

inline constexpr binpazer::Guid kWriterGuid    = {{0x69, 0x6d, 0x67, 0x70, 0x61, 0x7a, 0x65, 0x72, 0, 0, 0, 0, 0, 0, 0, 0}};
inline constexpr binpazer::Guid kDirectoryGuid = {{0x69, 0x6d, 0x67, 0x70, 0x61, 0x7a, 0x65, 0x72, 0, 0, 0, 0, 0, 0, 0, 1}};
inline constexpr binpazer::Guid kTileGuid      = {{0x69, 0x6d, 0x67, 0x70, 0x61, 0x7a, 0x65, 0x72, 0, 0, 0, 0, 0, 0, 0, 2}};

// The type ids that the writer of this library gives both image blocks.
inline constexpr uint16_t kDirectoryTypeId = 1;
inline constexpr uint16_t kTileTypeId      = 2;

inline constexpr uint32_t kHeaderSize          = 40;
inline constexpr uint32_t kLayerRecordSize     = 56;
inline constexpr uint32_t kChannelRecordSize   = 24;
inline constexpr uint32_t kAttributeRecordSize = 16;
inline constexpr uint32_t kMaxChannels         = 65535;

enum class Status : int {
	Ok = 0,
	Io,       // a callback failed, or the input ended early
	NotImage, // not a binpazer file, or one with no Image Directory type
	Version,  // a container or directory version that this library does not read
	Format,   // the file breaks a rule of SPEC.md
	Crc,      // a block checksum does not match
	Codec,    // a tile needs a codec that the caller did not supply
	Limit,    // an allocation is larger than ReaderOptions::max_alloc
	Invalid,  // the caller gave an image or an argument that SPEC.md does not allow
};

enum class SampleType : uint16_t {
	Pad    = 0,
	UInt   = 1,
	SInt   = 2,
	UNorm  = 3,
	SNorm  = 4,
	Float  = 5,
	UFloat = 6,
};

struct Channel {
	std::string name;
	SampleType  type = SampleType::UInt;
	uint16_t    bits = 8;
	bool        srgb = false;
	uint64_t    fill = 0; // raw sample of this channel in an absent tile
};

namespace attr {
enum : uint32_t {
	Bytes  = 0,
	String = 1,
	U64    = 2,
	I64    = 3,
	F64    = 4,
};
} // namespace attr

struct Attribute {
	std::string          name;
	uint32_t             type = attr::Bytes;
	std::vector<uint8_t> value;

	static Attribute bytes(std::string name, std::vector<uint8_t> v) {
		return Attribute{std::move(name), attr::Bytes, std::move(v)};
	}
	static Attribute string(std::string name, std::string_view text) {
		return Attribute{std::move(name), attr::String, std::vector<uint8_t>(text.begin(), text.end())};
	}
	static Attribute u64(std::string name, const std::vector<uint64_t> &v) { return words(std::move(name), attr::U64, v); }
	static Attribute i64(std::string name, const std::vector<int64_t> &v) { return words(std::move(name), attr::I64, v); }
	static Attribute f64(std::string name, const std::vector<double> &v) { return words(std::move(name), attr::F64, v); }

	std::string           as_string() const { return std::string(value.begin(), value.end()); }
	std::vector<uint64_t> as_u64() const { return from_words<uint64_t>(); }
	std::vector<int64_t>  as_i64() const { return from_words<int64_t>(); }
	std::vector<double>   as_f64() const { return from_words<double>(); }

private:
	template <class T> static Attribute words(std::string name, uint32_t type, const std::vector<T> &v) {
		Attribute a{std::move(name), type, std::vector<uint8_t>(v.size() * 8)};
		for (size_t i = 0; i < v.size(); ++i) {
			uint64_t w;
			std::memcpy(&w, &v[i], 8);
			for (int b = 0; b < 8; ++b) a.value[i * 8 + b] = uint8_t(w >> (8 * b));
		}
		return a;
	}
	template <class T> std::vector<T> from_words() const {
		std::vector<T> out(value.size() / 8);
		for (size_t i = 0; i < out.size(); ++i) {
			uint64_t w = 0;
			for (int b = 0; b < 8; ++b) w |= uint64_t(value[i * 8 + b]) << (8 * b);
			std::memcpy(&out[i], &w, 8);
		}
		return out;
	}
};

// How the tile data of a layer is rewritten before the codec. See SPEC.md, "Tile filters".
enum class Filter : uint32_t {
	None    = 0,
	Predict = 1,
	// For a writer: with a codec, each tile takes the smaller of its two encodings. A file never holds this value.
	Auto = 0xFFFFFFFF,
};

struct Layer {
	std::string name;
	int32_t     x = 0;
	int32_t     y = 0;
	uint32_t    width = 0;
	uint32_t    height = 0;
	// A tile size of no means that the layer is not tiled.
	uint32_t               tile_width = 0;
	uint32_t               tile_height = 0;
	bool                   planar = false;
	// The policy of a writer for the tiles of the layer. A file holds the filter of each tile, not this.
	Filter                 filter = Filter::Auto;
	std::vector<Channel>   channels;
	std::vector<Attribute> attributes;
};

struct Image {
	uint32_t               width = 0;
	uint32_t               height = 0;
	std::vector<Layer>     layers;
	std::vector<Attribute> attributes;
};

inline std::optional<size_t> find_layer(const Image &image, std::string_view name) {
	for (size_t i = 0; i < image.layers.size(); ++i)
		if (image.layers[i].name == name) return i;
	return std::nullopt;
}

inline std::optional<size_t> find_channel(const Layer &layer, std::string_view name) {
	for (size_t i = 0; i < layer.channels.size(); ++i)
		if (layer.channels[i].type != SampleType::Pad && layer.channels[i].name == name) return i;
	return std::nullopt;
}

// ---- Bits ----

inline uint64_t bit_mask(unsigned n) { return n >= 64 ? ~uint64_t(0) : (uint64_t(1) << n) - 1; }

inline uint64_t read_bits(const uint8_t *data, uint64_t pos, unsigned n) {
	const uint8_t *p = data + (pos >> 3);
	unsigned       shift = unsigned(pos & 7);
	unsigned       bytes = (shift + n + 7) / 8;
	uint64_t       v = 0;
	for (unsigned i = 0; i < bytes && i < 8; ++i) v |= uint64_t(p[i]) << (8 * i);
	v >>= shift;
	if (bytes == 9) v |= uint64_t(p[8]) << (64 - shift);
	return v & bit_mask(n);
}

inline void write_bits(uint8_t *data, uint64_t pos, unsigned n, uint64_t value) {
	uint8_t *p = data + (pos >> 3);
	unsigned bit = unsigned(pos & 7);
	unsigned done = 0;
	while (done < n) {
		unsigned take = std::min(8 - bit, n - done);
		unsigned mask = ((1u << take) - 1) << bit;
		*p = uint8_t((*p & ~mask) | ((unsigned(value >> done) << bit) & mask));
		done += take;
		bit = 0;
		++p;
	}
}

inline void copy_bits(uint8_t *dst, uint64_t dst_pos, const uint8_t *src, uint64_t src_pos, uint64_t n) {
	if (((dst_pos | src_pos | n) & 7) == 0) {
		std::memcpy(dst + (dst_pos >> 3), src + (src_pos >> 3), size_t(n >> 3));
		return;
	}
	while (n > 0) {
		unsigned take = unsigned(std::min<uint64_t>(n, 64));
		write_bits(dst, dst_pos, take, read_bits(src, src_pos, take));
		dst_pos += take;
		src_pos += take;
		n -= take;
	}
}

namespace detail {
inline uint64_t load_le64(const uint8_t *p) {
	uint64_t v;
	std::memcpy(&v, p, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	return v;
}
inline void store_le64(uint8_t *p, uint64_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	v = __builtin_bswap64(v);
#endif
	std::memcpy(p, &v, 8);
}
// read_bits and write_bits for a position with a whole word and one more byte of buffer after it.
inline uint64_t read_bits_wide(const uint8_t *data, uint64_t pos, unsigned n) {
	const uint8_t *p = data + (pos >> 3);
	unsigned       shift = unsigned(pos & 7);
	uint64_t       v = load_le64(p) >> shift;
	if (shift + n > 64) v |= uint64_t(p[8]) << (64 - shift);
	return v & bit_mask(n);
}
inline void write_bits_wide(uint8_t *data, uint64_t pos, unsigned n, uint64_t value) {
	uint8_t *p = data + (pos >> 3);
	unsigned shift = unsigned(pos & 7);
	uint64_t mask = bit_mask(n);
	value &= mask;
	store_le64(p, (load_le64(p) & ~(mask << shift)) | (value << shift));
	if (shift + n > 64) {
		unsigned spill = (1u << (shift + n - 64)) - 1;
		p[8] = uint8_t((p[8] & ~spill) | unsigned(value >> (64 - shift)));
	}
}
} // namespace detail

inline int64_t sign_extend(uint64_t raw, unsigned n) {
	if (n >= 64) return int64_t(raw);
	uint64_t sign = uint64_t(1) << (n - 1);
	return int64_t((raw ^ sign) - sign);
}

// ---- Geometry ----

inline constexpr uint64_t kTooLarge = ~uint64_t(0);

namespace detail {
inline uint64_t mul_sat(uint64_t a, uint64_t b) {
	if (a != 0 && b > kTooLarge / a) return kTooLarge;
	return a * b;
}
inline uint64_t add_sat(uint64_t a, uint64_t b) { return b > kTooLarge - a ? kTooLarge : a + b; }
inline uint32_t tile_span(uint32_t tile, uint32_t extent) { return tile == 0 ? std::max<uint32_t>(extent, 1) : tile; }
inline uint32_t tile_count(uint32_t extent, uint32_t tile) {
	return uint32_t((uint64_t(extent) + tile - 1) / tile);
}
} // namespace detail

inline uint32_t tile_width(const Layer &l) { return detail::tile_span(l.tile_width, l.width); }
inline uint32_t tile_height(const Layer &l) { return detail::tile_span(l.tile_height, l.height); }
inline uint32_t tiles_x(const Layer &l) { return detail::tile_count(l.width, tile_width(l)); }
inline uint32_t tiles_y(const Layer &l) { return detail::tile_count(l.height, tile_height(l)); }
inline uint64_t tile_total(const Layer &l) { return uint64_t(tiles_x(l)) * tiles_y(l); }

struct Rect {
	uint32_t x = 0, y = 0, width = 0, height = 0;
};

// The pixels of the layer that tile (tx, ty) covers, clipped to the layer.
inline Rect tile_rect(const Layer &l, uint32_t tx, uint32_t ty) {
	uint64_t tw = tile_width(l), th = tile_height(l);
	uint64_t x0 = tx * tw, y0 = ty * th;
	Rect     r;
	r.x = uint32_t(x0);
	r.y = uint32_t(y0);
	r.width = uint32_t(std::min<uint64_t>(x0 + tw, l.width) - x0);
	r.height = uint32_t(std::min<uint64_t>(y0 + th, l.height) - y0);
	return r;
}

inline uint64_t bits_per_pixel(const Layer &l) {
	uint64_t n = 0;
	for (const Channel &c : l.channels) n += c.bits;
	return n;
}

// The packing of a width by height region of a layer: one tile, or the whole layer.
class Grid {
public:
	// A run is a block of rows. A row holds `width` units of unit_bits bits and is padded to a byte.
	struct Run {
		uint64_t start = 0; // byte offset in the data
		uint64_t row_bytes = 0;
		uint32_t unit_bits = 0;
	};

	Grid() = default;
	Grid(const Layer &layer, uint32_t width, uint32_t height) : width_(width), height_(height) {
		chans_.reserve(layer.channels.size());
		if (layer.planar) {
			for (const Channel &c : layer.channels) {
				Run r;
				r.start = size_;
				r.unit_bits = c.bits;
				r.row_bytes = (uint64_t(width) * c.bits + 7) / 8;
				size_ = detail::add_sat(size_, detail::mul_sat(r.row_bytes, height));
				chans_.push_back(Chan{uint32_t(runs_.size()), 0, c.bits});
				runs_.push_back(r);
			}
		} else {
			Run r;
			for (const Channel &c : layer.channels) {
				chans_.push_back(Chan{0, r.unit_bits, c.bits});
				r.unit_bits += c.bits;
			}
			r.row_bytes = (uint64_t(width) * r.unit_bits + 7) / 8;
			size_ = detail::mul_sat(r.row_bytes, height);
			runs_.push_back(r);
		}
	}

	uint32_t width() const { return width_; }
	uint32_t height() const { return height_; }
	// The data size in bytes, or kTooLarge.
	uint64_t                size() const { return size_; }
	const std::vector<Run> &runs() const { return runs_; }

	// The bit position of a sample in the data.
	uint64_t position(size_t channel, uint32_t px, uint32_t py) const {
		const Chan &c = chans_[channel];
		const Run  &r = runs_[c.run];
		return 8 * (r.start + uint64_t(py) * r.row_bytes) + uint64_t(px) * r.unit_bits + c.shift;
	}
	uint64_t get(const uint8_t *data, size_t channel, uint32_t px, uint32_t py) const {
		return read_bits(data, position(channel, px, py), chans_[channel].bits);
	}
	void set(uint8_t *data, size_t channel, uint32_t px, uint32_t py, uint64_t raw) const {
		write_bits(data, position(channel, px, py), chans_[channel].bits, raw);
	}

	// Reads the raw samples of one row of one channel. A sample of whole bytes on a byte boundary takes a short path.
	template <class W> void load_row(const uint8_t *data, size_t channel, uint32_t py, W *out) const {
		const Chan &c = chans_[channel];
		uint64_t    pos = position(channel, 0, py);
		uint32_t    step = runs_[c.run].unit_bits;
		if (((pos | step) & 7) == 0) {
			const uint8_t *p = data + (pos >> 3);
			size_t         stride = step / 8;
			switch (c.bits) {
			case 8:
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = p[0];
				return;
			case 16:
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = uint64_t(p[0]) | (uint64_t(p[1]) << 8);
				return;
			case 32:
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = detail_get_u32(p);
				return;
			case 64:
				for (uint32_t x = 0; x < width_; ++x, p += stride)
					out[x] = uint64_t(detail_get_u32(p)) | (uint64_t(detail_get_u32(p + 4)) << 32);
				return;
			default:
				break;
			}
		}
		uint32_t x = 0;
		for (; x < width_ && (pos >> 3) + 9 <= size_; ++x, pos += step) out[x] = detail::read_bits_wide(data, pos, c.bits);
		for (; x < width_; ++x, pos += step) out[x] = read_bits(data, pos, c.bits);
	}

	template <class W> void store_row(uint8_t *data, size_t channel, uint32_t py, const W *in) const {
		const Chan &c = chans_[channel];
		uint64_t    pos = position(channel, 0, py);
		uint32_t    step = runs_[c.run].unit_bits;
		if (((pos | step) & 7) == 0 && (c.bits == 8 || c.bits == 16 || c.bits == 32 || c.bits == 64)) {
			uint8_t *p = data + (pos >> 3);
			size_t   stride = step / 8, bytes = c.bits / 8;
			for (uint32_t x = 0; x < width_; ++x, p += stride)
				for (size_t i = 0; i < bytes; ++i) p[i] = uint8_t(in[x] >> (8 * i));
			return;
		}
		uint32_t x = 0;
		for (; x < width_ && (pos >> 3) + 9 <= size_; ++x, pos += step) detail::write_bits_wide(data, pos, c.bits, in[x]);
		for (; x < width_; ++x, pos += step) write_bits(data, pos, c.bits, in[x]);
	}

private:
	static uint32_t detail_get_u32(const uint8_t *p) {
		return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
	}
	struct Chan {
		uint32_t run;
		uint32_t shift;
		uint16_t bits;
	};
	uint32_t          width_ = 0, height_ = 0;
	uint64_t          size_ = 0;
	std::vector<Run>  runs_;
	std::vector<Chan> chans_;
};

// Copies a w by h region between grids of the same layer.
inline void copy_region(const Grid &dst_grid, uint8_t *dst, uint32_t dx, uint32_t dy, const Grid &src_grid,
                        const uint8_t *src, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h) {
	for (size_t i = 0; i < dst_grid.runs().size(); ++i) {
		const Grid::Run &d = dst_grid.runs()[i];
		const Grid::Run &s = src_grid.runs()[i];
		for (uint32_t row = 0; row < h; ++row) {
			uint64_t dp = 8 * (d.start + uint64_t(dy + row) * d.row_bytes) + uint64_t(dx) * d.unit_bits;
			uint64_t sp = 8 * (s.start + uint64_t(sy + row) * s.row_bytes) + uint64_t(sx) * s.unit_bits;
			copy_bits(dst, dp, src, sp, uint64_t(w) * d.unit_bits);
		}
	}
}

// The data of a region in which every sample is the fill of its channel.
inline std::vector<uint8_t> fill_data(const Layer &layer, const Grid &grid) {
	std::vector<uint8_t> out(size_t(grid.size()));
	bool                 any = false;
	for (const Channel &c : layer.channels) any = any || c.fill != 0;
	if (!any || grid.width() == 0 || grid.height() == 0) return out;
	for (size_t c = 0; c < layer.channels.size(); ++c) {
		if (layer.channels[c].fill == 0) continue;
		for (uint32_t x = 0; x < grid.width(); ++x) grid.set(out.data(), c, x, 0, layer.channels[c].fill);
	}
	for (const Grid::Run &r : grid.runs())
		for (uint32_t y = 1; y < grid.height(); ++y)
			std::memcpy(out.data() + r.start + uint64_t(y) * r.row_bytes, out.data() + r.start, size_t(r.row_bytes));
	return out;
}

// ---- Tile filters ----

namespace detail {
inline unsigned bit_length(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
	return v ? 64u - unsigned(__builtin_clzll(v)) : 0u;
#else
	unsigned n = 0;
	for (; v; v >>= 1) ++n;
	return n;
#endif
}

// Maps a raw sample to an integer that grows with the value of the sample.
inline uint64_t order_key(SampleType type, unsigned n, uint64_t raw) {
	uint64_t top = uint64_t(1) << (n - 1);
	if (type == SampleType::Float) return (raw & top) ? (~raw & bit_mask(n)) : (raw | top);
	if (type == SampleType::SInt || type == SampleType::SNorm) return raw ^ top;
	return raw;
}

inline uint64_t order_raw(SampleType type, unsigned n, uint64_t key) {
	uint64_t top = uint64_t(1) << (n - 1);
	if (type == SampleType::Float) return (key & top) ? (key ^ top) : (~key & bit_mask(n));
	if (type == SampleType::SInt || type == SampleType::SNorm) return key ^ top;
	return key;
}

} // namespace detail

// The size of the predict-filtered data of a region of a layer, or kTooLarge.
inline uint64_t predict_size(const Layer &layer, uint32_t width, uint32_t height) {
	uint64_t total = 0, pixels = uint64_t(width) * height;
	for (const Channel &c : layer.channels) {
		if (c.type == SampleType::Pad) continue;
		uint64_t section = detail::add_sat(height, detail::mul_sat(c.bits / 8, pixels));
		if (c.bits % 8) section = detail::add_sat(section, detail::mul_sat(height, (uint64_t(width) * (c.bits % 8) + 7) / 8));
		total = detail::add_sat(total, section);
	}
	return total;
}

// The length of the logical payload of a tile block of the layer.
inline uint64_t stored_size(const Layer &layer, const Grid &grid, Filter filter) {
	return filter == Filter::Predict ? predict_size(layer, grid.width(), grid.height()) : grid.size();
}

// The row functions below are templates on W, the narrowest unsigned type that holds a sample of the channel.
// A narrow W lets the compiler use vector instructions. The result does not depend on W.
namespace detail {
inline constexpr unsigned kPredictors = 4;

inline bool has_order_map(SampleType t) {
	return t == SampleType::Float || t == SampleType::SInt || t == SampleType::SNorm;
}

template <class W> inline W zigzag(W residual, unsigned n, W mask) {
	return W(((residual << 1) ^ (0 - (residual >> (n - 1)))) & mask);
}

template <class W> inline W unzigzag(W coded) { return W((coded >> 1) ^ (0 - (coded & 1))); }

template <class W> inline W gradient(W a, W b, W c, W mask) {
	W lo = std::min(a, b), hi = std::max(a, b);
	return c >= hi ? lo : c <= lo ? hi : W((a + b - c) & mask);
}

// Writes the coded samples of one row for one predictor, and returns the cost of the row.
// `prev` is the row above, or null in the first row, where every predictor but `none` is `left`.
template <class W>
inline uint64_t predict_row(unsigned predictor, const W *cur, const W *prev, uint32_t w, unsigned n, W *coded) {
	W        mask = W(bit_mask(n));
	W        first = prev ? prev[0] : W(0);
	uint64_t cost = 0;
	if (predictor == 0) {
		for (uint32_t x = 0; x < w; ++x) coded[x] = zigzag<W>(cur[x], n, mask);
	} else if (predictor == 1 || !prev) {
		coded[0] = zigzag<W>(W((cur[0] - first) & mask), n, mask);
		for (uint32_t x = 1; x < w; ++x) coded[x] = zigzag<W>(W((cur[x] - cur[x - 1]) & mask), n, mask);
	} else if (predictor == 2) {
		for (uint32_t x = 0; x < w; ++x) coded[x] = zigzag<W>(W((cur[x] - prev[x]) & mask), n, mask);
	} else {
		coded[0] = zigzag<W>(W((cur[0] - first) & mask), n, mask);
		for (uint32_t x = 1; x < w; ++x)
			coded[x] = zigzag<W>(W((cur[x] - gradient<W>(cur[x - 1], prev[x], prev[x - 1], mask)) & mask), n, mask);
	}
	for (uint32_t x = 0; x < w; ++x) cost += bit_length(coded[x]);
	return cost;
}

// Turns the coded samples of one row back into keys, in place.
template <class W> inline void unpredict_row(unsigned predictor, W *cur, const W *prev, uint32_t w, W mask) {
	W first = prev ? prev[0] : W(0);
	if (predictor == 0) {
		for (uint32_t x = 0; x < w; ++x) cur[x] = W(unzigzag<W>(cur[x]) & mask);
	} else if (predictor == 1 || !prev) {
		W left = first;
		for (uint32_t x = 0; x < w; ++x) cur[x] = left = W((left + unzigzag<W>(cur[x])) & mask);
	} else if (predictor == 2) {
		for (uint32_t x = 0; x < w; ++x) cur[x] = W((prev[x] + unzigzag<W>(cur[x])) & mask);
	} else {
		cur[0] = W((first + unzigzag<W>(cur[0])) & mask);
		for (uint32_t x = 1; x < w; ++x)
			cur[x] = W((gradient<W>(cur[x - 1], prev[x], prev[x - 1], mask) + unzigzag<W>(cur[x])) & mask);
	}
}

// Packs the top `rem` bits of each coded sample of a row into bytes, low bits first.
template <class W> inline void pack_top(const W *coded, uint32_t w, unsigned shift, unsigned rem, uint8_t *dst) {
	uint32_t acc = 0, field = (1u << rem) - 1;
	unsigned have = 0;
	for (uint32_t x = 0; x < w; ++x) {
		acc |= (uint32_t(coded[x] >> shift) & field) << have;
		have += rem;
		while (have >= 8) {
			*dst++ = uint8_t(acc);
			acc >>= 8;
			have -= 8;
		}
	}
	if (have) *dst = uint8_t(acc);
}

template <class W> inline void unpack_top(const uint8_t *src, uint32_t w, unsigned shift, unsigned rem, W *coded) {
	uint32_t acc = 0, field = (1u << rem) - 1;
	unsigned have = 0;
	for (uint32_t x = 0; x < w; ++x) {
		while (have < rem) {
			acc |= uint32_t(*src++) << have;
			have += 8;
		}
		coded[x] = W(coded[x] | W(W(acc & field) << shift));
		acc >>= rem;
		have -= rem;
	}
}

// Filters one channel into its section at `out`.
template <class W>
inline void predict_channel(const Grid &grid, const uint8_t *data, size_t ci, const Channel &ch, uint8_t *out) {
	uint32_t       w = grid.width(), h = grid.height();
	if (w == 0) return;
	uint64_t       pixels = uint64_t(w) * h;
	unsigned       n = ch.bits, full = n / 8, rem = n % 8;
	uint8_t       *planes = out + h, *top = planes + full * pixels;
	uint64_t       top_row = (uint64_t(w) * rem + 7) / 8;
	std::vector<W> rows[2] = {std::vector<W>(w), std::vector<W>(w)};
	std::vector<W> coded[2] = {std::vector<W>(w), std::vector<W>(w)};
	bool           mapped = has_order_map(ch.type);
	for (uint32_t y = 0; y < h; ++y) {
		W       *cur = rows[y & 1].data();
		const W *prev = y ? rows[(y - 1) & 1].data() : nullptr;
		grid.load_row(data, ci, y, cur);
		if (mapped)
			for (uint32_t x = 0; x < w; ++x) cur[x] = W(order_key(ch.type, n, cur[x]));
		// `keep` names the buffer of the best row so far. Each new candidate goes to the other buffer.
		unsigned best = 0, keep = 0;
		uint64_t best_cost = predict_row<W>(0, cur, prev, w, n, coded[0].data());
		// In the first row the other predictors all equal `left`.
		unsigned last = prev ? kPredictors : 2;
		for (unsigned p = 1; p < last; ++p) {
			uint64_t cost = predict_row<W>(p, cur, prev, w, n, coded[keep ^ 1].data());
			if (cost < best_cost) {
				best_cost = cost;
				best = p;
				keep ^= 1;
			}
		}
		out[y] = uint8_t(best);
		const W *row = coded[keep].data();
		for (unsigned k = 0; k < full; ++k) {
			uint8_t *dst = planes + k * pixels + uint64_t(y) * w;
			for (uint32_t x = 0; x < w; ++x) dst[x] = uint8_t(row[x] >> (8 * k));
		}
		if (rem) pack_top<W>(row, w, 8 * full, rem, top + y * top_row);
	}
}

// Inverts one section. False means that a predictor is not in the list.
template <class W>
inline bool unpredict_channel(const Grid &grid, const uint8_t *in, size_t ci, const Channel &ch, uint8_t *out) {
	uint32_t       w = grid.width(), h = grid.height();
	if (w == 0) return true;
	uint64_t       pixels = uint64_t(w) * h;
	unsigned       n = ch.bits, full = n / 8, rem = n % 8;
	const uint8_t *planes = in + h, *top = planes + full * pixels;
	uint64_t       top_row = (uint64_t(w) * rem + 7) / 8;
	std::vector<W> rows[2] = {std::vector<W>(w), std::vector<W>(w)};
	std::vector<W> raw(w);
	bool           mapped = has_order_map(ch.type);
	for (uint32_t y = 0; y < h; ++y) {
		W       *cur = rows[y & 1].data();
		const W *prev = y ? rows[(y - 1) & 1].data() : nullptr;
		if (in[y] >= kPredictors) return false;
		if (full == 0) std::fill(cur, cur + w, W(0));
		for (unsigned k = 0; k < full; ++k) {
			const uint8_t *src = planes + k * pixels + uint64_t(y) * w;
			if (k == 0) {
				for (uint32_t x = 0; x < w; ++x) cur[x] = W(src[x]);
			} else {
				for (uint32_t x = 0; x < w; ++x) cur[x] = W(cur[x] | W(W(src[x]) << (8 * k)));
			}
		}
		if (rem) unpack_top<W>(top + y * top_row, w, 8 * full, rem, cur);
		unpredict_row<W>(in[y], cur, prev, w, W(bit_mask(n)));
		if (mapped) {
			for (uint32_t x = 0; x < w; ++x) raw[x] = W(order_raw(ch.type, n, cur[x]));
			grid.store_row(out, ci, y, raw.data());
		} else {
			grid.store_row(out, ci, y, cur);
		}
	}
	return true;
}
} // namespace detail

// Applies the predict filter to tile data. Each row of each channel takes the predictor with the lowest cost.
inline std::vector<uint8_t> predict_encode(const Layer &layer, const Grid &grid, const uint8_t *data) {
	uint32_t             w = grid.width(), h = grid.height();
	std::vector<uint8_t> out(size_t(predict_size(layer, w, h)));
	Layer                one;
	uint64_t             pos = 0;
	for (size_t ci = 0; ci < layer.channels.size(); ++ci) {
		const Channel &ch = layer.channels[ci];
		if (ch.type == SampleType::Pad) continue;
		uint8_t *section = out.data() + pos;
		if (ch.bits <= 8)
			detail::predict_channel<uint8_t>(grid, data, ci, ch, section);
		else if (ch.bits <= 16)
			detail::predict_channel<uint16_t>(grid, data, ci, ch, section);
		else if (ch.bits <= 32)
			detail::predict_channel<uint32_t>(grid, data, ci, ch, section);
		else
			detail::predict_channel<uint64_t>(grid, data, ci, ch, section);
		one.channels.assign(1, ch);
		pos += predict_size(one, w, h);
	}
	return out;
}

// Inverts the predict filter into `out`, which the caller gives with each byte clear. False means that `in` is not legal.
inline bool predict_decode(const Layer &layer, const Grid &grid, const uint8_t *in, uint64_t length, uint8_t *out) {
	uint32_t w = grid.width(), h = grid.height();
	if (length != predict_size(layer, w, h)) return false;
	Layer    one;
	uint64_t pos = 0;
	for (size_t ci = 0; ci < layer.channels.size(); ++ci) {
		const Channel &ch = layer.channels[ci];
		if (ch.type == SampleType::Pad) continue;
		const uint8_t *section = in + pos;
		bool           ok;
		if (ch.bits <= 8)
			ok = detail::unpredict_channel<uint8_t>(grid, section, ci, ch, out);
		else if (ch.bits <= 16)
			ok = detail::unpredict_channel<uint16_t>(grid, section, ci, ch, out);
		else if (ch.bits <= 32)
			ok = detail::unpredict_channel<uint32_t>(grid, section, ci, ch, out);
		else
			ok = detail::unpredict_channel<uint64_t>(grid, section, ci, ch, out);
		if (!ok) return false;
		one.channels.assign(1, ch);
		pos += predict_size(one, w, h);
	}
	return true;
}

// ---- Sample values ----

namespace detail {
inline double small_float_decode(uint64_t raw, unsigned k, bool has_sign) {
	uint64_t m = raw & bit_mask(k);
	unsigned e = unsigned(raw >> k) & 31;
	bool     neg = has_sign && ((raw >> (k + 5)) & 1);
	double   v;
	if (e == 0)
		v = std::ldexp(double(m), -14 - int(k));
	else if (e == 31)
		v = m ? std::numeric_limits<double>::quiet_NaN() : std::numeric_limits<double>::infinity();
	else
		v = std::ldexp(double(m | (uint64_t(1) << k)), int(e) - 15 - int(k));
	return neg ? -v : v;
}

// Rounds to nearest, ties to even. A value past the largest finite one gives infinity.
inline uint64_t small_float_encode(double v, unsigned k, bool has_sign) {
	uint64_t bits;
	std::memcpy(&bits, &v, 8);
	uint64_t sign = bits >> 63;
	int      exp = int((bits >> 52) & 0x7ff);
	uint64_t mant = bits & bit_mask(52);
	uint64_t top = has_sign ? sign << (k + 5) : 0;
	uint64_t inf = uint64_t(31) << k;
	if (exp == 0x7ff && mant != 0) return top | inf | (uint64_t(1) << (k - 1));
	if (!has_sign && sign) return 0;
	if (exp == 0x7ff) return top | inf;
	if (exp == 0) return top;
	int e = exp - 1023;
	if (e > 15) return top | inf;
	uint64_t full, base;
	unsigned shift;
	if (e >= -14) {
		full = mant;
		base = uint64_t(e + 15) << k;
		shift = 52 - k;
	} else if (e >= -15 - int(k)) {
		full = mant | (uint64_t(1) << 52);
		base = 0;
		shift = 52 - k + unsigned(-14 - e);
	} else {
		return top;
	}
	uint64_t r = base + (full >> shift);
	uint64_t rem = full & bit_mask(shift);
	uint64_t half = uint64_t(1) << (shift - 1);
	if (rem > half || (rem == half && (r & 1))) ++r;
	return top | r;
}
} // namespace detail

// The value of a raw sample as a double.
inline double to_double(const Channel &c, uint64_t raw) {
	unsigned n = c.bits;
	switch (c.type) {
	case SampleType::UInt:
		return double(raw);
	case SampleType::SInt:
		return double(sign_extend(raw, n));
	case SampleType::UNorm:
		return double(raw) / double(bit_mask(n));
	case SampleType::SNorm: {
		double v = double(sign_extend(raw, n)) / double(bit_mask(n - 1));
		return v < -1.0 ? -1.0 : v;
	}
	case SampleType::Float:
		if (n == 16) return detail::small_float_decode(raw, 10, true);
		if (n == 32) {
			uint32_t w = uint32_t(raw);
			float    f;
			std::memcpy(&f, &w, 4);
			return double(f);
		} else {
			double d;
			std::memcpy(&d, &raw, 8);
			return d;
		}
	case SampleType::UFloat:
		return detail::small_float_decode(raw, n - 5, false);
	case SampleType::Pad:
		break;
	}
	return 0.0;
}

// The raw sample nearest to v. An integer type rounds half away from zero and clamps to its range.
inline uint64_t from_double(const Channel &c, double v) {
	unsigned n = c.bits;
	uint64_t mask = bit_mask(n);
	switch (c.type) {
	case SampleType::UInt: {
		if (!(v > 0.0)) return 0;
		double r = std::round(v);
		if (r >= std::ldexp(1.0, int(n))) return mask;
		return uint64_t(r);
	}
	case SampleType::SInt: {
		if (v != v) return 0;
		double r = std::round(v);
		double lim = std::ldexp(1.0, int(n) - 1);
		if (r >= lim) return mask >> 1;
		if (r <= -lim) return uint64_t(1) << (n - 1);
		return uint64_t(int64_t(r)) & mask;
	}
	case SampleType::UNorm: {
		if (!(v > 0.0)) return 0;
		if (v >= 1.0) return mask;
		double r = std::round(v * double(mask));
		if (r >= std::ldexp(1.0, int(n))) return mask;
		return uint64_t(r);
	}
	case SampleType::SNorm: {
		if (v != v) return 0;
		uint64_t top = mask >> 1;
		if (v >= 1.0) return top;
		if (v <= -1.0) return (0 - top) & mask;
		double r = std::round(v * double(top));
		if (r >= std::ldexp(1.0, int(n) - 1)) return top;
		if (r <= -std::ldexp(1.0, int(n) - 1)) return (0 - top) & mask;
		return uint64_t(int64_t(r)) & mask;
	}
	case SampleType::Float:
		if (n == 16) return detail::small_float_encode(v, 10, true);
		if (n == 32) {
			float    f = float(v);
			uint32_t w;
			std::memcpy(&w, &f, 4);
			return w;
		} else {
			uint64_t w;
			std::memcpy(&w, &v, 8);
			return w;
		}
	case SampleType::UFloat:
		return detail::small_float_encode(v, n - 5, false);
	case SampleType::Pad:
		break;
	}
	return 0;
}

// The raw samples of one channel, row by row.
inline std::vector<uint64_t> unpack_raw(const Grid &grid, const uint8_t *data, size_t channel) {
	std::vector<uint64_t> out(size_t(grid.width()) * grid.height());
	size_t                i = 0;
	for (uint32_t y = 0; y < grid.height(); ++y)
		for (uint32_t x = 0; x < grid.width(); ++x) out[i++] = grid.get(data, channel, x, y);
	return out;
}

inline void pack_raw(const Grid &grid, uint8_t *data, size_t channel, const uint64_t *raw) {
	size_t i = 0;
	for (uint32_t y = 0; y < grid.height(); ++y)
		for (uint32_t x = 0; x < grid.width(); ++x) grid.set(data, channel, x, y, raw[i++]);
}

inline std::vector<double> unpack(const Layer &layer, const Grid &grid, const uint8_t *data, size_t channel) {
	std::vector<double> out(size_t(grid.width()) * grid.height());
	size_t              i = 0;
	for (uint32_t y = 0; y < grid.height(); ++y)
		for (uint32_t x = 0; x < grid.width(); ++x)
			out[i++] = to_double(layer.channels[channel], grid.get(data, channel, x, y));
	return out;
}

inline void pack(const Layer &layer, const Grid &grid, uint8_t *data, size_t channel, const double *values) {
	size_t i = 0;
	for (uint32_t y = 0; y < grid.height(); ++y)
		for (uint32_t x = 0; x < grid.width(); ++x)
			grid.set(data, channel, x, y, from_double(layer.channels[channel], values[i++]));
}

// ---- Rules of the image description ----

namespace detail {
// Accepts what Go's utf8.Valid accepts.
inline bool valid_utf8(std::string_view s) {
	size_t i = 0, n = s.size();
	auto   cont = [&](size_t at, unsigned lo, unsigned hi) {
        return at < n && uint8_t(s[at]) >= lo && uint8_t(s[at]) <= hi;
	};
	while (i < n) {
		unsigned c = uint8_t(s[i]);
		if (c < 0x80) {
			i += 1;
		} else if (c >= 0xC2 && c <= 0xDF) {
			if (!cont(i + 1, 0x80, 0xBF)) return false;
			i += 2;
		} else if (c >= 0xE0 && c <= 0xEF) {
			unsigned lo = c == 0xE0 ? 0xA0 : 0x80, hi = c == 0xED ? 0x9F : 0xBF;
			if (!cont(i + 1, lo, hi) || !cont(i + 2, 0x80, 0xBF)) return false;
			i += 3;
		} else if (c >= 0xF0 && c <= 0xF4) {
			unsigned lo = c == 0xF0 ? 0x90 : 0x80, hi = c == 0xF4 ? 0x8F : 0xBF;
			if (!cont(i + 1, lo, hi) || !cont(i + 2, 0x80, 0xBF) || !cont(i + 3, 0x80, 0xBF)) return false;
			i += 4;
		} else {
			return false;
		}
	}
	return true;
}

inline bool legal_bits(SampleType type, unsigned bits) {
	switch (type) {
	case SampleType::Pad:
	case SampleType::UInt:
	case SampleType::SInt:
	case SampleType::UNorm:
		return bits >= 1 && bits <= 64;
	case SampleType::SNorm:
		return bits >= 2 && bits <= 64;
	case SampleType::Float:
		return bits == 16 || bits == 32 || bits == 64;
	case SampleType::UFloat:
		return bits == 10 || bits == 11;
	}
	return false;
}

inline bool wide_attr(uint32_t type) { return type == attr::U64 || type == attr::I64 || type == attr::F64; }

inline std::string check_attributes(const std::vector<Attribute> &attrs, const std::string &owner) {
	std::set<std::string> seen;
	for (const Attribute &a : attrs) {
		if (!valid_utf8(a.name)) return owner + ": an attribute name is not UTF-8";
		if (!seen.insert(a.name).second) return owner + ": attribute name \"" + a.name + "\" repeats";
		if (wide_attr(a.type) && a.value.size() % 8 != 0)
			return owner + ": attribute \"" + a.name + "\" has a length that is not a multiple of 8";
		if (a.value.size() > 0xFFFFFFFFull) return owner + ": attribute \"" + a.name + "\" is too large";
	}
	return {};
}
} // namespace detail

// Returns an empty string when the image obeys SPEC.md, or the first rule that it breaks.
inline std::string check_image(const Image &image) {
	std::string err = detail::check_attributes(image.attributes, "image");
	if (!err.empty()) return err;
	std::set<std::string> layer_names;
	for (size_t li = 0; li < image.layers.size(); ++li) {
		const Layer &l = image.layers[li];
		std::string  who = "layer " + std::to_string(li);
		if (!detail::valid_utf8(l.name)) return who + ": the name is not UTF-8";
		if (!layer_names.insert(l.name).second) return who + ": layer name \"" + l.name + "\" repeats";
		if (l.channels.empty() || l.channels.size() > kMaxChannels) return who + ": the channel count is out of range";
		std::set<std::string> names;
		for (const Channel &c : l.channels) {
			if (!detail::valid_utf8(c.name)) return who + ": a channel name is not UTF-8";
			if (!detail::legal_bits(c.type, c.bits))
				return who + ": channel \"" + c.name + "\" has a type or a width that SPEC.md does not list";
			if (c.fill & ~bit_mask(c.bits)) return who + ": channel \"" + c.name + "\" has fill bits above its width";
			if (c.type == SampleType::Pad) {
				if (c.fill != 0) return who + ": a pad channel has a fill that is not 0";
			} else if (!names.insert(c.name).second) {
				return who + ": channel name \"" + c.name + "\" repeats";
			}
		}
		if (l.filter != Filter::None && l.filter != Filter::Predict && l.filter != Filter::Auto)
			return who + ": the filter is not known";
		if (l.width != 0 && l.height != 0) {
			Grid g(l, std::min(l.width, tile_width(l)), std::min(l.height, tile_height(l)));
			if (g.size() > 0xFFFFFFFFull || predict_size(l, g.width(), g.height()) > 0xFFFFFFFFull)
				return who + ": a tile is too large, use a smaller tile size";
		}
		err = detail::check_attributes(l.attributes, who);
		if (!err.empty()) return err;
	}
	return {};
}

// ---- Image Directory ----

namespace detail {
inline void put_u16(std::vector<uint8_t> &b, size_t at, uint16_t v) {
	b[at] = uint8_t(v);
	b[at + 1] = uint8_t(v >> 8);
}
inline void put_u32(std::vector<uint8_t> &b, size_t at, uint32_t v) {
	for (int i = 0; i < 4; ++i) b[at + i] = uint8_t(v >> (8 * i));
}
inline void put_u64(std::vector<uint8_t> &b, size_t at, uint64_t v) {
	for (int i = 0; i < 8; ++i) b[at + i] = uint8_t(v >> (8 * i));
}
inline uint16_t get_u16(const uint8_t *p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t get_u32(const uint8_t *p) {
	return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint64_t get_u64(const uint8_t *p) { return uint64_t(get_u32(p)) | (uint64_t(get_u32(p + 4)) << 32); }

// Lays a directory out in the canonical order of SPEC.md.
class DirectoryBuilder {
public:
	uint64_t reserve(uint64_t size, uint64_t align) {
		end_ = (end_ + align - 1) / align * align;
		uint64_t at = end_;
		end_ += size;
		return at;
	}
	uint32_t name(const std::string &s) {
		if (s.empty()) return 0;
		uint64_t at = reserve(4 + s.size() + 1, 4);
		grow();
		if (bad()) return 0;
		put_u32(bytes, size_t(at), uint32_t(s.size()));
		std::memcpy(bytes.data() + at + 4, s.data(), s.size());
		return uint32_t(at);
	}
	uint32_t value(const Attribute &a) {
		if (a.value.empty()) return 0;
		uint64_t at = reserve(a.value.size(), wide_attr(a.type) ? 8 : 4);
		grow();
		if (bad()) return 0;
		std::memcpy(bytes.data() + at, a.value.data(), a.value.size());
		return uint32_t(at);
	}
	void attribute(size_t record, const Attribute &a) {
		put_u32(bytes, record, name(a.name));
		put_u32(bytes, record + 4, a.type);
		put_u32(bytes, record + 8, value(a));
		put_u32(bytes, record + 12, uint32_t(a.value.size()));
	}
	void grow() {
		if (!bad()) bytes.resize(size_t(end_));
	}
	bool bad() const { return end_ > 0xFFFFFFFFull; }

	std::vector<uint8_t> bytes;

private:
	uint64_t end_ = 0;
};
} // namespace detail

// Writes the Image Directory payload. `tiles` holds the tile table of each layer.
// Returns nothing when the directory does not fit in a block.
inline std::optional<std::vector<uint8_t>> build_directory(const Image                              &image,
                                                           const std::vector<std::vector<uint64_t>> &tiles) {
	using namespace detail;
	DirectoryBuilder d;
	size_t           nl = image.layers.size();
	d.reserve(kHeaderSize, 8);
	uint64_t layers_at = d.reserve(uint64_t(nl) * kLayerRecordSize, 8);
	uint64_t attrs_at = d.reserve(uint64_t(image.attributes.size()) * kAttributeRecordSize, 8);
	std::vector<uint64_t> chans_at(nl), lattrs_at(nl), tiles_at(nl);
	for (size_t i = 0; i < nl; ++i) {
		chans_at[i] = d.reserve(uint64_t(image.layers[i].channels.size()) * kChannelRecordSize, 8);
		lattrs_at[i] = d.reserve(uint64_t(image.layers[i].attributes.size()) * kAttributeRecordSize, 8);
	}
	for (size_t i = 0; i < nl; ++i) tiles_at[i] = tiles[i].empty() ? 0 : d.reserve(uint64_t(tiles[i].size()) * 8, 8);
	if (d.bad()) return std::nullopt;
	d.grow();

	std::vector<uint8_t> &b = d.bytes;
	put_u16(b, 0, kVersionMajor);
	put_u16(b, 2, kVersionMinor);
	put_u32(b, 8, image.width);
	put_u32(b, 12, image.height);
	put_u32(b, 16, uint32_t(nl));
	put_u32(b, 20, nl ? uint32_t(layers_at) : 0);
	put_u32(b, 24, uint32_t(image.attributes.size()));
	put_u32(b, 28, image.attributes.empty() ? 0 : uint32_t(attrs_at));
	put_u16(b, 32, uint16_t(kLayerRecordSize));
	put_u16(b, 34, uint16_t(kChannelRecordSize));
	put_u16(b, 36, uint16_t(kAttributeRecordSize));

	for (size_t i = 0; i < image.attributes.size(); ++i)
		d.attribute(size_t(attrs_at) + i * kAttributeRecordSize, image.attributes[i]);
	for (size_t i = 0; i < nl; ++i) {
		const Layer &l = image.layers[i];
		size_t       rec = size_t(layers_at) + i * kLayerRecordSize;
		put_u32(b, rec, d.name(l.name));
		put_u32(b, rec + 4, l.planar ? 1 : 0);
		put_u32(b, rec + 8, uint32_t(l.x));
		put_u32(b, rec + 12, uint32_t(l.y));
		put_u32(b, rec + 16, l.width);
		put_u32(b, rec + 20, l.height);
		put_u32(b, rec + 24, tile_width(l));
		put_u32(b, rec + 28, tile_height(l));
		put_u32(b, rec + 32, uint32_t(l.channels.size()));
		put_u32(b, rec + 36, uint32_t(chans_at[i]));
		put_u32(b, rec + 40, uint32_t(tiles_at[i]));
		put_u32(b, rec + 44, uint32_t(l.attributes.size()));
		put_u32(b, rec + 48, l.attributes.empty() ? 0 : uint32_t(lattrs_at[i]));
		for (size_t c = 0; c < l.channels.size(); ++c) {
			const Channel &ch = l.channels[c];
			size_t         cr = size_t(chans_at[i]) + c * kChannelRecordSize;
			put_u32(b, cr, d.name(ch.name));
			put_u16(b, cr + 4, uint16_t(ch.type));
			put_u16(b, cr + 6, ch.bits);
			put_u32(b, cr + 8, ch.srgb ? 1 : 0);
			put_u64(b, cr + 16, ch.fill);
		}
		for (size_t a = 0; a < l.attributes.size(); ++a)
			d.attribute(size_t(lattrs_at[i]) + a * kAttributeRecordSize, l.attributes[a]);
		for (size_t t = 0; t < tiles[i].size(); ++t) put_u64(b, size_t(tiles_at[i]) + t * 8, tiles[i][t]);
	}
	if (d.bad()) return std::nullopt;
	return std::move(d.bytes);
}

namespace detail {
// Reads a directory payload. Each region is checked against the payload before it is used.
class DirectoryParser {
public:
	DirectoryParser(const uint8_t *p, uint64_t n) : p_(p), n_(n), budget_(n) {}

	Status      status = Status::Ok;
	std::string error;

	bool fail(Status s, std::string msg) {
		if (status == Status::Ok) {
			status = s;
			error = std::move(msg);
		}
		return false;
	}

	// The regions of a directory do not overlap, so their sizes add up to the payload length at most.
	bool spend(uint64_t size) {
		if (size > budget_) return fail(Status::Format, "directory regions overlap");
		budget_ -= size;
		return true;
	}

	bool region(uint64_t off, uint64_t count, uint64_t stride, uint64_t align, const char *what) {
		if (count == 0) return true;
		if (off % align != 0) return fail(Status::Format, std::string(what) + ": the offset is not aligned");
		if (off > n_ || count > (n_ - off) / stride)
			return fail(Status::Format, std::string(what) + ": the region is outside the directory");
		return spend(count * stride);
	}

	bool name(uint32_t off, std::string &out, const char *what) {
		out.clear();
		if (off == 0) return true;
		if (off % 4 != 0) return fail(Status::Format, std::string(what) + ": the name offset is not aligned");
		if (off > n_ || n_ - off < 5) return fail(Status::Format, std::string(what) + ": the name is outside the directory");
		uint64_t len = get_u32(p_ + off);
		if (len > n_ - off - 5) return fail(Status::Format, std::string(what) + ": the name is outside the directory");
		if (p_[off + 4 + len] != 0) return fail(Status::Format, std::string(what) + ": the name has no terminator");
		out.assign(reinterpret_cast<const char *>(p_ + off + 4), size_t(len));
		if (!valid_utf8(out)) return fail(Status::Format, std::string(what) + ": the name is not UTF-8");
		return spend(len + 5);
	}

	bool attributes(uint64_t off, uint64_t count, uint64_t stride, std::vector<Attribute> &out, const char *what) {
		if (!region(off, count, stride, 4, what)) return false;
		std::set<std::string> seen;
		out.resize(size_t(count));
		for (uint64_t i = 0; i < count; ++i) {
			const uint8_t *r = p_ + off + i * stride;
			Attribute     &a = out[size_t(i)];
			if (!name(get_u32(r), a.name, what)) return false;
			if (!seen.insert(a.name).second) return fail(Status::Format, std::string(what) + ": an attribute name repeats");
			a.type = get_u32(r + 4);
			uint64_t voff = get_u32(r + 8), vlen = get_u32(r + 12);
			bool     wide = wide_attr(a.type);
			if (wide && vlen % 8 != 0)
				return fail(Status::Format, std::string(what) + ": a value length is not a multiple of 8");
			if (!region(voff, vlen, 1, wide ? 8 : 4, what)) return false;
			if (vlen) a.value.assign(p_ + voff, p_ + voff + vlen);
		}
		return true;
	}

	bool parse(Image &image, std::vector<std::vector<uint64_t>> &tiles) {
		if (n_ < kHeaderSize) return fail(Status::Format, "the directory is shorter than its header");
		spend(kHeaderSize);
		if (get_u16(p_) != kVersionMajor)
			return fail(Status::Version, "directory version " + std::to_string(get_u16(p_)) + " is not supported");
		image.width = get_u32(p_ + 8);
		image.height = get_u32(p_ + 12);
		uint64_t nl = get_u32(p_ + 16), layers_at = get_u32(p_ + 20);
		uint64_t na = get_u32(p_ + 24), attrs_at = get_u32(p_ + 28);
		uint64_t lrs = get_u16(p_ + 32), crs = get_u16(p_ + 34), ars = get_u16(p_ + 36);
		if (lrs < kLayerRecordSize || crs < kChannelRecordSize || ars < kAttributeRecordSize || lrs % 8 || crs % 8 ||
		    ars % 8)
			return fail(Status::Format, "a record size is not legal");
		if (!attributes(attrs_at, na, ars, image.attributes, "image attributes")) return false;
		if (!region(layers_at, nl, lrs, 4, "layers")) return false;
		image.layers.resize(size_t(nl));
		tiles.resize(size_t(nl));
		std::set<std::string> layer_names;
		for (uint64_t i = 0; i < nl; ++i) {
			const uint8_t *r = p_ + layers_at + i * lrs;
			Layer         &l = image.layers[size_t(i)];
			if (!name(get_u32(r), l.name, "layer")) return false;
			if (!layer_names.insert(l.name).second) return fail(Status::Format, "a layer name repeats");
			l.planar = (get_u32(r + 4) & 1) != 0;
			l.x = int32_t(get_u32(r + 8));
			l.y = int32_t(get_u32(r + 12));
			l.width = get_u32(r + 16);
			l.height = get_u32(r + 20);
			l.tile_width = get_u32(r + 24);
			l.tile_height = get_u32(r + 28);
			if (l.tile_width == 0 || l.tile_height == 0) return fail(Status::Format, "layer: a tile size is 0");
			uint64_t nc = get_u32(r + 32), chans_at = get_u32(r + 36), tiles_at = get_u32(r + 40);
			if (nc == 0 || nc > kMaxChannels) return fail(Status::Format, "layer: the channel count is out of range");
			if (!region(chans_at, nc, crs, 4, "channels")) return false;
			l.channels.resize(size_t(nc));
			std::set<std::string> names;
			for (uint64_t c = 0; c < nc; ++c) {
				const uint8_t *cr = p_ + chans_at + c * crs;
				Channel       &ch = l.channels[size_t(c)];
				if (!name(get_u32(cr), ch.name, "channel")) return false;
				unsigned type = get_u16(cr + 4);
				ch.bits = get_u16(cr + 6);
				if (type > unsigned(SampleType::UFloat) || !legal_bits(SampleType(type), ch.bits))
					return fail(Status::Format, "channel: the type or the width is not in SPEC.md");
				ch.type = SampleType(type);
				ch.srgb = (get_u32(cr + 8) & 1) != 0;
				ch.fill = get_u64(cr + 16);
				if (ch.type == SampleType::Pad) {
					ch.fill = 0;
				} else {
					if (ch.fill & ~bit_mask(ch.bits)) return fail(Status::Format, "channel: fill has bits above the width");
					if (!names.insert(ch.name).second) return fail(Status::Format, "a channel name repeats");
				}
			}
			if (!attributes(get_u32(r + 48), get_u32(r + 44), ars, l.attributes, "layer attributes")) return false;
			uint64_t count = tile_total(l);
			if (!region(tiles_at, count, 8, 8, "tile table")) return false;
			tiles[size_t(i)].resize(size_t(count));
			for (uint64_t t = 0; t < count; ++t) {
				uint64_t off = get_u64(p_ + tiles_at + t * 8);
				if ((off & 7) > uint64_t(Filter::Predict) || (off != 0 && (off & ~uint64_t(7)) == 0))
					return fail(Status::Format, "tile table: an entry has an unknown filter or no offset");
				tiles[size_t(i)][size_t(t)] = off;
			}
		}
		return true;
	}

private:
	const uint8_t *p_;
	uint64_t       n_;
	uint64_t       budget_;
};
} // namespace detail

// Reads an Image Directory payload into `image` and the tile table of each layer into `tiles`.
inline Status parse_directory(const uint8_t *payload, uint64_t length, Image &image,
                              std::vector<std::vector<uint64_t>> &tiles, std::string *error = nullptr) {
	detail::DirectoryParser p(payload, length);
	image = Image{};
	tiles.clear();
	p.parse(image, tiles);
	if (error) *error = p.error;
	return p.status;
}

// ---- Codecs ----

// The codec work that the binpazer core does not do. Empty hooks leave `stored` as the one codec that works.
struct Codecs {
	std::function<std::optional<std::vector<uint8_t>>(uint16_t codec_id, const void *src, uint64_t len)> compress;
	std::function<bool(const binpazer::Compression &c, const void *stored, void *dst, uint64_t dst_len)> decompress;
};

// The codecs of binpazer_codec.c. A program that calls this links that file and its libraries.
inline Codecs binpazer_codecs() {
	Codecs c;
	c.compress = [](uint16_t id, const void *src, uint64_t len) { return binpazer::compress(id, src, len); };
	c.decompress = [](const binpazer::Compression &e, const void *stored, void *dst, uint64_t dst_len) {
		return binpazer_decompress(&e, stored, dst, dst_len) == BINPAZER_OK;
	};
	return c;
}

// ---- Writer ----

struct WriterOptions {
	binpazer::Guid writer_guid = kWriterGuid;
	std::string    writer_name = "imgpazer";
	// A CRC on each block. Clear it for a file whose tiles a shader writes.
	bool crc = true;
	uint16_t codec = 0;
	Codecs   codecs;
};

// A growable file in memory, with callbacks for Writer.
struct MemoryFile {
	std::vector<uint8_t> bytes;
	size_t               pos = 0;

	binpazer::WriteFn writer() {
		return [this](const void *buf, size_t n) {
			if (pos + n > bytes.size()) bytes.resize(pos + n);
			if (n) std::memcpy(bytes.data() + pos, buf, n);
			pos += n;
			return n;
		};
	}
	binpazer::SeekFn seeker() {
		return [this](uint64_t off) {
			if (off > bytes.size()) return false;
			pos = size_t(off);
			return true;
		};
	}
};

class Writer {
public:
	// Writes the file header at once. Tiles follow in the order of the calls, and finish() writes the directory.
	Writer(binpazer::WriteFn write, Image image, WriterOptions options = {}, binpazer::SeekFn seek = {})
		: image_(std::move(image)), opt_(std::move(options)) {
		for (Layer &l : image_.layers) {
			l.tile_width = imgpazer::tile_width(l);
			l.tile_height = imgpazer::tile_height(l);

		}
		std::string err = check_image(image_);
		if (!err.empty()) {
			fail(Status::Invalid, err);
			return;
		}
		tiles_.resize(image_.layers.size());
		for (size_t i = 0; i < image_.layers.size(); ++i) {
			uint64_t count = tile_total(image_.layers[i]);
			if (count > 0x1FFFFFFFull) {
				fail(Status::Invalid, "layer " + std::to_string(i) + ": the tile table is too large");
				return;
			}
			tiles_[i].assign(size_t(count), 0);
		}
		// A writer that cannot seek declares the compression version before the first block.
		uint16_t minor = (opt_.codec != 0 && !seek) ? BINPAZER_VERSION_MINOR_COMPRESSION : BINPAZER_VERSION_MINOR;
		std::vector<binpazer::TypeDef> defs = {
			{kDirectoryTypeId, kDirectoryGuid, "ImageDirectory"},
			{kTileTypeId, kTileGuid, "ImageTile"},
		};
		w_.emplace(std::move(write), opt_.writer_guid, opt_.writer_name, defs, std::move(seek), minor);
		check_container();
	}

	Status             status() const { return status_; }
	bool               ok() const { return status_ == Status::Ok; }
	const std::string &error() const { return error_; }
	// The image with each tile size made explicit.
	const Image &image() const { return image_; }
	uint64_t tile_offset(size_t layer, uint32_t tx, uint32_t ty) const {
		const Layer &l = image_.layers[layer];
		return tiles_[layer][size_t(ty) * tiles_x(l) + tx] & ~uint64_t(7);
	}
	// The filter of a tile that is written.
	Filter tile_filter(size_t layer, uint32_t tx, uint32_t ty) const {
		return Filter(tiles_[layer][size_t(ty) * tiles_x(image_.layers[layer]) + tx] & 7);
	}

	// Writes one tile. `data` is the packed tile data of SPEC.md and `len` is its exact size.
	Status write_tile(size_t layer, uint32_t tx, uint32_t ty, const void *data, uint64_t len) {
		Status    why;
		uint64_t *entry = slot(layer, tx, ty, why);
		if (!entry) return why;
		if (*entry != 0) return misuse("the tile is already written");
		Rect r = tile_rect(image_.layers[layer], tx, ty);
		Grid g(image_.layers[layer], r.width, r.height);
		if (len != g.size()) return misuse("the tile data has the wrong size");
		Filter               policy = image_.layers[layer].filter;
		bool                 with_plain = policy != Filter::Predict;
		bool                 with_predict = policy == Filter::Predict || (policy == Filter::Auto && opt_.codec != 0);
		std::vector<uint8_t> filtered;
		if (with_predict) filtered = predict_encode(image_.layers[layer], g, static_cast<const uint8_t *>(data));
		bool     real_codec = opt_.codec != 0 && opt_.codec != binpazer::codec::Stored;
		uint64_t at = w_->offset();
		uint16_t flags = binpazer::flag::Critical | (opt_.crc ? binpazer::flag::HasCrc : 0);
		std::optional<std::vector<uint8_t>> enc_plain, enc_predict;
		if (real_codec) {
			if (!opt_.codecs.compress) return fail(Status::Codec, "the writer has no codec hooks");
			if (with_plain) enc_plain = opt_.codecs.compress(opt_.codec, data, len);
			if (with_predict) enc_predict = opt_.codecs.compress(opt_.codec, filtered.data(), filtered.size());
			if ((with_plain && !enc_plain) || (with_predict && !enc_predict))
				return fail(Status::Codec, "codec " + std::to_string(opt_.codec) + " did not encode the tile");
		}
		uint64_t plain_cost = real_codec && with_plain ? enc_plain->size() : len;
		uint64_t predict_cost = real_codec && with_predict ? enc_predict->size() : filtered.size();
		bool     predict = with_predict && (!with_plain || predict_cost < plain_cost);
		const void *body = predict ? filtered.data() : data;
		uint64_t    body_len = predict ? filtered.size() : len;
		if (opt_.codec == 0) {
			w_->block(kTileTypeId, flags, body, body_len);
		} else if (!real_codec) {
			w_->compressed_block(kTileTypeId, flags, opt_.codec, body, body_len, body_len);
		} else {
			const std::vector<uint8_t> &enc = predict ? *enc_predict : *enc_plain;
			w_->compressed_block(kTileTypeId, flags, opt_.codec, enc.data(), enc.size(), body_len);
		}
		if (check_container() != Status::Ok) return status_;
		*entry = at | (predict ? uint64_t(Filter::Predict) : 0);
		return Status::Ok;
	}

	// Points a tile at the block of a tile that is already written. Both tiles hold the same data.
	Status share_tile(size_t layer, uint32_t tx, uint32_t ty, size_t from_layer, uint32_t from_tx, uint32_t from_ty) {
		Status    why;
		uint64_t *entry = slot(layer, tx, ty, why);
		if (!entry) return why;
		uint64_t *from = slot(from_layer, from_tx, from_ty, why);
		if (!from) return why;
		if (*entry != 0) return misuse("the tile is already written");
		if (*from == 0) return misuse("the source tile is not written");
		Rect a = tile_rect(image_.layers[layer], tx, ty), b = tile_rect(image_.layers[from_layer], from_tx, from_ty);
		const Layer &to = image_.layers[layer], &src = image_.layers[from_layer];
		Filter       used = Filter(*from & 7);
		if (Grid(to, a.width, a.height).size() != Grid(src, b.width, b.height).size() ||
		    stored_size(to, Grid(to, a.width, a.height), used) != stored_size(src, Grid(src, b.width, b.height), used))
			return misuse("the two tiles have different data sizes");
		*entry = *from;
		return Status::Ok;
	}

	// Splits the packed data of a whole layer into its tiles and writes each tile that is not written yet.
	// With `sparse`, a tile in which every sample is the fill stays absent.
	Status write_layer(size_t layer, const void *data, uint64_t len, bool sparse = false) {
		if (Status g = guard(); g != Status::Ok) return g;
		if (layer >= image_.layers.size()) return misuse("no such layer");
		const Layer &l = image_.layers[layer];
		Grid         whole(l, l.width, l.height);
		if (len != whole.size()) return misuse("the layer data has the wrong size");
		if (l.width == 0 || l.height == 0) return Status::Ok;
		const uint8_t *src = static_cast<const uint8_t *>(data);
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				if (tile_offset(layer, tx, ty) != 0) continue;
				Rect                 r = tile_rect(l, tx, ty);
				Grid                 g(l, r.width, r.height);
				std::vector<uint8_t> tile(size_t(g.size()));
				copy_region(g, tile.data(), 0, 0, whole, src, r.x, r.y, r.width, r.height);
				if (sparse && tile == fill_data(l, g)) continue;
				if (write_tile(layer, tx, ty, tile.data(), tile.size()) != Status::Ok) return status_;
			}
		}
		return Status::Ok;
	}

	// Writes the Image Directory, the Block Index and the footer.
	Status finish() {
		if (Status g = guard(); g != Status::Ok) return g;
		auto dir = build_directory(image_, tiles_);
		if (!dir || dir->size() > 0xFFFFFFFFull) return fail(Status::Invalid, "the directory is too large");
		uint16_t flags = binpazer::flag::Critical | (opt_.crc ? binpazer::flag::HasCrc : 0);
		w_->block(kDirectoryTypeId, flags, dir->data(), dir->size());
		w_->write_index();
		w_->end();
		finished_ = true;
		return check_container();
	}

private:
	Status guard() {
		if (status_ != Status::Ok) return status_;
		if (finished_) return misuse("the file is finished");
		return Status::Ok;
	}
	// A misuse does not stop the writer: the file is still correct.
	Status misuse(std::string msg) {
		error_ = std::move(msg);
		return Status::Invalid;
	}
	Status fail(Status s, std::string msg) {
		if (status_ == Status::Ok) {
			status_ = s;
			error_ = std::move(msg);
		}
		return status_;
	}
	Status check_container() {
		if (w_ && !w_->ok()) fail(Status::Io, "binpazer writer error " + std::to_string(int(w_->status())));
		return status_;
	}
	// Returns the tile table entry, or nothing with the reason in `why`.
	uint64_t *slot(size_t layer, uint32_t tx, uint32_t ty, Status &why) {
		why = guard();
		if (why != Status::Ok) return nullptr;
		if (layer >= image_.layers.size() || tx >= tiles_x(image_.layers[layer]) || ty >= tiles_y(image_.layers[layer])) {
			why = misuse("no such tile");
			return nullptr;
		}
		return &tiles_[layer][size_t(ty) * tiles_x(image_.layers[layer]) + tx];
	}

	Image                              image_;
	WriterOptions                      opt_;
	std::optional<binpazer::Writer>    w_;
	std::vector<std::vector<uint64_t>> tiles_;
	Status                             status_ = Status::Ok;
	std::string                        error_;
	bool                               finished_ = false;
};

// ---- Reader ----

struct ReaderOptions {
	// A known size bounds each read.
	uint64_t input_size = 0;
	// The largest single buffer that the reader allocates for file data.
	uint64_t max_alloc = uint64_t(1) << 30;
	Codecs   codecs;
};

class Reader {
public:
	// Reads the container header and the Image Directory. The input needs a seek callback.
	Reader(binpazer::ReadFn read, binpazer::SeekFn seek, ReaderOptions options = {}) : opt_(std::move(options)) {
		io_.read = std::move(read);
		io_.seek = std::move(seek);
		open();
	}
	// Reads a file that is in memory. The memory stays valid while the reader lives.
	Reader(const void *data, size_t size, ReaderOptions options = {}) : opt_(std::move(options)) {
		const uint8_t *p = static_cast<const uint8_t *>(data);
		opt_.input_size = size;
		io_.read = [this, p, size](void *buf, size_t n) {
			size_t left = size - mem_pos_;
			if (n > left) n = left;
			if (n) std::memcpy(buf, p + mem_pos_, n);
			mem_pos_ += n;
			return n;
		};
		io_.seek = [this, size](uint64_t off) {
			if (off > size) return false;
			mem_pos_ = size_t(off);
			return true;
		};
		open();
	}

	Reader(const Reader &) = delete;
	Reader &operator=(const Reader &) = delete;

	Status             status() const { return status_; }
	bool               ok() const { return status_ == Status::Ok; }
	const std::string &error() const { return error_; }
	const Image       &image() const { return image_; }
	// The file offset of the Image Directory payload: what a shader needs to read the file.
	uint64_t directory_offset() const { return directory_offset_; }
	uint64_t tile_offset(size_t layer, uint32_t tx, uint32_t ty) const {
		return tiles_[layer][size_t(ty) * tiles_x(image_.layers[layer]) + tx] & ~uint64_t(7);
	}
	// The filter of a tile that is present.
	Filter tile_filter(size_t layer, uint32_t tx, uint32_t ty) const {
		return Filter(tiles_[layer][size_t(ty) * tiles_x(image_.layers[layer]) + tx] & 7);
	}

	// Reads the data of one tile. An absent tile gives its fill.
	Status read_tile(size_t layer, uint32_t tx, uint32_t ty, std::vector<uint8_t> &out) {
		if (status_ != Status::Ok) return status_;
		if (layer >= image_.layers.size() || tx >= tiles_x(image_.layers[layer]) || ty >= tiles_y(image_.layers[layer]))
			return note(Status::Invalid, "no such tile");
		const Layer &l = image_.layers[layer];
		Rect         r = tile_rect(l, tx, ty);
		Grid         g(l, r.width, r.height);
		Filter   used = tile_filter(layer, tx, ty);
		// The predict filter holds three rows of words while it runs.
		uint64_t rows = used == Filter::Predict ? uint64_t(r.width) * 24 : 0;
		if (g.size() > opt_.max_alloc || stored_size(l, g, used) > opt_.max_alloc || rows > opt_.max_alloc)
			return note(Status::Limit, "the tile is larger than max_alloc");
		uint64_t at = tile_offset(layer, tx, ty);
		if (at == 0) {
			out = fill_data(l, g);
			return Status::Ok;
		}
		if (used != Filter::Predict) return read_block(at, g.size(), out);
		std::vector<uint8_t> filtered;
		Status               s = read_block(at, stored_size(l, g, used), filtered);
		if (s != Status::Ok) return s;
		out.assign(size_t(g.size()), 0);
		if (!predict_decode(l, g, filtered.data(), filtered.size(), out.data()))
			return note(Status::Format, "a tile has a predictor that SPEC.md does not list");
		return Status::Ok;
	}

	// Reads the packed data of a whole layer. Absent tiles give their fill.
	Status read_layer(size_t layer, std::vector<uint8_t> &out) {
		if (status_ != Status::Ok) return status_;
		if (layer >= image_.layers.size()) return note(Status::Invalid, "no such layer");
		const Layer &l = image_.layers[layer];
		Grid         whole(l, l.width, l.height);
		if (whole.size() > opt_.max_alloc) return note(Status::Limit, "the layer is larger than max_alloc");
		out.assign(size_t(whole.size()), 0);
		if (l.width == 0 || l.height == 0) return Status::Ok;
		std::vector<uint8_t> tile;
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				Status s = read_tile(layer, tx, ty, tile);
				if (s != Status::Ok) return s;
				Rect r = tile_rect(l, tx, ty);
				copy_region(whole, out.data(), r.x, r.y, Grid(l, r.width, r.height), tile.data(), 0, 0, r.width,
				            r.height);
			}
		}
		return Status::Ok;
	}

private:
	static size_t tramp_read(void *c, void *b, size_t n) { return static_cast<binpazer::detail::IoCtx *>(c)->read(b, n); }
	static int    tramp_seek(void *c, uint64_t o) { return static_cast<binpazer::detail::IoCtx *>(c)->seek(o) ? 0 : -1; }

	// A failure of one read does not stop the reader.
	Status note(Status s, std::string msg) {
		error_ = std::move(msg);
		return s;
	}
	Status fatal(Status s, std::string msg) {
		status_ = s;
		error_ = std::move(msg);
		return s;
	}
	static Status map(int s) {
		switch (s) {
		case BINPAZER_OK:
			return Status::Ok;
		case BINPAZER_ERR_MAGIC:
			return Status::NotImage;
		case BINPAZER_ERR_VERSION:
			return Status::Version;
		case BINPAZER_ERR_CRC:
			return Status::Crc;
		case BINPAZER_ERR_FORMAT:
		case BINPAZER_ERR_RANGE:
		case BINPAZER_ERR_CAPACITY:
			return Status::Format;
		default:
			return Status::Io;
		}
	}
	// Takes the error of the binpazer reader and clears it, so the next read starts clean.
	Status container_error(const char *what) {
		int s = r_.err;
		r_.err = BINPAZER_OK;
		return note(s == BINPAZER_OK ? Status::Io : map(s), std::string(what) + ": binpazer error " + std::to_string(s));
	}
	bool in_input(const binpazer_block &b) const {
		if (opt_.input_size == 0) return true;
		return b.payload_offset <= opt_.input_size && b.payload_len <= opt_.input_size - b.payload_offset;
	}

	void open() {
		if (!io_.seek) {
			fatal(Status::Invalid, "the reader needs a seek callback");
			return;
		}
		entries_.resize(256);
		size_t n = 0;
		int    s = binpazer_reader_begin(&r_, tramp_read, tramp_seek, &io_, nullptr, 0, entries_.data(), entries_.size(), &n);
		if (s == BINPAZER_ERR_CAPACITY && n <= binpazer::detail::kMaxTypeEntries && io_.seek(0)) {
			entries_.resize(n);
			n = 0;
			s = binpazer_reader_begin(&r_, tramp_read, tramp_seek, &io_, nullptr, 0, entries_.data(), entries_.size(), &n);
		}
		if (s != BINPAZER_OK) {
			fatal(map(s), "binpazer header: error " + std::to_string(s));
			return;
		}
		entries_.resize(n);
		if (r_.header_flags & BINPAZER_HEADER_FLAG_APPENDABLE) {
			fatal(Status::Format, "an imgpazer file is not appendable");
			return;
		}
		// A file that lost its end still holds whole blocks, so the length in its header is the check.
		if (opt_.input_size != 0 && r_.file_length != BINPAZER_FILE_LENGTH_UNKNOWN && r_.file_length != opt_.input_size) {
			fatal(Status::Format, "the file length in the header is not the size of the input");
			return;
		}
		bool     have_dir = false, have_tile = false;
		uint16_t dir_id = 0;
		for (const binpazer_type_entry &e : entries_) {
			if (!have_dir && std::memcmp(e.guid.bytes, kDirectoryGuid.bytes, 16) == 0) {
				have_dir = true;
				dir_id = e.type_id;
			}
			if (std::memcmp(e.guid.bytes, kTileGuid.bytes, 16) == 0) have_tile = true;
		}
		if (!have_dir) {
			fatal(Status::NotImage, "the Block Type Table has no Image Directory type");
			return;
		}
		if (!have_tile) {
			fatal(Status::Format, "the Block Type Table has no Image Tile type");
			return;
		}
		binpazer_index_entry found[2];
		size_t               count = 0;
		s = binpazer_reader_find(&r_, dir_id, found, 2, &count);
		if (s != BINPAZER_OK && s != BINPAZER_ERR_CAPACITY) {
			fatal(map(s), "find the Image Directory: binpazer error " + std::to_string(s));
			return;
		}
		if (count != 1) {
			fatal(Status::Format, "the file holds " + std::to_string(count) + " Image Directory blocks");
			return;
		}
		binpazer_block b{};
		s = binpazer_reader_at(&r_, entries_.data(), entries_.size(), found[0].offset, &b);
		if (s != BINPAZER_OK) {
			fatal(map(s), "read the Image Directory: binpazer error " + std::to_string(s));
			return;
		}
		if (b.type_id != dir_id || (b.flags & (BINPAZER_FLAG_COMPRESSED | BINPAZER_FLAG_LARGE_MODE))) {
			fatal(Status::Format, "the Image Directory block has an illegal type or flag");
			return;
		}
		if (!in_input(b)) {
			fatal(Status::Format, "the Image Directory runs past the end of the input");
			return;
		}
		if (b.payload_len > opt_.max_alloc) {
			fatal(Status::Limit, "the Image Directory is larger than max_alloc");
			return;
		}
		std::vector<uint8_t> payload(size_t(b.payload_len));
		s = binpazer_reader_read_payload(&r_, &b, payload.data(), payload.size());
		if (s != BINPAZER_OK) {
			fatal(map(s), "read the Image Directory: binpazer error " + std::to_string(s));
			return;
		}
		directory_offset_ = b.payload_offset;
		std::string err;
		Status      ps = parse_directory(payload.data(), payload.size(), image_, tiles_, &err);
		if (ps != Status::Ok) {
			fatal(ps, err);
			return;
		}
		if (opt_.input_size != 0) {
			for (const auto &table : tiles_)
				for (uint64_t at : table)
					if (at != 0 && ((at & ~uint64_t(7)) > opt_.input_size || opt_.input_size - (at & ~uint64_t(7)) < 8)) {
						fatal(Status::Format, "a tile table entry is outside the input");
						return;
					}
		}
	}

	Status read_block(uint64_t at, uint64_t size, std::vector<uint8_t> &out) {
		binpazer_block b{};
		if (binpazer_reader_at(&r_, entries_.data(), entries_.size(), at, &b) != BINPAZER_OK)
			return container_error("tile block");
		if (!b.known || std::memcmp(b.guid.bytes, kTileGuid.bytes, 16) != 0)
			return note(Status::Format, "a tile table entry does not name an Image Tile block");
		if (b.flags & BINPAZER_FLAG_LARGE_MODE) return note(Status::Format, "a tile block is in large mode");
		if (!in_input(b)) return note(Status::Format, "a tile block runs past the end of the input");
		if (!(b.flags & BINPAZER_FLAG_COMPRESSED)) {
			if (b.payload_len != size) return note(Status::Format, "a tile block has the wrong length");
			out.resize(size_t(size));
			if (binpazer_reader_read_payload(&r_, &b, out.data(), out.size()) != BINPAZER_OK)
				return container_error("tile block");
			return Status::Ok;
		}
		if (b.payload_len > opt_.max_alloc) return note(Status::Limit, "a tile block is larger than max_alloc");
		std::vector<uint8_t> stored(size_t(b.payload_len));
		if (binpazer_reader_read_payload(&r_, &b, stored.data(), stored.size()) != BINPAZER_OK)
			return container_error("tile block");
		binpazer::Compression c{};
		if (binpazer_compression_parse(stored.data(), stored.size(), &c) != BINPAZER_OK)
			return note(Status::Format, "a tile block has a bad Compression Envelope");
		if (c.uncompressed_length != size) return note(Status::Format, "a tile decodes to the wrong length");
		// A tile of pad channels alone filters to no bytes, and a codec has nothing to decode.
		if (size == 0) {
			out.clear();
			return Status::Ok;
		}
		const uint8_t *body = stored.data() + c.header_size;
		if (c.codec_id == binpazer::codec::Stored) {
			if (c.stored_length != size) return note(Status::Format, "a stored tile has the wrong length");
			out.assign(body, body + size);
			return Status::Ok;
		}
		if (!opt_.codecs.decompress)
			return note(Status::Codec, "codec " + std::to_string(c.codec_id) + " needs codec hooks");
		out.resize(size_t(size));
		if (!opt_.codecs.decompress(c, body, out.data(), size))
			return note(Status::Format, "codec " + std::to_string(c.codec_id) + " did not decode the tile");
		return Status::Ok;
	}

	ReaderOptions                      opt_;
	binpazer::detail::IoCtx            io_{};
	binpazer_reader                    r_{};
	std::vector<binpazer_type_entry>   entries_;
	Image                              image_;
	std::vector<std::vector<uint64_t>> tiles_;
	uint64_t                           directory_offset_ = 0;
	size_t                             mem_pos_ = 0;
	Status                             status_ = Status::Ok;
	std::string                        error_;
};

} // namespace imgpazer

#endif // IMGPAZER_HPP
