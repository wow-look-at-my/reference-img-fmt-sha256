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
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace refimg {

inline constexpr uint16_t kVersionMajor     = 1;
inline constexpr uint16_t kVersionMinor     = 0;
inline constexpr uint16_t kVersionMinorRans = 1;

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
	Rans    = 2,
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

	// Reads the raw samples of one row of one channel, taking fast paths for common byte, word and tight bit layouts.
	template <class W> void load_row(const uint8_t *data, size_t channel, uint32_t py, W *out) const {
		const Chan &c = chans_[channel];
		uint64_t    pos = position(channel, 0, py);
		uint32_t    step = runs_[c.run].unit_bits;
		if (((pos | step) & 7) == 0) {
			const uint8_t *p = data + (pos >> 3);
			size_t         stride = step / 8;
			switch (c.bits) {
			case 8:
				if constexpr (sizeof(W) == 1) {
					if (stride == 1) {
						std::memcpy(out, p, width_);
						return;
					}
				}
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = W(p[0]);
				return;
			case 16:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 2) {
					if (stride == 2) {
						std::memcpy(out, p, size_t(width_) * 2);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = W(uint32_t(p[0]) | (uint32_t(p[1]) << 8));
				return;
			case 32:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 4) {
					if (stride == 4) {
						std::memcpy(out, p, size_t(width_) * 4);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride) out[x] = W(detail_get_u32(p));
				return;
			case 64:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 8) {
					if (stride == 8) {
						std::memcpy(out, p, size_t(width_) * 8);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride)
					out[x] = W(uint64_t(detail_get_u32(p)) | (uint64_t(detail_get_u32(p + 4)) << 32));
				return;
			default:
				break;
			}
		}
		if (step == 32 && ((pos - c.shift) & 7) == 0 && c.shift + c.bits <= 32) {
			const uint8_t *p = data + ((pos - c.shift) >> 3);
			unsigned       shift = c.shift;
			uint32_t       mask = uint32_t(bit_mask(c.bits));
			for (uint32_t x = 0; x < width_; ++x, p += 4) out[x] = W((detail_get_u32(p) >> shift) & mask);
			return;
		}
		if (step == c.bits && (pos & 7) == 0) {
			const uint8_t *p = data + (pos >> 3);
			uint32_t       x = 0;
			if (c.bits == 1) {
				for (; x + 8 <= width_; x += 8, ++p) {
					uint8_t b = *p;
					out[x + 0] = W(b & 1u);
					out[x + 1] = W((b >> 1) & 1u);
					out[x + 2] = W((b >> 2) & 1u);
					out[x + 3] = W((b >> 3) & 1u);
					out[x + 4] = W((b >> 4) & 1u);
					out[x + 5] = W((b >> 5) & 1u);
					out[x + 6] = W((b >> 6) & 1u);
					out[x + 7] = W((b >> 7) & 1u);
				}
				if (x < width_) {
					uint8_t b = *p;
					for (unsigned i = 0; x < width_; ++x, ++i) out[x] = W((b >> i) & 1u);
				}
				return;
			}
			if (c.bits == 4) {
				for (; x + 2 <= width_; x += 2, ++p) {
					uint8_t b = *p;
					out[x + 0] = W(b & 0x0Fu);
					out[x + 1] = W(b >> 4);
				}
				if (x < width_) out[x] = W(*p & 0x0Fu);
				return;
			}
			if (c.bits == 12) {
				for (; x + 2 <= width_; x += 2, p += 3) {
					out[x + 0] = W(uint32_t(p[0]) | ((uint32_t(p[1]) & 0x0Fu) << 8));
					out[x + 1] = W((uint32_t(p[1]) >> 4) | (uint32_t(p[2]) << 4));
				}
				if (x < width_) out[x] = W(uint32_t(p[0]) | ((uint32_t(p[1]) & 0x0Fu) << 8));
				return;
			}
			if (c.bits == 20) {
				for (; x + 2 <= width_; x += 2, p += 5) {
					uint64_t v = uint64_t(p[0]) | (uint64_t(p[1]) << 8) | (uint64_t(p[2]) << 16) |
					             (uint64_t(p[3]) << 24) | (uint64_t(p[4]) << 32);
					out[x + 0] = W(v & 0xFFFFFu);
					out[x + 1] = W((v >> 20) & 0xFFFFFu);
				}
				if (x < width_)
					out[x] = W(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | ((uint32_t(p[2]) & 0x0Fu) << 16));
				return;
			}
		}
		uint32_t x = 0;
		for (; x < width_ && (pos >> 3) + 9 <= size_; ++x, pos += step) out[x] = W(detail::read_bits_wide(data, pos, c.bits));
		for (; x < width_; ++x, pos += step) out[x] = W(read_bits(data, pos, c.bits));
	}

	template <class W> void store_row(uint8_t *data, size_t channel, uint32_t py, const W *in) const {
		const Chan &c = chans_[channel];
		uint64_t    pos = position(channel, 0, py);
		uint32_t    step = runs_[c.run].unit_bits;
		if (((pos | step) & 7) == 0) {
			uint8_t *p = data + (pos >> 3);
			size_t   stride = step / 8;
			switch (c.bits) {
			case 8:
				if constexpr (sizeof(W) == 1) {
					if (stride == 1) {
						std::memcpy(p, in, width_);
						return;
					}
				}
				for (uint32_t x = 0; x < width_; ++x, p += stride) p[0] = uint8_t(in[x]);
				return;
			case 16:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 2) {
					if (stride == 2) {
						std::memcpy(p, in, size_t(width_) * 2);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride) {
					uint32_t v = uint32_t(in[x]);
					p[0] = uint8_t(v);
					p[1] = uint8_t(v >> 8);
				}
				return;
			case 32:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 4) {
					if (stride == 4) {
						std::memcpy(p, in, size_t(width_) * 4);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride) detail_put_u32(p, uint32_t(in[x]));
				return;
			case 64:
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
				if constexpr (sizeof(W) == 8) {
					if (stride == 8) {
						std::memcpy(p, in, size_t(width_) * 8);
						return;
					}
				}
#endif
				for (uint32_t x = 0; x < width_; ++x, p += stride) {
					uint64_t v = uint64_t(in[x]);
					detail_put_u32(p, uint32_t(v));
					detail_put_u32(p + 4, uint32_t(v >> 32));
				}
				return;
			default:
				break;
			}
		}
		if (step == 32 && ((pos - c.shift) & 7) == 0 && c.shift + c.bits <= 32) {
			uint8_t *p = data + ((pos - c.shift) >> 3);
			unsigned shift = c.shift;
			uint32_t mask = uint32_t(bit_mask(c.bits));
			uint32_t clear = ~(mask << shift);
			for (uint32_t x = 0; x < width_; ++x, p += 4)
				detail_put_u32(p, (detail_get_u32(p) & clear) | ((uint32_t(in[x]) & mask) << shift));
			return;
		}
		if (step == c.bits && (pos & 7) == 0) {
			uint8_t *p = data + (pos >> 3);
			uint32_t x = 0;
			if (c.bits == 1) {
				for (; x + 8 <= width_; x += 8, ++p) {
					*p = uint8_t((uint32_t(in[x + 0]) & 1u) | ((uint32_t(in[x + 1]) & 1u) << 1) |
					             ((uint32_t(in[x + 2]) & 1u) << 2) | ((uint32_t(in[x + 3]) & 1u) << 3) |
					             ((uint32_t(in[x + 4]) & 1u) << 4) | ((uint32_t(in[x + 5]) & 1u) << 5) |
					             ((uint32_t(in[x + 6]) & 1u) << 6) | ((uint32_t(in[x + 7]) & 1u) << 7));
				}
				if (x < width_) {
					uint8_t  b = 0;
					unsigned cnt = width_ - x;
					for (unsigned i = 0; i < cnt; ++i) b |= uint8_t((uint32_t(in[x + i]) & 1u) << i);
					uint8_t mask = uint8_t((1u << cnt) - 1u);
					*p = uint8_t((*p & ~mask) | b);
				}
				return;
			}
			if (c.bits == 4) {
				for (; x + 2 <= width_; x += 2, ++p)
					*p = uint8_t((uint32_t(in[x + 0]) & 0x0Fu) | ((uint32_t(in[x + 1]) & 0x0Fu) << 4));
				if (x < width_) *p = uint8_t((*p & 0xF0u) | (uint32_t(in[x]) & 0x0Fu));
				return;
			}
			if (c.bits == 12) {
				for (; x + 2 <= width_; x += 2, p += 3) {
					uint32_t a = uint32_t(in[x + 0]) & 0xFFFu, b = uint32_t(in[x + 1]) & 0xFFFu;
					p[0] = uint8_t(a);
					p[1] = uint8_t((a >> 8) | ((b & 0x0Fu) << 4));
					p[2] = uint8_t(b >> 4);
				}
				if (x < width_) {
					uint32_t a = uint32_t(in[x]) & 0xFFFu;
					p[0] = uint8_t(a);
					p[1] = uint8_t((p[1] & 0xF0u) | (a >> 8));
				}
				return;
			}
			if (c.bits == 20) {
				for (; x + 2 <= width_; x += 2, p += 5) {
					uint64_t a = uint64_t(in[x + 0]) & 0xFFFFFu, b = uint64_t(in[x + 1]) & 0xFFFFFu;
					uint64_t v = a | (b << 20);
					p[0] = uint8_t(v);
					p[1] = uint8_t(v >> 8);
					p[2] = uint8_t(v >> 16);
					p[3] = uint8_t(v >> 24);
					p[4] = uint8_t(v >> 32);
				}
				if (x < width_) {
					uint32_t a = uint32_t(in[x]) & 0xFFFFFu;
					p[0] = uint8_t(a);
					p[1] = uint8_t(a >> 8);
					p[2] = uint8_t((p[2] & 0xF0u) | (a >> 16));
				}
				return;
			}
		}
		uint32_t x = 0;
		for (; x < width_ && (pos >> 3) + 9 <= size_; ++x, pos += step) detail::write_bits_wide(data, pos, c.bits, in[x]);
		for (; x < width_; ++x, pos += step) write_bits(data, pos, c.bits, in[x]);
	}

private:
	static uint32_t detail_get_u32(const uint8_t *p) {
		uint32_t v;
		std::memcpy(&v, p, 4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
		v = __builtin_bswap32(v);
#endif
		return v;
	}
	static void detail_put_u32(uint8_t *p, uint32_t v) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
		v = __builtin_bswap32(v);
#endif
		std::memcpy(p, &v, 4);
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

inline unsigned bit_length_u8(uint8_t v) {
	static constexpr uint8_t kLen[256] = {
		0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
		6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
		7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
		7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
		8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
		8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
		8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
		8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
	};
	return kLen[v];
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

inline uint64_t section_size(unsigned bits, uint32_t width, uint32_t height) {
	uint64_t pixels = uint64_t(width) * height;
	uint64_t section = add_sat(height, mul_sat(bits / 8, pixels));
	if (bits % 8) section = add_sat(section, mul_sat(height, (uint64_t(width) * (bits % 8) + 7) / 8));
	return section;
}

} // namespace detail

// The size of the predict-filtered data of a region of a layer, or kTooLarge.
inline uint64_t predict_size(const Layer &layer, uint32_t width, uint32_t height) {
	uint64_t total = 0;
	for (const Channel &c : layer.channels) {
		if (c.type == SampleType::Pad) continue;
		total = detail::add_sat(total, detail::section_size(c.bits, width, height));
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
	return W(((residual << 1) ^ (W(0) - W(residual >> (n - 1)))) & mask);
}

template <class W> inline W unzigzag(W coded) { return W((coded >> 1) ^ (W(0) - W(coded & 1))); }

template <class W> inline W gradient(W a, W b, W c, W mask) {
	W lo = std::min(a, b), hi = std::max(a, b);
	W cl = std::min(std::max(c, lo), hi);
	return W((a + b - cl) & mask);
}

template <class W> inline void order_key_row(SampleType type, unsigned n, W *row, uint32_t w) {
	W top = W(uint64_t(1) << (n - 1));
	if (type == SampleType::SInt || type == SampleType::SNorm) {
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 1) {
			__m256i vt = _mm256_set1_epi8(char(top));
			for (; x + 32 <= w; x += 32)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(row + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x)), vt));
		} else if constexpr (sizeof(W) == 2) {
			__m256i vt = _mm256_set1_epi16(int16_t(top));
			for (; x + 16 <= w; x += 16)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(row + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x)), vt));
		} else if constexpr (sizeof(W) == 4) {
			__m256i vt = _mm256_set1_epi32(int32_t(top));
			for (; x + 8 <= w; x += 8)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(row + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x)), vt));
		}
#endif
		for (; x < w; ++x) row[x] = W(row[x] ^ top);
	} else if (type == SampleType::Float) {
		W        low = W(bit_mask(n) ^ top);
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 2) {
			if (n == 16) {
				__m256i vt = _mm256_set1_epi16(int16_t(0x8000));
				__m256i vl = _mm256_set1_epi16(0x7FFF);
				for (; x + 16 <= w; x += 16) {
					__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x));
					__m256i m = _mm256_or_si256(vt, _mm256_and_si256(_mm256_srai_epi16(v, 15), vl));
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(row + x), _mm256_xor_si256(v, m));
				}
			}
		} else if constexpr (sizeof(W) == 4) {
			if (n == 32) {
				__m256i vt = _mm256_set1_epi32(int32_t(0x80000000u));
				__m256i vl = _mm256_set1_epi32(0x7FFFFFFF);
				for (; x + 8 <= w; x += 8) {
					__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x));
					__m256i m = _mm256_or_si256(vt, _mm256_and_si256(_mm256_srai_epi32(v, 31), vl));
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(row + x), _mm256_xor_si256(v, m));
				}
			}
		}
#endif
		for (; x < w; ++x) {
			W v = row[x];
			W neg = W(W(0) - W(v >> (n - 1)));
			row[x] = W(v ^ (top | (neg & low)));
		}
	}
}

template <class W> inline void order_raw_row(SampleType type, unsigned n, const W *keys, W *raw, uint32_t w) {
	W top = W(uint64_t(1) << (n - 1));
	if (type == SampleType::SInt || type == SampleType::SNorm) {
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 1) {
			__m256i vt = _mm256_set1_epi8(char(top));
			for (; x + 32 <= w; x += 32)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(raw + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(keys + x)), vt));
		} else if constexpr (sizeof(W) == 2) {
			__m256i vt = _mm256_set1_epi16(int16_t(top));
			for (; x + 16 <= w; x += 16)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(raw + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(keys + x)), vt));
		} else if constexpr (sizeof(W) == 4) {
			__m256i vt = _mm256_set1_epi32(int32_t(top));
			for (; x + 8 <= w; x += 8)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(raw + x),
				                    _mm256_xor_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(keys + x)), vt));
		}
#endif
		for (; x < w; ++x) raw[x] = W(keys[x] ^ top);
	} else if (type == SampleType::Float) {
		W        low = W(bit_mask(n) ^ top);
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 2) {
			if (n == 16) {
				__m256i vt = _mm256_set1_epi16(int16_t(0x8000));
				__m256i vl = _mm256_set1_epi16(0x7FFF);
				for (; x + 16 <= w; x += 16) {
					__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(keys + x));
					__m256i m = _mm256_or_si256(vt, _mm256_andnot_si256(_mm256_srai_epi16(v, 15), vl));
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(raw + x), _mm256_xor_si256(v, m));
				}
			}
		} else if constexpr (sizeof(W) == 4) {
			if (n == 32) {
				__m256i vt = _mm256_set1_epi32(int32_t(0x80000000u));
				__m256i vl = _mm256_set1_epi32(0x7FFFFFFF);
				for (; x + 8 <= w; x += 8) {
					__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(keys + x));
					__m256i m = _mm256_or_si256(vt, _mm256_andnot_si256(_mm256_srai_epi32(v, 31), vl));
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(raw + x), _mm256_xor_si256(v, m));
				}
			}
		}
#endif
		for (; x < w; ++x) {
			W v = keys[x];
			W pos = W(W(0) - W(1u - unsigned(v >> (n - 1))));
			raw[x] = W(v ^ (top | (pos & low)));
		}
	}
}

#if defined(__AVX2__)
inline uint64_t hsum_u64(__m256i v) {
	__m128i lo = _mm256_castsi256_si128(v), hi = _mm256_extracti128_si256(v, 1);
	__m128i s = _mm_add_epi64(lo, hi);
	uint64_t a = uint64_t(_mm_cvtsi128_si64(s));
	uint64_t b = uint64_t(_mm_cvtsi128_si64(_mm_srli_si128(s, 8)));
	return a + b;
}

