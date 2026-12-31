// refimg -- GLSL access to an refimg file. See SPEC.md, "GPU access".
//
// The file is an array of 32-bit words. Define REFIMG_WORD(i) as an expression
// that reads word i of the file, then include this text. It has no #version
// line and no buffer declaration, so the same text compiles as GLSL ES, as
// desktop GLSL and as Vulkan GLSL.
//
// A shader trusts the file. Check a file from an unknown source with a CPU
// library first. A shader reads only tiles that have no Compression Envelope.
//
// Define REFIMG_ENCODE to get refimg_encode_word, and REFIMG_FP64 to get the double
// conversions on a target that has the double type.
#ifndef REFIMG_GLSL
#define REFIMG_GLSL

#ifndef REFIMG_WORD
#error define REFIMG_WORD(i) before this file
#endif

const uint REFIMG_OK = 0u;
const uint REFIMG_ERR_VERSION = 1u;   // the directory version is not supported
const uint REFIMG_ERR_FORMAT = 2u;    // a field breaks a rule of SPEC.md
const uint REFIMG_ERR_RANGE = 3u;     // no such layer, channel, tile or pixel
const uint REFIMG_ERR_TOO_LARGE = 4u; // an offset or a size does not fit this word arithmetic
const uint REFIMG_ERR_ENCODED = 5u;   // the tile is filtered, compressed or in large mode

const uint REFIMG_PAD = 0u;
const uint REFIMG_UINT = 1u;
const uint REFIMG_SINT = 2u;
const uint REFIMG_UNORM = 3u;
const uint REFIMG_SNORM = 4u;
const uint REFIMG_FLOAT = 5u;
const uint REFIMG_UFLOAT = 6u;

const uint REFIMG_SATURATED = 0xFFFFFFFFu;
// A tile for a shader holds less data than this, so each bit position fits a word.
const uint REFIMG_MAX_TILE_BYTES = 0x20000000u;

struct RefimgImage {
	uint status;
	uint base; // word index of the Image Directory payload
	uvec2 size;
	uint layer_count;
	uint layers; // directory offset of the Layer records
	uint layer_stride;
	uint channel_stride;
};

struct RefimgLayer {
	uint status;
	uint base;
	ivec2 origin; // position on the canvas
	uvec2 size;
	uvec2 tile_size;
	uvec2 tile_count;
	bool planar;
	uint channel_count;
	uint channels; // directory offset of the Channel records
	uint channel_stride;
	uint tiles; // directory offset of the tile table
	uint bits_per_pixel;
};

struct RefimgChannel {
	uint status;
	uint index;
	uint type;
	uint bits;
	uint flags;
	uvec2 fill;  // raw sample in an absent tile, as (low word, high word)
	uint shift;  // bit offset of the channel in an interleaved pixel
};

struct RefimgTile {
	uint status;
	bool present;
	uint data;    // word index of the tile data
	uvec2 origin; // first pixel of the tile in the layer
	uvec2 size;   // clipped to the layer
	uint bytes;   // data size, saturated
};

// The place of one channel in the data of one tile.
struct RefimgRun {
	uint data;
	uint start; // byte offset of the first row
	uint row_bytes;
	uint unit_bits;
	uint shift;
	uint bits;
};

// ---- Word arithmetic ----

uint refimg_mul_sat(uint a, uint b) {
	uint hi;
	uint lo;
	umulExtended(a, b, hi, lo);
	return hi != 0u ? REFIMG_SATURATED : lo;
}

uint refimg_add_sat(uint a, uint b) {
	uint s = a + b;
	return s < a ? REFIMG_SATURATED : s;
}

uint refimg_bytes(uint bits) {
	return (bits >> 3u) + ((bits & 7u) != 0u ? 1u : 0u);
}

uvec2 refimg_mask(uint n) {
	if (n >= 64u) return uvec2(0xFFFFFFFFu);
	if (n > 32u) return uvec2(0xFFFFFFFFu, (1u << (n - 32u)) - 1u);
	if (n == 32u) return uvec2(0xFFFFFFFFu, 0u);
	return uvec2((1u << n) - 1u, 0u);
}

uvec2 refimg_neg(uvec2 v) {
	uvec2 r = ~v;
	r.x += 1u;
	if (r.x == 0u) r.y += 1u;
	return r;
}

uvec2 refimg_shr1(uvec2 v) {
	return uvec2((v.x >> 1u) | (v.y << 31u), v.y >> 1u);
}

uvec2 refimg_min64(uvec2 a, uvec2 b) {
	bool less = a.y < b.y || (a.y == b.y && a.x < b.x);
	return less ? a : b;
}

