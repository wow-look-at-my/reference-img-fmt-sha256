// Tests of gpu/refimg.glsl on a real GL implementation, against the C++
// library.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#include "check.hpp"
#include "fixture.hpp"

#include <cmath>
#include <map>

using namespace refimg;

namespace {

struct Dialect {
	const char *name;
	bool        es;
	const char *header;
};

const Dialect kDialects[] = {
	{"GLSL ES 3.10", true, "#version 310 es\nprecision highp float;\nprecision highp int;\n"},
	{"GLSL 4.30", false, "#version 430\n"},
};

const uint32_t kErrVersion = 1, kErrRange = 3, kErrEncoded = 5;

std::string read_text(const std::string &path) {
	std::vector<unsigned char> b = read_file(path);
	return std::string(b.begin(), b.end());
}

std::vector<uint32_t> to_words(const std::vector<uint8_t> &bytes) {
	std::vector<uint32_t> w((bytes.size() + 3) / 4 + 1);
	if (!bytes.empty()) std::memcpy(w.data(), bytes.data(), bytes.size());
	return w;
}

class Gpu {
public:
	Gpu(EGLDisplay display, const Dialect &dialect, std::string dir)
		: display_(display), dialect_(dialect), dir_(std::move(dir)) {
		eglBindAPI(dialect.es ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
		const EGLint config_attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
		                              dialect.es ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_BIT, EGL_NONE};
		EGLConfig    config;
		EGLint       n = 0;
		if (!eglChooseConfig(display, config_attr, &config, 1, &n) || n == 0) return;
		const EGLint es_attr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
		const EGLint gl_attr[] = {EGL_CONTEXT_MAJOR_VERSION,
		                          4,
		                          EGL_CONTEXT_MINOR_VERSION,
		                          3,
		                          EGL_CONTEXT_OPENGL_PROFILE_MASK,
		                          EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
		                          EGL_NONE};
		context_ = eglCreateContext(display, config, EGL_NO_CONTEXT, dialect.es ? es_attr : gl_attr);
		if (context_ == EGL_NO_CONTEXT) return;
		ok_ = eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context_) == EGL_TRUE;
		if (ok_) glGenBuffers(1, &params_);
	}
	~Gpu() {
		eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
	}

	bool           ok() const { return ok_; }
	const Dialect &dialect() const { return dialect_; }

	// Builds a test shader. The line that includes the library becomes the text of the library.
	GLuint program(const std::string &name) {
		auto it = programs_.find(name);
		if (it != programs_.end()) return it->second;
		std::string       body = read_text(dir_ + "/shaders/" + name);
		const std::string include = "#include \"refimg.glsl\"";
		size_t            at = body.find(include);
		std::string       lib = read_text(dir_ + "/refimg.glsl");
		if (body.empty() || lib.empty() || at == std::string::npos) {
			std::fprintf(stderr, "%s: cannot load shader %s\n", dialect_.name, name.c_str());
			return programs_[name] = 0;
		}
		body.replace(at, include.size(), lib);
		std::string source = std::string(dialect_.header) + body;
		const char *text = source.c_str();
		GLuint      shader = glCreateShader(GL_COMPUTE_SHADER);
		glShaderSource(shader, 1, &text, nullptr);
		glCompileShader(shader);
		GLint  ok = 0;
		GLuint prog = glCreateProgram();
		glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
		if (ok) {
			glAttachShader(prog, shader);
			glLinkProgram(prog);
			glGetProgramiv(prog, GL_LINK_STATUS, &ok);
		}
		if (!ok) {
			char log[8192] = {0};
			glGetShaderInfoLog(shader, sizeof log, nullptr, log);
			std::fprintf(stderr, "%s: shader %s does not build:\n%s\n", dialect_.name, name.c_str(), log);
			glGetProgramInfoLog(prog, sizeof log, nullptr, log);
			std::fprintf(stderr, "%s\n", log);
			prog = 0;
		}
		return programs_[name] = prog;
	}