inline __m256i bitlen_bytes_avx2(__m256i v) {
	const __m256i low = _mm256_setr_epi8(0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4,
	                                     0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4);
	const __m256i high = _mm256_setr_epi8(0, 5, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8,
	                                      0, 5, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8);
	const __m256i nib = _mm256_set1_epi8(15);
	return _mm256_max_epu8(_mm256_shuffle_epi8(low, _mm256_and_si256(v, nib)),
	                       _mm256_shuffle_epi8(high, _mm256_and_si256(_mm256_srli_epi16(v, 4), nib)));
}

inline __m256i bitlen_u16_avx2(__m256i v) {
	const __m256i zero = _mm256_setzero_si256();
	__m256i w = bitlen_bytes_avx2(v);
	__m256i hi = _mm256_srli_epi16(w, 8);
	hi = _mm256_add_epi16(hi, _mm256_and_si256(_mm256_cmpgt_epi16(hi, zero), _mm256_set1_epi16(8)));
	return _mm256_max_epi16(hi, _mm256_and_si256(w, _mm256_set1_epi16(255)));
}

inline __m256i bitlen_u32_avx2(__m256i v) {
	const __m256i zero = _mm256_setzero_si256();
	const __m256i ff = _mm256_set1_epi32(255);
	__m256i w = bitlen_bytes_avx2(v);
	__m256i b0 = _mm256_and_si256(w, ff);
	__m256i b1 = _mm256_and_si256(_mm256_srli_epi32(w, 8), ff);
	__m256i b2 = _mm256_and_si256(_mm256_srli_epi32(w, 16), ff);
	__m256i b3 = _mm256_srli_epi32(w, 24);
	b1 = _mm256_add_epi32(b1, _mm256_and_si256(_mm256_cmpgt_epi32(b1, zero), _mm256_set1_epi32(8)));
	b2 = _mm256_add_epi32(b2, _mm256_and_si256(_mm256_cmpgt_epi32(b2, zero), _mm256_set1_epi32(16)));
	b3 = _mm256_add_epi32(b3, _mm256_and_si256(_mm256_cmpgt_epi32(b3, zero), _mm256_set1_epi32(24)));
	return _mm256_max_epi32(_mm256_max_epi32(b0, b1), _mm256_max_epi32(b2, b3));
}

// Evaluates all four row predictors in one pass and returns the lowest-cost predictor id (ties to lowest id).
// cur[-1] must hold prev ? prev[0] : 0, and if prev != nullptr then prev[-1] must hold prev[0].
inline unsigned choose_predictor_u8_avx2(const uint8_t *cur, const uint8_t *prev, uint32_t w, unsigned n) {
	const uint8_t *cur_m1 = cur - 1;
	uint8_t        mask = uint8_t(bit_mask(n));
	uint8_t        top = uint8_t(1u << (n - 1));
	const __m256i  zero = _mm256_setzero_si256();
	const __m256i  vmask = _mm256_set1_epi8(char(mask));
	const __m256i  vtop = _mm256_set1_epi8(char(top));
	auto zz = [&](__m256i r) {
		__m256i s = _mm256_cmpeq_epi8(_mm256_and_si256(r, vtop), vtop);
		__m256i z = _mm256_xor_si256(_mm256_add_epi8(r, r), s);
		return n == 8 ? z : _mm256_and_si256(z, vmask);
	};
	if (!prev) {
		__m256i  s0 = zero, s1 = zero;
		uint32_t x = 0;
		for (; x + 32 <= w; x += 32) {
			__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
			__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
			s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_bytes_avx2(zz(vc)), zero));
			s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_bytes_avx2(zz(_mm256_sub_epi8(vc, va))), zero));
		}
		uint64_t c0 = hsum_u64(s0), c1 = hsum_u64(s1);
		for (; x < w; ++x) {
			uint8_t v = cur[x];
			c0 += bit_length_u8(zigzag<uint8_t>(v, n, mask));
			c1 += bit_length_u8(zigzag<uint8_t>(uint8_t((v - cur_m1[x]) & mask), n, mask));
		}
		return c1 < c0 ? 1u : 0u;
	}
	const uint8_t *prev_m1 = prev - 1;
	__m256i        s0 = zero, s1 = zero, s2 = zero, s3 = zero;
	uint32_t       x = 0;
	for (; x + 32 <= w; x += 32) {
		__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
		__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
		__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
		__m256i lo = _mm256_min_epu8(va, vb), hi = _mm256_max_epu8(va, vb);
		__m256i gr = _mm256_sub_epi8(_mm256_add_epi8(va, vb), _mm256_min_epu8(_mm256_max_epu8(vd, lo), hi));
		s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_bytes_avx2(zz(vc)), zero));
		s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_bytes_avx2(zz(_mm256_sub_epi8(vc, va))), zero));
		s2 = _mm256_add_epi64(s2, _mm256_sad_epu8(bitlen_bytes_avx2(zz(_mm256_sub_epi8(vc, vb))), zero));
		s3 = _mm256_add_epi64(s3, _mm256_sad_epu8(bitlen_bytes_avx2(zz(_mm256_sub_epi8(vc, gr))), zero));
	}
	uint64_t cost[4] = {hsum_u64(s0), hsum_u64(s1), hsum_u64(s2), hsum_u64(s3)};
	for (; x < w; ++x) {
		uint8_t v = cur[x], a = cur_m1[x], b = prev[x], c = prev_m1[x];
		cost[0] += bit_length_u8(zigzag<uint8_t>(v, n, mask));
		cost[1] += bit_length_u8(zigzag<uint8_t>(uint8_t((v - a) & mask), n, mask));
		cost[2] += bit_length_u8(zigzag<uint8_t>(uint8_t((v - b) & mask), n, mask));
		cost[3] += bit_length_u8(zigzag<uint8_t>(uint8_t((v - gradient<uint8_t>(a, b, c, mask)) & mask), n, mask));
	}
	unsigned best = 0;
	for (unsigned p = 1; p < 4; ++p)
		if (cost[p] < cost[best]) best = p;
	return best;
}

inline unsigned choose_predictor_u16_avx2(const uint16_t *cur, const uint16_t *prev, uint32_t w, unsigned n) {
	const uint16_t *cur_m1 = cur - 1;
	uint16_t        mask = uint16_t(bit_mask(n));
	uint16_t        top = uint16_t(1u << (n - 1));
	const __m256i   zero = _mm256_setzero_si256();
	const __m256i   vmask = _mm256_set1_epi16(int16_t(mask));
	const __m256i   vtop = _mm256_set1_epi16(int16_t(top));
	auto zz = [&](__m256i r) {
		__m256i s = _mm256_cmpeq_epi16(_mm256_and_si256(r, vtop), vtop);
		__m256i z = _mm256_xor_si256(_mm256_add_epi16(r, r), s);
		return n == 16 ? z : _mm256_and_si256(z, vmask);
	};
	if (!prev) {
		__m256i  s0 = zero, s1 = zero;
		uint32_t x = 0;
		for (; x + 16 <= w; x += 16) {
			__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
			__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
			s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_u16_avx2(zz(vc)), zero));
			s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_u16_avx2(zz(_mm256_sub_epi16(vc, va))), zero));
		}
		uint64_t c0 = hsum_u64(s0), c1 = hsum_u64(s1);
		for (; x < w; ++x) {
			uint16_t v = cur[x];
			c0 += bit_length(zigzag<uint16_t>(v, n, mask));
			c1 += bit_length(zigzag<uint16_t>(uint16_t((v - cur_m1[x]) & mask), n, mask));
		}
		return c1 < c0 ? 1u : 0u;
	}
	const uint16_t *prev_m1 = prev - 1;
	__m256i         s0 = zero, s1 = zero, s2 = zero, s3 = zero;
	uint32_t        x = 0;
	for (; x + 16 <= w; x += 16) {
		__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
		__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
		__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
		__m256i lo = _mm256_min_epu16(va, vb), hi = _mm256_max_epu16(va, vb);
		__m256i gr = _mm256_sub_epi16(_mm256_add_epi16(va, vb), _mm256_min_epu16(_mm256_max_epu16(vd, lo), hi));
		s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_u16_avx2(zz(vc)), zero));
		s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_u16_avx2(zz(_mm256_sub_epi16(vc, va))), zero));
		s2 = _mm256_add_epi64(s2, _mm256_sad_epu8(bitlen_u16_avx2(zz(_mm256_sub_epi16(vc, vb))), zero));
		s3 = _mm256_add_epi64(s3, _mm256_sad_epu8(bitlen_u16_avx2(zz(_mm256_sub_epi16(vc, gr))), zero));
	}
	uint64_t cost[4] = {hsum_u64(s0), hsum_u64(s1), hsum_u64(s2), hsum_u64(s3)};
	for (; x < w; ++x) {
		uint16_t v = cur[x], a = cur_m1[x], b = prev[x], c = prev_m1[x];
		cost[0] += bit_length(zigzag<uint16_t>(v, n, mask));
		cost[1] += bit_length(zigzag<uint16_t>(uint16_t((v - a) & mask), n, mask));
		cost[2] += bit_length(zigzag<uint16_t>(uint16_t((v - b) & mask), n, mask));
		cost[3] += bit_length(zigzag<uint16_t>(uint16_t((v - gradient<uint16_t>(a, b, c, mask)) & mask), n, mask));
	}
	unsigned best = 0;
	for (unsigned p = 1; p < 4; ++p)
		if (cost[p] < cost[best]) best = p;
	return best;
}

inline unsigned choose_predictor_u32_avx2(const uint32_t *cur, const uint32_t *prev, uint32_t w, unsigned n) {
	const uint32_t *cur_m1 = cur - 1;
	uint32_t        mask = uint32_t(bit_mask(n));
	uint32_t        top = uint32_t(1u) << (n - 1);
	const __m256i   zero = _mm256_setzero_si256();
	const __m256i   vmask = _mm256_set1_epi32(int32_t(mask));
	const __m256i   vtop = _mm256_set1_epi32(int32_t(top));
	auto zz = [&](__m256i r) {
		__m256i s = _mm256_cmpeq_epi32(_mm256_and_si256(r, vtop), vtop);
		__m256i z = _mm256_xor_si256(_mm256_add_epi32(r, r), s);
		return n == 32 ? z : _mm256_and_si256(z, vmask);
	};
	if (!prev) {
		__m256i  s0 = zero, s1 = zero;
		uint32_t x = 0;
		for (; x + 8 <= w; x += 8) {
			__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
			__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
			s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_u32_avx2(zz(vc)), zero));
			s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_u32_avx2(zz(_mm256_sub_epi32(vc, va))), zero));
		}
		uint64_t c0 = hsum_u64(s0), c1 = hsum_u64(s1);
		for (; x < w; ++x) {
			uint32_t v = cur[x];
			c0 += bit_length(zigzag<uint32_t>(v, n, mask));
			c1 += bit_length(zigzag<uint32_t>(uint32_t((v - cur_m1[x]) & mask), n, mask));
		}
		return c1 < c0 ? 1u : 0u;
	}
	const uint32_t *prev_m1 = prev - 1;
	__m256i         s0 = zero, s1 = zero, s2 = zero, s3 = zero;
	uint32_t        x = 0;
	for (; x + 8 <= w; x += 8) {
		__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
		__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
		__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
		__m256i lo = _mm256_min_epu32(va, vb), hi = _mm256_max_epu32(va, vb);
		__m256i gr = _mm256_sub_epi32(_mm256_add_epi32(va, vb), _mm256_min_epu32(_mm256_max_epu32(vd, lo), hi));
		s0 = _mm256_add_epi64(s0, _mm256_sad_epu8(bitlen_u32_avx2(zz(vc)), zero));
		s1 = _mm256_add_epi64(s1, _mm256_sad_epu8(bitlen_u32_avx2(zz(_mm256_sub_epi32(vc, va))), zero));
		s2 = _mm256_add_epi64(s2, _mm256_sad_epu8(bitlen_u32_avx2(zz(_mm256_sub_epi32(vc, vb))), zero));
		s3 = _mm256_add_epi64(s3, _mm256_sad_epu8(bitlen_u32_avx2(zz(_mm256_sub_epi32(vc, gr))), zero));
	}
	uint64_t cost[4] = {hsum_u64(s0), hsum_u64(s1), hsum_u64(s2), hsum_u64(s3)};
	for (; x < w; ++x) {
		uint32_t v = cur[x], a = cur_m1[x], b = prev[x], c = prev_m1[x];
		cost[0] += bit_length(zigzag<uint32_t>(v, n, mask));
		cost[1] += bit_length(zigzag<uint32_t>(uint32_t((v - a) & mask), n, mask));
		cost[2] += bit_length(zigzag<uint32_t>(uint32_t((v - b) & mask), n, mask));
		cost[3] += bit_length(zigzag<uint32_t>(uint32_t((v - gradient<uint32_t>(a, b, c, mask)) & mask), n, mask));
	}
	unsigned best = 0;
	for (unsigned p = 1; p < 4; ++p)
		if (cost[p] < cost[best]) best = p;
	return best;
}
#endif

// Selects the lowest-cost predictor for one row (ties to lowest id).
// cur[-1] must hold prev ? prev[0] : 0, and if prev != nullptr then prev[-1] must hold prev[0].
template <class W> inline unsigned choose_predictor(const W *cur, const W *prev, uint32_t w, unsigned n) {
#if defined(__AVX2__)
	if constexpr (sizeof(W) == 1) return choose_predictor_u8_avx2(cur, prev, w, n);
	if constexpr (sizeof(W) == 2) return choose_predictor_u16_avx2(cur, prev, w, n);
	if constexpr (sizeof(W) == 4) return choose_predictor_u32_avx2(cur, prev, w, n);
#endif
	const W *cur_m1 = cur - 1;
	W        mask = W(bit_mask(n));
	uint64_t cost[4] = {0, 0, 0, 0};
	auto     bl = [](W v) -> unsigned {
        if constexpr (sizeof(W) == 1) return bit_length_u8(v);
        return bit_length(v);
	};
	if (!prev) {
		for (uint32_t x = 0; x < w; ++x) {
			W v = cur[x];
			cost[0] += bl(zigzag<W>(v, n, mask));
			cost[1] += bl(zigzag<W>(W((v - cur_m1[x]) & mask), n, mask));
		}
		return cost[1] < cost[0] ? 1u : 0u;
	}
	const W *prev_m1 = prev - 1;
	for (uint32_t x = 0; x < w; ++x) {
		W v = cur[x], a = cur_m1[x], b = prev[x], c = prev_m1[x];
		cost[0] += bl(zigzag<W>(v, n, mask));
		cost[1] += bl(zigzag<W>(W((v - a) & mask), n, mask));
		cost[2] += bl(zigzag<W>(W((v - b) & mask), n, mask));
		cost[3] += bl(zigzag<W>(W((v - gradient<W>(a, b, c, mask)) & mask), n, mask));
	}
	unsigned best = 0;
	for (unsigned p = 1; p < 4; ++p)
		if (cost[p] < cost[best]) best = p;
	return best;
}