// Reads n bits. `bit` counts from the first bit of the word at `word`.
uvec2 refimg_read_bits(uint word, uint bit, uint n) {
	word += bit >> 5u;
	bit &= 31u;
	uint lo = REFIMG_WORD(word) >> bit;
	uint hi = 0u;
	uint have = 32u - bit;
	if (have < n) {
		uint next = REFIMG_WORD(word + 1u);
		if (bit != 0u) {
			lo |= next << have;
			hi = next >> bit;
		} else {
			hi = next;
		}
		have += 32u;
		if (have < n) hi |= REFIMG_WORD(word + 2u) << (32u - bit);
	}
	return uvec2(lo, hi) & refimg_mask(n);
}

// Takes n bits of a raw sample from bit `at`, n at most one word.
uint refimg_extract(uvec2 v, uint at, uint n) {
	uint r;
	if (at >= 32u) {
		r = v.y >> (at - 32u);
	} else {
		r = v.x >> at;
		if (at != 0u && at + n > 32u) r |= v.y << (32u - at);
	}
	if (n < 32u) r &= (1u << n) - 1u;
	return r;
}

// ---- Image Directory ----

uint refimg_channel_bits(RefimgLayer L, uint index) {
	uint rec = L.base + ((L.channels + index * L.channel_stride) >> 2u);
	return REFIMG_WORD(rec + 1u) >> 16u;
}

uint refimg_channel_type(RefimgLayer L, uint index) {
	uint rec = L.base + ((L.channels + index * L.channel_stride) >> 2u);
	return REFIMG_WORD(rec + 1u) & 0xFFFFu;
}

// Reads the directory header. `directory_word` is the file offset of the directory payload divided by a set amount.
RefimgImage refimg_open(uint directory_word) {
	uint sizes = REFIMG_WORD(directory_word + 8u);
	RefimgImage img;
	img.status = REFIMG_OK;
	img.base = directory_word;
	img.size = uvec2(REFIMG_WORD(directory_word + 2u), REFIMG_WORD(directory_word + 3u));
	img.layer_count = REFIMG_WORD(directory_word + 4u);
	img.layers = REFIMG_WORD(directory_word + 5u);
	img.layer_stride = sizes & 0xFFFFu;
	img.channel_stride = sizes >> 16u;
	if ((REFIMG_WORD(directory_word) & 0xFFFFu) != 1u) {
		img.status = REFIMG_ERR_VERSION;
	} else if (img.layer_stride < 56u || img.channel_stride < 24u ||
	           ((img.layer_stride | img.channel_stride) & 7u) != 0u || (img.layers & 3u) != 0u) {
		img.status = REFIMG_ERR_FORMAT;
	}
	return img;
}

RefimgLayer refimg_layer(RefimgImage img, uint index) {
	RefimgLayer L;
	L.status = img.status;
	L.base = img.base;
	L.origin = ivec2(0);
	L.size = uvec2(0u);
	L.tile_size = uvec2(1u);
	L.tile_count = uvec2(0u);
	L.planar = false;
	L.channel_count = 0u;
	L.channels = 0u;
	L.channel_stride = img.channel_stride;
	L.tiles = 0u;
	L.bits_per_pixel = 0u;
	if (L.status != REFIMG_OK) return L;
	if (index >= img.layer_count) {
		L.status = REFIMG_ERR_RANGE;
		return L;
	}
	uint rec = img.base + ((img.layers + index * img.layer_stride) >> 2u);
	L.planar = (REFIMG_WORD(rec + 1u) & 1u) != 0u;
	L.origin = ivec2(int(REFIMG_WORD(rec + 2u)), int(REFIMG_WORD(rec + 3u)));
	L.size = uvec2(REFIMG_WORD(rec + 4u), REFIMG_WORD(rec + 5u));
	L.tile_size = uvec2(REFIMG_WORD(rec + 6u), REFIMG_WORD(rec + 7u));
	L.channel_count = REFIMG_WORD(rec + 8u);
	L.channels = REFIMG_WORD(rec + 9u);
	L.tiles = REFIMG_WORD(rec + 10u);
	if (L.tile_size.x == 0u || L.tile_size.y == 0u || L.channel_count == 0u || L.channel_count > 65535u ||
	    (L.channels & 3u) != 0u || (L.tiles & 7u) != 0u) {
		L.status = REFIMG_ERR_FORMAT;
		L.tile_size = uvec2(1u);
		L.channel_count = 0u;
		return L;
	}
	L.tile_count = L.size / L.tile_size + uvec2(notEqual(L.size % L.tile_size, uvec2(0u)));
	for (uint c = 0u; c < L.channel_count; ++c) L.bits_per_pixel += refimg_channel_bits(L, c);
	return L;
}

