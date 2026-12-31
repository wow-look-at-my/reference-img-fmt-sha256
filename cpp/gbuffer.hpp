// A G-buffer of a small ray-cast scene, in the render target formats of a deferred renderer.
// It gives the benchmark hard edges, analytic normals, perspective depth and flat regions, which noise does not.
#ifndef IMGPAZER_GBUFFER_HPP
#define IMGPAZER_GBUFFER_HPP

#include "content.hpp"

namespace gbuffer {

struct V {
	double x = 0, y = 0, z = 0;
};
inline V      operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V      operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V      operator*(V a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V      unit(V a) { return a * (1.0 / std::sqrt(dot(a, a))); }

struct Pixel {
	V        albedo, normal, light;
	double   depth = 0, roughness = 0, metal = 0, motion_x = 0, motion_y = 0;
	uint32_t id = 0;
};

struct Shape {
	bool   sphere;
	V      center, half; // a sphere uses half.x as its radius
	V      color;
	double roughness, metal;
};

inline std::vector<Shape> scene() {
	std::vector<Shape> s;
	for (uint32_t i = 0; i < 14; ++i) {
		auto  r = [&](uint32_t k) { return content::hash01(i, k, 900); };
		Shape o;
		o.sphere = i % 3 != 0;
		o.half = o.sphere ? V{0.25 + 0.5 * r(1), 0, 0} : V{0.3 + 0.5 * r(1), 0.3 + 0.9 * r(2), 0.3 + 0.5 * r(3)};
		o.center = {-5.0 + 10.0 * r(4), o.sphere ? o.half.x : o.half.y, -1.0 - 9.0 * r(5)};
		o.color = {0.2 + 0.7 * r(6), 0.2 + 0.7 * r(7), 0.2 + 0.7 * r(8)};
		o.roughness = 0.1 + 0.8 * r(9);
		o.metal = r(10) > 0.6 ? 1.0 : 0.0;
		s.push_back(o);
	}
	return s;
}

// The nearest hit of a ray, or a distance below zero. `n` gets the normal.
inline double hit(const Shape &o, V from, V dir, V &n) {
	if (o.sphere) {
		V      oc = from - o.center;
		double b = dot(oc, dir), c = dot(oc, oc) - o.half.x * o.half.x, d = b * b - c;
		if (d < 0) return -1;
		double t = -b - std::sqrt(d);
		n = unit(from + dir * t - o.center);
		return t;
	}
	double t0 = -1e30, t1 = 1e30;
	int    axis = 0;
	for (int a = 0; a < 3; ++a) {
		double p = a == 0 ? from.x : a == 1 ? from.y : from.z, d = a == 0 ? dir.x : a == 1 ? dir.y : dir.z;
		double c = a == 0 ? o.center.x : a == 1 ? o.center.y : o.center.z, h = a == 0 ? o.half.x : a == 1 ? o.half.y : o.half.z;
		double near = (c - h - p) / d, far = (c + h - p) / d;
		if (near > far) std::swap(near, far);
		if (near > t0) {
			t0 = near;
			axis = a;
		}
		t1 = std::min(t1, far);
	}
	if (t0 > t1) return -1;
	double sign = (axis == 0 ? dir.x : axis == 1 ? dir.y : dir.z) > 0 ? -1.0 : 1.0;
	n = {axis == 0 ? sign : 0, axis == 1 ? sign : 0, axis == 2 ? sign : 0};
	return t0;
}

inline std::vector<Pixel> render(uint32_t w, uint32_t h) {
	std::vector<Shape> shapes = scene();
	std::vector<Pixel> out(size_t(w) * h);
	V                  eye{0, 1.6, 4}, sun = unit({0.5, 0.8, 0.3});
	double             focal = 1.2 * h, near = 0.1;
	for (uint32_t y = 0; y < h; ++y) {
		for (uint32_t x = 0; x < w; ++x) {
			Pixel &p = out[size_t(y) * w + x];
			V      dir = unit({x + 0.5 - w * 0.5, h * 0.5 - (y + 0.5) - 0.12 * h, -focal});
			double best = 1e30;
			V      n, bn;
			const Shape *shape = nullptr;
			for (size_t i = 0; i < shapes.size(); ++i) {
				double t = hit(shapes[i], eye, dir, n);
				if (t > 0 && t < best) {
					best = t;
					bn = n;
					shape = &shapes[i];
					p.id = uint32_t(i) + 2;
				}
			}
			double ground = dir.y < 0 ? -eye.y / dir.y : -1;
			if (ground > 0 && ground < best) {
				best = ground;
				bn = {0, 1, 0};
				shape = nullptr;
				p.id = 1;
			}
			if (best > 1e29) {
				// The sky: no geometry, and light that changes slowly.
				p.light = V{0.5, 0.7, 1.0} * (1.5 + dir.y);
				continue;
			}
			V      pos = eye + dir * best;
			double detail = content::cloud(pos.x * 6, pos.z * 6 + pos.y * 6, 910);
			if (shape) {
				p.albedo = shape->color * (0.75 + 0.25 * detail);
				p.roughness = std::min(1.0, shape->roughness * (0.8 + 0.4 * content::cloud(pos.x * 3, pos.y * 3 + pos.z * 3, 911)));
				p.metal = shape->metal;
			} else {
				double tile = (int64_t(std::floor(pos.x)) + int64_t(std::floor(pos.z))) & 1 ? 0.55 : 0.35;
				p.albedo = V{tile, tile * 0.95, tile * 0.9} * (0.8 + 0.2 * detail);
				p.roughness = 0.5 + 0.4 * detail;
			}
			p.normal = bn;
			p.depth = near / -(dir.z * best);
			// The camera moved a little to the right since the last frame.
			p.motion_x = focal * 0.03 / -(dir.z * best);
			p.motion_y = focal * 0.004 / -(dir.z * best);
			V      half_way = unit(sun - dir);
			double diffuse = std::max(0.0, dot(bn, sun)), shine = std::pow(std::max(0.0, dot(bn, half_way)), 2.0 / (p.roughness * p.roughness + 0.01));
			p.light = p.albedo * (0.25 + 2.5 * diffuse) + V{1, 0.95, 0.9} * (shine * 8.0 * (0.04 + 0.96 * p.metal));
		}
	}
	return out;
}

// The render targets of the scene, one layer each.
inline std::vector<content::Case> cases(uint32_t w, uint32_t h) {
	using namespace imgpazer;
	using T = SampleType;
	std::vector<Pixel> px = render(w, h);
	struct Target {
		const char                                           *name;
		std::vector<Channel>                                  channels;
		std::function<double(const Pixel &, size_t channel)> value;
	};
	auto component = [](V v, size_t c) { return c == 0 ? v.x : c == 1 ? v.y : v.z; };
	auto oct = [](V n, size_t c) {
		if (n.x == 0 && n.y == 0 && n.z == 0) return 0.0;
		double s = std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z), u = n.x / s, v = n.y / s;
		if (n.z < 0) {
			double fu = (1 - std::fabs(v)) * (u >= 0 ? 1 : -1), fv = (1 - std::fabs(u)) * (v >= 0 ? 1 : -1);
			u = fu;
			v = fv;
		}
		return c == 0 ? u : v;
	};
	std::vector<Target> targets = {
		{"albedo: RGBA unorm 8", {{"R", T::UNorm, 8, true, 0}, {"G", T::UNorm, 8, true, 0}, {"B", T::UNorm, 8, true, 0}, {"A", T::UNorm, 8, false, 0}},
	     [&](const Pixel &p, size_t c) { return c == 3 ? 1.0 : std::sqrt(component(p.albedo, c)); }},
		{"normal: RGB unorm 10, 2 unused", {{"X", T::UNorm, 10, false, 0}, {"Y", T::UNorm, 10, false, 0}, {"Z", T::UNorm, 10, false, 0}, {"", T::Pad, 2, false, 0}},
	     [&](const Pixel &p, size_t c) { return component(p.normal, c) * 0.5 + 0.5; }},
		{"normal, octahedral: RG snorm 16", {{"U", T::SNorm, 16, false, 0}, {"V", T::SNorm, 16, false, 0}}, [&](const Pixel &p, size_t c) { return oct(p.normal, c); }},
		{"depth: float 32", {{"Z", T::Float, 32, false, 0}}, [&](const Pixel &p, size_t) { return p.depth; }},
		{"material: roughness, metal unorm 8", {{"roughness", T::UNorm, 8, false, 0}, {"metal", T::UNorm, 8, false, 0}},
	     [&](const Pixel &p, size_t c) { return c == 0 ? p.roughness : p.metal; }},
		{"motion: RG float 16", {{"X", T::Float, 16, false, 0}, {"Y", T::Float, 16, false, 0}}, [&](const Pixel &p, size_t c) { return c == 0 ? p.motion_x : p.motion_y; }},
		{"object id: uint 16", {{"id", T::UInt, 16, false, 0}}, [&](const Pixel &p, size_t) { return double(p.id); }},
		{"lighting: R11 G11 B10 ufloat", {{"R", T::UFloat, 11, false, 0}, {"G", T::UFloat, 11, false, 0}, {"B", T::UFloat, 10, false, 0}},
	     [&](const Pixel &p, size_t c) { return component(p.light, c); }},
	};
	std::vector<content::Case> out;
	for (const Target &t : targets) {
		content::Case c;
		c.name = t.name;
		c.layer.name = t.name;
		c.layer.width = w;
		c.layer.height = h;
		c.layer.tile_width = 256;
		c.layer.tile_height = 256;
		c.layer.channels = t.channels;
		Grid g(c.layer, w, h);
		c.data.assign(size_t(g.size()), 0);
		std::vector<uint64_t> row(w);
		for (size_t ch = 0; ch < t.channels.size(); ++ch) {
			if (t.channels[ch].type == T::Pad) continue;
			for (uint32_t y = 0; y < h; ++y) {
				for (uint32_t x = 0; x < w; ++x) row[x] = from_double(t.channels[ch], t.value(px[size_t(y) * w + x], ch));
				g.store_row(c.data.data(), ch, y, row.data());
			}
		}
		out.push_back(std::move(c));
	}
	return out;
}

} // namespace gbuffer

#endif // IMGPAZER_GBUFFER_HPP
