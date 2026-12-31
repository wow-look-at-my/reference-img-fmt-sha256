// A small test harness: each failed check prints its place and counts.
#ifndef IMGPAZER_CHECK_HPP
#define IMGPAZER_CHECK_HPP

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

inline int g_failures = 0;
inline int g_checks = 0;

#define CHECK(cond)                                                                 \
	do {                                                                            \
		++g_checks;                                                                 \
		if (!(cond)) {                                                              \
			std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
			++g_failures;                                                           \
		}                                                                           \
	} while (0)

#define CHECK_EQ(a, b)                                                                                 \
	do {                                                                                               \
		++g_checks;                                                                                    \
		auto va_ = (a);                                                                                \
		auto vb_ = (b);                                                                                \
		if (!(va_ == vb_)) {                                                                           \
			std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
			             static_cast<long long>(va_), static_cast<long long>(vb_));                    \
			++g_failures;                                                                              \
		}                                                                                              \
	} while (0)

inline std::vector<unsigned char> read_file(const std::string &path) {
	std::ifstream f(path, std::ios::binary);
	return std::vector<unsigned char>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

inline int finish_tests(const char *name) {
	if (g_failures) {
		std::fprintf(stderr, "%s: %d of %d checks FAILED\n", name, g_failures, g_checks);
		return 1;
	}
	std::printf("%s: %d checks passed\n", name, g_checks);
	return 0;
}

#endif // IMGPAZER_CHECK_HPP