RefimgChannel refimg_channel(RefimgLayer L, uint index) {
	RefimgChannel C;
	C.status = L.status;
	C.index = index;
	C.type = REFIMG_PAD;
	C.bits = 1u;
	C.flags = 0u;
	C.fill = uvec2(0u);
	C.shift = 0u;
	if (C.status != REFIMG_OK) return C;
	if (index >= L.channel_count) {
		C.status = REFIMG_ERR_RANGE;
		return C;
	}
	uint rec = L.base + ((L.channels + index * L.channel_stride) >> 2u);
	uint kind = REFIMG_WORD(rec + 1u);
	C.type = kind & 0xFFFFu;
	C.bits = kind >> 16u;
	C.flags = REFIMG_WORD(rec + 2u);
	C.fill = uvec2(REFIMG_WORD(rec + 4u), REFIMG_WORD(rec + 5u));
	if (C.type > REFIMG_UFLOAT || C.bits == 0u || C.bits > 64u) {
		C.status = REFIMG_ERR_FORMAT;
		C.type = REFIMG_PAD;
		C.bits = 1u;
		return C;
	}
	for (uint c = 0u; c < index; ++c) C.shift += refimg_channel_bits(L, c);
	return C;
}

// The data size of a region of the layer in bytes, saturated.
uint refimg_data_size(RefimgLayer L, uvec2 size) {
	if (!L.planar) return refimg_mul_sat(size.y, refimg_bytes(refimg_mul_sat(size.x, L.bits_per_pixel)));
	uint total = 0u;
	for (uint c = 0u; c < L.channel_count; ++c) {
		uint row = refimg_bytes(refimg_mul_sat(size.x, refimg_channel_bits(L, c)));
		total = refimg_add_sat(total, refimg_mul_sat(size.y, row));
	}
	return total;
}

RefimgTile refimg_tile_with(RefimgLayer L, uvec2 t, uint filter_id) {
	RefimgTile T;
	T.status = L.status;
	T.present = false;
	T.data = 0u;
	T.origin = uvec2(0u);
	T.size = uvec2(0u);
	T.bytes = 0u;
	if (T.status != REFIMG_OK) return T;
	if (any(greaterThanEqual(t, L.tile_count))) {
		T.status = REFIMG_ERR_RANGE;
		return T;
	}
	T.origin = t * L.tile_size;
	T.size = min(L.tile_size, L.size - T.origin);
	T.bytes = refimg_data_size(L, T.size);
	uint entry = L.base + ((L.tiles + 8u * (t.y * L.tile_count.x + t.x)) >> 2u);
	uint at = REFIMG_WORD(entry);
	if (REFIMG_WORD(entry + 1u) != 0u) {
		T.status = REFIMG_ERR_TOO_LARGE;
		return T;
	}
	if (at == 0u) return T;
	uint used = at & 7u;
	at &= ~7u;
	if (used > 2u || at == 0u) {
		T.status = REFIMG_ERR_FORMAT;
		return T;
	}
	uint block = at >> 2u;
	uint flags = REFIMG_WORD(block) >> 16u;
	if ((flags & 0x14u) != 0u || used != filter_id) {
		T.status = REFIMG_ERR_ENCODED;
		return T;
	}
	// A rANS tile has no fixed length, so `bytes` becomes the length of its block.
	uint length = REFIMG_WORD(block + 1u);
	if (filter_id != 0u) T.bytes = length;
	if (T.bytes >= REFIMG_MAX_TILE_BYTES) {
		T.status = REFIMG_ERR_TOO_LARGE;
		return T;
	}
	if (length != T.bytes) {
		T.status = REFIMG_ERR_FORMAT;
		return T;
	}
	T.present = true;
	T.data = block + 2u;
	return T;
}

// Finds a tile to sample in place: a tile with no filter and no envelope.
RefimgTile refimg_tile(RefimgLayer L, uvec2 t) {
	return refimg_tile_with(L, t, 0u);
}

RefimgRun refimg_run(RefimgLayer L, RefimgChannel C, RefimgTile T) {
	RefimgRun R;
	R.data = T.data;
	R.start = 0u;
	R.bits = C.bits;
	if (L.planar) {
		for (uint c = 0u; c < C.index; ++c) R.start += T.size.y * refimg_bytes(T.size.x * refimg_channel_bits(L, c));
		R.unit_bits = C.bits;
		R.shift = 0u;
	} else {
		R.unit_bits = L.bits_per_pixel;
		R.shift = C.shift;
	}
	R.row_bytes = refimg_bytes(T.size.x * R.unit_bits);
	return R;
}

// The raw sample of pixel p of the tile.
uvec2 refimg_run_read(RefimgRun R, uvec2 p) {
	uint bit = 8u * (R.start + p.y * R.row_bytes) + p.x * R.unit_bits + R.shift;
	return refimg_read_bits(R.data, bit, R.bits);
}

