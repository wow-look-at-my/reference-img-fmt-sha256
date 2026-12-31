# imgpazer GLSL library: tests on a software GL implementation, and a Vulkan GLSL compile check.
# Needs the EGL and GLES development packages, Mesa llvmpipe, and glslangValidator.
CXX      ?= c++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2
BINPAZER ?= ../deps/bin-file-fmt
CORE     := $(BINPAZER)/c/binpazer.c
INCLUDE  := -I../cpp -I$(BINPAZER)/c -I$(BINPAZER)/cpp
TESTDATA := ../testdata
SHADERS  := decode encode convert fp64
GLSLANG  ?= glslangValidator

.PHONY: test vulkan-check clean
test: test_gpu vulkan-check
	./test_gpu . $(TESTDATA)

# Each test shader, and so the library, is also legal Vulkan GLSL.
vulkan-check:
	for s in $(SHADERS); do $(GLSLANG) -V --glsl-version 450 -I. -S comp -o /dev/null shaders/$$s.comp || exit 1; done

$(CORE):
	$(MAKE) -C ../cpp $(CORE)

test_gpu: test_gpu.cpp imgpazer.glsl ../cpp/imgpazer.hpp ../cpp/fixture.hpp ../cpp/check.hpp $(CORE)
	$(CXX) $(CXXFLAGS) $(INCLUDE) test_gpu.cpp $(CORE) -o $@ -lEGL -lGLESv2

clean:
	rm -f test_gpu