// Writes the coded samples of one row for `predictor`.
// cur[-1] must hold prev ? prev[0] : 0, and if prev != nullptr then prev[-1] must hold prev[0].
template <class W>
inline void encode_row(unsigned predictor, const W *cur, const W *prev, uint32_t w, unsigned n, W *coded) {
	const W *cur_m1 = cur - 1;
	const W *prev_m1 = prev ? prev - 1 : nullptr;
	W        mask = W(bit_mask(n));
	uint32_t x = 0;
#if defined(__AVX2__)
	if constexpr (sizeof(W) == 1) {
		const __m256i vmask = _mm256_set1_epi8(char(mask));
		const __m256i vtop = _mm256_set1_epi8(char(1u << (n - 1)));
		auto          zz = [&](__m256i r) {
            __m256i s = _mm256_cmpeq_epi8(_mm256_and_si256(r, vtop), vtop);
            __m256i z = _mm256_xor_si256(_mm256_add_epi8(r, r), s);
            return n == 8 ? z : _mm256_and_si256(z, vmask);
		};
		if (predictor == 0) {
			for (; x + 32 <= w; x += 32)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x),
				                    zz(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x))));
		} else if (predictor == 1 || !prev) {
			for (; x + 32 <= w; x += 32) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi8(vc, va)));
			}
		} else if (predictor == 2) {
			for (; x + 32 <= w; x += 32) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi8(vc, vb)));
			}
		} else {
			for (; x + 32 <= w; x += 32) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
				__m256i lo = _mm256_min_epu8(va, vb), hi = _mm256_max_epu8(va, vb);
				__m256i gr = _mm256_sub_epi8(_mm256_add_epi8(va, vb), _mm256_min_epu8(_mm256_max_epu8(vd, lo), hi));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi8(vc, gr)));
			}
		}
	} else if constexpr (sizeof(W) == 2) {
		const __m256i vmask = _mm256_set1_epi16(int16_t(mask));
		const __m256i vtop = _mm256_set1_epi16(int16_t(1u << (n - 1)));
		auto          zz = [&](__m256i r) {
            __m256i s = _mm256_cmpeq_epi16(_mm256_and_si256(r, vtop), vtop);
            __m256i z = _mm256_xor_si256(_mm256_add_epi16(r, r), s);
            return n == 16 ? z : _mm256_and_si256(z, vmask);
		};
		if (predictor == 0) {
			for (; x + 16 <= w; x += 16)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x),
				                    zz(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x))));
		} else if (predictor == 1 || !prev) {
			for (; x + 16 <= w; x += 16) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi16(vc, va)));
			}
		} else if (predictor == 2) {
			for (; x + 16 <= w; x += 16) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi16(vc, vb)));
			}
		} else {
			for (; x + 16 <= w; x += 16) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
				__m256i lo = _mm256_min_epu16(va, vb), hi = _mm256_max_epu16(va, vb);
				__m256i gr = _mm256_sub_epi16(_mm256_add_epi16(va, vb), _mm256_min_epu16(_mm256_max_epu16(vd, lo), hi));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi16(vc, gr)));
			}
		}
	} else if constexpr (sizeof(W) == 4) {
		const __m256i vmask = _mm256_set1_epi32(int32_t(mask));
		const __m256i vtop = _mm256_set1_epi32(int32_t(uint32_t(1u) << (n - 1)));
		auto          zz = [&](__m256i r) {
            __m256i s = _mm256_cmpeq_epi32(_mm256_and_si256(r, vtop), vtop);
            __m256i z = _mm256_xor_si256(_mm256_add_epi32(r, r), s);
            return n == 32 ? z : _mm256_and_si256(z, vmask);
		};
		if (predictor == 0) {
			for (; x + 8 <= w; x += 8)
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x),
				                    zz(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x))));
		} else if (predictor == 1 || !prev) {
			for (; x + 8 <= w; x += 8) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi32(vc, va)));
			}
		} else if (predictor == 2) {
			for (; x + 8 <= w; x += 8) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi32(vc, vb)));
			}
		} else {
			for (; x + 8 <= w; x += 8) {
				__m256i vc = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
				__m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur_m1 + x));
				__m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x));
				__m256i vd = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev_m1 + x));
				__m256i lo = _mm256_min_epu32(va, vb), hi = _mm256_max_epu32(va, vb);
				__m256i gr = _mm256_sub_epi32(_mm256_add_epi32(va, vb), _mm256_min_epu32(_mm256_max_epu32(vd, lo), hi));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(coded + x), zz(_mm256_sub_epi32(vc, gr)));
			}
		}
	}
#endif
	if (predictor == 0) {
		for (; x < w; ++x) coded[x] = zigzag<W>(cur[x], n, mask);
	} else if (predictor == 1 || !prev) {
		for (; x < w; ++x) coded[x] = zigzag<W>(W((cur[x] - cur_m1[x]) & mask), n, mask);
	} else if (predictor == 2) {
		for (; x < w; ++x) coded[x] = zigzag<W>(W((cur[x] - prev[x]) & mask), n, mask);
	} else {
		for (; x < w; ++x)
			coded[x] = zigzag<W>(W((cur[x] - gradient<W>(cur_m1[x], prev[x], prev_m1[x], mask)) & mask), n, mask);
	}
}

#if defined(__AVX2__)
inline void unzigzag_row_u8_avx2(uint8_t *cur, uint32_t w) {
	const __m256i zero = _mm256_setzero_si256(), one = _mm256_set1_epi8(1), lo7 = _mm256_set1_epi8(0x7F);
	uint32_t      x = 0;
	for (; x + 32 <= w; x += 32) {
		__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i half = _mm256_and_si256(_mm256_srli_epi16(v, 1), lo7);
		__m256i neg = _mm256_sub_epi8(zero, _mm256_and_si256(v, one));
		_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_xor_si256(half, neg));
	}
	for (; x < w; ++x) cur[x] = unzigzag<uint8_t>(cur[x]);
}

inline void unzigzag_row_u16_avx2(uint16_t *cur, uint32_t w) {
	const __m256i zero = _mm256_setzero_si256(), one = _mm256_set1_epi16(1);
	uint32_t      x = 0;
	for (; x + 16 <= w; x += 16) {
		__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i half = _mm256_srli_epi16(v, 1);
		__m256i neg = _mm256_sub_epi16(zero, _mm256_and_si256(v, one));
		_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_xor_si256(half, neg));
	}
	for (; x < w; ++x) cur[x] = unzigzag<uint16_t>(cur[x]);
}

inline void unzigzag_row_u32_avx2(uint32_t *cur, uint32_t w) {
	const __m256i zero = _mm256_setzero_si256(), one = _mm256_set1_epi32(1);
	uint32_t      x = 0;
	for (; x + 8 <= w; x += 8) {
		__m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x));
		__m256i half = _mm256_srli_epi32(v, 1);
		__m256i neg = _mm256_sub_epi32(zero, _mm256_and_si256(v, one));
		_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_xor_si256(half, neg));
	}
	for (; x < w; ++x) cur[x] = unzigzag<uint32_t>(cur[x]);
}

inline void transpose8x8_u8(__m128i r[8]) {
	__m128i t0 = _mm_unpacklo_epi8(r[0], r[1]), t1 = _mm_unpacklo_epi8(r[2], r[3]);
	__m128i t2 = _mm_unpacklo_epi8(r[4], r[5]), t3 = _mm_unpacklo_epi8(r[6], r[7]);
	__m128i u0 = _mm_unpacklo_epi16(t0, t1), u1 = _mm_unpackhi_epi16(t0, t1);
	__m128i u2 = _mm_unpacklo_epi16(t2, t3), u3 = _mm_unpackhi_epi16(t2, t3);
	__m128i v0 = _mm_unpacklo_epi32(u0, u2), v1 = _mm_unpackhi_epi32(u0, u2);
	__m128i v2 = _mm_unpacklo_epi32(u1, u3), v3 = _mm_unpackhi_epi32(u1, u3);
	r[0] = v0;
	r[1] = _mm_srli_si128(v0, 8);
	r[2] = v1;
	r[3] = _mm_srli_si128(v1, 8);
	r[4] = v2;
	r[5] = _mm_srli_si128(v2, 8);
	r[6] = v3;
	r[7] = _mm_srli_si128(v3, 8);
}

inline void transpose8x8_u16(__m128i r[8]) {
	__m128i t0 = _mm_unpacklo_epi16(r[0], r[1]), t1 = _mm_unpackhi_epi16(r[0], r[1]);
	__m128i t2 = _mm_unpacklo_epi16(r[2], r[3]), t3 = _mm_unpackhi_epi16(r[2], r[3]);
	__m128i t4 = _mm_unpacklo_epi16(r[4], r[5]), t5 = _mm_unpackhi_epi16(r[4], r[5]);
	__m128i t6 = _mm_unpacklo_epi16(r[6], r[7]), t7 = _mm_unpackhi_epi16(r[6], r[7]);
	__m128i u0 = _mm_unpacklo_epi32(t0, t2), u1 = _mm_unpackhi_epi32(t0, t2);
	__m128i u2 = _mm_unpacklo_epi32(t1, t3), u3 = _mm_unpackhi_epi32(t1, t3);
	__m128i u4 = _mm_unpacklo_epi32(t4, t6), u5 = _mm_unpackhi_epi32(t4, t6);
	__m128i u6 = _mm_unpacklo_epi32(t5, t7), u7 = _mm_unpackhi_epi32(t5, t7);
	r[0] = _mm_unpacklo_epi64(u0, u4);
	r[1] = _mm_unpackhi_epi64(u0, u4);
	r[2] = _mm_unpacklo_epi64(u1, u5);
	r[3] = _mm_unpackhi_epi64(u1, u5);
	r[4] = _mm_unpacklo_epi64(u2, u6);
	r[5] = _mm_unpackhi_epi64(u2, u6);
	r[6] = _mm_unpacklo_epi64(u3, u7);
	r[7] = _mm_unpackhi_epi64(u3, u7);
}

inline void transpose8x8_u32(__m256i r[8]) {
	__m256i t0 = _mm256_unpacklo_epi32(r[0], r[1]), t1 = _mm256_unpackhi_epi32(r[0], r[1]);
	__m256i t2 = _mm256_unpacklo_epi32(r[2], r[3]), t3 = _mm256_unpackhi_epi32(r[2], r[3]);
	__m256i t4 = _mm256_unpacklo_epi32(r[4], r[5]), t5 = _mm256_unpackhi_epi32(r[4], r[5]);
	__m256i t6 = _mm256_unpacklo_epi32(r[6], r[7]), t7 = _mm256_unpackhi_epi32(r[6], r[7]);
	__m256i u0 = _mm256_unpacklo_epi64(t0, t2), u1 = _mm256_unpackhi_epi64(t0, t2);
	__m256i u2 = _mm256_unpacklo_epi64(t1, t3), u3 = _mm256_unpackhi_epi64(t1, t3);
	__m256i u4 = _mm256_unpacklo_epi64(t4, t6), u5 = _mm256_unpackhi_epi64(t4, t6);
	__m256i u6 = _mm256_unpacklo_epi64(t5, t7), u7 = _mm256_unpackhi_epi64(t5, t7);
	r[0] = _mm256_permute2x128_si256(u0, u4, 0x20);
	r[1] = _mm256_permute2x128_si256(u1, u5, 0x20);
	r[2] = _mm256_permute2x128_si256(u2, u6, 0x20);
	r[3] = _mm256_permute2x128_si256(u3, u7, 0x20);
	r[4] = _mm256_permute2x128_si256(u0, u4, 0x31);
	r[5] = _mm256_permute2x128_si256(u1, u5, 0x31);
	r[6] = _mm256_permute2x128_si256(u2, u6, 0x31);
	r[7] = _mm256_permute2x128_si256(u3, u7, 0x31);
}

// Diagonal wavefront MED decode over consecutive gradient rows.
// `buf[r][r..r+len-1]` holds unzigzagged residuals on entry and decoded keys on exit;
// `prev_pad` holds the row above row zero, and `left`/`corner` supply the prior strip boundary when `cont` is true.
inline void wavefront_grad_u8(uint8_t buf[8][272], const uint8_t *prev_pad, uint32_t len, uint8_t mask, bool cont,
                              const uint8_t left[8], const uint8_t corner[8]) {
	const __m128i vmask = _mm_set1_epi8(char(mask));
	const __m128i vleft = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(left));
	const __m128i vcorner = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(corner));
	__m128i       a = _mm_setzero_si128(), c = _mm_setzero_si128();
	const uint32_t steps = (len + 7u + 7u) & ~7u;
	for (uint32_t t0 = 0; t0 < steps; t0 += 8) {
		__m128i v[8];
		for (int r = 0; r < 8; ++r) v[r] = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(buf[r] + t0));
		transpose8x8_u8(v);
		for (int k = 0; k < 8; ++k) {
			__m128i b = _mm_or_si128(_mm_slli_si128(a, 1), _mm_cvtsi32_si128(int(prev_pad[t0 + uint32_t(k)])));
			if (t0 == 0) {
				__m128i lm = _mm_cmpeq_epi8(_mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, -1, -1, -1, -1, -1, -1, -1, -1),
				                            _mm_set1_epi8(char(k)));
				if (cont) {
					a = _mm_blendv_epi8(a, vleft, lm);
					c = _mm_blendv_epi8(c, vcorner, lm);
				} else {
					a = _mm_blendv_epi8(a, b, lm);
				}
			}
			__m128i lo = _mm_min_epu8(a, b), hi = _mm_max_epu8(a, b);
			__m128i pred = _mm_sub_epi8(_mm_add_epi8(a, b), _mm_min_epu8(_mm_max_epu8(c, lo), hi));
			__m128i val = _mm_and_si128(_mm_add_epi8(pred, v[k]), vmask);
			c = b;
			a = val;
			v[k] = val;
		}
		transpose8x8_u8(v);
		for (int r = 0; r < 8; ++r) _mm_storel_epi64(reinterpret_cast<__m128i *>(buf[r] + t0), v[r]);
	}
}

inline void wavefront_grad_u16(uint16_t buf[8][272], const uint16_t *prev_pad, uint32_t len, uint16_t mask, bool cont,
                               const uint16_t left[8], const uint16_t corner[8]) {
	const __m128i vmask = _mm_set1_epi16(int16_t(mask));
	const __m128i vleft = _mm_loadu_si128(reinterpret_cast<const __m128i *>(left));
	const __m128i vcorner = _mm_loadu_si128(reinterpret_cast<const __m128i *>(corner));
	__m128i       a = _mm_setzero_si128(), c = _mm_setzero_si128();
	const uint32_t steps = (len + 7u + 7u) & ~7u;
	for (uint32_t t0 = 0; t0 < steps; t0 += 8) {
		__m128i v[8];
		for (int r = 0; r < 8; ++r) v[r] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(buf[r] + t0));
		transpose8x8_u16(v);
		for (int k = 0; k < 8; ++k) {
			__m128i b = _mm_or_si128(_mm_slli_si128(a, 2), _mm_cvtsi32_si128(int(prev_pad[t0 + uint32_t(k)])));
			if (t0 == 0) {
				__m128i lm = _mm_cmpeq_epi16(_mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7), _mm_set1_epi16(int16_t(k)));
				if (cont) {
					a = _mm_blendv_epi8(a, vleft, lm);
					c = _mm_blendv_epi8(c, vcorner, lm);
				} else {
					a = _mm_blendv_epi8(a, b, lm);
				}
			}
			__m128i lo = _mm_min_epu16(a, b), hi = _mm_max_epu16(a, b);
			__m128i pred = _mm_sub_epi16(_mm_add_epi16(a, b), _mm_min_epu16(_mm_max_epu16(c, lo), hi));
			__m128i val = _mm_and_si128(_mm_add_epi16(pred, v[k]), vmask);
			c = b;
			a = val;
			v[k] = val;
		}
		transpose8x8_u16(v);
		for (int r = 0; r < 8; ++r) _mm_storeu_si128(reinterpret_cast<__m128i *>(buf[r] + t0), v[r]);
	}
}

inline void wavefront_grad_u32(uint32_t buf[8][272], const uint32_t *prev_pad, uint32_t len, uint32_t mask, bool cont,
                               const uint32_t left[8], const uint32_t corner[8]) {
	const __m256i vmask = _mm256_set1_epi32(int32_t(mask));
	const __m256i vleft = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(left));
	const __m256i vcorner = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(corner));
	__m256i       a = _mm256_setzero_si256(), c = _mm256_setzero_si256();
	const uint32_t steps = (len + 7u + 7u) & ~7u;
	for (uint32_t t0 = 0; t0 < steps; t0 += 8) {
		__m256i v[8];
		for (int r = 0; r < 8; ++r) v[r] = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(buf[r] + t0));
		transpose8x8_u32(v);
		for (int k = 0; k < 8; ++k) {
			__m256i prev_lane = _mm256_permute2x128_si256(a, a, 0x08);
			__m256i b = _mm256_alignr_epi8(a, prev_lane, 12);
			b = _mm256_or_si256(b, _mm256_zextsi128_si256(_mm_cvtsi32_si128(int(prev_pad[t0 + uint32_t(k)]))));
			if (t0 == 0) {
				__m256i lm = _mm256_cmpeq_epi32(_mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7), _mm256_set1_epi32(k));
				if (cont) {
					a = _mm256_blendv_epi8(a, vleft, lm);
					c = _mm256_blendv_epi8(c, vcorner, lm);
				} else {
					a = _mm256_blendv_epi8(a, b, lm);
				}
			}
			__m256i lo = _mm256_min_epu32(a, b), hi = _mm256_max_epu32(a, b);
			__m256i pred = _mm256_sub_epi32(_mm256_add_epi32(a, b), _mm256_min_epu32(_mm256_max_epu32(c, lo), hi));
			__m256i val = _mm256_and_si256(_mm256_add_epi32(pred, v[k]), vmask);
			c = b;
			a = val;
			v[k] = val;
		}
		transpose8x8_u32(v);
		for (int r = 0; r < 8; ++r) _mm256_storeu_si256(reinterpret_cast<__m256i *>(buf[r] + t0), v[r]);
	}
}
#endif

// Turns the coded samples of one row back into keys, in place.
template <class W> inline void unpredict_row(unsigned predictor, W *cur, const W *prev, uint32_t w, W mask) {
	W        first = prev ? prev[0] : W(0);
	uint32_t x = 0;
	if (predictor == 0) {
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 1) {
			unzigzag_row_u8_avx2(cur, w);
			if (mask != 0xFFu) {
				__m256i vm = _mm256_set1_epi8(char(mask));
				for (; x + 32 <= w; x += 32)
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x),
					                    _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)), vm));
				for (; x < w; ++x) cur[x] = W(cur[x] & mask);
			}
			return;
		} else if constexpr (sizeof(W) == 2) {
			unzigzag_row_u16_avx2(cur, w);
			if (mask != 0xFFFFu) {
				__m256i vm = _mm256_set1_epi16(int16_t(mask));
				for (; x + 16 <= w; x += 16)
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x),
					                    _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)), vm));
				for (; x < w; ++x) cur[x] = W(cur[x] & mask);
			}
			return;
		} else if constexpr (sizeof(W) == 4) {
			unzigzag_row_u32_avx2(cur, w);
			if (mask != 0xFFFFFFFFu) {
				__m256i vm = _mm256_set1_epi32(int32_t(mask));
				for (; x + 8 <= w; x += 8)
					_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x),
					                    _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)), vm));
				for (; x < w; ++x) cur[x] = W(cur[x] & mask);
			}
			return;
		}
