// refimg -- a layered image format on the binpazer container. See SPEC.md.
// It links the binpazer C core (binpazer.c) and does no file IO: the caller
// gives the read, write and seek callbacks.
#ifndef REFIMG_HPP
#define REFIMG_HPP

#include "binpazer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace refimg {

inline constexpr uint16_t kVersionMajor = 1;
inline constexpr uint16_t kVersionMinor = 0;

inline constexpr binpazer::Guid kWriterGuid    = {{0x72, 0x65, 0x66, 0x69, 0x6d, 0x67, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0}};
inline constexpr binpazer::Guid kDirectoryGuid = {{0x72, 0x65, 0x66, 0x69, 0x6d, 0x67, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 1}};
inline constexpr binpazer::Guid kTileGuid      = {{0x72, 0x65, 0x66, 0x69, 0x6d, 0x67, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 2}};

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
<<<<<<< HEAD
	// For a writer: with a codec, each tile takes the smaller of its encodings. A file never holds this value.
=======
	Rans    = 2,
	// For a writer: with a codec, each tile takes the smallest of its encodings. A file never holds this value.
>>>>>>> origin/master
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
			size_t   stride = step / 8;
			switch (c.bits) {
			case 8:
				for (uint32_t x = 0; x < width_; ++x, p += stride) p[0] = uint8_t(in[x]);
				return;
			case 16:
				for (uint32_t x = 0; x < width_; ++x, p += stride) {
					p[0] = uint8_t(in[x]);
					p[1] = uint8_t(uint64_t(in[x]) >> 8);
				}
				return;
			default:
				for (uint32_t x = 0; x < width_; ++x, p += stride)
					for (size_t i = 0; i < size_t(c.bits / 8); ++i) p[i] = uint8_t(uint64_t(in[x]) >> (8 * i));
				return;
			}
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
// A rANS tile has no fixed length, and this gives the length of its plain data.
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

// ---- rANS filter ----

// The side of a block of the rANS filter. Each block of each channel decodes on its own.
inline constexpr uint32_t kRansBlock = 64;

namespace detail {
inline constexpr unsigned kRansContexts = 16, kRansScaleBits = 11, kRansTokens = 136;
inline constexpr uint32_t kRansScale = 1u << kRansScaleBits, kRansLow = 1u << 15;

inline void     put_u32(std::vector<uint8_t> &b, size_t at, uint32_t v);
inline uint16_t get_u16(const uint8_t *p);
inline uint32_t get_u32(const uint8_t *p);

// The token of a coded sample.
inline unsigned rans_token(uint64_t z, unsigned &raw_bits) {
	if (z < 16) {
		raw_bits = 0;
		return unsigned(z);
	}
	unsigned n = bit_length(z) - 1;
	raw_bits = n - 1;
	return 16 + 2 * (n - 4) + unsigned((z >> (n - 1)) & 1);
}

// The count of tokens that a channel of `bits` bits can use.
inline unsigned rans_token_limit(unsigned bits) { return bits < 4 ? 1u << bits : 2 * bits + 8; }

// The context of a pixel from `c`.
inline unsigned rans_context(unsigned c) { return c < 8 ? c >> 1 : std::min(15u, 4 + ((c - 8) >> 2)); }

// The contexts of a row of a block from the tokens of the row above.
inline void rans_contexts(const uint8_t *above, uint32_t bw, uint8_t *context) {
	// A copy with each end repeated gives each pixel its neighbors with no test.
	uint8_t row[kRansBlock + 2];
	row[0] = above[0];
	std::memcpy(row + 1, above, bw);
	row[bw + 1] = above[bw - 1];
	for (uint32_t x = 0; x < bw; ++x) {
		unsigned u = row[x + 1], c = std::max(u, (unsigned(row[x]) + row[x + 2] + 1) >> 1);
		unsigned low = c >> 1, high = std::min(15u, 2 + (c >> 2));
		context[x] = uint8_t(c < 8 ? low : high);
	}
}

// Turns the token counts of one context into frequencies that sum to kRansScale. `end` gets the running sums.
inline unsigned rans_normalize(const uint64_t *counts, uint16_t *end) {
	uint64_t total = 0;
	unsigned count = 0, most = 0;
	for (unsigned s = 0; s < kRansTokens; ++s) {
		total += counts[s];
		if (counts[s]) count = s + 1;
		if (counts[s] > counts[most]) most = s;
	}
	if (!total) return 0;
	uint32_t freq[kRansTokens];
	int64_t  spare = kRansScale;
	for (unsigned s = 0; s < count; ++s) {
		freq[s] = counts[s] ? std::max<uint32_t>(1, uint32_t(counts[s] * kRansScale / total)) : 0;
		spare -= freq[s];
	}
	if (spare > 0) freq[most] += uint32_t(spare);
	while (spare < 0) {
		unsigned top = 0;
		for (unsigned s = 1; s < count; ++s)
			if (freq[s] > freq[top]) top = s;
		uint32_t cut = uint32_t(std::min<int64_t>(-spare, freq[top] - 1));
		freq[top] -= cut;
		spare += cut;
	}
	uint32_t sum = 0;
	for (unsigned s = 0; s < count; ++s) end[s] = uint16_t(sum += freq[s]);
	return count;
}

// One step of a stream, as `start << 16 | freq`.
inline uint32_t rans_symbol(const uint16_t *end, unsigned s) {
	uint32_t start = s ? end[s - 1] : 0;
	return start << 16 | (end[s] - start);
}
inline uint32_t rans_bits(unsigned k, uint32_t v) { return (v << (kRansScaleBits - k)) << 16 | (1u << (kRansScaleBits - k)); }

// The raw bits of one stream. They go to the back of the stream, and a decoder reads them from the end.
struct RansRawBits {
	std::vector<uint16_t> words;
	uint64_t              acc = 0;
	unsigned              have = 0;