// Reads the raw sample of layer pixel p into `raw`. An absent tile gives the fill, and so does each error.
uint refimg_sample(RefimgLayer L, RefimgChannel C, ivec2 p, out uvec2 raw) {
	raw = C.fill;
	if (C.status != REFIMG_OK) return C.status;
	if (p.x < 0 || p.y < 0 || uint(p.x) >= L.size.x || uint(p.y) >= L.size.y) return REFIMG_ERR_RANGE;
	uvec2 q = uvec2(p);
	RefimgTile T = refimg_tile(L, q / L.tile_size);
	if (T.status != REFIMG_OK || !T.present) return T.status;
	raw = refimg_run_read(refimg_run(L, C, T), q - T.origin);
	return REFIMG_OK;
}

// ---- Sample values ----

float refimg_u64_to_float(uvec2 v) {
	return float(v.y) * 4294967296.0 + float(v.x);
}

// Rounds half away from zero.
float refimg_round(float v) {
	float a = abs(v);
	float f = floor(a);
	if (a - f >= 0.5) f += 1.0;
	return v < 0.0 ? -f : f;
}

// A whole number that is not negative, clamped to the width of a raw sample.
uvec2 refimg_float_to_u64(float v) {
	if (!(v > 0.0)) return uvec2(0u);
	if (v >= 18446744073709551616.0) return uvec2(0xFFFFFFFFu);
	float hi = floor(v / 4294967296.0);
	return uvec2(uint(v - hi * 4294967296.0), uint(hi));
}

bool refimg_negative(uvec2 raw, uint n) {
	if (n > 32u) return ((raw.y >> (n - 33u)) & 1u) != 0u;
	return ((raw.x >> (n - 1u)) & 1u) != 0u;
}

float refimg_signed_to_float(uvec2 raw, uint n) {
	if (!refimg_negative(raw, n)) return refimg_u64_to_float(raw);
	return -refimg_u64_to_float(refimg_neg(raw | ~refimg_mask(n)));
}

// A float with a 5-bit exponent and k mantissa bits.
float refimg_small_float_decode(uint raw, uint k, bool has_sign) {
	uint m = raw & ((1u << k) - 1u);
	uint e = (raw >> k) & 31u;
	bool neg = has_sign && ((raw >> (k + 5u)) & 1u) != 0u;
	float v;
	if (e == 0u) {
		v = ldexp(float(m), -14 - int(k));
	} else if (e == 31u) {
		v = uintBitsToFloat(m != 0u ? 0x7FC00000u : 0x7F800000u);
	} else {
		v = ldexp(float(m | (1u << k)), int(e) - 15 - int(k));
	}
	return neg ? -v : v;
}

// Rounds to nearest, ties to even. A value past the largest finite one gives infinity.
uint refimg_small_float_encode(float v, uint k, bool has_sign) {
	uint bits = floatBitsToUint(v);
	uint sign = bits >> 31u;
	uint exponent = (bits >> 23u) & 0xFFu;
	uint mant = bits & 0x7FFFFFu;
	uint top = has_sign ? sign << (k + 5u) : 0u;
	uint inf = 31u << k;
	if (exponent == 0xFFu && mant != 0u) return top | inf | (1u << (k - 1u));
	if (!has_sign && sign != 0u) return 0u;
	if (exponent == 0xFFu) return top | inf;
	if (exponent == 0u) return top;
	int e = int(exponent) - 127;
	if (e > 15) return top | inf;
	uint full;
	uint base;
	uint shift;
	if (e >= -14) {
		full = mant;
		base = uint(e + 15) << k;
		shift = 23u - k;
	} else if (e >= -15 - int(k)) {
		full = mant | 0x800000u;
		base = 0u;
		shift = 23u - k + uint(-14 - e);
	} else {
		return top;
	}
	uint r = base + (full >> shift);
	uint rem = full & ((1u << shift) - 1u);
	uint half_way = 1u << (shift - 1u);
	if (rem > half_way || (rem == half_way && (r & 1u) != 0u)) r += 1u;
	return top | r;
}

// The value of a binary64 sample, rounded to a float.
float refimg_double_bits_to_float(uvec2 raw) {
	uint m = raw.y & 0xFFFFFu;
	int e = int((raw.y >> 20u) & 0x7FFu);
	float v;
	if (e == 2047) {
		v = uintBitsToFloat((m | raw.x) != 0u ? 0x7FC00000u : 0x7F800000u);
	} else if (e == 0 || e - 1023 < -149) {
		v = 0.0;
	} else if (e - 1023 > 127) {
		v = uintBitsToFloat(0x7F800000u);
	} else {
		float frac = (float(m) * 4294967296.0 + float(raw.x)) / 4503599627370496.0;
		v = ldexp(1.0 + frac, e - 1023);
	}
	return (raw.y >> 31u) != 0u ? -v : v;
}