	GLuint buffer(const std::vector<uint32_t> &words) {
		GLuint b = 0;
		glGenBuffers(1, &b);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, b);
		glBufferData(GL_SHADER_STORAGE_BUFFER, GLsizeiptr(words.size() * 4), words.data(), GL_DYNAMIC_COPY);
		return b;
	}
	void free_buffer(GLuint b) { glDeleteBuffers(1, &b); }

	std::vector<uint32_t> read(GLuint b, size_t words) {
		std::vector<uint32_t> out(words);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, b);
		void *p = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, GLsizeiptr(words * 4), GL_MAP_READ_BIT);
		if (p) std::memcpy(out.data(), p, words * 4);
		glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
		return out;
	}

	void run(GLuint prog, GLuint b0, GLuint b1, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t gx,
	         uint32_t gy) {
		const uint32_t params[4] = {p0, p1, p2, p3};
		glBindBuffer(GL_UNIFORM_BUFFER, params_);
		glBufferData(GL_UNIFORM_BUFFER, sizeof params, params, GL_DYNAMIC_DRAW);
		glBindBufferBase(GL_UNIFORM_BUFFER, 2, params_);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, b0);
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, b1);
		glUseProgram(prog);
		glDispatchCompute(gx ? gx : 1, gy ? gy : 1, 1);
		glMemoryBarrier(GL_ALL_BARRIER_BITS);
		CHECK_EQ(glGetError(), GLenum(GL_NO_ERROR));
	}

private:
	EGLDisplay                    display_;
	Dialect                       dialect_;
	std::string                   dir_;
	EGLContext                    context_ = EGL_NO_CONTEXT;
	bool                          ok_ = false;
	GLuint                        params_ = 0;
	std::map<std::string, GLuint> programs_;
};

bool close_to(float got, double want) {
	float w = float(want);
	if (std::isnan(w)) return std::isnan(got);
	if (std::isinf(w)) return got == w;
	return std::fabs(double(got) - want) <= 1e-6 * std::fabs(want) + 1e-37;
}

float float_of(uint32_t bits) {
	float f;
	std::memcpy(&f, &bits, 4);
	return f;
}

// Runs the decode shader on one channel. The result is the header words, then the words of each pixel.
std::vector<uint32_t> decode(Gpu &gpu, GLuint file, uint64_t directory, uint32_t layer, uint32_t channel, uint32_t w,
                             uint32_t h) {
	size_t words = 16 + size_t(4) * w * h;
	GLuint out = gpu.buffer(std::vector<uint32_t>(words, 0xDEADBEEF));
	gpu.run(gpu.program("decode.comp"), file, out, uint32_t(directory / 4), layer, channel, 0, (w + 7) / 8, (h + 7) / 8);
	std::vector<uint32_t> got = gpu.read(out, words);
	gpu.free_buffer(out);
	return got;
}