	void put32(uint32_t v, unsigned count) {
		acc |= uint64_t(v) << have;
		for (have += count; have >= 16; have -= 16, acc >>= 16) words.push_back(uint16_t(acc));
	}
	void put(uint64_t v, unsigned count) {
		if (count > 32) {
			put32(uint32_t(v), 32);
			put32(uint32_t(v >> 32), count - 32);
		} else {
			put32(uint32_t(v), count);
		}
	}
	// Writes the words from the last to the first, and clears the state for the next stream.
	void finish(std::vector<uint8_t> &out) {
		if (have) words.push_back(uint16_t(acc));
		for (size_t i = words.size(); i-- > 0;) {
			out.push_back(uint8_t(words[i]));
			out.push_back(uint8_t(words[i] >> 8));
		}
		words.clear();
		acc = 0;
		have = 0;
	}
};

// A division of a state by a frequency as a multiply and a shift.
struct RansDivide {
	uint32_t multiply;
	uint32_t shift;
};
inline std::vector<RansDivide> rans_divide_table() {
	std::vector<RansDivide> t(kRansScale + 1, RansDivide{0, 0});
	for (uint32_t d = 1; d <= kRansScale; ++d) {
		unsigned log = bit_length(d - 1);
		t[d] = {uint32_t(((uint64_t(1) << (31 + log)) + d - 1) / d), 31 + log};
	}
	return t;
}

// Encodes the steps of one stream from the last to the first, so a decoder reads them from the first to the last.
inline void rans_flush(const std::vector<uint32_t> &steps, std::vector<uint16_t> &words, std::vector<uint8_t> &out) {
	static const std::vector<RansDivide> divide = rans_divide_table();
	uint32_t x = kRansLow;
	words.clear();
	for (size_t i = steps.size(); i-- > 0;) {
		uint32_t step = steps[i];
		uint32_t start = step >> 16, freq = step & 0xFFFF;
		if (x >= freq << 20) {
			words.push_back(uint16_t(x));
			x >>= 16;
		}
		const RansDivide &d = divide[freq];
		uint32_t          q = uint32_t(uint64_t(x) * d.multiply >> d.shift);
		x = (q << kRansScaleBits) + (x - q * freq) + start;
	}
	for (unsigned i = 0; i < 4; ++i) out.push_back(uint8_t(x >> (8 * i)));
	for (size_t i = words.size(); i-- > 0;) {
		out.push_back(uint8_t(words[i]));
		out.push_back(uint8_t(words[i] >> 8));
	}
}

// The coded samples of one block for one predictor, and their cost. `first` is the top left sample of the block.
template <class W>
inline uint64_t rans_block(unsigned predictor, const W *first, size_t stride, uint32_t bw, uint32_t bh, unsigned n,
                           W *coded) {
	uint64_t cost = 0;
	for (uint32_t y = 0; y < bh; ++y)
		cost += predict_row<W>(predictor, first + y * stride, y ? first + (y - 1) * stride : nullptr, bw, n,
		                              coded + size_t(y) * bw);
	return cost;
}

// Writes the section of one channel: the stream offsets, the tables, then one stream for each block.
template <class W>
inline void rans_channel(const Grid &grid, const uint8_t *data, size_t ci, const Channel &ch, std::vector<uint8_t> &out) {
	const uint32_t B = kRansBlock;
	uint32_t       w = grid.width(), h = grid.height();
	uint32_t       nbx = (w + B - 1) / B, nby = (h + B - 1) / B;
	unsigned       n = ch.bits;
	bool           mapped = has_order_map(ch.type);
	std::vector<W>        stripe(size_t(B) * w), coded(size_t(B) * B);
	std::vector<uint8_t>  predictors(size_t(nbx) * nby), tokens(size_t(B) * B);
	std::vector<uint64_t> counts(size_t(kRansContexts) * kRansTokens, 0);
	std::vector<uint32_t> steps;
	std::vector<uint16_t> words;
	RansRawBits           raw;
	uint16_t              end[kRansContexts][kRansTokens];
	unsigned              used[kRansContexts];
	size_t                base = out.size(), offsets = base;

	// The first pass selects the predictor of each block and counts the tokens. The second pass writes the streams.
	for (int pass = 0; pass < 2; ++pass) {
		if (pass == 1) {
			out.resize(base + 4 * (size_t(nbx) * nby + 1));
			for (unsigned k = 0; k < kRansContexts; ++k) {
				used[k] = rans_normalize(counts.data() + size_t(k) * kRansTokens, end[k]);
				out.push_back(uint8_t(used[k]));
				out.push_back(0);
				for (unsigned s = 0; s < used[k]; ++s) {
					out.push_back(uint8_t(end[k][s]));
					out.push_back(uint8_t(end[k][s] >> 8));
				}
			}
		}
		for (uint32_t by = 0; by < nby; ++by) {
			uint32_t bh = std::min(B, h - by * B);
			for (uint32_t y = 0; y < bh; ++y) {
				W *row = stripe.data() + size_t(y) * w;
				grid.load_row(data, ci, by * B + y, row);
				if (mapped)
					for (uint32_t x = 0; x < w; ++x) row[x] = W(order_key(ch.type, n, row[x]));
			}
			for (uint32_t bx = 0; bx < nbx; ++bx) {
				uint32_t        bw = std::min(B, w - bx * B);
				const W        *first = stripe.data() + size_t(bx) * B;
				uint8_t        &predictor = predictors[size_t(by) * nbx + bx];
				if (pass == 0) {
					uint64_t best = rans_block<W>(0, first, w, bw, bh, n, coded.data());
					// In a block of one row the other predictors all equal `left`.
					for (unsigned p = 1; p < (bh > 1 ? kPredictors : 2u); ++p) {
						uint64_t cost = rans_block<W>(p, first, w, bw, bh, n, coded.data());
						if (cost < best) {
							best = cost;
							predictor = uint8_t(p);
						}
					}
				}
				rans_block<W>(predictor, first, w, bw, bh, n, coded.data());
				steps.clear();
				if (pass == 1) steps.push_back(rans_bits(2, predictor));
				for (uint32_t y = 0; y < bh; ++y) {
					uint8_t above[kRansBlock];
					if (y) rans_contexts(tokens.data() + size_t(y - 1) * bw, bw, above);
					for (uint32_t x = 0; x < bw; ++x) {
						size_t   at = size_t(y) * bw + x;
						unsigned raw_bits;
						unsigned token = rans_token(coded[at], raw_bits);
						unsigned context = y ? above[x] : rans_context(x ? tokens[at - 1] : 0);
						tokens[at] = uint8_t(token);
						if (pass == 0) {
							++counts[size_t(context) * kRansTokens + token];
							continue;
						}
						steps.push_back(rans_symbol(end[context], token));
						if (raw_bits) raw.put(uint64_t(coded[at]) & bit_mask(raw_bits), raw_bits);
					}
				}
				if (pass == 0) continue;
				put_u32(out, offsets, uint32_t(out.size() - base));
				offsets += 4;
				rans_flush(steps, words, out);
				raw.finish(out);
			}
		}
	}
	put_u32(out, offsets, uint32_t(out.size() - base));
}

// The tables of one channel, ready for a decoder.
struct RansTable {
	// One entry for each slot: the token, its frequency from a later bit. This also covers the slot less the start of the token from a later bit.
	uint32_t slot[kRansScale];
};
// The entry of each slot of a table with no token. A stream that takes one is not legal.
inline constexpr uint32_t kRansUnused = 0x80000000u;

struct RansReader {
	const uint8_t *p, *end;
	uint32_t       x = 0;
	bool           ok = true;
	// The union of the table entries that the stream used.
	uint32_t       seen = 0;
	// The raw bits: the place of the next word, then the bits that wait.
	const uint8_t *tail = nullptr;
	uint64_t       acc = 0;
	unsigned       have = 0;

