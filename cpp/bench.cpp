// Measures each tile coding of the format: file size and speed, on a rendered
// G-buffer and on noisy content.
#include "content.hpp"
#include "gbuffer.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace refimg;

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

struct Setup {
	const char *name;
	uint16_t    codec;
	Filter      filter;
};

// One table of sizes for a set of layers: each coding of the format, then the choice of a writer.
void sizes(const char *title, const std::vector<content::Case> &cases) {
	const Setup setups[] = {{"zstd alone", binpazer::codec::Zstd, Filter::None},
	                        {"predict + zstd", binpazer::codec::Zstd, Filter::Predict},
	                        {"rANS", 0, Filter::Rans},
	                        {"automatic", binpazer::codec::Zstd, Filter::Auto}};
	std::printf("| %s | Raw KiB | zstd alone | predict + zstd | rANS | Automatic | Smaller than zstd alone |\n", title);
	std::printf("|---|---:|---:|---:|---:|---:|---:|\n");
	size_t total[5] = {0, 0, 0, 0, 0};
	for (const content::Case &c : cases) {
		size_t bytes[4];
		for (int i = 0; i < 4; ++i) total[i + 1] += bytes[i] = run(c, setups[i].codec, setups[i].filter).bytes;
		total[0] += c.data.size();
		std::printf("| %s | %zu | %zu | %zu | %zu | %zu | %.0f%% |\n", c.name, c.data.size() / 1024, bytes[0] / 1024, bytes[1] / 1024,
		            bytes[2] / 1024, bytes[3] / 1024, 100.0 * (1.0 - double(bytes[3]) / double(bytes[0])));
	}
	std::printf("| **all** | %zu | %zu | %zu | %zu | %zu | %.0f%% |\n\n", total[0] / 1024, total[1] / 1024, total[2] / 1024,
	            total[3] / 1024, total[4] / 1024, 100.0 * (1.0 - double(total[4]) / double(total[1])));
}

} // namespace

int main(int argc, char **argv) {
	uint32_t                   size = argc > 1 ? uint32_t(std::atoi(argv[1])) : 1024;
	uint32_t                   gw = size * 15 / 8, gh = size * 135 / 128;
	std::vector<content::Case> scene = gbuffer::cases(gw, gh), noisy = content::cases(size);
	char                       title[96];
	std::snprintf(title, sizeof title, "G-buffer target, %u x %u", gw, gh);
	sizes(title, scene);
	std::snprintf(title, sizeof title, "Noisy content, %u x %u", size, size);
	sizes(title, noisy);

	// Speed on both sets together, on one core.
	const Setup setups[] = {{"zstd alone", binpazer::codec::Zstd, Filter::None},
	                        {"lz4 alone", binpazer::codec::Lz4, Filter::None},
	                        {"predict + zstd", binpazer::codec::Zstd, Filter::Predict},
	                        {"predict + lz4", binpazer::codec::Lz4, Filter::Predict},
	                        {"rANS", 0, Filter::Rans},
	                        {"automatic with zstd", binpazer::codec::Zstd, Filter::Auto}};
	std::printf("| Coding | KiB | Write MiB/s | Read MiB/s |\n|---|---:|---:|---:|\n");
	for (const Setup &s : setups) {
		Result sum;
		size_t raw = 0;
		for (const std::vector<content::Case> *set : {&scene, &noisy}) {
			for (const content::Case &c : *set) {
				Result r = run(c, s.codec, s.filter);
				sum.bytes += r.bytes;
				sum.write_seconds += r.write_seconds;
				sum.read_seconds += r.read_seconds;
				raw += c.data.size();
			}
		}
		double mib = double(raw) / 1048576.0;
		std::printf("| %s | %zu | %.0f | %.0f |\n", s.name, sum.bytes / 1024, mib / sum.write_seconds, mib / sum.read_seconds);
	}
	return 0;
}