// Each raw sample that a shader reads equals the sample that the C++ library reads.
void test_decode(Gpu &gpu, const std::string &testdata) {
	std::vector<uint8_t> bytes = read_file(testdata + "/sample.refimg");
	CHECK(!bytes.empty());
	Reader r(bytes.data(), bytes.size());
	CHECK(r.ok());
	if (!r.ok() || !gpu.program("decode.comp")) return;
	GLuint       file = gpu.buffer(to_words(bytes));
	const Image &img = r.image();
	for (size_t li = 0; li < img.layers.size(); ++li) {
		const Layer         &l = img.layers[li];
		std::vector<uint8_t> data;
		CHECK(r.read_layer(li, data) == Status::Ok);
		Grid g(l, l.width, l.height);
		for (size_t c = 0; c < l.channels.size(); ++c) {
			const Channel        &ch = l.channels[c];
			std::vector<uint32_t> got = decode(gpu, file, r.directory_offset(), uint32_t(li), uint32_t(c), l.width, l.height);
			CHECK_EQ(got[0], 0u);
			CHECK_EQ(got[1], img.width);
			CHECK_EQ(got[2], img.height);
			CHECK_EQ(got[3], uint32_t(img.layers.size()));
			CHECK_EQ(got[4], 0u);
			CHECK_EQ(got[5], l.width);
			CHECK_EQ(got[6], l.height);
			CHECK_EQ(int32_t(got[7]), l.x);
			CHECK_EQ(int32_t(got[8]), l.y);
			CHECK_EQ(got[9], uint32_t(l.channels.size()));
			CHECK_EQ(got[10], uint32_t(bits_per_pixel(l)));
			CHECK_EQ(got[11], 0u);
			CHECK_EQ(got[12], uint32_t(ch.type));
			CHECK_EQ(got[13], uint32_t(ch.bits));
			CHECK_EQ(got[14], kErrRange);
			size_t bad = 0;
			for (uint32_t y = 0; y < l.height; ++y) {
				for (uint32_t x = 0; x < l.width; ++x) {
					const uint32_t *p = &got[16 + 4 * (size_t(y) * l.width + x)];
					uint64_t        want = g.get(data.data(), c, x, y);
					uint64_t        raw = uint64_t(p[1]) | (uint64_t(p[2]) << 32);
					if (p[0] != 0 || raw != want || !close_to(float_of(p[3]), to_double(ch, want))) {
						if (bad++ == 0)
							std::fprintf(stderr, "%s: layer %s channel %zu pixel (%u, %u): status %u raw %llx want %llx float %g want %g\n",
							             gpu.dialect().name, l.name.c_str(), c, x, y, p[0], (unsigned long long)raw,
							             (unsigned long long)want, double(float_of(p[3])), to_double(ch, want));
					}
				}
			}
			CHECK_EQ(bad, size_t(0));
		}
	}

	// An index past the end is an error status and not a read of some other record.
	std::vector<uint32_t> got = decode(gpu, file, r.directory_offset(), uint32_t(img.layers.size()), 0, 0, 0);
	CHECK_EQ(got[4], kErrRange);
	CHECK_EQ(got[11], kErrRange);
	got = decode(gpu, file, r.directory_offset(), 0, 99, 0, 0);
	CHECK_EQ(got[4], 0u);
	CHECK_EQ(got[11], kErrRange);
	gpu.free_buffer(file);

	// A tile with a Compression Envelope is reported. An absent tile still gives its fill.
	bytes = read_file(testdata + "/sample-stored.refimg");
	Reader stored(bytes.data(), bytes.size());
	CHECK(stored.ok());
	if (stored.ok()) {
		file = gpu.buffer(to_words(bytes));
		const Layer &hdr = stored.image().layers[fixture::kHdrLayer];
		got = decode(gpu, file, stored.directory_offset(), uint32_t(fixture::kHdrLayer), 0, hdr.width, hdr.height);
		size_t bad = 0;
		for (uint32_t y = 0; y < hdr.height; ++y) {
			for (uint32_t x = 0; x < hdr.width; ++x) {
				const uint32_t *p = &got[16 + 4 * (size_t(y) * hdr.width + x)];
				bool            absent = ((x / hdr.tile_width + y / hdr.tile_height) & 1) == 1;
				if (p[0] != (absent ? 0u : kErrEncoded) || p[1] != hdr.channels[0].fill) ++bad;
			}
		}
		CHECK_EQ(bad, size_t(0));
		gpu.free_buffer(file);
	}

	// A layer with a tile filter is reported the same way.
	bytes = read_file(testdata + "/sample-predict.refimg");
	Reader predicted(bytes.data(), bytes.size());
	CHECK(predicted.ok());
	if (predicted.ok()) {
		file = gpu.buffer(to_words(bytes));
		const Layer &color = predicted.image().layers[0];
		got = decode(gpu, file, predicted.directory_offset(), 0, 0, color.width, color.height);
		size_t bad = 0;
		for (size_t i = 0; i < size_t(color.width) * color.height; ++i)
			if (got[16 + 4 * i] != kErrEncoded) ++bad;
		CHECK_EQ(bad, size_t(0));
		gpu.free_buffer(file);
	}

	bytes = fixture::write_sample(0, Filter::Rans);
	Reader rans(bytes.data(), bytes.size());
	CHECK(rans.ok());
	if (rans.ok()) {
		file = gpu.buffer(to_words(bytes));
		const Layer &color = rans.image().layers[0];
		got = decode(gpu, file, rans.directory_offset(), 0, 0, color.width, color.height);
		size_t bad = 0;
		for (size_t i = 0; i < size_t(color.width) * color.height; ++i)
			if (got[16 + 4 * i] != kErrEncoded) ++bad;
		CHECK_EQ(bad, size_t(0));
		gpu.free_buffer(file);
	}

	// A directory of a later major version is refused.
	bytes = fixture::write_example();
	bytes[240] = 2;
	file = gpu.buffer(to_words(bytes));
	got = decode(gpu, file, 240, 0, 0, 0, 0);
	CHECK_EQ(got[0], kErrVersion);
	CHECK_EQ(got[4], kErrVersion);
	CHECK_EQ(got[11], kErrVersion);
	gpu.free_buffer(file);
}