#endif
		for (; x < w; ++x) cur[x] = W(unzigzag<W>(cur[x]) & mask);
	} else if (predictor == 1 || !prev) {
		W left = first;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 1) {
			unzigzag_row_u8_avx2(cur, w);
			const __m128i vm = _mm_set1_epi8(char(mask));
			const __m128i last15 = _mm_set1_epi8(15);
			__m128i       carry = _mm_set1_epi8(char(left));
			for (; x + 16 <= w; x += 16) {
				__m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cur + x));
				s = _mm_add_epi8(s, _mm_slli_si128(s, 1));
				s = _mm_add_epi8(s, _mm_slli_si128(s, 2));
				s = _mm_add_epi8(s, _mm_slli_si128(s, 4));
				s = _mm_add_epi8(s, _mm_slli_si128(s, 8));
				s = _mm_add_epi8(s, carry);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x), _mm_and_si128(s, vm));
				carry = _mm_shuffle_epi8(s, last15);
			}
			if (x > 0) left = cur[x - 1];
			for (; x < w; ++x) cur[x] = left = W((left + cur[x]) & mask);
			return;
		} else if constexpr (sizeof(W) == 2) {
			unzigzag_row_u16_avx2(cur, w);
			const __m128i vm = _mm_set1_epi16(int16_t(mask));
			const __m128i last7 = _mm_setr_epi8(14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15, 14, 15);
			__m128i       carry = _mm_set1_epi16(int16_t(left));
			for (; x + 8 <= w; x += 8) {
				__m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cur + x));
				s = _mm_add_epi16(s, _mm_slli_si128(s, 2));
				s = _mm_add_epi16(s, _mm_slli_si128(s, 4));
				s = _mm_add_epi16(s, _mm_slli_si128(s, 8));
				s = _mm_add_epi16(s, carry);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x), _mm_and_si128(s, vm));
				carry = _mm_shuffle_epi8(s, last7);
			}
			if (x > 0) left = cur[x - 1];
			for (; x < w; ++x) cur[x] = left = W((left + cur[x]) & mask);
			return;
		} else if constexpr (sizeof(W) == 4) {
			unzigzag_row_u32_avx2(cur, w);
			const __m128i vm = _mm_set1_epi32(int32_t(mask));
			__m128i       carry = _mm_set1_epi32(int32_t(left));
			for (; x + 4 <= w; x += 4) {
				__m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cur + x));
				s = _mm_add_epi32(s, _mm_slli_si128(s, 4));
				s = _mm_add_epi32(s, _mm_slli_si128(s, 8));
				s = _mm_add_epi32(s, carry);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x), _mm_and_si128(s, vm));
				carry = _mm_shuffle_epi32(s, 0xFF);
			}
			if (x > 0) left = cur[x - 1];
			for (; x < w; ++x) cur[x] = left = W((left + cur[x]) & mask);
			return;
		}
#endif
		for (; x < w; ++x) cur[x] = left = W((left + unzigzag<W>(cur[x])) & mask);
	} else if (predictor == 2) {
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 1) {
			unzigzag_row_u8_avx2(cur, w);
			const __m256i vm = _mm256_set1_epi8(char(mask));
			for (; x + 32 <= w; x += 32) {
				__m256i s = _mm256_add_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x)),
				                            _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_and_si256(s, vm));
			}
			for (; x < w; ++x) cur[x] = W((prev[x] + cur[x]) & mask);
			return;
		} else if constexpr (sizeof(W) == 2) {
			unzigzag_row_u16_avx2(cur, w);
			const __m256i vm = _mm256_set1_epi16(int16_t(mask));
			for (; x + 16 <= w; x += 16) {
				__m256i s = _mm256_add_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x)),
				                             _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_and_si256(s, vm));
			}
			for (; x < w; ++x) cur[x] = W((prev[x] + cur[x]) & mask);
			return;
		} else if constexpr (sizeof(W) == 4) {
			unzigzag_row_u32_avx2(cur, w);
			const __m256i vm = _mm256_set1_epi32(int32_t(mask));
			for (; x + 8 <= w; x += 8) {
				__m256i s = _mm256_add_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(prev + x)),
				                             _mm256_loadu_si256(reinterpret_cast<const __m256i *>(cur + x)));
				_mm256_storeu_si256(reinterpret_cast<__m256i *>(cur + x), _mm256_and_si256(s, vm));
			}
			for (; x < w; ++x) cur[x] = W((prev[x] + cur[x]) & mask);
			return;
		}
#endif
		for (; x < w; ++x) cur[x] = W((prev[x] + unzigzag<W>(cur[x])) & mask);
	} else {
		cur[0] = W((first + unzigzag<W>(cur[0])) & mask);
		for (x = 1; x < w; ++x)
			cur[x] = W((gradient<W>(cur[x - 1], prev[x], prev[x - 1], mask) + unzigzag<W>(cur[x])) & mask);
	}
}

// Packs the top `rem` bits of each coded sample of a row into bytes, low bits first.
template <class W> inline void pack_top(const W *coded, uint32_t w, unsigned shift, unsigned rem, uint8_t *dst) {
	uint32_t x = 0;
	if (rem == 1) {
		for (; x + 8 <= w; x += 8) {
			*dst++ = uint8_t(((coded[x + 0] >> shift) & 1u) | (((coded[x + 1] >> shift) & 1u) << 1) |
			                 (((coded[x + 2] >> shift) & 1u) << 2) | (((coded[x + 3] >> shift) & 1u) << 3) |
			                 (((coded[x + 4] >> shift) & 1u) << 4) | (((coded[x + 5] >> shift) & 1u) << 5) |
			                 (((coded[x + 6] >> shift) & 1u) << 6) | (((coded[x + 7] >> shift) & 1u) << 7));
		}
	} else if (rem == 2) {
		for (; x + 4 <= w; x += 4) {
			*dst++ = uint8_t(((coded[x + 0] >> shift) & 3u) | (((coded[x + 1] >> shift) & 3u) << 2) |
			                 (((coded[x + 2] >> shift) & 3u) << 4) | (((coded[x + 3] >> shift) & 3u) << 6));
		}
	} else if (rem == 3) {
		for (; x + 8 <= w; x += 8, dst += 3) {
			uint32_t v = uint32_t((coded[x + 0] >> shift) & 7u) | (uint32_t((coded[x + 1] >> shift) & 7u) << 3) |
			             (uint32_t((coded[x + 2] >> shift) & 7u) << 6) | (uint32_t((coded[x + 3] >> shift) & 7u) << 9) |
			             (uint32_t((coded[x + 4] >> shift) & 7u) << 12) | (uint32_t((coded[x + 5] >> shift) & 7u) << 15) |
			             (uint32_t((coded[x + 6] >> shift) & 7u) << 18) | (uint32_t((coded[x + 7] >> shift) & 7u) << 21);
			dst[0] = uint8_t(v);
			dst[1] = uint8_t(v >> 8);
			dst[2] = uint8_t(v >> 16);
		}
	} else if (rem == 4) {
		for (; x + 2 <= w; x += 2) {
			*dst++ = uint8_t(((coded[x + 0] >> shift) & 15u) | (((coded[x + 1] >> shift) & 15u) << 4));
		}
	}
	uint32_t acc = 0, field = (1u << rem) - 1;
	unsigned have = 0;
	for (; x < w; ++x) {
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
	uint32_t x = 0;
	if (rem == 1) {
		for (; x + 8 <= w; x += 8) {
			uint8_t b = *src++;
			coded[x + 0] = W(coded[x + 0] | W(W(b & 1u) << shift));
			coded[x + 1] = W(coded[x + 1] | W(W((b >> 1) & 1u) << shift));
			coded[x + 2] = W(coded[x + 2] | W(W((b >> 2) & 1u) << shift));
			coded[x + 3] = W(coded[x + 3] | W(W((b >> 3) & 1u) << shift));
			coded[x + 4] = W(coded[x + 4] | W(W((b >> 4) & 1u) << shift));
			coded[x + 5] = W(coded[x + 5] | W(W((b >> 5) & 1u) << shift));
			coded[x + 6] = W(coded[x + 6] | W(W((b >> 6) & 1u) << shift));
			coded[x + 7] = W(coded[x + 7] | W(W((b >> 7) & 1u) << shift));
		}
	} else if (rem == 2) {
		for (; x + 4 <= w; x += 4) {
			uint8_t b = *src++;
			coded[x + 0] = W(coded[x + 0] | W(W(b & 3u) << shift));
			coded[x + 1] = W(coded[x + 1] | W(W((b >> 2) & 3u) << shift));
			coded[x + 2] = W(coded[x + 2] | W(W((b >> 4) & 3u) << shift));
			coded[x + 3] = W(coded[x + 3] | W(W((b >> 6) & 3u) << shift));
		}
	} else if (rem == 3) {
		for (; x + 8 <= w; x += 8, src += 3) {
			uint32_t v = uint32_t(src[0]) | (uint32_t(src[1]) << 8) | (uint32_t(src[2]) << 16);
			coded[x + 0] = W(coded[x + 0] | W(W(v & 7u) << shift));
			coded[x + 1] = W(coded[x + 1] | W(W((v >> 3) & 7u) << shift));
			coded[x + 2] = W(coded[x + 2] | W(W((v >> 6) & 7u) << shift));
			coded[x + 3] = W(coded[x + 3] | W(W((v >> 9) & 7u) << shift));
			coded[x + 4] = W(coded[x + 4] | W(W((v >> 12) & 7u) << shift));
			coded[x + 5] = W(coded[x + 5] | W(W((v >> 15) & 7u) << shift));
			coded[x + 6] = W(coded[x + 6] | W(W((v >> 18) & 7u) << shift));
			coded[x + 7] = W(coded[x + 7] | W(W((v >> 21) & 7u) << shift));
		}
	} else if (rem == 4) {
		for (; x + 2 <= w; x += 2) {
			uint8_t b = *src++;
			coded[x + 0] = W(coded[x + 0] | W(W(b & 15u) << shift));
			coded[x + 1] = W(coded[x + 1] | W(W(b >> 4) << shift));
		}
	}
	uint32_t acc = 0, field = (1u << rem) - 1;
	unsigned have = 0;
	for (; x < w; ++x) {
		while (have < rem) {
			acc |= uint32_t(*src++) << have;
			have += 8;
		}
		coded[x] = W(coded[x] | W(W(acc & field) << shift));
		acc >>= rem;
		have -= rem;
	}
}

template <class W>
inline void scatter_planes(const W *row, uint32_t w, unsigned full, uint8_t *planes, uint64_t pixels, uint32_t y) {
	if (full == 1) {
		uint8_t *dst = planes + uint64_t(y) * w;
		if constexpr (sizeof(W) == 1) {
			std::memcpy(dst, row, w);
		} else {
			for (uint32_t x = 0; x < w; ++x) dst[x] = uint8_t(row[x]);
		}
		return;
	}
	if (full == 2) {
		uint8_t *p0 = planes + uint64_t(y) * w;
		uint8_t *p1 = p0 + pixels;
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 2) {
			const __m256i shuf = _mm256_setr_epi8(0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15,
			                                      0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15);
			for (; x + 16 <= w; x += 16) {
				__m256i s = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x)), shuf);
				__m256i p = _mm256_permute4x64_epi64(s, 0xD8);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(p0 + x), _mm256_castsi256_si128(p));
				_mm_storeu_si128(reinterpret_cast<__m128i *>(p1 + x), _mm256_extracti128_si256(p, 1));
			}
		}
#endif
		for (; x < w; ++x) {
			uint32_t v = uint32_t(row[x]);
			p0[x] = uint8_t(v);
			p1[x] = uint8_t(v >> 8);
		}
		return;
	}
	if (full == 4) {
		uint8_t *p0 = planes + uint64_t(y) * w, *p1 = p0 + pixels, *p2 = p1 + pixels, *p3 = p2 + pixels;
		uint32_t x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 4) {
			const __m256i shuf = _mm256_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15,
			                                      0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
			for (; x + 8 <= w; x += 8) {
				__m256i s = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(row + x)), shuf);
				__m128i a = _mm256_castsi256_si128(s), b = _mm256_extracti128_si256(s, 1);
				__m128i u0 = _mm_unpacklo_epi32(a, b), u1 = _mm_unpackhi_epi32(a, b);
				_mm_storel_epi64(reinterpret_cast<__m128i *>(p0 + x), u0);
				_mm_storel_epi64(reinterpret_cast<__m128i *>(p1 + x), _mm_srli_si128(u0, 8));
				_mm_storel_epi64(reinterpret_cast<__m128i *>(p2 + x), u1);
				_mm_storel_epi64(reinterpret_cast<__m128i *>(p3 + x), _mm_srli_si128(u1, 8));
			}
		}
#endif
		for (; x < w; ++x) {
			uint32_t v = uint32_t(row[x]);
			p0[x] = uint8_t(v);
			p1[x] = uint8_t(v >> 8);
			p2[x] = uint8_t(v >> 16);
			p3[x] = uint8_t(v >> 24);
		}
		return;
	}
	for (unsigned k = 0; k < full; ++k) {
		uint8_t *dst = planes + k * pixels + uint64_t(y) * w;
		for (uint32_t x = 0; x < w; ++x) dst[x] = uint8_t(row[x] >> (8 * k));
	}
}

template <class W>
inline void gather_planes(const uint8_t *planes, uint64_t pixels, uint32_t y, uint32_t w, unsigned full, W *cur) {
	if (full == 0) {
		std::fill(cur, cur + w, W(0));
		return;
	}
	if (full == 1) {
		const uint8_t *src = planes + uint64_t(y) * w;
		if constexpr (sizeof(W) == 1) {
			std::memcpy(cur, src, w);
		} else {
			for (uint32_t x = 0; x < w; ++x) cur[x] = W(src[x]);
		}
		return;
	}
	if (full == 2) {
		const uint8_t *p0 = planes + uint64_t(y) * w, *p1 = p0 + pixels;
		uint32_t       x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 2) {
			for (; x + 16 <= w; x += 16) {
				__m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p0 + x));
				__m128i hi = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p1 + x));
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x), _mm_unpacklo_epi8(lo, hi));
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x + 8), _mm_unpackhi_epi8(lo, hi));
			}
		}
#endif
		for (; x < w; ++x) cur[x] = W(uint32_t(p0[x]) | (uint32_t(p1[x]) << 8));
		return;
	}
	if (full == 4) {
		const uint8_t *p0 = planes + uint64_t(y) * w, *p1 = p0 + pixels, *p2 = p1 + pixels, *p3 = p2 + pixels;
		uint32_t       x = 0;
#if defined(__AVX2__)
		if constexpr (sizeof(W) == 4) {
			for (; x + 8 <= w; x += 8) {
				__m128i b0 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p0 + x));
				__m128i b1 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p1 + x));
				__m128i b2 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p2 + x));
				__m128i b3 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p3 + x));
				__m128i w01 = _mm_unpacklo_epi8(b0, b1), w23 = _mm_unpacklo_epi8(b2, b3);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x), _mm_unpacklo_epi16(w01, w23));
				_mm_storeu_si128(reinterpret_cast<__m128i *>(cur + x + 4), _mm_unpackhi_epi16(w01, w23));
			}
		}
#endif
		for (; x < w; ++x)
			cur[x] = W(uint32_t(p0[x]) | (uint32_t(p1[x]) << 8) | (uint32_t(p2[x]) << 16) | (uint32_t(p3[x]) << 24));
		return;
	}
	for (unsigned k = 0; k < full; ++k) {
		const uint8_t *src = planes + k * pixels + uint64_t(y) * w;
		if (k == 0) {
			for (uint32_t x = 0; x < w; ++x) cur[x] = W(src[x]);
		} else {
			for (uint32_t x = 0; x < w; ++x) cur[x] = W(cur[x] | W(W(src[x]) << (8 * k)));
		}
	}
}