	uint32_t word() {
		if (end - p < 2) {
			ok = false;
			return 0;
		}
		uint32_t v = uint32_t(p[0]) | uint32_t(p[1]) << 8;
		p += 2;
		return v;
	}
	// Away from the end of the stream this has no branch on the state, which a processor cannot guess.
	void renorm() {
		if (end - p < 2) {
			if (x < kRansLow) x = x << 16 | word();
			return;
		}
		uint32_t next = x << 16 | uint32_t(p[0]) | uint32_t(p[1]) << 8;
		bool     low = x < kRansLow;
		x = low ? next : x;
		p += low ? 2 : 0;
	}
	uint32_t bits(unsigned k) {
		unsigned shift = kRansScaleBits - k;
		uint32_t slot = x & (kRansScale - 1);
		x = ((x >> kRansScaleBits) << shift) + (slot & ((1u << shift) - 1));
		renorm();
		return slot >> shift;
	}
	unsigned symbol(const RansTable &t) {
		uint32_t slot = x & (kRansScale - 1);
		uint32_t e = t.slot[slot];
		seen |= e;
		x = (e >> 8 & 0xFFF) * (x >> kRansScaleBits) + (e >> 20);
		renorm();
		return e & 0xFF;
	}
	// Takes bits from the raw bits, which run from the end of the stream toward its front.
	uint32_t take(unsigned count) {
		while (have < count) {
			if (tail - p < 2) {
				ok = false;
			} else {
				tail -= 2;
				acc |= uint64_t(uint32_t(tail[0]) | uint32_t(tail[1]) << 8) << have;
			}
			have += 16;
		}
		uint32_t v = uint32_t(acc & ((uint64_t(1) << count) - 1));
		acc >>= count;
		have -= count;
		return v;
	}
	uint64_t raw(unsigned count) {
		if (count <= 32) return take(count);
		uint64_t low = take(32);
		return low | uint64_t(take(count - 32)) << 32;
	}
};

// Decodes the streams of G blocks of the same size side by side. The streams do not depend on each other.
template <class W, unsigned G>
inline bool rans_blocks(const uint8_t *in, uint64_t length, const RansTable *tables, uint64_t first, uint32_t bw, uint32_t bh,
                        W *keys, uint8_t *tokens, unsigned *predictors) {
	const size_t area = size_t(kRansBlock) * kRansBlock;
	RansReader   r[G];
	for (unsigned j = 0; j < G; ++j) {
		uint64_t from = get_u32(in + 4 * (first + j)), to = get_u32(in + 4 * (first + j) + 4);
		if (from > to || to > length || to - from < 4) return false;
		r[j] = RansReader{in + from + 4, in + to, get_u32(in + from), true, 0, in + to, 0, 0};
		predictors[j] = r[j].bits(2);
	}
	uint8_t above[G][kRansBlock];
	for (uint32_t y = 0; y < bh; ++y) {
		if (y)
			for (unsigned j = 0; j < G; ++j) rans_contexts(tokens + j * area + size_t(y - 1) * bw, bw, above[j]);
		for (uint32_t x = 0; x < bw; ++x) {
			size_t at = size_t(y) * bw + x;
			for (unsigned j = 0; j < G; ++j) {
				uint8_t         *row = tokens + j * area;
				const RansTable &t = tables[y ? above[j][x] : rans_context(x ? row[at - 1] : 0)];
				unsigned token = r[j].symbol(t);
				row[at] = uint8_t(token);
				W &key = keys[j * area + at];
				if (token < 16) {
					key = W(token);
					continue;
				}
				unsigned high = 4 + ((token - 16) >> 1);
				key = W(uint64_t(2 | (token & 1)) << (high - 1) | r[j].raw(high - 1));
			}
		}
	}
	for (unsigned j = 0; j < G; ++j)
		if (!r[j].ok || r[j].p != r[j].tail || r[j].acc != 0 || r[j].x != kRansLow || (r[j].seen & kRansUnused)) return false;
	return true;
}

// Inverts the section of one channel. False means that the section is not legal.
template <class W>
inline bool rans_unchannel(const Grid &grid, const uint8_t *in, uint64_t length, size_t ci, const Channel &ch, uint8_t *out) {
	const uint32_t B = kRansBlock;
	uint32_t       w = grid.width(), h = grid.height();
	uint32_t       nbx = (w + B - 1) / B, nby = (h + B - 1) / B;
	uint64_t       blocks = uint64_t(nbx) * nby;
	unsigned       n = ch.bits, limit = rans_token_limit(n);
	W              mask = W(bit_mask(n));
	bool           mapped = has_order_map(ch.type);
	uint64_t       pos = 4 * (blocks + 1);
	if (length < pos) return false;
	std::unique_ptr<RansTable[]> tables(new RansTable[kRansContexts]);
	for (unsigned k = 0; k < kRansContexts; ++k) {
		RansTable &t = tables[k];
		if (length - pos < 2) return false;
		unsigned count = get_u16(in + pos);
		pos += 2;
		if (count > limit || length - pos < 2 * uint64_t(count)) return false;
		uint32_t start = 0;
		for (unsigned s = 0; s < count; ++s, pos += 2) {
			uint32_t stop = get_u16(in + pos);
			if (stop < start || stop > kRansScale) return false;
			for (uint32_t i = start; i < stop; ++i) t.slot[i] = s | (stop - start) << 8 | (i - start) << 20;
			start = stop;
		}
		if (count && start != kRansScale) return false;
		if (!count)
			for (uint32_t i = 0; i < kRansScale; ++i) t.slot[i] = kRansUnused;
	}
	if (get_u32(in) != pos || get_u32(in + 4 * blocks) != length) return false;
	const unsigned        kGroup = 4;
	const size_t          area = size_t(B) * B;
	std::vector<W>        stripe(size_t(B) * w), keys(kGroup * area);
	std::vector<uint8_t>  tokens(kGroup * area);
	uint32_t              whole = w / B;
	for (uint32_t by = 0; by < nby; ++by) {
		uint32_t bh = std::min(B, h - by * B);
		for (uint32_t bx = 0; bx < nbx;) {
			// Blocks of the full width go in groups. The last blocks of the stripe go one at a time.
			unsigned group = bx + kGroup <= whole ? kGroup : 1;
			uint32_t bw = std::min(B, w - bx * B);
			uint64_t first = uint64_t(by) * nbx + bx;
			unsigned predictors[kGroup];
			bool     ok = group == kGroup
			                  ? rans_blocks<W, kGroup>(in, length, tables.get(), first, bw, bh, keys.data(), tokens.data(), predictors)
			                  : rans_blocks<W, 1>(in, length, tables.get(), first, bw, bh, keys.data(), tokens.data(), predictors);
			if (!ok) return false;
			for (unsigned j = 0; j < group; ++j) {
				for (uint32_t y = 0; y < bh; ++y) {
					W *row = keys.data() + j * area + size_t(y) * bw;
					unpredict_row<W>(predictors[j], row, y ? row - bw : nullptr, bw, mask);
					W *dst = stripe.data() + size_t(y) * w + size_t(bx + j) * B;
					for (uint32_t x = 0; x < bw; ++x) dst[x] = mapped ? W(order_raw(ch.type, n, row[x])) : row[x];
				}
			}
			bx += group;
		}
		for (uint32_t y = 0; y < bh; ++y) grid.store_row(out, ci, by * B + y, stripe.data() + size_t(y) * w);
	}
	return true;
}

} // namespace detail