std::vector<uint8_t> write_plain(const Image &img, const std::vector<std::vector<uint8_t>> &layers, const Reader *like) {
	MemoryFile    f;
	WriterOptions opt;
	opt.crc = false;
	Writer w(f.writer(), img, opt, f.seeker());
	for (size_t li = 0; li < img.layers.size(); ++li) {
		const Layer &l = w.image().layers[li];
		if (li == fixture::kAliasLayer) {
			w.share_tile(li, 0, 0, fixture::kMaskLayer, 0, 0);
			continue;
		}
		if (!like) {
			w.write_layer(li, layers[li].data(), layers[li].size(), li == fixture::kHdrLayer);
			continue;
		}
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				if (like->tile_offset(li, tx, ty) == 0) continue;
				Rect                 r = tile_rect(l, tx, ty);
				std::vector<uint8_t> zero(size_t(Grid(l, r.width, r.height).size()));
				w.write_tile(li, tx, ty, zero.data(), zero.size());
			}
		}
	}
	w.finish();
	CHECK(w.ok());
	return f.bytes;
}

// A shader that fills the tiles of a file gives the bytes that the C++ writer gives.
void test_encode(Gpu &gpu) {
	Image                             img = fixture::sample_image();
	std::vector<std::vector<uint8_t>> layers;
	for (size_t li = 0; li < img.layers.size(); ++li) layers.push_back(fixture::layer_data(img, li));
	std::vector<uint8_t> want = write_plain(img, layers, nullptr);
	Reader               r(want.data(), want.size());
	CHECK(r.ok());
	std::vector<uint8_t> file_bytes = write_plain(img, layers, &r);
	CHECK_EQ(file_bytes.size(), want.size());
	CHECK(file_bytes != want);
	if (!r.ok() || !gpu.program("encode.comp") || file_bytes.size() != want.size()) return;

	GLuint file = gpu.buffer(to_words(file_bytes));
	for (size_t li = 0; li < img.layers.size(); ++li) {
		const Layer &l = r.image().layers[li];
		if (li == fixture::kAliasLayer || l.width == 0 || l.height == 0) continue;
		Grid                  g(l, l.width, l.height);
		std::vector<uint32_t> source;
		for (uint32_t y = 0; y < l.height; ++y) {
			for (uint32_t x = 0; x < l.width; ++x) {
				for (size_t c = 0; c < l.channels.size(); ++c) {
					uint64_t raw = g.get(layers[li].data(), c, x, y);
					source.push_back(uint32_t(raw));
					source.push_back(uint32_t(raw >> 32));
				}
			}
		}
		GLuint src = gpu.buffer(source);
		for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
			for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
				Rect     rect = tile_rect(l, tx, ty);
				uint64_t size = Grid(l, rect.width, rect.height).size();
				gpu.run(gpu.program("encode.comp"), file, src, uint32_t(r.directory_offset() / 4), uint32_t(li), tx, ty,
				        uint32_t((size + 255) / 256), 1);
			}
		}
		gpu.free_buffer(src);
	}
	std::vector<uint32_t> got_words = gpu.read(file, want.size() / 4);
	std::vector<uint8_t>  got(want.size());
	std::memcpy(got.data(), got_words.data(), got.size());
	CHECK(got == want);
	if (got != want) {
		for (size_t i = 0; i < got.size(); ++i)
			if (got[i] != want[i]) {
				std::fprintf(stderr, "%s: first different byte at %zu: got %02x want %02x\n", gpu.dialect().name, i, got[i],
				             want[i]);
				break;
			}
	}
	gpu.free_buffer(file);
}