// Filters one channel into its section at `out`.
template <class W>
inline void predict_channel(const Grid &grid, const uint8_t *data, size_t ci, const Channel &ch, uint8_t *out) {
	uint32_t w = grid.width(), h = grid.height();
	if (w == 0) return;
	uint64_t pixels = uint64_t(w) * h;
	unsigned n = ch.bits, full = n / 8, rem = n % 8;
	uint8_t *planes = out + h, *top = planes + full * pixels;
	uint64_t top_row = (uint64_t(w) * rem + 7) / 8;
	// Stack buffers avoid heap allocations for typical tile widths.
	constexpr uint32_t kStack = 512;
	W                  srow0[kStack + 1], srow1[kStack + 1], scoded[kStack];
	std::vector<W>     hbuf;
	W                 *r0 = srow0, *r1 = srow1, *coded = scoded;
	if (w > kStack) {
		hbuf.resize(size_t(w) * 3 + 2);
		r0 = hbuf.data();
		r1 = r0 + w + 1;
		coded = r1 + w + 1;
	}
	bool mapped = has_order_map(ch.type);
	for (uint32_t y = 0; y < h; ++y) {
		W *cur = (y & 1 ? r1 : r0) + 1;
		W *prev = y ? ((y - 1) & 1 ? r1 : r0) + 1 : nullptr;
		grid.load_row(data, ci, y, cur);
		if (mapped) order_key_row(ch.type, n, cur, w);
		// Prefix elements cur[-1] and prev[-1] remove edge branches for the first column.
		cur[-1] = prev ? prev[0] : W(0);
		if (prev) prev[-1] = prev[0];
		unsigned best = choose_predictor<W>(cur, prev, w, n);
		out[y] = uint8_t(best);
		if constexpr (sizeof(W) == 1) {
			if (n == 8) {
				encode_row<uint8_t>(best, cur, prev, w, 8, planes + uint64_t(y) * w);
				continue;
			}
		}
		encode_row<W>(best, cur, prev, w, n, coded);
		scatter_planes<W>(coded, w, full, planes, pixels, y);
		if (rem) pack_top<W>(coded, w, 8 * full, rem, top + y * top_row);
	}
}

// Inverts one section. False means that a predictor is not in the list.
template <class W>
inline bool unpredict_channel(const Grid &grid, const uint8_t *in, size_t ci, const Channel &ch, uint8_t *out) {
	uint32_t w = grid.width(), h = grid.height();
	if (w == 0) return true;
	for (uint32_t y = 0; y < h; ++y)
		if (in[y] >= kPredictors) return false;
	uint64_t       pixels = uint64_t(w) * h;
	unsigned       n = ch.bits, full = n / 8, rem = n % 8;
	const uint8_t *planes = in + h, *top = planes + full * pixels;
	uint64_t       top_row = (uint64_t(w) * rem + 7) / 8;
	W              mask = W(bit_mask(n));
	constexpr uint32_t kStack = 512;
	W                  srow0[kStack], srow1[kStack], sraw[kStack];
	std::vector<W>     hbuf;
	W                 *r0 = srow0, *r1 = srow1, *raw = sraw;
	if (w > kStack) {
		hbuf.resize(size_t(w) * 3);
		r0 = hbuf.data();
		r1 = r0 + w;
		raw = r1 + w;
	}
	bool mapped = has_order_map(ch.type);
	W   *prev = nullptr;
	uint32_t y = 0;
	while (y < h) {
#if defined(__AVX2__)
		if constexpr (sizeof(W) <= 4) {
			if (y > 0 && w >= 8 && in[y] == 3) {
				uint32_t run = 1;
				while (run < 8 && y + run < h && in[y + run] == 3) ++run;
				if (run >= 4) {
					// Decode a run of consecutive gradient rows in fixed strips via diagonal wavefront SIMD.
					constexpr uint32_t kStrip = 256;
					alignas(32) W      wbuf[8][kStrip + 16];
					alignas(32) W      prev_pad[kStrip + 16];
					alignas(32) W      left[8] = {}, corner[8] = {};
					// Unpack and unzigzag rows y..y+run-1 per strip (or full row when w <= kStrip).
					W *row_ptrs[8];
					std::vector<W> wide_res;
					if (w > kStrip) {
						wide_res.resize(size_t(run) * w);
						for (uint32_t r = 0; r < run; ++r) {
							row_ptrs[r] = wide_res.data() + size_t(r) * w;
							gather_planes<W>(planes, pixels, y + r, w, full, row_ptrs[r]);
							if (rem) unpack_top<W>(top + (y + r) * top_row, w, 8 * full, rem, row_ptrs[r]);
							if constexpr (sizeof(W) == 1) unzigzag_row_u8_avx2(row_ptrs[r], w);
							else if constexpr (sizeof(W) == 2) unzigzag_row_u16_avx2(row_ptrs[r], w);
							else unzigzag_row_u32_avx2(row_ptrs[r], w);
						}
					}
					W *last_row = (prev == r0) ? r1 : r0;
					for (uint32_t x0 = 0; x0 < w; x0 += kStrip) {
						uint32_t len = std::min(kStrip, w - x0);
						std::memset(wbuf, 0, sizeof wbuf);
						std::memset(prev_pad, 0, sizeof prev_pad);
						std::memcpy(prev_pad, prev + x0, size_t(len) * sizeof(W));
						if (w <= kStrip) {
							for (uint32_t r = 0; r < run; ++r) {
								W *dst = wbuf[r] + r;
								gather_planes<W>(planes, pixels, y + r, len, full, dst);
								if (rem) unpack_top<W>(top + (y + r) * top_row, len, 8 * full, rem, dst);
								if constexpr (sizeof(W) == 1) unzigzag_row_u8_avx2(dst, len);
								else if constexpr (sizeof(W) == 2) unzigzag_row_u16_avx2(dst, len);
								else unzigzag_row_u32_avx2(dst, len);
							}
						} else {
							for (uint32_t r = 0; r < run; ++r)
								std::memcpy(wbuf[r] + r, row_ptrs[r] + x0, size_t(len) * sizeof(W));
						}
						if constexpr (sizeof(W) == 1)
							wavefront_grad_u8(wbuf, prev_pad, len, mask, x0 > 0, left, corner);
						else if constexpr (sizeof(W) == 2)
							wavefront_grad_u16(wbuf, prev_pad, len, mask, x0 > 0, left, corner);
						else
							wavefront_grad_u32(wbuf, prev_pad, len, mask, x0 > 0, left, corner);
						// Save boundary values for the next strip.
						corner[0] = prev[x0 + len - 1];
						for (uint32_t r = 0; r < run; ++r) {
							left[r] = wbuf[r][r + len - 1];
							if (r + 1 < 8) corner[r + 1] = left[r];
						}
						if (w <= kStrip) {
							for (uint32_t r = 0; r < run; ++r) {
								const W *src = wbuf[r] + r;
								if (mapped) {
									order_raw_row(ch.type, n, src, raw, w);
									grid.store_row(out, ci, y + r, raw);
								} else {
									grid.store_row(out, ci, y + r, src);
								}
							}
							std::memcpy(last_row, wbuf[run - 1] + (run - 1), size_t(w) * sizeof(W));
						} else {
							for (uint32_t r = 0; r < run; ++r)
								std::memcpy(row_ptrs[r] + x0, wbuf[r] + r, size_t(len) * sizeof(W));
						}
					}
					if (w > kStrip) {
						for (uint32_t r = 0; r < run; ++r) {
							if (mapped) {
								order_raw_row(ch.type, n, row_ptrs[r], raw, w);
								grid.store_row(out, ci, y + r, raw);
							} else {
								grid.store_row(out, ci, y + r, row_ptrs[r]);
							}
						}
						std::memcpy(last_row, row_ptrs[run - 1], size_t(w) * sizeof(W));
					}
					prev = last_row;
					y += run;
					continue;
				}
			}
		}
#endif
		W *cur = (prev == r0) ? r1 : r0;
		gather_planes<W>(planes, pixels, y, w, full, cur);
		if (rem) unpack_top<W>(top + y * top_row, w, 8 * full, rem, cur);
		unpredict_row<W>(in[y], cur, prev, w, mask);
		if (mapped) {
			order_raw_row(ch.type, n, cur, raw, w);
			grid.store_row(out, ci, y, raw);
		} else {
			grid.store_row(out, ci, y, cur);
		}
		prev = cur;
		++y;
	}
	return true;
}
} // namespace detail

// Applies the predict filter to tile data. Each row of each channel takes the predictor with the lowest cost.
inline std::vector<uint8_t> predict_encode(const Layer &layer, const Grid &grid, const uint8_t *data) {
	uint32_t             w = grid.width(), h = grid.height();
	std::vector<uint8_t> out(size_t(predict_size(layer, w, h)));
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
		pos += detail::section_size(ch.bits, w, h);
	}
	return out;
}

// Inverts the predict filter into `out`, which the caller gives with each byte clear. False means that `in` is not legal.
inline bool predict_decode(const Layer &layer, const Grid &grid, const uint8_t *in, uint64_t length, uint8_t *out) {
	uint32_t w = grid.width(), h = grid.height();
	if (length != predict_size(layer, w, h)) return false;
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
		pos += detail::section_size(ch.bits, w, h);
	}
	return true;
}

// ---- Rans filter (filter = 2) ----

// Working memory bound for decoding a Filter::Rans tile, or kTooLarge.
inline uint64_t rans_work_bytes(const Layer &layer, uint32_t width, uint32_t height) {
	uint64_t planes = 0;
	for (const Channel &c : layer.channels)
		if (c.type != SampleType::Pad) planes += c.bits > 32 ? 2 : 1;
	if (planes == 0 || width == 0 || height == 0) return 0;
	// 8 decode tables (64 KiB) + 17-row coded/key strips (136 bytes/col) per internal plane.
	uint64_t per_plane = detail::add_sat(65536, detail::mul_sat(width, 136));
	return detail::mul_sat(planes, per_plane);
}

namespace detail {
inline constexpr unsigned kRansBlock     = 16;
inline constexpr unsigned kRansCtxs      = 8;
inline constexpr unsigned kRansDirect    = 16;
inline constexpr unsigned kRansMaxTokens = 72;
inline constexpr unsigned kRansScaleBits = 11;
inline constexpr uint32_t kRansScale     = 1u << kRansScaleBits;
inline constexpr uint32_t kRansLow       = 1u << 15;
inline constexpr size_t   kRansStates    = 32;

struct RansPlane {
	size_t     chan = 0;
	SampleType type = SampleType::UInt;
	unsigned   bits = 8;
	uint32_t   mask = 0xFFu;
	int        ref = -1;
	bool       split_lo = false;
	bool       split_hi = false;
};

inline std::vector<RansPlane> rans_planes(const Layer &layer) {
	std::vector<RansPlane> out;
	for (size_t ci = 0; ci < layer.channels.size(); ++ci) {
		const Channel &ch = layer.channels[ci];
		if (ch.type == SampleType::Pad) continue;
		if (ch.bits <= 32) {
			int ref = -1;
			for (size_t q = out.size(); q-- > 0;) {
				if (!out[q].split_lo && !out[q].split_hi && out[q].type == ch.type && out[q].bits == ch.bits) {
					ref = int(q);
					break;
				}
			}
			uint32_t mask = ch.bits == 32 ? 0xFFFFFFFFu : ((uint32_t(1) << ch.bits) - 1u);
			out.push_back(RansPlane{ci, ch.type, ch.bits, mask, ref, false, false});
		} else {
			unsigned hi_bits = ch.bits - 32;
			uint32_t hi_mask = hi_bits == 32 ? 0xFFFFFFFFu : ((uint32_t(1) << hi_bits) - 1u);
			out.push_back(RansPlane{ci, ch.type, 32, 0xFFFFFFFFu, -1, true, false});
			out.push_back(RansPlane{ci, ch.type, hi_bits, hi_mask, -1, false, true});
		}
	}
	return out;
}

inline bool rans_compatible(const Layer &a, uint32_t aw, uint32_t ah, const Layer &b, uint32_t bw, uint32_t bh) {
	if (aw != bw || ah != bh) return false;
	size_t ia = 0, ib = 0;
	for (;;) {
		while (ia < a.channels.size() && a.channels[ia].type == SampleType::Pad) ++ia;
		while (ib < b.channels.size() && b.channels[ib].type == SampleType::Pad) ++ib;
		if (ia == a.channels.size() || ib == b.channels.size()) return ia == a.channels.size() && ib == b.channels.size();
		if (a.channels[ia].type != b.channels[ib].type || a.channels[ia].bits != b.channels[ib].bits) return false;
		++ia;
		++ib;
	}
}

inline int32_t rans_wrap_signed(uint32_t d, unsigned n) {
	if (n >= 32) return int32_t(d);
	uint32_t sign = uint32_t(1) << (n - 1);
	return int32_t((d ^ sign) - sign);
}

inline uint32_t rans_uabs(int32_t v) {
	uint32_t u = uint32_t(v);
	return v < 0 ? 0u - u : u;
}

inline uint64_t rans_res_cost(int32_t r) {
	if (r == 0) return 1;
	return 4u + 2u * uint64_t(bit_length(rans_uabs(r)));
}

inline uint32_t rans_med(uint32_t a, uint32_t b, uint32_t c) {
	uint32_t lo = std::min(a, b), hi = std::max(a, b);
	if (c >= hi) return lo;
	if (c <= lo) return hi;
	return a + b - c;
}

inline uint32_t rans_zigzag(int32_t v) { return (uint32_t(v) << 1) ^ (v < 0 ? ~uint32_t(0) : 0u); }
inline int32_t  rans_unzigzag(uint32_t u) { return int32_t((u >> 1) ^ (0u - (u & 1u))); }

inline unsigned rans_token_of(uint32_t u, unsigned &bits) {
	if (u < kRansDirect) {
		bits = 0;
		return u;
	}
	unsigned n = bit_length(u) - 1u;
	bits = n - 1u;
	return kRansDirect + (n - 4u) * 2u + ((u >> (n - 1u)) & 1u);
}

inline unsigned rans_token_bits(unsigned token) { return token < kRansDirect ? 0u : 3u + ((token - kRansDirect) >> 1); }

inline uint32_t rans_token_value(unsigned token, uint32_t raw) {
	if (token < kRansDirect) return token;
	unsigned t = token - kRansDirect;
	unsigned n = 4u + (t >> 1);
	return (uint32_t(1) << n) | ((t & 1u) << (n - 1u)) | raw;
}

inline unsigned rans_max_tokens(unsigned bits) {
	uint32_t mask = bits >= 32 ? 0xFFFFFFFFu : ((uint32_t(1) << bits) - 1u);
	unsigned dummy = 0;
	return rans_token_of(mask, dummy) + 1u;
}

inline unsigned rans_value_ctx(uint64_t side, uint32_t up) {
	uint64_t t = side + uint64_t(up);
	if (t < 3) return unsigned(t);
	unsigned c = 1u + bit_length(t - 1u);
	return c < kRansCtxs ? c : (kRansCtxs - 1u);
}

struct RansProb {
	uint16_t fast = 1u << 15;
	uint16_t slow = 1u << 15;
	uint32_t p15() const { return (uint32_t(fast) + uint32_t(slow)) >> 2; }
	void     update(uint32_t bit) {
		if (bit == 0) {
			fast = uint16_t(fast + ((65536u - uint32_t(fast)) >> 4));
			slow = uint16_t(slow + ((65536u - uint32_t(slow)) >> 7));
		} else {
			fast = uint16_t(fast - (fast >> 4));
			slow = uint16_t(slow - (slow >> 7));
		}
	}
};

class RansRangeEncoder {
public:
	void encode(RansProb &p, uint32_t bit) {
		uint32_t bound = (range_ >> 15) * p.p15();
		if (bit == 0) {
			range_ = bound;
		} else {
			low_ += bound;
			range_ -= bound;
		}
		p.update(bit);
		while (range_ < (1u << 24)) {
			range_ <<= 8;
			shift_low();
		}
	}
	std::vector<uint8_t> &finish() {
		for (int i = 0; i < 5; ++i) shift_low();
		return out_;
	}

private:
	void shift_low() {
		if (uint32_t(low_) < 0xFF000000u || (low_ >> 32) != 0) {
			uint8_t carry = uint8_t(low_ >> 32);
			uint8_t b = cache_;
			do {
				out_.push_back(uint8_t(b + carry));
				b = 0xFF;
			} while (--cache_size_ != 0);
			cache_ = uint8_t(low_ >> 24);
		}
		++cache_size_;
		low_ = (low_ & 0x00FFFFFFu) << 8;
	}
	uint64_t             low_ = 0;
	uint32_t             range_ = 0xFFFFFFFFu;
	uint8_t              cache_ = 0;
	uint64_t             cache_size_ = 1;
	std::vector<uint8_t> out_;
};

class RansRangeDecoder {
public:
	RansRangeDecoder(const uint8_t *data, size_t size) : data_(data), size_(size) {
		for (int i = 0; i < 5; ++i) code_ = (code_ << 8) | next();
	}
	uint32_t decode(RansProb &p) {
		uint32_t bound = (range_ >> 15) * p.p15();
		uint32_t bit = 0;
		if (code_ < bound) {
			range_ = bound;
		} else {
			code_ -= bound;
			range_ -= bound;
			bit = 1;
		}
		p.update(bit);
		while (range_ < (1u << 24)) {
			range_ <<= 8;
			code_ = (code_ << 8) | next();
		}
		return bit;
	}
	bool overrun() const { return pos_ > size_; }

private:
	uint32_t next() {
		uint8_t b = pos_ < size_ ? data_[pos_] : 0;
		++pos_;
		return b;
	}
	const uint8_t *data_ = nullptr;
	size_t         size_ = 0;
	size_t         pos_ = 0;
	uint32_t       range_ = 0xFFFFFFFFu;
	uint32_t       code_ = 0;
};

class RansBitWriter {
public:
	void put(uint32_t v, unsigned n) {
		acc_ |= uint64_t(v) << fill_;
		fill_ += n;
		if (fill_ >= 32) {
			out_.push_back(uint8_t(acc_));
			out_.push_back(uint8_t(acc_ >> 8));
			out_.push_back(uint8_t(acc_ >> 16));
			out_.push_back(uint8_t(acc_ >> 24));
			acc_ >>= 32;
			fill_ -= 32;
		}
	}
	std::vector<uint8_t> &finish() {
		for (; fill_ > 0; acc_ >>= 8) {
			out_.push_back(uint8_t(acc_));
			fill_ = fill_ > 8 ? fill_ - 8 : 0;
		}
		acc_ = 0;
		return out_;
	}

private:
	uint64_t             acc_ = 0;
	unsigned             fill_ = 0;
	std::vector<uint8_t> out_;
};

struct RansBitReader {
	const uint8_t *data = nullptr;
	size_t         size = 0;
	size_t         pos = 0;

