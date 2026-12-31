# imgpazer C++ library: tests and fixtures. The library links the binpazer C core.
CXX      ?= c++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2
SANFLAGS := -std=c++17 -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
# A checkout of https://github.com/wow-look-at-my/bin-file-fmt. The default is fetched when it is absent.
BINPAZER ?= ../deps/bin-file-fmt
CORE     := $(BINPAZER)/c/binpazer.c
CODEC    := $(BINPAZER)/c/binpazer_codec.c
INCLUDE  := -I$(BINPAZER)/c -I$(BINPAZER)/cpp
TESTDATA := ../testdata
HEADERS  := imgpazer.hpp fixture.hpp check.hpp content.hpp gbuffer.hpp
# Only the codec test links these. test_core proves that the library needs the core alone.
CODEC_LIBS ?= -lz -lzstd -llz4

.PHONY: test test-san fixtures bench clean
test: test_core test_codec bench_predict
	./test_core $(TESTDATA)
	./test_codec $(TESTDATA)
	./bench_predict 64 > /dev/null

test-san: test_core_san test_codec_san
	./test_core_san $(TESTDATA)
	./test_codec_san $(TESTDATA)

fixtures: gen
	mkdir -p $(TESTDATA)
	./gen $(TESTDATA)

$(CORE):
	git clone --depth 1 https://github.com/wow-look-at-my/bin-file-fmt $(BINPAZER)

test_core: test.cpp $(HEADERS) $(CORE)
	$(CXX) $(CXXFLAGS) $(INCLUDE) test.cpp $(CORE) -o $@

test_codec: test_codec.cpp $(HEADERS) $(CORE)
	$(CXX) $(CXXFLAGS) $(INCLUDE) test_codec.cpp $(CORE) $(CODEC) -o $@ $(CODEC_LIBS)

test_core_san: test.cpp $(HEADERS) $(CORE)
	$(CXX) $(SANFLAGS) $(INCLUDE) test.cpp $(CORE) -o $@

test_codec_san: test_codec.cpp $(HEADERS) $(CORE)
	$(CXX) $(SANFLAGS) $(INCLUDE) test_codec.cpp $(CORE) $(CODEC) -o $@ $(CODEC_LIBS)

gen: gen.cpp $(HEADERS) $(CORE)
	$(CXX) $(CXXFLAGS) $(INCLUDE) gen.cpp $(CORE) $(CODEC) -o $@ $(CODEC_LIBS)

# The compression benchmark. It prints the tables of the README.
BENCHFLAGS ?= -std=c++17 -O3 -march=native
bench: bench_predict
	./bench_predict

bench_predict: bench.cpp $(HEADERS) $(CORE)
	$(CXX) $(BENCHFLAGS) $(INCLUDE) bench.cpp $(CORE) $(CODEC) -o $@ $(CODEC_LIBS)

clean:
	rm -f test_core test_codec test_core_san test_codec_san gen bench_predict