// refimg_from_float gives the raw sample that from_double gives.
void test_convert(Gpu &gpu) {
	if (!gpu.program("convert.comp")) return;
	using T = SampleType;
	const Channel kinds[] = {
		{"", T::UInt, 1, false, 0},    {"", T::UInt, 8, false, 0},   {"", T::UInt, 12, false, 0},  {"", T::UInt, 24, false, 0},
		{"", T::UInt, 32, false, 0},   {"", T::UInt, 33, false, 0},  {"", T::UInt, 64, false, 0},  {"", T::SInt, 1, false, 0},
		{"", T::SInt, 5, false, 0},    {"", T::SInt, 16, false, 0},  {"", T::SInt, 32, false, 0},  {"", T::SInt, 33, false, 0},
		{"", T::SInt, 64, false, 0},   {"", T::UNorm, 1, false, 0},  {"", T::UNorm, 8, false, 0},  {"", T::UNorm, 10, false, 0},
		{"", T::UNorm, 16, false, 0},  {"", T::UNorm, 24, false, 0}, {"", T::UNorm, 32, false, 0}, {"", T::UNorm, 64, false, 0},
		{"", T::SNorm, 2, false, 0},   {"", T::SNorm, 8, false, 0},  {"", T::SNorm, 16, false, 0}, {"", T::SNorm, 32, false, 0},
		{"", T::SNorm, 64, false, 0},  {"", T::Float, 16, false, 0}, {"", T::Float, 32, false, 0}, {"", T::Float, 64, false, 0},
		{"", T::UFloat, 10, false, 0}, {"", T::UFloat, 11, false, 0}, {"", T::Pad, 7, false, 0},
	};
	std::vector<float> values = {0.0f,          -0.0f,         0.5f,        1.0f,          -1.0f,        1.5f,        2.5f,
	                             -2.5f,         0.25f,         0.75f,       255.0f,        255.5f,       1e-3f,       65504.0f,
	                             65520.0f,      1e10f,         -1e10f,      3e38f,         -3e38f,       INFINITY,    -INFINITY,
	                             NAN,           0x1p-24f,      0x1p-25f,    0x1.8p-25f,    0x1p-14f,     0x1p-15f,    0x1p-20f,
	                             0x1p-21f,      8388609.0f,    16777215.0f, 4294967296.0f, 1.8e19f,      0x1p63f,     -0x1p63f,
	                             2147483648.0f, -2147483648.0f, 15.5f,      -15.5f,        -16.5f,       65024.0f,    64512.0f};
	uint64_t           state = 99;
	for (int i = 0; i < 3000; ++i) {
		uint32_t bits = uint32_t(fixture::splitmix64(state++));
		if (i % 3 == 0) {
			values.push_back(float_of(bits));
		} else {
			values.push_back(float(bits) / 4294967296.0f * 2.0f - (i % 3 == 1 ? 1.0f : 0.5f));
		}
	}
	std::vector<uint32_t> in(values.size());
	std::memcpy(in.data(), values.data(), values.size() * 4);
	GLuint in_buf = gpu.buffer(in);
	for (const Channel &ch : kinds) {
		GLuint out_buf = gpu.buffer(std::vector<uint32_t>(values.size() * 2, 0xDEADBEEF));
		gpu.run(gpu.program("convert.comp"), in_buf, out_buf, uint32_t(ch.type), ch.bits, uint32_t(values.size()), 0,
		        uint32_t((values.size() + 63) / 64), 1);
		std::vector<uint32_t> out = gpu.read(out_buf, values.size() * 2);
		gpu.free_buffer(out_buf);
		bool   norm = ch.type == T::UNorm || ch.type == T::SNorm;
		size_t bad = 0;
		for (size_t i = 0; i < values.size(); ++i) {
			uint64_t got = uint64_t(out[2 * i]) | (uint64_t(out[2 * i + 1]) << 32);
			uint64_t want = from_double(ch, double(values[i]));
			bool     same = got == want;
			if (!same && std::isnan(values[i]) && (ch.type == T::Float || ch.type == T::UFloat))
				same = std::isnan(to_double(ch, got));
			// A float product rounds, so a normalized sample can land one step off.
			if (!same && norm)
				same = std::fabs(to_double(ch, got) - to_double(ch, want)) <=
				       std::max(1.5 / double(bit_mask(ch.bits - (ch.type == T::SNorm ? 1 : 0))), 2e-7);
			if (!same && bad++ == 0)
				std::fprintf(stderr, "%s: type %u bits %u value %a: got %llx want %llx\n", gpu.dialect().name,
				             unsigned(ch.type), unsigned(ch.bits), double(values[i]), (unsigned long long)got,
				             (unsigned long long)want);
		}
		CHECK_EQ(bad, size_t(0));
	}
	gpu.free_buffer(in_buf);
}