	RansBitReader(const uint8_t *d, size_t n) : data(d), size(n) {}
	uint32_t get(unsigned n) {
		const size_t at = pos >> 3;
		uint64_t     v = 0;
		if (at + 8 <= size) {
			v = load_le64(data + at);
		} else {
			for (size_t i = at; i < size && i < at + 8; ++i) v |= uint64_t(data[i]) << (8 * (i - at));
		}
		v = (v >> (pos & 7)) & ((uint64_t(1) << n) - 1);
		pos += n;
		return uint32_t(v);
	}
	bool overrun() const { return pos > 8 * size; }
};

struct RansFreqTable {
	uint16_t freq[kRansMaxTokens] = {};
	uint16_t start[kRansMaxTokens] = {};
	bool     used = false;
};

inline void rans_normalize(const uint32_t *counts, RansFreqTable &t, unsigned ntok) {
	uint64_t total = 0;
	for (unsigned i = 0; i < ntok; ++i) total += counts[i];
	t = RansFreqTable{};
	if (total == 0) return;
	t.used = true;
	int      sum = 0;
	unsigned top = 0;
	for (unsigned i = 0; i < ntok; ++i) {
		if (counts[i] == 0) continue;
		t.freq[i] = uint16_t(std::max<uint64_t>(1, (uint64_t(counts[i]) * kRansScale + total / 2) / total));
		sum += t.freq[i];
		if (t.freq[i] > t.freq[top]) top = i;
	}
	int excess = sum - int(kRansScale);
	if (excess < int(t.freq[top])) {
		t.freq[top] = uint16_t(int(t.freq[top]) - excess);
	} else {
		for (unsigned i = 0; excess > 0; i = (i + 1) % ntok) {
			if (t.freq[i] > 1) {
				--t.freq[i];
				--excess;
			}
		}
	}
	uint32_t at = 0;
	for (unsigned i = 0; i < ntok; ++i) {
		t.start[i] = uint16_t(at);
		at += t.freq[i];
	}
}

struct RansEncSymbol {
	uint32_t x_max = 0, rcp = 0, bias = 0;
	uint16_t cmpl = 0, shift = 0;

	void init(uint32_t start, uint32_t freq) {
		x_max = ((kRansLow >> kRansScaleBits) << 16) * freq;
		cmpl = uint16_t(kRansScale - freq);
		if (freq < 2) {
			rcp = ~0u;
			shift = 0;
			bias = start + kRansScale - 1;
		} else {
			uint32_t s = 0;
			while (freq > (1u << s)) ++s;
			rcp = uint32_t(((uint64_t(1) << (s + 31)) + freq - 1) / freq);
			shift = uint16_t(s - 1);
			bias = start;
		}
	}
};

struct RansEncoder {
	uint32_t xs[kRansStates];
	uint8_t *at = nullptr;

	RansEncoder() { std::fill_n(xs, kRansStates, kRansLow); }
	void put(const RansEncSymbol &s, size_t state) {
		uint32_t &x = xs[state];
		uint32_t  v = x;
		if (v >= s.x_max) {
			at -= 2;
			at[0] = uint8_t(v);
			at[1] = uint8_t(v >> 8);
			v >>= 16;
		}
		uint32_t q = uint32_t((uint64_t(v) * s.rcp) >> 32) >> s.shift;
		x = v + s.bias + q * s.cmpl;
	}
	void flush() {
		for (size_t k = kRansStates; k-- > 0;) {
			at -= 4;
			uint32_t v = xs[k];
			at[0] = uint8_t(v);
			at[1] = uint8_t(v >> 8);
			at[2] = uint8_t(v >> 16);
			at[3] = uint8_t(v >> 24);
		}
	}
};

struct RansDecoder {
	uint32_t       xs[kRansStates] = {};
	const uint8_t *data = nullptr;
	size_t         size = 0;
	size_t         pos = 0;

	void init(const uint8_t *d, size_t n) {
		data = d;
		size = n;
		pos = 0;
		for (size_t k = 0; k < kRansStates && n > 0; ++k) {
			xs[k] = next();
			xs[k] |= next() << 16;
		}
	}
	uint32_t next() {
		uint32_t w = pos + 2 <= size ? (uint32_t(data[pos]) | (uint32_t(data[pos + 1]) << 8)) : 0u;
		pos += 2;
		return w;
	}
	unsigned take(uint32_t &x, const uint32_t *slots) {
		const uint32_t s = slots[x & (kRansScale - 1)];
		x = (((s >> 7) & (kRansScale - 1)) + 1u) * (x >> kRansScaleBits) + (s >> 18);
		if (x < kRansLow) x = (x << 16) | next();
		return s & 127u;
	}
	bool overrun() const { return pos > size; }
};

inline void rans_write_table(const RansFreqTable &t, std::vector<uint8_t> &out, unsigned ntok) {
	unsigned n = 0;
	for (unsigned i = 0; t.used && i < ntok; ++i)
		if (t.freq[i]) n = i + 1;
	out.push_back(uint8_t(n));
	for (unsigned i = 0; i < n; ++i) {
		out.push_back(uint8_t(t.freq[i]));
		out.push_back(uint8_t(t.freq[i] >> 8));
	}
}

inline size_t rans_read_table(const uint8_t *p, size_t size, RansFreqTable &t, unsigned ntok) {
	t = RansFreqTable{};
	if (size < 1) return 0;
	size_t n = p[0];
	if (n > ntok || size < 1 + 2 * n) return 0;
	uint32_t at = 0;
	for (size_t i = 0; i < n; ++i) {
		t.freq[i] = uint16_t(uint16_t(p[1 + 2 * i]) | (uint16_t(p[2 + 2 * i]) << 8));
		t.start[i] = uint16_t(at);
		at += t.freq[i];
		if (at > kRansScale) return 0;
	}
	if (n > 0 && at != kRansScale) return 0;
	t.used = n > 0;
	if (!t.used) t.freq[0] = uint16_t(kRansScale);
	return 1 + 2 * n;
}

inline void rans_fill_slots(const RansFreqTable &t, uint32_t *slots, unsigned ntok) {
	for (unsigned i = 0; i < ntok; ++i)
		for (uint32_t s = 0; s < t.freq[i]; ++s)
			*slots++ = i | (uint32_t(t.freq[i] - 1) << 7) | (s << 18);
}

#if defined(__AVX2__)
struct RansWordOrder {
	alignas(32) uint32_t at[256][8];
	RansWordOrder() {
		for (uint32_t m = 0; m < 256; ++m) {
			uint32_t next = 0;
			for (uint32_t l = 0; l < 8; ++l) at[m][l] = (m >> l) & 1u ? next++ : 0u;
		}
	}
};
inline const RansWordOrder &rans_word_order() {
	static const RansWordOrder k;
	return k;
}

struct RansTokenRaw {
	uint8_t  bits[128];
	uint32_t mask[128];
	uint32_t base[128];
	RansTokenRaw() {
		std::memset(bits, 0, sizeof bits);
		std::memset(mask, 0, sizeof mask);
		std::memset(base, 0, sizeof base);
		for (uint32_t tok = 0; tok < kRansMaxTokens; ++tok) {
			if (tok < kRansDirect) {
				base[tok] = tok;
			} else {
				uint32_t t = tok - kRansDirect;
				uint32_t b = 3u + (t >> 1);
				bits[tok] = uint8_t(b);
				mask[tok] = (1u << b) - 1u;
				base[tok] = (2u | (t & 1u)) << b;
			}
		}
	}
};
inline const RansTokenRaw &rans_token_raw() {
	static const RansTokenRaw k;
	return k;
}

inline __m256i rans_finish_tokens8(const uint32_t s[8], __m256i info, RansBitReader &raw) {
	const RansTokenRaw &tr = rans_token_raw();
	__m256i             z;
	if (((s[0] | s[1] | s[2] | s[3] | s[4] | s[5] | s[6] | s[7]) & 112u) == 0) {
		z = _mm256_and_si256(info, _mm256_set1_epi32(127));
	} else {
		uint32_t tok[8];
		size_t   pos[8];
		size_t   p = raw.pos;
		for (int l = 0; l < 8; ++l) {
			tok[l] = s[l] & 127u;
			pos[l] = p;
			p += tr.bits[tok[l]];
		}
		raw.pos = p;
		alignas(32) uint32_t zv[8];
		for (int l = 0; l < 8; ++l) {
			uint32_t bits = uint32_t((load_le64(raw.data + (pos[l] >> 3)) >> (pos[l] & 7)) & tr.mask[tok[l]]);
			zv[l] = tr.base[tok[l]] | bits;
		}
		z = _mm256_load_si256(reinterpret_cast<const __m256i *>(zv));
	}
	__m256i sign = _mm256_sub_epi32(_mm256_setzero_si256(), _mm256_and_si256(z, _mm256_set1_epi32(1)));
	return _mm256_xor_si256(_mm256_srli_epi32(z, 1), sign);
}

inline void rans_decode16_avx2(RansDecoder &rans, RansBitReader &raw, uint32_t *xs, const uint32_t *plane_slots,
                               const uint8_t ctx[16], int32_t *val) {
	constexpr uint32_t  kMask = kRansScale - 1;
	const RansWordOrder &wo = rans_word_order();
	uint32_t            s0[8], s1[8];
	for (int l = 0; l < 8; ++l) s0[l] = plane_slots[(size_t(ctx[l]) << kRansScaleBits) | (xs[l] & kMask)];
	for (int l = 0; l < 8; ++l) s1[l] = plane_slots[(size_t(ctx[l + 8]) << kRansScaleBits) | (xs[l + 8] & kMask)];

	const __m256i mask = _mm256_set1_epi32(int(kMask));
	const __m256i one = _mm256_set1_epi32(1);
	const __m256i low_lim = _mm256_set1_epi32(int(kRansLow));

	__m256i info0 = _mm256_setr_epi32(int(s0[0]), int(s0[1]), int(s0[2]), int(s0[3]), int(s0[4]), int(s0[5]), int(s0[6]), int(s0[7]));
	__m256i info1 = _mm256_setr_epi32(int(s1[0]), int(s1[1]), int(s1[2]), int(s1[3]), int(s1[4]), int(s1[5]), int(s1[6]), int(s1[7]));

	__m256i x0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xs));
	__m256i x1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xs + 8));

	__m256i freq0 = _mm256_add_epi32(_mm256_and_si256(_mm256_srli_epi32(info0, 7), mask), one);
	__m256i freq1 = _mm256_add_epi32(_mm256_and_si256(_mm256_srli_epi32(info1, 7), mask), one);
	x0 = _mm256_add_epi32(_mm256_mullo_epi32(freq0, _mm256_srli_epi32(x0, kRansScaleBits)), _mm256_srli_epi32(info0, 18));
	x1 = _mm256_add_epi32(_mm256_mullo_epi32(freq1, _mm256_srli_epi32(x1, kRansScaleBits)), _mm256_srli_epi32(info1, 18));

	__m256i  low0 = _mm256_cmpgt_epi32(low_lim, x0);
	unsigned m0 = unsigned(_mm256_movemask_ps(_mm256_castsi256_ps(low0)));
	__m256i  words0 = _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(rans.data + rans.pos)));
	words0 = _mm256_permutevar8x32_epi32(words0, _mm256_load_si256(reinterpret_cast<const __m256i *>(wo.at[m0])));
	x0 = _mm256_blendv_epi8(x0, _mm256_or_si256(_mm256_slli_epi32(x0, 16), words0), low0);
	rans.pos += 2u * size_t(__builtin_popcount(m0));
	_mm256_storeu_si256(reinterpret_cast<__m256i *>(xs), x0);

	__m256i  low1 = _mm256_cmpgt_epi32(low_lim, x1);
	unsigned m1 = unsigned(_mm256_movemask_ps(_mm256_castsi256_ps(low1)));
	__m256i  words1 = _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(rans.data + rans.pos)));
	words1 = _mm256_permutevar8x32_epi32(words1, _mm256_load_si256(reinterpret_cast<const __m256i *>(wo.at[m1])));
	x1 = _mm256_blendv_epi8(x1, _mm256_or_si256(_mm256_slli_epi32(x1, 16), words1), low1);
	rans.pos += 2u * size_t(__builtin_popcount(m1));
	_mm256_storeu_si256(reinterpret_cast<__m256i *>(xs + 8), x1);

	_mm256_storeu_si256(reinterpret_cast<__m256i *>(val), rans_finish_tokens8(s0, info0, raw));
	_mm256_storeu_si256(reinterpret_cast<__m256i *>(val + 8), rans_finish_tokens8(s1, info1, raw));
}
#endif
} // namespace detail

