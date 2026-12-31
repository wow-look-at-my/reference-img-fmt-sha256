// Synthetic image content for the compression benchmark and its test: smooth structure, edges and noise
// in the proportions of rendered and captured images. It is made from a hash, so every run gives the same bytes.
#ifndef IMGPAZER_CONTENT_HPP
#define IMGPAZER_CONTENT_HPP

#include "imgpazer.hpp"

#include <cmath>

namespace content {

inline double hash01(uint32_t x, uint32_t y, uint32_t seed) {
	uint64_t z = (uint64_t(seed) << 40) ^ (uint64_t(y) << 20) ^ x;
	z += 0x9E3779B97F4A7C15ull;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	z ^= z >> 31;
	return double(z >> 11) / 9007199254740992.0;
}

// Value noise: a hash on a lattice, joined with a smooth curve.
inline double lattice(double x, double y, uint32_t seed) {
	double   fx = std::floor(x), fy = std::floor(y);
	uint32_t ix = uint32_t(int64_t(fx)), iy = uint32_t(int64_t(fy));
	double   tx = x - fx, ty = y - fy;
	tx = tx * tx * (3 - 2 * tx);
	ty = ty * ty * (3 - 2 * ty);
	double a = hash01(ix, iy, seed), b = hash01(ix + 1, iy, seed);
	double c = hash01(ix, iy + 1, seed), d = hash01(ix + 1, iy + 1, seed);
	return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}

inline double cloud(double x, double y, uint32_t seed) {
	double sum = 0, weight = 0.5, total = 0;
	for (int octave = 0; octave < 5; ++octave) {
		sum += weight * lattice(x, y, seed + uint32_t(octave));
		total += weight;
		weight *= 0.5;
		x *= 2;
		y *= 2;
	}
	return sum / total;
}

struct Case {
	const char          *name;
	imgpazer::Layer      layer;
	std::vector<uint8_t> data;
};

inline Case make(const char *name, uint32_t size, bool planar, std::vector<imgpazer::Channel> channels,
                 const std::function<double(size_t channel, uint32_t x, uint32_t y)> &value) {
	using namespace imgpazer;
	Case c;
	c.name = name;
	c.layer.name = name;
	c.layer.width = size;
	c.layer.height = size;
	c.layer.tile_width = 256;
	c.layer.tile_height = 256;
	c.layer.planar = planar;
	c.layer.channels = std::move(channels);
	Grid g(c.layer, size, size);
	c.data.assign(size_t(g.size()), 0);
	std::vector<uint64_t> row(size);
	for (size_t ch = 0; ch < c.layer.channels.size(); ++ch) {
		if (c.layer.channels[ch].type == SampleType::Pad) continue;
		for (uint32_t y = 0; y < size; ++y) {
			for (uint32_t x = 0; x < size; ++x) row[x] = from_double(c.layer.channels[ch], value(ch, x, y));
			g.store_row(c.data.data(), ch, y, row.data());
		}
	}
	return c;
}

// One layer of each kind of content, `size` pixels on a side.
inline std::vector<Case> cases(uint32_t size) {
	using namespace imgpazer;
	using T = SampleType;
	std::vector<Case> out;
	double            s = 1.0 / 96.0;

	out.push_back(make("color: RGBA unorm 8", size, false,
	                   {{"R", T::UNorm, 8, true, 0}, {"G", T::UNorm, 8, true, 0}, {"B", T::UNorm, 8, true, 0}, {"A", T::UNorm, 8, false, 0}},
	                   [&](size_t c, uint32_t x, uint32_t y) {
						   if (c == 3) return 1.0;
						   double v = 0.15 + 0.7 * cloud(x * s, y * s, uint32_t(10 + c)) + 0.1 * x / size;
						   return v + (hash01(x, y, uint32_t(20 + c)) - 0.5) * 3.0 / 255.0;
					   }));

	out.push_back(make("radiance: RGB float 16", size, false,
	                   {{"R", T::Float, 16, false, 0}, {"G", T::Float, 16, false, 0}, {"B", T::Float, 16, false, 0}},
	                   [&](size_t c, uint32_t x, uint32_t y) {
						   double v = std::exp(cloud(x * s, y * s, 30) * 6.0 - 2.0) * (0.7 + 0.3 * cloud(x * s, y * s, uint32_t(31 + c)));
						   return v * (1.0 + (hash01(x, y, uint32_t(40 + c)) - 0.5) * 0.02);
					   }));

	out.push_back(make("depth: float 32", size, false, {{"Z", T::Float, 32, false, 0}}, [&](size_t, uint32_t x, uint32_t y) {
		double object = cloud(x * s * 0.5, y * s * 0.5, 50) > 0.55 ? 3.0 : 9.0;
		return object + 0.002 * x + 0.001 * y + 0.3 * cloud(x * s, y * s, 51);
	}));

	out.push_back(make("normal: XYZ snorm 16", size, false,
	                   {{"X", T::SNorm, 16, false, 0}, {"Y", T::SNorm, 16, false, 0}, {"Z", T::SNorm, 16, false, 0}},
	                   [&](size_t c, uint32_t x, uint32_t y) {
						   double dx = (cloud((x + 1) * s, y * s, 60) - cloud((x - 1.0) * s, y * s, 60)) * 20.0;
						   double dy = (cloud(x * s, (y + 1) * s, 60) - cloud(x * s, (y - 1.0) * s, 60)) * 20.0;
						   double len = std::sqrt(dx * dx + dy * dy + 1.0);
						   return c == 0 ? -dx / len : c == 1 ? -dy / len : 1.0 / len;
					   }));

	out.push_back(make("object id: uint 20", size, false, {{"id", T::UInt, 20, false, 0}}, [&](size_t, uint32_t x, uint32_t y) {
		double wx = x + 30.0 * cloud(x * s, y * s, 70), wy = y + 30.0 * cloud(x * s, y * s, 71);
		return std::floor(hash01(uint32_t(wx / 80.0), uint32_t(wy / 80.0), 72) * 1048575.0);
	}));

	out.push_back(make("mask: uint 1", size, false, {{"m", T::UInt, 1, false, 0}},
	                   [&](size_t, uint32_t x, uint32_t y) { return cloud(x * s, y * s, 80) > 0.5 ? 1.0 : 0.0; }));

	out.push_back(make("packed: RGB unorm 10, A uint 2", size, false,
	                   {{"R", T::UNorm, 10, false, 0}, {"G", T::UNorm, 10, false, 0}, {"B", T::UNorm, 10, false, 0}, {"A", T::UInt, 2, false, 0}},
	                   [&](size_t c, uint32_t x, uint32_t y) {
						   if (c == 3) return 3.0;
						   return 0.1 + 0.8 * cloud(x * s, y * s, uint32_t(90 + c)) + (hash01(x, y, uint32_t(95 + c)) - 0.5) * 3.0 / 1023.0;
					   }));

	out.push_back(make("sensor: unorm 12", size, false, {{"L", T::UNorm, 12, false, 0}}, [&](size_t, uint32_t x, uint32_t y) {
		return 0.05 + 0.9 * cloud(x * s, y * s, 100) + (hash01(x, y, 101) - 0.5) * 12.0 / 4095.0;
	}));

	out.push_back(make("mixed planar: float 16, unorm 4, uint 20", size, true,
	                   {{"L", T::Float, 16, false, 0}, {"coverage", T::UNorm, 4, false, 0}, {"id", T::UInt, 20, false, 0}},
	                   [&](size_t c, uint32_t x, uint32_t y) {
						   if (c == 0) return std::exp(cloud(x * s, y * s, 110) * 4.0);
						   if (c == 1) return cloud(x * s * 2, y * s * 2, 111) > 0.5 ? 1.0 : cloud(x * s * 2, y * s * 2, 111) * 2.0;
						   return std::floor(hash01(x / 64, y / 64, 112) * 1048575.0);
					   }));
	return out;
}

} // namespace content

#endif // IMGPAZER_CONTENT_HPP