// The bits of the binary64 number that equals v.
uvec2 refimg_float_to_double_bits(float v) {
	uint bits = floatBitsToUint(v);
	uint sign = bits & 0x80000000u;
	uint exponent = (bits >> 23u) & 0xFFu;
	uint mant = bits & 0x7FFFFFu;
	if (exponent == 0xFFu) return uvec2(mant << 29u, sign | 0x7FF00000u | (mant >> 3u));
	if (exponent == 0u) {
		if (mant == 0u) return uvec2(0u, sign);
		int top = findMSB(mant);
		mant = (mant << uint(23 - top)) & 0x7FFFFFu;
		return uvec2(mant << 29u, sign | (uint(top - 149 + 1023) << 20u) | (mant >> 3u));
	}
	return uvec2(mant << 29u, sign | ((exponent + 896u) << 20u) | (mant >> 3u));
}

// The value of a raw sample as a float. A float holds less than a wide sample: use the raw bits when each bit counts.
float refimg_to_float(RefimgChannel C, uvec2 raw) {
	uint n = C.bits;
	if (C.type == REFIMG_UINT) return refimg_u64_to_float(raw);
	if (C.type == REFIMG_SINT) return refimg_signed_to_float(raw, n);
	if (C.type == REFIMG_UNORM) return min(refimg_u64_to_float(raw) / refimg_u64_to_float(refimg_mask(n)), 1.0);
	if (C.type == REFIMG_SNORM) {
		return clamp(refimg_signed_to_float(raw, n) / refimg_u64_to_float(refimg_mask(n - 1u)), -1.0, 1.0);
	}
	if (C.type == REFIMG_FLOAT) {
		if (n == 16u) return refimg_small_float_decode(raw.x, 10u, true);
		if (n == 32u) return uintBitsToFloat(raw.x);
		return refimg_double_bits_to_float(raw);
	}
	if (C.type == REFIMG_UFLOAT) return refimg_small_float_decode(raw.x, n - 5u, false);
	return 0.0;
}

// The low word of an integer sample, with the sign of a `sint` extended.
int refimg_to_int(RefimgChannel C, uvec2 raw) {
	if (C.type == REFIMG_SINT && C.bits < 32u && refimg_negative(raw, C.bits)) return int(raw.x | ~refimg_mask(C.bits).x);
	return int(raw.x);
}

// The raw sample nearest to v. An integer type rounds half away from zero and clamps to its range.
uvec2 refimg_from_float(RefimgChannel C, float v) {
	uint n = C.bits;
	uvec2 mask = refimg_mask(n);
	bool is_nan = !(v == v);
	if (C.type == REFIMG_UINT) {
		if (!(v > 0.0)) return uvec2(0u);
		return refimg_min64(refimg_float_to_u64(refimg_round(v)), mask);
	}
	if (C.type == REFIMG_SINT) {
		if (is_nan) return uvec2(0u);
		float r = refimg_round(v);
		uvec2 top = refimg_shr1(mask);
		uvec2 mag = refimg_float_to_u64(abs(r));
		if (r >= 0.0) return refimg_min64(mag, top);
		return refimg_neg(refimg_min64(mag, refimg_neg(~top))) & mask;
	}
	if (C.type == REFIMG_UNORM) {
		if (!(v > 0.0)) return uvec2(0u);
		if (v >= 1.0) return mask;
		return refimg_min64(refimg_float_to_u64(refimg_round(v * refimg_u64_to_float(mask))), mask);
	}
	if (C.type == REFIMG_SNORM) {
		if (is_nan) return uvec2(0u);
		uvec2 top = refimg_shr1(mask);
		float r = refimg_round(clamp(v, -1.0, 1.0) * refimg_u64_to_float(top));
		uvec2 mag = refimg_min64(refimg_float_to_u64(abs(r)), top);
		return r >= 0.0 ? mag : refimg_neg(mag) & mask;
	}
	if (C.type == REFIMG_FLOAT) {
		if (n == 16u) return uvec2(refimg_small_float_encode(v, 10u, true), 0u);
		if (n == 32u) return uvec2(floatBitsToUint(v), 0u);
		return refimg_float_to_double_bits(v);
	}
	if (C.type == REFIMG_UFLOAT) return uvec2(refimg_small_float_encode(v, n - 5u, false), 0u);
	return uvec2(0u);
}

#ifdef REFIMG_FP64

double refimg_u64_to_double(uvec2 v) {
	return double(v.y) * 4294967296.0LF + double(v.x);
}

double refimg_signed_to_double(uvec2 raw, uint n) {
	if (!refimg_negative(raw, n)) return refimg_u64_to_double(raw);
	return -refimg_u64_to_double(refimg_neg(raw | ~refimg_mask(n)));
}

uvec2 refimg_double_to_u64(double v) {
	if (!(v > 0.0LF)) return uvec2(0u);
	if (v >= 18446744073709551616.0LF) return uvec2(0xFFFFFFFFu);
	double hi = floor(v / 4294967296.0LF);
	return uvec2(uint(v - hi * 4294967296.0LF), uint(hi));
}