// The double conversions keep each bit of a wide sample.
void test_fp64(Gpu &gpu) {
	if (!gpu.program("fp64.comp")) {
		CHECK(!"fp64.comp does not build");
		return;
	}
	using T = SampleType;
	Image img;
	Layer l;
	l.name = "p";
	l.width = 5;
	l.height = 4;
	l.channels = {
		{"u", T::UInt, 53, false, 0},  {"s", T::SInt, 40, false, 0},   {"d", T::Float, 64, false, 0},
		{"n", T::UNorm, 16, false, 0}, {"f", T::Float, 32, false, 0},  {"m", T::SNorm, 12, false, 0},
	};
	img.layers = {l};
	Grid                 g(l, l.width, l.height);
	std::vector<uint8_t> data(size_t(g.size()));
	uint64_t             state = 7;
	for (uint32_t y = 0; y < l.height; ++y) {
		for (uint32_t x = 0; x < l.width; ++x) {
			for (size_t c = 0; c < l.channels.size(); ++c) {
				uint64_t raw = fixture::splitmix64(state++) & bit_mask(l.channels[c].bits);
				// Finite numbers only: the bits of a NaN do not survive a double variable.
				if (c == 2) raw = from_double(l.channels[c], (double(int64_t(raw >> 11)) - 0x1p52) / 0x1p30);
				if (c == 4) raw = from_double(l.channels[c], double(int32_t(raw)) / 65536.0);
				if (c == 5 && raw == 0x800) raw = 0x801;
				g.set(data.data(), c, x, y, raw);
			}
		}
	}
	MemoryFile    f;
	WriterOptions opt;
	opt.crc = false;
	Writer w(f.writer(), img, opt, f.seeker());
	w.write_layer(0, data.data(), data.size());
	CHECK(w.finish() == Status::Ok);
	Reader r(f.bytes.data(), f.bytes.size());
	CHECK(r.ok());
	if (!r.ok()) return;
	GLuint file = gpu.buffer(to_words(f.bytes));
	for (size_t c = 0; c < l.channels.size(); ++c) {
		size_t words = size_t(4) * l.width * l.height;
		GLuint out = gpu.buffer(std::vector<uint32_t>(words, 0xDEADBEEF));
		gpu.run(gpu.program("fp64.comp"), file, out, uint32_t(r.directory_offset() / 4), 0, uint32_t(c), 0, 1, 1);
		std::vector<uint32_t> got = gpu.read(out, words);
		gpu.free_buffer(out);
		size_t bad = 0;
		for (uint32_t y = 0; y < l.height; ++y) {
			for (uint32_t x = 0; x < l.width; ++x) {
				const uint32_t *p = &got[4 * (size_t(y) * l.width + x)];
				uint64_t        raw = g.get(data.data(), c, x, y);
				double          want = to_double(l.channels[c], raw);
				uint64_t        want_bits;
				std::memcpy(&want_bits, &want, 8);
				uint64_t value_bits = uint64_t(p[0]) | (uint64_t(p[1]) << 32);
				uint64_t back = uint64_t(p[2]) | (uint64_t(p[3]) << 32);
				if (value_bits != want_bits || back != raw) {
					if (bad++ == 0)
						std::fprintf(stderr, "%s: fp64 channel %zu: value %llx want %llx, back %llx want %llx\n",
						             gpu.dialect().name, c, (unsigned long long)value_bits, (unsigned long long)want_bits,
						             (unsigned long long)back, (unsigned long long)raw);
				}
			}
		}
		CHECK_EQ(bad, size_t(0));
	}
	gpu.free_buffer(file);
}

} // namespace