// Encodes tile data with Filter::Rans (filter = 2).
inline std::vector<uint8_t> rans_encode(const Layer &layer, const Grid &grid, const uint8_t *data) {
	using namespace detail;
	const uint32_t         w = grid.width(), h = grid.height();
	std::vector<RansPlane> planes = rans_planes(layer);
	const size_t           P = planes.size();
	if (w == 0 || h == 0 || P == 0) return {};

	const uint32_t bx_count = (w + kRansBlock - 1) / kRansBlock;
	const uint32_t by_count = (h + kRansBlock - 1) / kRansBlock;

	// Strip buffers keep working memory bounded by 16-17 rows instead of whole tiles.
	std::vector<uint32_t> prev_key(P * size_t(w), 0);
	std::vector<uint32_t> cur_key(size_t(w), 0);
	std::vector<uint32_t> cur_key_hi(size_t(w), 0);
	std::vector<uint64_t> row64;
	std::vector<int32_t>  strip_res(P * size_t(kRansBlock) * size_t(w), 0);
	std::vector<int32_t>  strip_coded(P * size_t(kRansBlock + 1) * size_t(w), 0);

	std::vector<uint8_t>  prev_coded(P * size_t(bx_count), 0);
	std::vector<uint8_t>  cur_coded(P * size_t(bx_count), 0);
	std::vector<uint8_t>  cur_cross(P * size_t(bx_count), 0);
	std::vector<RansProb> probs(P * 5);

	std::vector<size_t>   table_base(P * kRansCtxs);
	std::vector<unsigned> plane_ntok(P);
	size_t                total_bins = 0;
	for (size_t p = 0; p < P; ++p) {
		plane_ntok[p] = rans_max_tokens(planes[p].bits);
		for (unsigned c = 0; c < kRansCtxs; ++c) {
			table_base[p * kRansCtxs + c] = total_bins;
			total_bins += plane_ntok[p];
		}
	}
	std::vector<uint32_t> counts(total_bins, 0);
	std::vector<uint32_t> sym_table;
	std::vector<uint8_t>  sym_tok;
	std::vector<uint8_t>  sym_state;

	RansRangeEncoder rc;
	RansBitWriter    raw;

	auto load_plane_row = [&](size_t &p, uint32_t y, uint32_t dy) {
		const RansPlane &pl = planes[p];
		const Channel   &ch = layer.channels[pl.chan];
		auto             compute_med_row = [&](size_t pidx, const uint32_t *cur) {
			uint32_t *prev = &prev_key[pidx * size_t(w)];
			int32_t  *dst = &strip_res[(pidx * size_t(kRansBlock) + dy) * size_t(w)];
			uint32_t  mask = planes[pidx].mask;
			unsigned  bits = planes[pidx].bits;
			if (y == 0) {
				uint32_t left = 0;
				for (uint32_t x = 0; x < w; ++x) {
					uint32_t k = cur[x];
					dst[x] = rans_wrap_signed((k - left) & mask, bits);
					left = k;
				}
			} else {
				dst[0] = rans_wrap_signed((cur[0] - prev[0]) & mask, bits);
				for (uint32_t x = 1; x < w; ++x) {
					uint32_t pred = rans_med(cur[x - 1], prev[x], prev[x - 1]);
					dst[x] = rans_wrap_signed((cur[x] - pred) & mask, bits);
				}
			}
			std::memcpy(prev, cur, size_t(w) * sizeof(uint32_t));
		};
		if (!pl.split_lo) {
			grid.load_row(data, pl.chan, y, cur_key.data());
			if (has_order_map(ch.type)) order_key_row(ch.type, ch.bits, cur_key.data(), w);
			compute_med_row(p, cur_key.data());
			++p;
		} else {
			if (row64.size() < w) row64.resize(w);
			grid.load_row(data, pl.chan, y, row64.data());
			if (has_order_map(ch.type)) order_key_row(ch.type, ch.bits, row64.data(), w);
			for (uint32_t x = 0; x < w; ++x) {
				cur_key[x] = uint32_t(row64[x]);
				cur_key_hi[x] = uint32_t(row64[x] >> 32);
			}
			compute_med_row(p, cur_key.data());
			compute_med_row(p + 1, cur_key_hi.data());
			p += 2;
		}
	};

	for (uint32_t by = 0; by < by_count; ++by) {
		const uint32_t y0 = by * kRansBlock;
		const uint32_t bh = std::min<uint32_t>(kRansBlock, h - y0);
		for (uint32_t dy = 0; dy < bh; ++dy) {
			for (size_t p = 0; p < P;) load_plane_row(p, y0 + dy, dy);
		}
		for (uint32_t bx = 0; bx < bx_count; ++bx) {
			const uint32_t x0 = bx * kRansBlock;
			const uint32_t bw = std::min<uint32_t>(kRansBlock, w - x0);
			// 1. Decide and range-code block flags for every internal plane.
			for (size_t p = 0; p < P; ++p) {
				bool is_coded = false;
				for (uint32_t dy = 0; dy < bh && !is_coded; ++dy) {
					const int32_t *rr = &strip_res[(p * size_t(kRansBlock) + dy) * size_t(w) + x0];
					for (uint32_t k = 0; k < bw; ++k) {
						if (rr[k] != 0) {
							is_coded = true;
							break;
						}
					}
				}
				unsigned c_ctx = (bx > 0 ? cur_coded[p * bx_count + bx - 1] : 0u) +
				                 (by > 0 ? prev_coded[p * bx_count + bx] : 0u);
				rc.encode(probs[p * 5 + c_ctx], is_coded ? 1u : 0u);
				cur_coded[p * bx_count + bx] = is_coded ? 1u : 0u;
				bool is_cross = false;
				int  ref = planes[p].ref;
				if (is_coded && ref >= 0 && cur_coded[size_t(ref) * bx_count + bx]) {
					uint64_t own = 0, xcost = 2;
					uint32_t mask = planes[p].mask;
					unsigned bits = planes[p].bits;
					for (uint32_t dy = 0; dy < bh; ++dy) {
						const int32_t *rr = &strip_res[(p * size_t(kRansBlock) + dy) * size_t(w) + x0];
						const int32_t *rq = &strip_res[(size_t(ref) * size_t(kRansBlock) + dy) * size_t(w) + x0];
						for (uint32_t k = 0; k < bw; ++k) {
							own += rans_res_cost(rr[k]);
							int32_t d = rans_wrap_signed((uint32_t(rr[k]) - uint32_t(rq[k])) & mask, bits);
							xcost += rans_res_cost(d);
						}
					}
					is_cross = xcost < own;
					unsigned x_ctx = (bx > 0 && cur_cross[p * bx_count + bx - 1]) ? 1u : 0u;
					rc.encode(probs[p * 5 + 3 + x_ctx], is_cross ? 1u : 0u);
				}
				cur_cross[p * bx_count + bx] = is_cross ? 1u : 0u;
			}
			// 2. Emit tokens, raw bits, and update strip_coded row by row.
			for (uint32_t dy = 0; dy < bh; ++dy) {
				for (size_t p = 0; p < P; ++p) {
					int32_t *dst_c = &strip_coded[(p * size_t(kRansBlock + 1) + dy + 1) * size_t(w) + x0];
					if (!cur_coded[p * bx_count + bx]) {
						std::memset(dst_c, 0, size_t(bw) * sizeof(int32_t));
						continue;
					}
					const int32_t *above = &strip_coded[(p * size_t(kRansBlock + 1) + dy) * size_t(w) + x0];
					int32_t        up[kRansBlock + 2];
					up[0] = bx > 0 ? above[-1] : 0;
					std::memcpy(up + 1, above, size_t(bw) * sizeof(int32_t));
					up[bw + 1] = up[bw];

					const int32_t *rr = &strip_res[(p * size_t(kRansBlock) + dy) * size_t(w) + x0];
					const bool     cross = cur_cross[p * bx_count + bx] != 0;
					const int32_t *rq = cross ? &strip_res[(size_t(planes[p].ref) * size_t(kRansBlock) + dy) * size_t(w) + x0] : nullptr;
					const uint32_t mask = planes[p].mask;
					const unsigned bits = planes[p].bits;
					const uint8_t  state_hi = uint8_t((p & 1u) << 4);
					for (uint32_t k = 0; k < bw; ++k) {
						int32_t val = cross ? rans_wrap_signed((uint32_t(rr[k]) - uint32_t(rq[k])) & mask, bits) : rr[k];
						dst_c[k] = val;
						uint64_t side = (uint64_t(rans_uabs(up[k])) + uint64_t(rans_uabs(up[k + 2])) + 1u) >> 1;
						unsigned ctx = rans_value_ctx(side, rans_uabs(up[k + 1]));
						uint32_t u = rans_zigzag(val);
						unsigned nbits = 0;
						unsigned tok = rans_token_of(u, nbits);
						uint32_t tidx = uint32_t(p * kRansCtxs + ctx);
						++counts[table_base[tidx] + tok];
						sym_table.push_back(tidx);
						sym_tok.push_back(uint8_t(tok));
						sym_state.push_back(uint8_t(state_hi | k));
						if (nbits) raw.put(u & ((uint32_t(1) << nbits) - 1u), nbits);
					}
				}
			}
		}
		prev_coded.swap(cur_coded);
		for (size_t p = 0; p < P; ++p) {
			std::memcpy(&strip_coded[p * size_t(kRansBlock + 1) * size_t(w)],
			            &strip_coded[(p * size_t(kRansBlock + 1) + bh) * size_t(w)], size_t(w) * sizeof(int32_t));
		}
	}

	std::vector<uint8_t> &head_bytes = rc.finish();
	std::vector<uint8_t> &raw_bytes = raw.finish();

	// Normalize frequency tables and build rANS encode symbols.
	std::vector<uint8_t>       out;
	out.push_back(0); // flags = 0
	std::vector<RansEncSymbol> enc_syms(total_bins);
	for (size_t p = 0; p < P; ++p) {
		unsigned ntok = plane_ntok[p];
		for (unsigned c = 0; c < kRansCtxs; ++c) {
			size_t        base = table_base[p * kRansCtxs + c];
			RansFreqTable ft;
			rans_normalize(&counts[base], ft, ntok);
			rans_write_table(ft, out, ntok);
			for (unsigned t = 0; t < ntok; ++t)
				if (ft.freq[t]) enc_syms[base + t].init(ft.start[t], ft.freq[t]);
		}
	}

	// Run 32-state rANS backwards over all recorded tokens.
	std::vector<uint8_t> rans_buf;
	const uint8_t       *rans_start = nullptr;
	size_t               rans_size = 0;
	if (!sym_tok.empty()) {
		rans_buf.resize(sym_tok.size() * 2 + kRansStates * 4);
		RansEncoder rans;
		rans.at = rans_buf.data() + rans_buf.size();
		for (size_t i = sym_tok.size(); i-- > 0;) {
			rans.put(enc_syms[table_base[sym_table[i]] + sym_tok[i]], sym_state[i]);
		}
		rans.flush();
		rans_start = rans.at;
		rans_size = size_t((rans_buf.data() + rans_buf.size()) - rans.at);
	}

	size_t hdr_at = out.size();
	out.resize(hdr_at + 12 + head_bytes.size() + rans_size + raw_bytes.size());
	auto put32_at = [&](size_t at, uint32_t v) {
		out[at + 0] = uint8_t(v);
		out[at + 1] = uint8_t(v >> 8);
		out[at + 2] = uint8_t(v >> 16);
		out[at + 3] = uint8_t(v >> 24);
	};
	put32_at(hdr_at + 0, uint32_t(head_bytes.size()));
	put32_at(hdr_at + 4, uint32_t(rans_size));
	put32_at(hdr_at + 8, uint32_t(raw_bytes.size()));
	size_t dst = hdr_at + 12;
	if (!head_bytes.empty()) {
		std::memcpy(out.data() + dst, head_bytes.data(), head_bytes.size());
		dst += head_bytes.size();
	}
	if (rans_size) {
		std::memcpy(out.data() + dst, rans_start, rans_size);
		dst += rans_size;
	}
	if (!raw_bytes.empty()) std::memcpy(out.data() + dst, raw_bytes.data(), raw_bytes.size());
	return out;
}