double refimg_round_double(double v) {
	double a = abs(v);
	double f = floor(a);
	if (a - f >= 0.5LF) f += 1.0LF;
	return v < 0.0LF ? -f : f;
}

// The value of a raw sample as a double.
double refimg_to_double(RefimgChannel C, uvec2 raw) {
	uint n = C.bits;
	if (C.type == REFIMG_UINT) return refimg_u64_to_double(raw);
	if (C.type == REFIMG_SINT) return refimg_signed_to_double(raw, n);
	if (C.type == REFIMG_UNORM) return min(refimg_u64_to_double(raw) / refimg_u64_to_double(refimg_mask(n)), 1.0LF);
	if (C.type == REFIMG_SNORM) {
		return clamp(refimg_signed_to_double(raw, n) / refimg_u64_to_double(refimg_mask(n - 1u)), -1.0LF, 1.0LF);
	}
	if (C.type == REFIMG_FLOAT && n == 64u) return packDouble2x32(raw);
	return double(refimg_to_float(C, raw));
}

// The raw sample nearest to v.
uvec2 refimg_from_double(RefimgChannel C, double v) {
	uint n = C.bits;
	uvec2 mask = refimg_mask(n);
	bool is_nan = !(v == v);
	if (C.type == REFIMG_UINT) {
		if (!(v > 0.0LF)) return uvec2(0u);
		return refimg_min64(refimg_double_to_u64(refimg_round_double(v)), mask);
	}
	if (C.type == REFIMG_SINT) {
		if (is_nan) return uvec2(0u);
		double r = refimg_round_double(v);
		uvec2 top = refimg_shr1(mask);
		uvec2 mag = refimg_double_to_u64(abs(r));
		if (r >= 0.0LF) return refimg_min64(mag, top);
		return refimg_neg(refimg_min64(mag, refimg_neg(~top))) & mask;
	}
	if (C.type == REFIMG_UNORM) {
		if (!(v > 0.0LF)) return uvec2(0u);
		if (v >= 1.0LF) return mask;
		return refimg_min64(refimg_double_to_u64(refimg_round_double(v * refimg_u64_to_double(mask))), mask);
	}
	if (C.type == REFIMG_SNORM) {
		if (is_nan) return uvec2(0u);
		uvec2 top = refimg_shr1(mask);
		double r = refimg_round_double(clamp(v, -1.0LF, 1.0LF) * refimg_u64_to_double(top));
		uvec2 mag = refimg_min64(refimg_double_to_u64(abs(r)), top);
		return r >= 0.0LF ? mag : refimg_neg(mag) & mask;
	}
	if (C.type == REFIMG_FLOAT && n == 64u) return unpackDouble2x32(v);
	return refimg_from_float(C, float(v));
}

#endif // REFIMG_FP64

// ---- Tile data from a shader ----

#ifdef REFIMG_ENCODE

// The caller defines this: the raw sample of a channel at a layer pixel.
uvec2 refimg_source(uint channel, ivec2 p);

// Builds word `word_index` of the data of a tile. Each word depends on no other word, so one invocation
// writes one word and no invocations touch the same memory.
uint refimg_encode_word(RefimgLayer L, RefimgTile T, uint word_index) {
	uint result = 0u;
	uint first = word_index * 32u;
	uint total = T.bytes * 8u;
	if (T.bytes >= REFIMG_MAX_TILE_BYTES || first >= total) return 0u;
	uint left = min(32u, total - first);
	uint pos = first;
	while (left > 0u) {
		uint byte_at = pos >> 3u;
		uint start = 0u;
		uint row_bytes = 0u;
		uint unit = L.bits_per_pixel;
		uint chan = 0u;
		if (L.planar) {
			for (uint c = 0u; c < L.channel_count; ++c) {
				unit = refimg_channel_bits(L, c);
				row_bytes = refimg_bytes(T.size.x * unit);
				uint plane = T.size.y * row_bytes;
				chan = c;
				if (byte_at < start + plane) break;
				start += plane;
			}
		} else {
			row_bytes = refimg_bytes(T.size.x * unit);
		}
		uint row = (byte_at - start) / row_bytes;
		uint row_bit = pos - 8u * (start + row * row_bytes);
		uint take;
		if (row_bit >= T.size.x * unit) {
			take = min(left, 8u * row_bytes - row_bit);
		} else {
			uint px = row_bit / unit;
			uint unit_bit = row_bit % unit;
			uint bits = unit;
			uint shift = 0u;
			if (!L.planar) {
				for (uint c = 0u; c < L.channel_count; ++c) {
					bits = refimg_channel_bits(L, c);
					chan = c;
					if (unit_bit < shift + bits) break;
					shift += bits;
				}
			}
			uint at = unit_bit - shift;
			take = min(left, bits - at);
			if (refimg_channel_type(L, chan) != REFIMG_PAD) {
				uvec2 raw = refimg_source(chan, ivec2(T.origin + uvec2(px, row)));
				result |= refimg_extract(raw, at, take) << (pos - first);
			}
		}
		pos += take;
		left -= take;
	}
	return result;
}