// Decodes each rANS tile of a file on the GPU, one stream in each invocation, and compares with the C++ reader.
void check_rans_file(Gpu &gpu, const std::vector<uint8_t> &bytes) {
	const size_t kHead = 66;
	Reader       r(bytes.data(), bytes.size());
	CHECK(r.ok());
	if (!r.ok()) return;
	GLuint       file = gpu.buffer(to_words(bytes));
	const Image &img = r.image();
	for (size_t li = 0; li < img.layers.size(); ++li) {
		const Layer &l = img.layers[li];
		if (l.width == 0 || l.height == 0) continue;
		std::vector<uint8_t> data;
		CHECK(r.read_layer(li, data) == Status::Ok);
		Grid g(l, l.width, l.height);
		for (size_t c = 0; c < l.channels.size(); ++c) {
			if (l.channels[c].type == SampleType::Pad) continue;
			size_t words = kHead + size_t(2) * l.width * l.height;
			GLuint out = gpu.buffer(std::vector<uint32_t>(words, 0xDEADBEEF));
			for (uint32_t ty = 0; ty < tiles_y(l); ++ty) {
				for (uint32_t tx = 0; tx < tiles_x(l); ++tx) {
					Rect     rect = tile_rect(l, tx, ty);
					uint32_t bx = (rect.width + 63) / 64, by = (rect.height + 63) / 64;
					bool     absent = r.tile_offset(li, tx, ty) == 0;
					gpu.run(gpu.program("rans.comp"), file, out, uint32_t(r.directory_offset() / 4), uint32_t(li), uint32_t(c),
					        tx | ty << 16, (bx + 1) / 2, (by + 1) / 2);
					std::vector<uint32_t> head = gpu.read(out, kHead);
					CHECK_EQ(head[0], 0u);
					CHECK_EQ(head[1], absent ? 0u : 1u);
					for (uint32_t i = 0; !absent && i < bx * by; ++i) CHECK_EQ(head[2 + i], 0u);
				}
			}
			std::vector<uint32_t> got = gpu.read(out, words);
			size_t                bad = 0;
			for (uint32_t y = 0; y < l.height; ++y) {
				for (uint32_t x = 0; x < l.width; ++x) {
					const uint32_t *p = &got[kHead + 2 * (size_t(y) * l.width + x)];
					bool            absent = r.tile_offset(li, x / tile_width(l), y / tile_height(l)) == 0;
					uint64_t        want = absent ? 0xDEADBEEFDEADBEEFull : g.get(data.data(), c, x, y);
					if ((uint64_t(p[1]) << 32 | p[0]) != want) ++bad;
				}
			}
			CHECK_EQ(bad, size_t(0));
			gpu.free_buffer(out);
		}
	}
	gpu.free_buffer(file);
}