// Applies the rANS filter to tile data. False means that the result does not fit the 32-bit offsets of the filter.
inline bool rans_encode(const Layer &layer, const Grid &grid, const uint8_t *data, std::vector<uint8_t> &out) {
	const uint64_t kLimit = 0xFFFFFFFFull;
	uint64_t       blocks = (uint64_t(grid.width()) + kRansBlock - 1) / kRansBlock * ((uint64_t(grid.height()) + kRansBlock - 1) / kRansBlock);
	std::vector<size_t> coded;
	for (size_t ci = 0; ci < layer.channels.size(); ++ci)
		if (layer.channels[ci].type != SampleType::Pad) coded.push_back(ci);
	// A stream holds less than twice the bytes of its samples, plus its state and its tables.
	uint64_t samples = detail::mul_sat(detail::mul_sat(grid.width(), grid.height()), coded.size());
	uint64_t worst = detail::add_sat(detail::add_sat(detail::mul_sat(grid.size(), 2), detail::mul_sat(samples, 4)),
	                                 detail::mul_sat(coded.size(), detail::add_sat(detail::mul_sat(blocks, 8), 8192)));
	out.clear();
	if (worst > kLimit) return false;
	out.resize(4 * coded.size());
	for (size_t k = 0; k < coded.size(); ++k) {
		detail::put_u32(out, 4 * k, uint32_t(out.size()));
		const Channel &ch = layer.channels[coded[k]];
		if (ch.bits <= 8)
			detail::rans_channel<uint8_t>(grid, data, coded[k], ch, out);
		else if (ch.bits <= 16)
			detail::rans_channel<uint16_t>(grid, data, coded[k], ch, out);
		else if (ch.bits <= 32)
			detail::rans_channel<uint32_t>(grid, data, coded[k], ch, out);
		else
			detail::rans_channel<uint64_t>(grid, data, coded[k], ch, out);
	}
	return true;
}