#endif // REFIMG_ENCODE

// ---- rANS tiles ----

#ifdef REFIMG_RANS

const uint REFIMG_RANS_BLOCK = 64u;

// The caller defines this. It gets each sample that refimg_rans_stream decodes: a channel, a layer pixel, a raw sample.
void refimg_store(uint channel, ivec2 p, uvec2 raw);

// Finds a tile with the rANS filter and no envelope. `bytes` is the length of its filtered data.
RefimgTile refimg_rans_tile(RefimgLayer L, uvec2 t) {
	return refimg_tile_with(L, t, 2u);
}

// The count of blocks of a tile in each direction. Each block of each channel that is not pad is one stream.
uvec2 refimg_rans_blocks(RefimgTile T) {
	return (T.size + (REFIMG_RANS_BLOCK - 1u)) / REFIMG_RANS_BLOCK;
}

// Reads a u16 or a u32 of the filtered data. `at` is an even byte offset.
uint refimg_rans_u16(uint data, uint at) {
	return (REFIMG_WORD(data + (at >> 2u)) >> ((at & 2u) << 3u)) & 0xFFFFu;
}

uint refimg_rans_u32(uint data, uint at) {
	uint word = data + (at >> 2u);
	if ((at & 2u) == 0u) return REFIMG_WORD(word);
	return (REFIMG_WORD(word) >> 16u) | (REFIMG_WORD(word + 1u) << 16u);
}

uvec2 refimg_add64(uvec2 a, uvec2 b) {
	uint lo = a.x + b.x;
	return uvec2(lo, a.y + b.y + (lo < a.x ? 1u : 0u));
}

bool refimg_less64(uvec2 a, uvec2 b) {
	return a.y < b.y || (a.y == b.y && a.x < b.x);
}

// Shifts left by less than the width of the pair.
uvec2 refimg_shl64(uvec2 v, uint s) {
	if (s == 0u) return v;
	if (s >= 32u) return uvec2(0u, v.x << (s - 32u));
	return uvec2(v.x << s, (v.y << s) | (v.x >> (32u - s)));
}

void refimg_rans_renorm(uint data, inout uint x, inout uint pos) {
	if (x < 0x8000u) {
		x = (x << 16u) | refimg_rans_u16(data, pos);
		pos += 2u;
	}
}

uint refimg_rans_bits(uint data, inout uint x, inout uint pos, uint k) {
	uint shift = 11u - k;
	uint slot = x & 2047u;
	x = ((x >> 11u) << shift) + (slot & ((1u << shift) - 1u));
	refimg_rans_renorm(data, x, pos);
	return slot >> shift;
}

// Takes one token. `table` is the byte offset of a table: its count, then the end of each token.
uint refimg_rans_token(uint data, uint table, inout uint x, inout uint pos) {
	uint slot = x & 2047u;
	uint lo = 0u;
	uint hi = refimg_rans_u16(data, table);
	hi = hi == 0u ? 0u : hi - 1u;
	for (int i = 0; i < 8 && lo < hi; ++i) {
		uint mid = (lo + hi) >> 1u;
		if (refimg_rans_u16(data, table + 2u + 2u * mid) <= slot) {
			lo = mid + 1u;
		} else {
			hi = mid;
		}
	}
	uint start = lo == 0u ? 0u : refimg_rans_u16(data, table + 2u * lo);
	uint end = refimg_rans_u16(data, table + 2u + 2u * lo);
	x = (end - start) * (x >> 11u) + slot - start;
	refimg_rans_renorm(data, x, pos);
	return lo;
}

// Reads n bits of the raw bits of a stream, n at most one u16. Bit `at` of the bits counts back from `stop`.
uint refimg_rans_raw(uint data, uint stop, uint at, uint n) {
	uint word = stop - 2u * ((at >> 4u) + 1u);
	uint low = at & 15u;
	uint v = refimg_rans_u16(data, word) >> low;
	if (low + n > 16u) v |= refimg_rans_u16(data, word - 2u) << (16u - low);
	return v & ((1u << n) - 1u);
}

uvec2 refimg_rans_gradient(uvec2 a, uvec2 b, uvec2 c, uvec2 mask) {
	bool  ab = refimg_less64(a, b);
	uvec2 lo = ab ? a : b;
	uvec2 hi = ab ? b : a;
	if (!refimg_less64(c, hi)) return lo;
	if (!refimg_less64(lo, c)) return hi;
	return refimg_add64(refimg_add64(a, b), refimg_neg(c)) & mask;
}