// Decodes Filter::Rans tile data into `out` (caller gives `out` zeroed). False means `in` is invalid.
inline bool rans_decode(const Layer &layer, const Grid &grid, const uint8_t *in, uint64_t length, uint8_t *out) {
	using namespace detail;
	const uint32_t         w = grid.width(), h = grid.height();
	std::vector<RansPlane> planes = rans_planes(layer);
	const size_t           P = planes.size();
	if (w == 0 || h == 0 || P == 0) return length == 0;
	if (length < 1 + 12 || in[0] != 0) return false;

	size_t                at = 1;
	std::vector<uint32_t> slots(P * kRansCtxs * kRansScale);
	for (size_t p = 0; p < P; ++p) {
		unsigned ntok = rans_max_tokens(planes[p].bits);
		for (unsigned c = 0; c < kRansCtxs; ++c) {
			RansFreqTable ft;
			size_t        used = rans_read_table(in + at, size_t(length - at), ft, ntok);
			if (used == 0) return false;
			rans_fill_slots(ft, &slots[(p * kRansCtxs + c) * kRansScale], ntok);
			at += used;
		}
	}
	if (length - at < 12) return false;
	auto get32_at = [&](size_t pos) {
		return uint32_t(in[pos]) | (uint32_t(in[pos + 1]) << 8) | (uint32_t(in[pos + 2]) << 16) | (uint32_t(in[pos + 3]) << 24);
	};
	uint64_t head_size = get32_at(at);
	uint64_t rans_size = get32_at(at + 4);
	uint64_t raw_size = get32_at(at + 8);
	at += 12;
	if (head_size > length - at) return false;
	const uint8_t *head_ptr = in + at;
	at += size_t(head_size);
	if (rans_size > length - at) return false;
	const uint8_t *rans_ptr = in + at;
	at += size_t(rans_size);
	if (raw_size != length - at) return false;
	const uint8_t *raw_ptr = in + at;

	if (rans_size != 0 && rans_size < kRansStates * 4) return false;

	RansRangeDecoder rc(head_ptr, size_t(head_size));
	RansDecoder      rans;
	rans.init(rans_ptr, size_t(rans_size));
	RansBitReader raw(raw_ptr, size_t(raw_size));

	const uint32_t        bx_count = (w + kRansBlock - 1) / kRansBlock;
	const uint32_t        by_count = (h + kRansBlock - 1) / kRansBlock;
	std::vector<int32_t>  strip_coded(P * size_t(kRansBlock + 1) * size_t(w), 0);
	std::vector<uint32_t> strip_keys(P * size_t(kRansBlock + 1) * size_t(w), 0);
	std::vector<int32_t>  block_res(P * size_t(kRansBlock * kRansBlock), 0);
	std::vector<uint8_t>  prev_coded(P * size_t(bx_count), 0);
	std::vector<uint8_t>  cur_coded(P * size_t(bx_count), 0);
	std::vector<uint8_t>  cur_cross(P * size_t(bx_count), 0);
	std::vector<RansProb> probs(P * 5);
	std::vector<uint32_t> raw_row(size_t(w), 0);
	std::vector<uint64_t> row64;

	bool any_coded = false;
	for (uint32_t by = 0; by < by_count; ++by) {
		const uint32_t y0 = by * kRansBlock;
		const uint32_t bh = std::min<uint32_t>(kRansBlock, h - y0);
		for (uint32_t bx = 0; bx < bx_count; ++bx) {
			const uint32_t x0 = bx * kRansBlock;
			const uint32_t bw = std::min<uint32_t>(kRansBlock, w - x0);
			for (size_t p = 0; p < P; ++p) {
				unsigned c_ctx = (bx > 0 ? cur_coded[p * bx_count + bx - 1] : 0u) +
				                 (by > 0 ? prev_coded[p * bx_count + bx] : 0u);
				uint32_t is_coded = rc.decode(probs[p * 5 + c_ctx]);
				cur_coded[p * bx_count + bx] = uint8_t(is_coded);
				uint32_t is_cross = 0;
				if (is_coded) {
					any_coded = true;
					if (rans_size == 0) return false;
					int ref = planes[p].ref;
					if (ref >= 0 && cur_coded[size_t(ref) * bx_count + bx]) {
						unsigned x_ctx = (bx > 0 && cur_cross[p * bx_count + bx - 1]) ? 1u : 0u;
						is_cross = rc.decode(probs[p * 5 + 3 + x_ctx]);
					}
				}
				cur_cross[p * bx_count + bx] = uint8_t(is_cross);
			}
			if (rc.overrun()) return false;

			for (uint32_t dy = 0; dy < bh; ++dy) {
				for (size_t p = 0; p < P; ++p) {
					int32_t *dst_c = &strip_coded[(p * size_t(kRansBlock + 1) + dy + 1) * size_t(w) + x0];
					int32_t *dst_r = &block_res[(p * kRansBlock + dy) * kRansBlock];
					if (!cur_coded[p * bx_count + bx]) {
						std::memset(dst_c, 0, size_t(bw) * sizeof(int32_t));
						std::memset(dst_r, 0, size_t(bw) * sizeof(int32_t));
						continue;
					}
					const int32_t *above = &strip_coded[(p * size_t(kRansBlock + 1) + dy) * size_t(w) + x0];
					int32_t        up[kRansBlock + 2];
					up[0] = bx > 0 ? above[-1] : 0;
					std::memcpy(up + 1, above, size_t(bw) * sizeof(int32_t));
					up[bw + 1] = up[bw];

					uint8_t ctxs[kRansBlock];
					for (uint32_t k = 0; k < bw; ++k) {
						uint64_t side = (uint64_t(rans_uabs(up[k])) + uint64_t(rans_uabs(up[k + 2])) + 1u) >> 1;
						ctxs[k] = uint8_t(rans_value_ctx(side, rans_uabs(up[k + 1])));
					}
					uint32_t       *xs = &rans.xs[(p & 1u) << 4];
					const uint32_t *pslots = &slots[p * kRansCtxs * kRansScale];
#if defined(__AVX2__)
					if (bw == kRansBlock && rans.pos + 32 <= rans.size && raw.pos + 544 <= 8 * raw.size) {
						rans_decode16_avx2(rans, raw, xs, pslots, ctxs, dst_c);
					} else
#endif
					{
						for (uint32_t k = 0; k < bw; ++k) {
							unsigned tok = rans.take(xs[k], pslots + size_t(ctxs[k]) * kRansScale);
							unsigned nbits = rans_token_bits(tok);
							uint32_t u = rans_token_value(tok, nbits ? raw.get(nbits) : 0u);
							dst_c[k] = rans_unzigzag(u);
						}
					}
					if (cur_cross[p * bx_count + bx]) {
						const int32_t *rq = &block_res[(size_t(planes[p].ref) * kRansBlock + dy) * kRansBlock];
						uint32_t       mask = planes[p].mask;
						unsigned       bits = planes[p].bits;
						for (uint32_t k = 0; k < bw; ++k)
							dst_r[k] = rans_wrap_signed((uint32_t(dst_c[k]) + uint32_t(rq[k])) & mask, bits);
					} else {
						std::memcpy(dst_r, dst_c, size_t(bw) * sizeof(int32_t));
					}
				}
			}
			if (rans.overrun() || raw.overrun()) return false;

			// Reconstruct ordered keys for this block via MED.
			for (size_t p = 0; p < P; ++p) {
				const uint32_t mask = planes[p].mask;
				for (uint32_t dy = 0; dy < bh; ++dy) {
					const uint32_t  y = y0 + dy;
					uint32_t       *cur = &strip_keys[(p * size_t(kRansBlock + 1) + dy + 1) * size_t(w)];
					const uint32_t *prev = &strip_keys[(p * size_t(kRansBlock + 1) + dy) * size_t(w)];
					const int32_t  *rr = &block_res[(p * kRansBlock + dy) * kRansBlock];
					if (y == 0) {
						uint32_t left = x0 > 0 ? cur[x0 - 1] : 0u;
						for (uint32_t k = 0; k < bw; ++k) {
							left = (left + uint32_t(rr[k])) & mask;
							cur[x0 + k] = left;
						}
					} else {
						uint32_t k = 0;
						if (x0 == 0) {
							cur[0] = (prev[0] + uint32_t(rr[0])) & mask;
							k = 1;
						}
						uint32_t left = cur[x0 + k - 1];
						for (; k < bw; ++k) {
							uint32_t x = x0 + k;
							uint32_t pred = rans_med(left, prev[x], prev[x - 1]);
							left = (pred + uint32_t(rr[k])) & mask;
							cur[x] = left;
						}
					}
				}
			}
		}

		// Store completed strip rows to packed tile output.
		for (size_t p = 0; p < P;) {
			const RansPlane &pl = planes[p];
			const Channel   &ch = layer.channels[pl.chan];
			const bool       mapped = has_order_map(ch.type);
			if (!pl.split_lo) {
				for (uint32_t dy = 0; dy < bh; ++dy) {
					const uint32_t *krow = &strip_keys[(p * size_t(kRansBlock + 1) + dy + 1) * size_t(w)];
					if (mapped) {
						order_raw_row(ch.type, ch.bits, krow, raw_row.data(), w);
						grid.store_row(out, pl.chan, y0 + dy, raw_row.data());
					} else {
						grid.store_row(out, pl.chan, y0 + dy, krow);
					}
				}
				++p;
			} else {
				if (row64.size() < w) row64.resize(w);
				for (uint32_t dy = 0; dy < bh; ++dy) {
					const uint32_t *klo = &strip_keys[(p * size_t(kRansBlock + 1) + dy + 1) * size_t(w)];
					const uint32_t *khi = &strip_keys[((p + 1) * size_t(kRansBlock + 1) + dy + 1) * size_t(w)];
					for (uint32_t x = 0; x < w; ++x) row64[x] = uint64_t(klo[x]) | (uint64_t(khi[x]) << 32);
					if (mapped) order_raw_row(ch.type, ch.bits, row64.data(), row64.data(), w);
					grid.store_row(out, pl.chan, y0 + dy, row64.data());
				}
				p += 2;
			}
		}
		prev_coded.swap(cur_coded);
		for (size_t p = 0; p < P; ++p) {
			std::memcpy(&strip_coded[p * size_t(kRansBlock + 1) * size_t(w)],
			            &strip_coded[(p * size_t(kRansBlock + 1) + bh) * size_t(w)], size_t(w) * sizeof(int32_t));
			std::memcpy(&strip_keys[p * size_t(kRansBlock + 1) * size_t(w)],
			            &strip_keys[(p * size_t(kRansBlock + 1) + bh) * size_t(w)], size_t(w) * sizeof(uint32_t));
		}
	}

	if (rc.overrun() || rans.overrun() || raw.overrun()) return false;
	if ((raw.pos + 7) / 8 != raw_size) return false;
	if (!any_coded) return rans_size == 0 && raw_size == 0;
	if (rans.pos != rans_size) return false;
	for (size_t k = 0; k < kRansStates; ++k)
		if (rans.xs[k] != kRansLow) return false;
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
	bool uses_rans = false;
	for (size_t i = 0; i < nl; ++i) {
		tiles_at[i] = tiles[i].empty() ? 0 : d.reserve(uint64_t(tiles[i].size()) * 8, 8);
		for (uint64_t entry : tiles[i])
			if (entry != 0 && (entry & 7) == uint64_t(Filter::Rans)) uses_rans = true;
	}
	if (d.bad()) return std::nullopt;
	d.grow();

	std::vector<uint8_t> &b = d.bytes;
	put_u16(b, 0, kVersionMajor);
	put_u16(b, 2, uses_rans ? kVersionMinorRans : kVersionMinor);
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
		if (!init_image()) return;
		// A writer that cannot seek declares the compression version before the first block.
		uint16_t minor = (opt_.codec != 0 && !seek) ? BINPAZER_VERSION_MINOR_COMPRESSION : BINPAZER_VERSION_MINOR;
		std::vector<binpazer::TypeDef> defs = {
			{kDirectoryTypeId, kDirectoryGuid, "ImageDirectory"},
			{kTileTypeId, kTileGuid, "ImageTile"},
		};
		w_.emplace(std::move(write), opt_.writer_guid, opt_.writer_name, defs, std::move(seek), minor);
		wp_ = &*w_;
		check_container();
	}

	// Embeds an image inside an existing non-appendable binpazer::Writer whose Block Type
	// Table registers ImageDirectory and ImageTile. finish() leaves write_index()/end() to the caller.
	Writer(binpazer::Writer &shared, Image image, WriterOptions options = {}, uint16_t dir_type_id = kDirectoryTypeId,
	       uint16_t tile_type_id = kTileTypeId)
		: image_(std::move(image)), opt_(std::move(options)), wp_(&shared), dir_type_id_(dir_type_id),
		  tile_type_id_(tile_type_id) {
		if (shared.appendable()) {
			fail(Status::Invalid, "an refimg file is not appendable");
			return;
		}
		if (!init_image()) return;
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
		Filter   policy = image_.layers[layer].filter;
		bool     real_codec = opt_.codec != 0 && opt_.codec != binpazer::codec::Stored;
		uint64_t at = wp_->offset();
		uint16_t flags = binpazer::flag::Critical | (opt_.crc ? binpazer::flag::HasCrc : 0);

		if (policy == Filter::Rans) {
			std::vector<uint8_t> encoded = rans_encode(image_.layers[layer], g, static_cast<const uint8_t *>(data));
			if (encoded.size() > 0xFFFFFFFFull) return fail(Status::Invalid, "the encoded tile is too large");
			if (opt_.codec == 0) {
				wp_->block(tile_type_id_, flags, encoded.data(), encoded.size());
			} else if (!real_codec) {
				wp_->compressed_block(tile_type_id_, flags, opt_.codec, encoded.data(), encoded.size(), encoded.size());
			} else {
				if (!opt_.codecs.compress) return fail(Status::Codec, "the writer has no codec hooks");
				auto enc = opt_.codecs.compress(opt_.codec, encoded.data(), encoded.size());
				if (!enc) return fail(Status::Codec, "codec " + std::to_string(opt_.codec) + " did not encode the tile");
				wp_->compressed_block(tile_type_id_, flags, opt_.codec, enc->data(), enc->size(), encoded.size());
			}
			if (check_container() != Status::Ok) return status_;
			*entry = at | uint64_t(Filter::Rans);
			return Status::Ok;
		}

		bool                 with_plain = policy != Filter::Predict;
		bool                 with_predict = policy == Filter::Predict || (policy == Filter::Auto && opt_.codec != 0);
		std::vector<uint8_t> filtered;
		if (with_predict) filtered = predict_encode(image_.layers[layer], g, static_cast<const uint8_t *>(data));
		std::optional<std::vector<uint8_t>> enc_plain, enc_predict;
		if (real_codec) {
			if (!opt_.codecs.compress) return fail(Status::Codec, "the writer has no codec hooks");
			if (with_plain) enc_plain = opt_.codecs.compress(opt_.codec, data, len);
			if (with_predict) enc_predict = opt_.codecs.compress(opt_.codec, filtered.data(), filtered.size());
			if ((with_plain && !enc_plain) || (with_predict && !enc_predict))
				return fail(Status::Codec, "codec " + std::to_string(opt_.codec) + " did not encode the tile");
		}
		uint64_t    plain_cost = real_codec && with_plain ? enc_plain->size() : len;
		uint64_t    predict_cost = real_codec && with_predict ? enc_predict->size() : filtered.size();
		bool        predict = with_predict && (!with_plain || predict_cost < plain_cost);
		const void *body = predict ? filtered.data() : data;
		uint64_t    body_len = predict ? filtered.size() : len;
		if (opt_.codec == 0) {
			wp_->block(tile_type_id_, flags, body, body_len);
		} else if (!real_codec) {
			wp_->compressed_block(tile_type_id_, flags, opt_.codec, body, body_len, body_len);
		} else {
			const std::vector<uint8_t> &enc = predict ? *enc_predict : *enc_plain;
			wp_->compressed_block(tile_type_id_, flags, opt_.codec, enc.data(), enc.size(), body_len);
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
		if (used == Filter::Rans) {
			if (!detail::rans_compatible(to, a.width, a.height, src, b.width, b.height))
				return misuse("the two tiles are not compatible for rans sharing");
		} else if (Grid(to, a.width, a.height).size() != Grid(src, b.width, b.height).size() ||
		           stored_size(to, Grid(to, a.width, a.height), used) !=
		               stored_size(src, Grid(src, b.width, b.height), used)) {
			return misuse("the two tiles have different data sizes");
		}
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
		uint32_t       tw = tile_width(l), th = tile_height(l);
		Grid           full_grid(l, std::min(tw, l.width), std::min(th, l.height));
		std::vector<uint8_t> full_fill;
		if (sparse) full_fill = fill_data(l, full_grid);
		std::vector<uint8_t> tile;
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				if (tile_offset(layer, tx, ty) != 0) continue;
				Rect r = tile_rect(l, tx, ty);
				bool full = r.width == full_grid.width() && r.height == full_grid.height();
				Grid edge_grid;
				const Grid &g = full ? full_grid : (edge_grid = Grid(l, r.width, r.height));
				tile.resize(size_t(g.size()));
				copy_region(g, tile.data(), 0, 0, whole, src, r.x, r.y, r.width, r.height);
				if (sparse && tile == (full ? full_fill : fill_data(l, g))) continue;
				if (write_tile(layer, tx, ty, tile.data(), tile.size()) != Status::Ok) return status_;
			}
		}
		return Status::Ok;
	}

	// Writes the Image Directory (and, when owning the container, the Block Index and footer).
	Status finish() {
		if (Status g = guard(); g != Status::Ok) return g;
		auto dir = build_directory(image_, tiles_);
		if (!dir || dir->size() > 0xFFFFFFFFull) return fail(Status::Invalid, "the directory is too large");
		uint16_t flags = binpazer::flag::Critical | (opt_.crc ? binpazer::flag::HasCrc : 0);
		wp_->block(dir_type_id_, flags, dir->data(), dir->size());
		if (w_) {
			wp_->write_index();
			wp_->end();
		}
		finished_ = true;
		return check_container();
	}

private:
	bool init_image() {
		for (Layer &l : image_.layers) {
			l.tile_width = refimg::tile_width(l);
			l.tile_height = refimg::tile_height(l);
		}
		std::string err = check_image(image_);
		if (!err.empty()) {
			fail(Status::Invalid, err);
			return false;
		}
		tiles_.resize(image_.layers.size());
		for (size_t i = 0; i < image_.layers.size(); ++i) {
			uint64_t count = tile_total(image_.layers[i]);
			if (count > 0x1FFFFFFFull) {
				fail(Status::Invalid, "layer " + std::to_string(i) + ": the tile table is too large");
				return false;
			}
			tiles_[i].assign(size_t(count), 0);
		}
		return true;
	}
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
		if (wp_ && !wp_->ok()) fail(Status::Io, "binpazer writer error " + std::to_string(int(wp_->status())));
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
	binpazer::Writer                  *wp_ = nullptr;
	uint16_t                           dir_type_id_ = kDirectoryTypeId;
	uint16_t                           tile_type_id_ = kTileTypeId;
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
		Filter       used = tile_filter(layer, tx, ty);
		if (used == Filter::Rans) {
			uint64_t work = rans_work_bytes(l, r.width, r.height);
			if (g.size() > opt_.max_alloc || work > opt_.max_alloc)
				return note(Status::Limit, "the tile is larger than max_alloc");
			uint64_t at = tile_offset(layer, tx, ty);
			if (at == 0) {
				out = fill_data(l, g);
				return Status::Ok;
			}
			Status s = read_block(at, 0, false, scratch_filtered_);
			if (s != Status::Ok) return s;
			out.assign(size_t(g.size()), 0);
			if (!rans_decode(l, g, scratch_filtered_.data(), scratch_filtered_.size(), out.data()))
				return note(Status::Format, "a tile has invalid rans data");
			return Status::Ok;
		}
		// The predict filter holds three rows of words while it runs.
		uint64_t rows = used == Filter::Predict ? uint64_t(r.width) * 24 : 0;
		if (g.size() > opt_.max_alloc || stored_size(l, g, used) > opt_.max_alloc || rows > opt_.max_alloc)
			return note(Status::Limit, "the tile is larger than max_alloc");
		uint64_t at = tile_offset(layer, tx, ty);
		if (at == 0) {
			out = fill_data(l, g);
			return Status::Ok;
		}
		if (used != Filter::Predict) return read_block(at, g.size(), true, out);
		Status s = read_block(at, stored_size(l, g, used), true, scratch_filtered_);
		if (s != Status::Ok) return s;
		out.assign(size_t(g.size()), 0);
		if (!predict_decode(l, g, scratch_filtered_.data(), scratch_filtered_.size(), out.data()))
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
		uint32_t             tw = tile_width(l), th = tile_height(l);
		Grid                 full_grid(l, std::min(tw, l.width), std::min(th, l.height));
		std::vector<uint8_t> tile;
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				Status s = read_tile(layer, tx, ty, tile);
				if (s != Status::Ok) return s;
				Rect        r = tile_rect(l, tx, ty);
				bool        full = r.width == full_grid.width() && r.height == full_grid.height();
				Grid        edge_grid;
				const Grid &g = full ? full_grid : (edge_grid = Grid(l, r.width, r.height));
				copy_region(whole, out.data(), r.x, r.y, g, tile.data(), 0, 0, r.width, r.height);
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

	Status read_block(uint64_t at, uint64_t size, bool fixed_size, std::vector<uint8_t> &out) {
		binpazer_block b{};
		if (binpazer_reader_at(&r_, entries_.data(), entries_.size(), at, &b) != BINPAZER_OK)
			return container_error("tile block");
		if (!b.known || std::memcmp(b.guid.bytes, kTileGuid.bytes, 16) != 0)
			return note(Status::Format, "a tile table entry does not name an Image Tile block");
		if (b.flags & BINPAZER_FLAG_LARGE_MODE) return note(Status::Format, "a tile block is in large mode");
		if (!in_input(b)) return note(Status::Format, "a tile block runs past the end of the input");
		if (!(b.flags & BINPAZER_FLAG_COMPRESSED)) {
			if (fixed_size) {
				if (b.payload_len != size) return note(Status::Format, "a tile block has the wrong length");
			} else if (b.payload_len > opt_.max_alloc) {
				return note(Status::Limit, "a tile block is larger than max_alloc");
			}
			out.resize(size_t(b.payload_len));
			if (binpazer_reader_read_payload(&r_, &b, out.data(), out.size()) != BINPAZER_OK)
				return container_error("tile block");
			return Status::Ok;
		}
		if (b.payload_len > opt_.max_alloc) return note(Status::Limit, "a tile block is larger than max_alloc");
		scratch_stored_.resize(size_t(b.payload_len));
		if (binpazer_reader_read_payload(&r_, &b, scratch_stored_.data(), scratch_stored_.size()) != BINPAZER_OK)
			return container_error("tile block");
		binpazer::Compression c{};
		if (binpazer_compression_parse(scratch_stored_.data(), scratch_stored_.size(), &c) != BINPAZER_OK)
			return note(Status::Format, "a tile block has a bad Compression Envelope");
		if (fixed_size) {
			if (c.uncompressed_length != size) return note(Status::Format, "a tile decodes to the wrong length");
		} else {
			if (c.uncompressed_length > 0xFFFFFFFFull) return note(Status::Format, "a tile decodes to too many bytes");
			if (c.uncompressed_length > opt_.max_alloc) return note(Status::Limit, "a tile is larger than max_alloc");
			size = c.uncompressed_length;
		}
		// A tile of pad channels alone filters to no bytes, and a codec has nothing to decode.
		if (size == 0) {
			out.clear();
			return Status::Ok;
		}
		const uint8_t *body = scratch_stored_.data() + c.header_size;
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
	std::vector<uint8_t>               scratch_filtered_;
	std::vector<uint8_t>               scratch_stored_;
	uint64_t                           directory_offset_ = 0;
	size_t                             mem_pos_ = 0;
	Status                             status_ = Status::Ok;
	std::string                        error_;
};

} // namespace refimg

#endif // REFIMG_HPP