// Inverts the rANS filter into `out`, which the caller gives with each byte clear. False means that `in` is not legal.
inline bool rans_decode(const Layer &layer, const Grid &grid, const uint8_t *in, uint64_t length, uint8_t *out) {
	std::vector<size_t> coded;
	for (size_t ci = 0; ci < layer.channels.size(); ++ci)
		if (layer.channels[ci].type != SampleType::Pad) coded.push_back(ci);
	if (length < 4 * uint64_t(coded.size())) return false;
	for (size_t k = 0; k < coded.size(); ++k) {
		uint64_t from = detail::get_u32(in + 4 * k), to = k + 1 < coded.size() ? detail::get_u32(in + 4 * k + 4) : length;
		if (from < 4 * uint64_t(coded.size()) || from > to || to > length) return false;
		const Channel &ch = layer.channels[coded[k]];
		const uint8_t *section = in + from;
		bool           ok;
		if (ch.bits <= 8)
			ok = detail::rans_unchannel<uint8_t>(grid, section, to - from, coded[k], ch, out);
		else if (ch.bits <= 16)
			ok = detail::rans_unchannel<uint16_t>(grid, section, to - from, coded[k], ch, out);
		else if (ch.bits <= 32)
			ok = detail::rans_unchannel<uint32_t>(grid, section, to - from, coded[k], ch, out);
		else
			ok = detail::rans_unchannel<uint64_t>(grid, section, to - from, coded[k], ch, out);
		if (!ok) return false;
	}
	return coded.empty() ? length == 0 : detail::get_u32(in) == 4 * uint64_t(coded.size());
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
		if (l.filter != Filter::None && l.filter != Filter::Predict && l.filter != Filter::Rans && l.filter != Filter::Auto)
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
				if ((off & 7) > uint64_t(Filter::Rans) || (off != 0 && (off & ~uint64_t(7)) == 0))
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
	std::string    writer_name = "reference-img-fmt";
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
			l.tile_width = refimg::tile_width(l);
			l.tile_height = refimg::tile_height(l);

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
		bool                 automatic = policy == Filter::Auto && opt_.codec != 0;
		bool                 with_plain = policy == Filter::None || policy == Filter::Auto;
		bool                 with_predict = policy == Filter::Predict || automatic;
		bool                 with_rans = policy == Filter::Rans || automatic;
		std::vector<uint8_t> filtered, coded;
		if (with_predict) filtered = predict_encode(image_.layers[layer], g, static_cast<const uint8_t *>(data));
		if (with_rans && !rans_encode(image_.layers[layer], g, static_cast<const uint8_t *>(data), coded)) {
			if (!automatic) return fail(Status::Limit, "the tile is too large for the rANS filter");
			with_rans = false;
		}
		bool     real_codec = opt_.codec != 0 && opt_.codec != binpazer::codec::Stored;
		uint64_t at = w_->offset();
		uint16_t flags = binpazer::flag::Critical | (opt_.crc ? binpazer::flag::HasCrc : 0);
		std::optional<std::vector<uint8_t>> enc_plain, enc_predict;
		if (real_codec && (with_plain || with_predict)) {
			if (!opt_.codecs.compress) return fail(Status::Codec, "the writer has no codec hooks");
			if (with_plain) enc_plain = opt_.codecs.compress(opt_.codec, data, len);
			if (with_predict) enc_predict = opt_.codecs.compress(opt_.codec, filtered.data(), filtered.size());
			if ((with_plain && !enc_plain) || (with_predict && !enc_predict))
				return fail(Status::Codec, "codec " + std::to_string(opt_.codec) + " did not encode the tile");
		}
		// The size of a candidate is the length of its block payload, so an envelope counts its header.
		uint64_t envelope = opt_.codec != 0 ? BINPAZER_ENVELOPE_FIXED_SIZE : 0;
		uint64_t plain_cost = envelope + (real_codec && with_plain ? enc_plain->size() : len);
		uint64_t predict_cost = envelope + (real_codec && with_predict ? enc_predict->size() : filtered.size());
		// The smallest block wins, and a tie goes to the lower filter id. A rANS tile takes no envelope.
		Filter   use = with_plain ? Filter::None : with_predict ? Filter::Predict : Filter::Rans;
		uint64_t cost = with_plain ? plain_cost : with_predict ? predict_cost : coded.size();
		if (with_plain && with_predict && predict_cost < cost) {
			use = Filter::Predict;
			cost = predict_cost;
		}
		if (with_rans && coded.size() < cost) use = Filter::Rans;
		bool        predict = use == Filter::Predict;
		const void *body = predict ? filtered.data() : data;
		uint64_t    body_len = predict ? filtered.size() : len;
		if (use == Filter::Rans) {
			w_->block(kTileTypeId, flags, coded.data(), coded.size());
		} else if (opt_.codec == 0) {
			w_->block(kTileTypeId, flags, body, body_len);
		} else if (!real_codec) {
			w_->compressed_block(kTileTypeId, flags, opt_.codec, body, body_len, body_len);
		} else {
			const std::vector<uint8_t> &enc = predict ? *enc_predict : *enc_plain;
			w_->compressed_block(kTileTypeId, flags, opt_.codec, enc.data(), enc.size(), body_len);
		}
		if (check_container() != Status::Ok) return status_;
		*entry = at | uint64_t(use);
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
		// A rANS block decodes by channel, so both layers need the same samples in the same order.
		if (used == Filter::Rans) {
			std::vector<std::pair<SampleType, unsigned>> x, y;
			for (const Channel &c : to.channels)
				if (c.type != SampleType::Pad) x.emplace_back(c.type, c.bits);
			for (const Channel &c : src.channels)
				if (c.type != SampleType::Pad) y.emplace_back(c.type, c.bits);
			if (a.width != b.width || a.height != b.height || x != y)
				return misuse("the two tiles have different samples");
			*entry = *from;
			return Status::Ok;
		}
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
		// The predict filter holds a few rows of words while it runs.
		uint64_t rows = used == Filter::Predict ? uint64_t(r.width) * 24 : 0;
		// The rANS filter holds one stripe of blocks while it runs.
		if (used == Filter::Rans) rows = uint64_t(r.width) * 8 * kRansBlock;
		if (g.size() > opt_.max_alloc || stored_size(l, g, used) > opt_.max_alloc || rows > opt_.max_alloc)
			return note(Status::Limit, "the tile is larger than max_alloc");
		uint64_t at = tile_offset(layer, tx, ty);
		if (at == 0) {
			out = fill_data(l, g);
			return Status::Ok;
		}
		if (used == Filter::Rans) {
			std::vector<uint8_t> coded;
			Status               s = read_block(at, 0, coded, true);
			if (s != Status::Ok) return s;
			out.assign(size_t(g.size()), 0);
			if (!rans_decode(l, g, coded.data(), coded.size(), out.data()))
				return note(Status::Format, "a tile has rANS data that SPEC.md does not allow");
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
			fatal(Status::Format, "an refimg file is not appendable");
			return;
		}
		// A file from a stream has no length in its header, and the binpazer C core then does not look for the footer.
		// This reader knows the input size, so it finds the footer and the Block Index itself, as SPEC.md asks.
		if (r_.file_length == BINPAZER_FILE_LENGTH_UNKNOWN && opt_.input_size >= 16) {
			uint8_t  footer[16];
			uint64_t at = opt_.input_size - 16;
			if (io_.seek(at) && io_.read(footer, 16) == 16 && std::memcmp(footer + 8, "rezapnib", 8) == 0 &&
			    detail::get_u64(footer) % 8 == 0 && detail::get_u64(footer) < at) {
				r_.index_offset = detail::get_u64(footer);
				r_.has_index = 1;
				r_.blocks_end = at;
			}
			// The core goes on from the place where it stopped.
			if (!io_.seek(r_.offset)) {
				fatal(Status::Io, "binpazer footer: the input does not seek");
				return;
			}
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

	// With `any`, the block gives its own length, and `size` is not used.
	Status read_block(uint64_t at, uint64_t size, std::vector<uint8_t> &out, bool any = false) {
		binpazer_block b{};
		if (binpazer_reader_at(&r_, entries_.data(), entries_.size(), at, &b) != BINPAZER_OK)
			return container_error("tile block");
		if (!b.known || std::memcmp(b.guid.bytes, kTileGuid.bytes, 16) != 0)
			return note(Status::Format, "a tile table entry does not name an Image Tile block");
		if (b.flags & BINPAZER_FLAG_LARGE_MODE) return note(Status::Format, "a tile block is in large mode");
		if (!in_input(b)) return note(Status::Format, "a tile block runs past the end of the input");
		if (!(b.flags & BINPAZER_FLAG_COMPRESSED)) {
			if (any) size = b.payload_len;
			if (size > opt_.max_alloc) return note(Status::Limit, "a tile block is larger than max_alloc");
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
		if (any) size = c.uncompressed_length;
		if (size > opt_.max_alloc) return note(Status::Limit, "a tile decodes to more than max_alloc");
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

} // namespace refimg

#endif // REFIMG_HPP