// Decodes one stream: block `block` of channel C of a rANS tile. Each sample goes to refimg_store.
// A stream reads nothing outside its block, so one invocation decodes one stream.
uint refimg_rans_stream(RefimgLayer L, RefimgChannel C, RefimgTile T, uvec2 block) {
	if (C.status != REFIMG_OK) return C.status;
	if (T.status != REFIMG_OK) return T.status;
	uvec2 blocks = refimg_rans_blocks(T);
	if (!T.present || C.type == REFIMG_PAD || any(greaterThanEqual(block, blocks))) return REFIMG_ERR_RANGE;
	uint data = T.data;

	// The section of the channel follows one section for each channel before it that is not pad.
	uint coded = 0u;
	for (uint i = 0u; i < C.index; ++i) {
		if (refimg_channel_type(L, i) != REFIMG_PAD) ++coded;
	}
	uint section = refimg_rans_u32(data, 4u * coded);
	uint stream = block.y * blocks.x + block.x;
	uint table[16];
	uint next = section + 4u * (blocks.x * blocks.y + 1u);
	for (int k = 0; k < 16; ++k) {
		table[k] = next;
		next += 2u + 2u * refimg_rans_u16(data, next);
	}
	uint pos = section + refimg_rans_u32(data, section + 4u * stream);
	uint stop = section + refimg_rans_u32(data, section + 4u * stream + 4u);
	uint x = refimg_rans_u32(data, pos);
	pos += 4u;

	uvec2 origin = block * REFIMG_RANS_BLOCK;
	uvec2 size = min(uvec2(REFIMG_RANS_BLOCK), T.size - origin);
	uvec2 mask = refimg_mask(C.bits);
	uvec2 top = refimg_shl64(uvec2(1u, 0u), C.bits - 1u);
	bool  is_float = C.type == REFIMG_FLOAT;
	bool  is_signed = C.type == REFIMG_SINT || C.type == REFIMG_SNORM;
	uint  predictor = refimg_rans_bits(data, x, pos, 2u);
	uint  raw_at = 0u;

	// The keys and the tokens of the row above. A row replaces them from the left to the right.
	uvec2 key[64];
	uint  token[64];
	for (uint y = 0u; y < size.y; ++y) {
		uvec2 left = uvec2(0u);
		uvec2 corner = uvec2(0u);
		uint  token_left = 0u;
		uint  token_corner = 0u;
		for (uint col = 0u; col < size.x; ++col) {
			uint c = token_left;
			if (y != 0u) {
				uint u = token[col];
				uint ul = col == 0u ? u : token_corner;
				uint ur = col + 1u < size.x ? token[col + 1u] : u;
				c = max(u, (ul + ur + 1u) >> 1u);
				token_corner = u;
			}
			uint context = c < 8u ? c >> 1u : min(15u, 4u + ((c - 8u) >> 2u));
			uint t = refimg_rans_token(data, table[context], x, pos);
			uvec2 z = uvec2(t, 0u);
			if (t >= 16u) {
				uint  n = 4u + ((t - 16u) >> 1u);
				uint  rest = n - 1u;
				uint  at = 0u;
				uvec2 raw = uvec2(0u);
				for (int i = 0; i < 4 && rest != 0u; ++i) {
					uint take = min(rest, 16u);
					raw |= refimg_shl64(uvec2(refimg_rans_raw(data, stop, raw_at, take), 0u), at);
					raw_at += take;
					at += take;
					rest -= take;
				}
				z = refimg_shl64(uvec2(2u | (t & 1u), 0u), n - 1u) | raw;
			}

			// The edges of the block follow the edge rules of the predict filter.
			uvec2 a = left;
			uvec2 above = y == 0u ? uvec2(0u) : key[col];
			uvec2 c3 = corner;
			if (y == 0u) {
				above = a;
				c3 = a;
			} else if (col == 0u) {
				a = above;
				c3 = above;
			}
			uvec2 guess = uvec2(0u);
			if (predictor == 1u) guess = a;
			if (predictor == 2u) guess = above;
			if (predictor == 3u) guess = refimg_rans_gradient(a, above, c3, mask);
			uvec2 residual = refimg_shr1(z) ^ ((z.x & 1u) != 0u ? uvec2(0xFFFFFFFFu) : uvec2(0u));
			uvec2 k = refimg_add64(guess, residual) & mask;
			corner = above;
			left = k;
			key[col] = k;
			token[col] = t;
			token_left = t;

			uvec2 raw_sample = k;
			if (is_signed) raw_sample = k ^ top;
			if (is_float) raw_sample = (k & top) != uvec2(0u) ? k ^ top : ~k & mask;
			refimg_store(C.index, ivec2(T.origin + origin + uvec2(col, y)), raw_sample);
		}
	}
	return x == 0x8000u && pos == stop - 2u * ((raw_at + 15u) >> 4u) ? REFIMG_OK : REFIMG_ERR_FORMAT;
}

#endif // REFIMG_RANS

#endif // REFIMG_GLSL