void test_rans(Gpu &gpu, const std::string &testdata) {
	if (!gpu.program("rans.comp")) return;
	check_rans_file(gpu, read_file(testdata + "/sample-rans.refimg"));
	check_rans_file(gpu, read_file(testdata + "/blocks-rans.refimg"));

	// A layer with several blocks in a tile, edge blocks, an absent tile, and each width of sample.
	using T = SampleType;
	Image img;
	Layer l;
	l.name = "big";
	l.width = 150;
	l.height = 100;
	l.tile_width = 136;
	l.tile_height = 70;
	l.filter = Filter::Rans;
	l.channels = {{"a", T::UNorm, 8, false, 0},  {"z", T::Float, 32, false, 0}, {"s", T::SInt, 12, false, 0},
	              {"", T::Pad, 3, false, 0},     {"w", T::UInt, 64, false, 7},  {"h", T::Float, 16, false, 0},
	              {"u", T::UFloat, 11, false, 0}, {"m", T::UInt, 1, false, 0},   {"n", T::SNorm, 33, false, 0}};
	img.width = l.width;
	img.height = l.height;
	img.layers = {l};
	Grid                 g(l, l.width, l.height);
	std::vector<uint8_t> data(size_t(g.size()));
	for (uint32_t y = 0; y < l.height; ++y) {
		for (uint32_t x = 0; x < l.width; ++x) {
			uint64_t noise = fixture::splitmix64(uint64_t(y) * 1000 + x);
			double   smooth = std::sin(x * 0.07) * std::cos(y * 0.05);
			g.set(data.data(), 0, x, y, (x * 2 + y + (noise & 3)) & 0xFF);
			g.set(data.data(), 1, x, y, from_double(l.channels[1], smooth * 40.0 - 3.0));
			g.set(data.data(), 2, x, y, from_double(l.channels[2], std::floor(smooth * 900.0)));
			g.set(data.data(), 4, x, y, (x % 37 == 0 ? noise : uint64_t(x) << 40 | y));
			g.set(data.data(), 5, x, y, from_double(l.channels[5], smooth));
			g.set(data.data(), 6, x, y, from_double(l.channels[6], 2.0 + smooth));
			g.set(data.data(), 7, x, y, (x / 9 + y / 7) & 1);
			g.set(data.data(), 8, x, y, from_double(l.channels[8], smooth * 0.9));
		}
	}
	MemoryFile f;
	Writer     w(f.writer(), img, {}, f.seeker());
	// The last tile stays absent.
	for (uint32_t ty = 0; ty < 2; ++ty) {
		for (uint32_t tx = 0; tx < 2 - ty; ++tx) {
			Rect                 rect = tile_rect(l, tx, ty);
			Grid                 tg(l, rect.width, rect.height);
			std::vector<uint8_t> tile(size_t(tg.size()));
			copy_region(tg, tile.data(), 0, 0, g, data.data(), rect.x, rect.y, rect.width, rect.height);
			CHECK(w.write_tile(0, tx, ty, tile.data(), tile.size()) == Status::Ok);
		}
	}
	CHECK(w.finish() == Status::Ok);
	check_rans_file(gpu, f.bytes);

	// A tile with no filter is not a rANS tile.
	std::vector<uint8_t> plain = read_file(testdata + "/sample.refimg");
	Reader               r(plain.data(), plain.size());
	GLuint               file = gpu.buffer(to_words(plain));
	GLuint               out = gpu.buffer(std::vector<uint32_t>(66, 0xDEADBEEF));
	gpu.run(gpu.program("rans.comp"), file, out, uint32_t(r.directory_offset() / 4), 0, 0, 0, 1, 1);
	CHECK_EQ(gpu.read(out, 66)[0], kErrEncoded);
	gpu.free_buffer(out);
	gpu.free_buffer(file);
}

int main(int argc, char **argv) {
	if (argc != 3) {
		std::fprintf(stderr, "usage: test_gpu <gpu directory> <testdata directory>\n");
		return 2;
	}
	EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
	EGLint     major = 0, minor = 0;
	if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor)) {
		std::fprintf(stderr, "test_gpu: no surfaceless EGL display. Install Mesa with llvmpipe.\n");
		return 1;
	}
	for (const Dialect &dialect : kDialects) {
		Gpu gpu(display, dialect, argv[1]);
		CHECK(gpu.ok());
		if (!gpu.ok()) {
			std::fprintf(stderr, "test_gpu: no context for %s\n", dialect.name);
			continue;
		}
		std::printf("%s on %s\n", dialect.name, reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
		test_decode(gpu, argv[2]);
		test_rans(gpu, argv[2]);
		test_encode(gpu);
		test_convert(gpu);
		if (!dialect.es) test_fp64(gpu);
	}
	return finish_tests("refimg gpu");
}
