// Measures the predict filter: file size and speed with and without it, for
// each codec. Usage: bench [size] -- prints a markdown table
#include "content.hpp"
#include "gbuffer.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace imgpazer;

namespace {

struct Result {
	size_t bytes = 0;
	double write_seconds = 0, read_seconds = 0;
};

double now() {
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Result run(const content::Case &c, uint16_t codec, Filter filter) {
	Image img;
	img.width = c.layer.width;
	img.height = c.layer.height;
	img.layers = {c.layer};
	img.layers[0].filter = filter;
	Result        best;
	WriterOptions opt;
	opt.codec = codec;
	opt.codecs = binpazer_codecs();
	ReaderOptions ropt;
	ropt.codecs = binpazer_codecs();
	// The fastest of a few runs: the machine has other work.
	for (int round = 0; round < 3; ++round) {
		MemoryFile file;
		double     t0 = now();
		Writer     w(file.writer(), img, opt, file.seeker());
		w.write_layer(0, c.data.data(), c.data.size());
		w.finish();
		double               t1 = now();
		Reader               r(file.bytes.data(), file.bytes.size(), ropt);
		std::vector<uint8_t> back;
		Status               s = r.read_layer(0, back);
		double               t2 = now();
		if (!w.ok() || s != Status::Ok || back != c.data) {
			std::fprintf(stderr, "bench: %s does not round-trip\n", c.name);
			std::exit(1);
		}
		if (round == 0 || t1 - t0 < best.write_seconds) best.write_seconds = t1 - t0;
		if (round == 0 || t2 - t1 < best.read_seconds) best.read_seconds = t2 - t1;
		best.bytes = file.bytes.size();
	}
	return best;
}

} // namespace

int main(int argc, char **argv) {
	uint32_t                   size = argc > 1 ? uint32_t(std::atoi(argv[1])) : 1024;
	std::vector<content::Case> cases = content::cases(size);
	struct Codec {
		const char *name;
		uint16_t    id;
	};
	const Codec codecs[] = {{"zstd", binpazer::codec::Zstd}, {"lz4", binpazer::codec::Lz4}, {"deflate", binpazer::codec::Deflate}};

	std::printf("| Content, %u x %u | Raw KiB | zstd alone | predict + zstd | Smaller by |\n|---|---:|---:|---:|---:|\n", size, size);
	size_t raw_total = 0, alone_total = 0, filtered_total = 0;
	for (const content::Case &c : cases) {
		Result alone = run(c, binpazer::codec::Zstd, Filter::None), filtered = run(c, binpazer::codec::Zstd, Filter::Predict);
	std::printf("| Content, %u x %u | Raw KiB | zstd alone | filter + zstd | Smaller by |\n|---|---:|---:|---:|---:|\n", size, size);
	size_t raw_total = 0, alone_total = 0, filtered_total = 0;
	for (const content::Case &c : cases) {
		Result alone = run(c, binpazer::codec::Zstd, Filter::None), filtered = run(c, binpazer::codec::Zstd, Filter::Auto);
		raw_total += c.data.size();
		alone_total += alone.bytes;
		filtered_total += filtered.bytes;
		std::printf("| %s | %zu | %zu | %zu | %.0f%% |\n", c.name, c.data.size() / 1024, alone.bytes / 1024, filtered.bytes / 1024,
		            100.0 * (1.0 - double(filtered.bytes) / double(alone.bytes)));
	}
	std::printf("| **all** | %zu | %zu | %zu | %.0f%% |\n\n", raw_total / 1024, alone_total / 1024, filtered_total / 1024,
	            100.0 * (1.0 - double(filtered_total) / double(alone_total)));

	std::printf("| Codec | Alone KiB | With predict KiB | Write MiB/s alone | Write MiB/s predict | Read MiB/s alone | Read MiB/s predict |\n");
	std::printf("| Codec | Alone KiB | With filter KiB | Write MiB/s alone | Write MiB/s filter | Read MiB/s alone | Read MiB/s filter |\n");
	std::printf("|---|---:|---:|---:|---:|---:|---:|\n");
	for (const Codec &codec : codecs) {
		Result alone, filtered;
		for (const content::Case &c : cases) {
			Result a = run(c, codec.id, Filter::None), f = run(c, codec.id, Filter::Predict);
			Result a = run(c, codec.id, Filter::None), f = run(c, codec.id, Filter::Auto);
			alone.bytes += a.bytes;
			alone.write_seconds += a.write_seconds;
			alone.read_seconds += a.read_seconds;
			filtered.bytes += f.bytes;
			filtered.write_seconds += f.write_seconds;
			filtered.read_seconds += f.read_seconds;
		}
		double mib = double(raw_total) / 1048576.0;
		std::printf("| %s | %zu | %zu | %.0f | %.0f | %.0f | %.0f |\n", codec.name, alone.bytes / 1024, filtered.bytes / 1024,
		            mib / alone.write_seconds, mib / filtered.write_seconds, mib / alone.read_seconds, mib / filtered.read_seconds);
	}

	// The same comparison for the render targets of a ray-cast scene, for zstd and for lz4.
	uint32_t gw = size * 15 / 8, gh = size * 135 / 128;
	std::printf("\n| G-buffer target, %u x %u | Raw KiB | zstd alone | predict + zstd | Smaller by | lz4 alone | predict + lz4 |\n|---|---:|---:|---:|---:|---:|---:|\n", gw, gh);
	size_t t[5] = {0, 0, 0, 0, 0};
	for (const content::Case &c : gbuffer::cases(gw, gh)) {
		size_t a = run(c, binpazer::codec::Zstd, Filter::None).bytes, f = run(c, binpazer::codec::Zstd, Filter::Predict).bytes;
		size_t la = run(c, binpazer::codec::Lz4, Filter::None).bytes, lf = run(c, binpazer::codec::Lz4, Filter::Predict).bytes;
	std::printf("\n| G-buffer target, %u x %u | Raw KiB | zstd alone | filter + zstd | Smaller by | lz4 alone | filter + lz4 |\n|---|---:|---:|---:|---:|---:|---:|\n", gw, gh);
	size_t t[5] = {0, 0, 0, 0, 0};
	for (const content::Case &c : gbuffer::cases(gw, gh)) {
		size_t a = run(c, binpazer::codec::Zstd, Filter::None).bytes, f = run(c, binpazer::codec::Zstd, Filter::Auto).bytes;
		size_t la = run(c, binpazer::codec::Lz4, Filter::None).bytes, lf = run(c, binpazer::codec::Lz4, Filter::Auto).bytes;
		std::printf("| %s | %zu | %zu | %zu | %.0f%% | %zu | %zu |\n", c.name, c.data.size() / 1024, a / 1024, f / 1024, 100.0 * (1.0 - double(f) / double(a)), la / 1024, lf / 1024);
		t[0] += c.data.size();
		t[1] += a;
		t[2] += f;
		t[3] += la;
		t[4] += lf;
	}
	std::printf("| **all** | %zu | %zu | %zu | %.0f%% | %zu | %zu |\n", t[0] / 1024, t[1] / 1024, t[2] / 1024, 100.0 * (1.0 - double(t[2]) / double(t[1])), t[3] / 1024, t[4] / 1024);
	return 0;
}
