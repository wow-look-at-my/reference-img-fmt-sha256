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
| compression | per tile: a filter that predicts each sample from its neighbors, then any codec binpazer has |
| attributes | named bytes, text and number arrays on the file and on each layer |

A layer with one `uint` channel of 1 bit is a mask at one bit per pixel.

## Compression

A codec such as zstd sees bytes. It does not know that a pixel looks like its neighbors, or that the low bits of a float are noise. The high bits are not. The **predict filter** tells it. Before the codec runs, the filter:

- takes each channel on its own, whatever the packing of the layer is,
- maps floats and signed samples to integers that keep the order of the values,
- replaces each sample with its difference from a prediction, with the best of several predictors for each row,
- splits the differences into byte planes, so the quiet high bytes sit together.

It is lossless. It works on every sample type and width. A writer turns it on when the tiles get a codec. A layer can turn it off.

File size with zstd, with and without the filter:

| Content, 1024 x 1024 | Raw KiB | zstd alone | predict + zstd | Smaller by |
The filter does not win on every tile. Flat data and channels that change together can pack better as plain bytes. So the choice is per tile: with a codec, the writer encodes each tile both ways and keeps the smaller block. The result is never larger than the codec alone.

A G-buffer of a ray-cast scene, in render target formats, with that per-tile choice:

| G-buffer target, 1920 x 1080 | Raw KiB | zstd alone | filter + zstd | Smaller by | lz4 alone | filter + lz4 |
|---|---:|---:|---:|---:|---:|---:|
| albedo: RGBA unorm 8 | 8100 | 923 | 838 | 9% | 1734 | 1677 |
| normal: RGB unorm 10, 2 unused | 8100 | 596 | 131 | 78% | 655 | 256 |
| normal, octahedral: RG snorm 16 | 8100 | 614 | 204 | 67% | 661 | 295 |
| depth: float 32 | 8100 | 529 | 210 | 60% | 683 | 268 |
| material: roughness, metal unorm 8 | 4050 | 705 | 471 | 33% | 1220 | 824 |
| motion: RG float 16 | 8100 | 132 | 98 | 26% | 224 | 191 |
| object id: uint 16 | 4050 | 9 | 7 | 25% | 32 | 26 |
| lighting: R11 G11 B10 ufloat | 8100 | 1048 | 931 | 11% | 1796 | 1757 |
| **all** | 56700 | 4561 | 2893 | 37% | 7007 | 5297 |

Content with noise in it, as a camera or a path tracer gives:

| Content, 1024 x 1024 | Raw KiB | zstd alone | filter + zstd | Smaller by |
|---|---:|---:|---:|---:|
| color: RGBA unorm 8 | 4096 | 2632 | 1219 | 54% |
| radiance: RGB float 16 | 6144 | 5133 | 2541 | 50% |
| depth: float 32 | 4096 | 3312 | 1599 | 52% |
| normal: XYZ snorm 16 | 6144 | 5832 | 4129 | 29% |
| object id: uint 20 | 2560 | 20 | 35 | -73% |
| mask: uint 1 | 128 | 13 | 16 | -17% |
| packed: RGB unorm 10, A uint 2 | 4096 | 3826 | 1402 | 63% |
| sensor: unorm 12 | 1536 | 1495 | 687 | 54% |
| mixed planar: float 16, unorm 4, uint 20 | 5120 | 1768 | 770 | 56% |
| **all** | 33920 | 24035 | 12400 | 48% |

The same content with each codec, and the speed of the C++ library on one core (`-O3 -march=native`, a 2.1 GHz Xeon):

| Codec | Alone KiB | With predict KiB | Write MiB/s alone | Write MiB/s predict | Read MiB/s alone | Read MiB/s predict |
|---|---:|---:|---:|---:|---:|---:|
| zstd | 24035 | 12400 | 321 | 178 | 821 | 173 |
| lz4 | 28315 | 16309 | 1139 | 259 | 3326 | 187 |
| deflate | 23041 | 12162 | 28 | 23 | 175 | 123 |

lz4 behind the filter gives a smaller file than zstd alone. Tiles are independent. A program can filter and compress them on several threads.

The content is synthetic: smooth structure, edges and noise from `cpp/content.hpp`. `make -C cpp bench` prints both tables. Speeds are for one core and depend on the machine: read them as a ratio. Flat data such as an id map or a mask is tiny with or without the filter. The codec alone does a little better there, so such a layer can set `filter = Filter::None`.
| object id: uint 20 | 2560 | 20 | 20 | 0% |
| mask: uint 1 | 128 | 13 | 13 | 0% |
| packed: RGB unorm 10, A uint 2 | 4096 | 3826 | 1402 | 63% |
| sensor: unorm 12 | 1536 | 1495 | 687 | 54% |
| mixed planar: float 16, unorm 4, uint 20 | 5120 | 1768 | 770 | 56% |
| **all** | 33920 | 24035 | 12383 | 48% |

The noisy content again with each codec, and the speed of the C++ library on one core (`-O3 -march=native`, a 2.1 GHz Xeon):

| Codec | Alone KiB | With filter KiB | Write MiB/s alone | Write MiB/s filter | Read MiB/s alone | Read MiB/s filter |
|---|---:|---:|---:|---:|---:|---:|
| zstd | 24035 | 12383 | 312 | 114 | 804 | 176 |
| lz4 | 28315 | 16305 | 1078 | 201 | 3155 | 183 |
| deflate | 23041 | 12155 | 28 | 12 | 177 | 126 |

lz4 behind the filter gives a smaller file than zstd alone. The write speed includes both encodings of each tile. A layer that sets `filter = Filter::Predict` skips the comparison and writes at about the speed of the codec. Tiles are independent. A program can filter and compress them on several threads.

By code in this repository: `cpp/gbuffer.hpp` renders the G-buffer and `cpp/content.hpp` makes the noisy content, both data sets are made. Neither is a capture from a real renderer. `make -C cpp bench` prints the tables. Speeds depend on the machine: read them as a ratio.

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

`Grid` gives the bit position of every sample, `to_double` and `from_double` convert a raw sample, and `write_tile` and `read_tile` move one tile at a time. Compile with `-I` for `bin-file-fmt/c` and `bin-file-fmt/cpp`, and link `binpazer.c`. A program that compresses also links `binpazer_codec.c` and passes `binpazer_codecs()` in its options:

```cpp
WriterOptions opt;
opt.codec = binpazer::codec::Zstd;            // the predict filter comes with it
opt.codec = binpazer::codec::Zstd;            // each tile takes the filter when it helps
opt.codecs = binpazer_codecs();
Writer w(file.writer(), img, opt, file.seeker());
```

Build with `-O3`. The filter is plain loops that the compiler turns into vector code at that level.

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
opt := &imgpazer.WriterOptions{Codec: binpazer.CodecZstd}  // the predict filter comes with it
opt := &imgpazer.WriterOptions{Codec: binpazer.CodecZstd}  // each tile takes the filter when it helps
w, _ := imgpazer.NewWriter(f, img, opt)          // f is an io.Writer, and an io.Seeker when it can be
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
make -C cpp bench       # size and speed of the predict filter with each codec
cd go && go-toolchain   # vet, tests, coverage gate
```

The C++ and GPU targets fetch `bin-file-fmt` into `deps/` when it is absent. The GPU suite needs no GPU: it runs on a software GL through a surfaceless EGL context.
