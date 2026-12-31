# reference-img-fmt

**imgpazer** -- an image format in the spirit of OpenEXR, without its floor on sample formats. A file holds any number of named layers. A layer holds any number of named channels, and each channel selects its own type and its own width, down to a single bit.

See **[SPEC.md](./SPEC.md)** for the format. The file is a [binpazer](https://github.com/wow-look-at-my/bin-file-fmt) container, so every binpazer tool walks it.

## What a file holds

| Thing | Freedom |
|---|---|
| layers | any count, each with a name, its own rectangle on the canvas, and its own attributes |
| channels | any count per layer, each with a name, a type and a width |
| sample widths | 1 to 64 bits for the integer and normalized types |
| packing | interleaved pixels or one plane per channel, bit-exact with no byte floor |
| sparse data | a layer is a grid of tiles, and a tile that is absent reads as a fill value |
| compression | per tile, with every codec binpazer has |
| attributes | named bytes, text and number arrays on the file and on each layer |

A layer with one `uint` channel of 1 bit is a mask at one bit per pixel.

## Implementations

The libraries do no file IO. The caller gives the bytes or the IO callbacks.

| Dir | Language | Test |
|---|---|---|
| [`cpp/`](./cpp) | C++17, header-only over the binpazer C core | `make -C cpp test` |
| [`gpu/`](./gpu) | GLSL: ES 3.10, desktop 4.30, and Vulkan | `make -C gpu test` |
| [`go/`](./go) | pure Go | `go-toolchain` (in `go/`) |

All CPU implementations write byte-identical files. Each one checks its writer against the shared fixtures in [`testdata/`](./testdata), which the C++ generator writes. Compressed tiles are the exception, as in binpazer: a codec id names a format to decode, not one encoder. Each implementation decodes the compressed files that the other one wrote.

## C++

```cpp
#include "imgpazer.hpp"
using namespace imgpazer;

Image img;
img.width = 1920;
img.height = 1080;
Layer color;
color.name = "color";
color.width = 1920;
color.height = 1080;
color.tile_width = color.tile_height = 256;
color.channels = {{"R", SampleType::Float, 16}, {"G", SampleType::Float, 16}, {"B", SampleType::Float, 16},
                  {"coverage", SampleType::UNorm, 4}, {"id", SampleType::UInt, 20}};
img.layers = {color};

MemoryFile file;
Writer w(file.writer(), img, {}, file.seeker());
w.write_layer(0, pixels.data(), pixels.size(), /*sparse=*/true);
w.finish();                                   // file.bytes is the file

Reader r(file.bytes.data(), file.bytes.size());
std::vector<uint8_t> data;
r.read_layer(0, data);
Grid g(r.image().layers[0], 1920, 1080);
double red = to_double(r.image().layers[0].channels[0], g.get(data.data(), 0, x, y));
```

`Grid` gives the bit position of every sample, `to_double` and `from_double` convert a raw sample, and `write_tile` and `read_tile` move one tile at a time. Compile with `-I` for `bin-file-fmt/c` and `bin-file-fmt/cpp`, and link `binpazer.c`. A program that compresses also links `binpazer_codec.c` and passes `binpazer_codecs()` in its options.

## GPU

`gpu/imgpazer.glsl` reads a file through an array of 32-bit words. Upload the file as it is, define one macro, and paste the library into the shader:

```glsl
layout(std430, binding = 0) readonly buffer File { uint words[]; } file;
#define IPZ_WORD(i) file.words[i]
#include "imgpazer.glsl"

IpzImage   img = ipz_open(directory_offset / 4u);   // Reader::directory_offset()
IpzLayer   L   = ipz_layer(img, 0u);
IpzChannel C   = ipz_channel(L, 3u);
uvec2 raw;                                           // low word, high word
uint status = ipz_sample(L, C, pixel, raw);
float value = ipz_to_float(C, raw);
```

With `IPZ_ENCODE`, `ipz_encode_word` builds one word of tile data per invocation, so a compute shader writes a tile with no data race. The host first writes the file with the tiles present and zero, then the shader fills them. `IPZ_FP64` adds the double conversions.

A shader reads tiles that have no Compression Envelope. It reports any other tile with a status code and never guesses.

## Go

```go
w, _ := imgpazer.NewWriter(f, img, nil)          // f is an io.Writer, and an io.Seeker when it can be
w.WriteLayer(0, pixels, true)
w.Finish()

r, _ := imgpazer.NewReader(ra, size, nil)        // an io.ReaderAt: a file, an mmap, a bytes.Reader
data, _ := r.ReadLayer(0)
g := imgpazer.NewGrid(&r.Image().Layers[0], 1920, 1080)
red := imgpazer.ToFloat64(r.Image().Layers[0].Channels[0], g.Get(data, 0, x, y))
```

## Tests

```sh
make -C cpp test        # core suite, then the codec suite
make -C cpp test-san    # the same suites under ASan and UBSan
make -C gpu test        # GLSL on Mesa llvmpipe, and the Vulkan GLSL compile check
cd go && go-toolchain   # vet, tests, coverage gate
```

The C++ and GPU targets fetch `bin-file-fmt` into `deps/` when it is absent. The GPU suite needs no GPU: it runs on a software GL through a surfaceless EGL context.
