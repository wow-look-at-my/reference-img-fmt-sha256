# reference-img-fmt

**reference-img-fmt** -- an image format in the spirit of OpenEXR, without its floor on sample formats. A file holds any number of named layers. A layer holds any number of named channels, and each channel selects its own type and its own width, down to a single bit.

See **[SPEC.md](./SPEC.md)** for the format. The file is a [binpazer](https://github.com/wow-look-at-my/bin-file-fmt) container, so every binpazer tool walks it.

## What a file holds

| Thing | Freedom |
|---|---|
| layers | any count, each with a name, its own rectangle on the canvas, and its own attributes |
| channels | any count per layer, each with a name, a type and a width |
| sample widths | 1 to 64 bits for the integer and normalized types |
| packing | interleaved pixels or one plane per channel, bit-exact with no byte floor |
| sparse data | a layer is a grid of tiles, and a tile that is absent reads as a fill value |
| compression | per tile, the smallest of: a predict filter in front of any codec binpazer has, or a rANS coding that a compute shader decodes |
| attributes | named bytes, text and number arrays on the file and on each layer |

A layer with one `uint` channel of 1 bit is a mask at one bit per pixel.

## Compression

A codec such as zstd sees bytes. It does not know that a pixel looks like its neighbors, or that the low bits of a float are noise. The high bits are not. The format has filters that know. Both are lossless, and both work on every sample type and width.

The **predict filter** runs in front of a codec. Before the codec sees a tile, the filter:

- takes each channel on its own, whatever the packing of the layer is,
- maps floats and signed samples to integers that keep the order of the values,
- replaces each sample with its difference from a prediction, with the best of several predictors for each row,
- splits the differences into byte planes, so the quiet high bytes sit together.

The **rANS filter** is a compression of its own and needs no codec. It predicts each sample the same way. Then it codes the result with a static rANS coder, and the tables of the coder follow the neighbors of each sample. The filter cuts a tile into small blocks that decode on their own. A reader can therefore decode them side by side, and a compute shader decodes one block of one channel in each invocation.

No coding wins on every tile. Flat data packs best as plain bytes in a codec, and regular data can favor the predict filter. So the choice is per tile: with a codec, the writer makes each candidate and keeps the smallest block. The result is never larger than the codec alone.

A G-buffer of a ray-cast scene, in render target formats. "Automatic" is that per-tile choice with zstd as the codec:

| G-buffer target, 1920 x 1080 | Raw KiB | zstd alone | predict + zstd | rANS | Automatic | Smaller than zstd alone |
|---|---:|---:|---:|---:|---:|---:|
| albedo: RGBA unorm 8 | 8100 | 923 | 869 | 662 | 619 | 33% |
| normal: RGB unorm 10, 2 unused | 8100 | 596 | 132 | 162 | 131 | 78% |
| normal, octahedral: RG snorm 16 | 8100 | 614 | 205 | 251 | 204 | 67% |
| depth: float 32 | 8100 | 529 | 210 | 272 | 210 | 60% |
| material: roughness, metal unorm 8 | 4050 | 705 | 471 | 416 | 412 | 42% |
| motion: RG float 16 | 8100 | 132 | 98 | 130 | 98 | 26% |
| object id: uint 16 | 4050 | 9 | 7 | 11 | 7 | 25% |
| lighting: R11 G11 B10 ufloat | 8100 | 1048 | 956 | 742 | 710 | 32% |
| **all** | 56700 | 4561 | 2952 | 2650 | 2394 | 48% |

Content with noise in it, as a camera or a path tracer gives:

<<<<<<< HEAD
| Content, 1024 x 1024 | Raw KiB | zstd alone | filter + zstd | Smaller by |
|---|---:|---:|---:|---:|
| color: RGBA unorm 8 | 4096 | 2632 | 1219 | 54% |
| radiance: RGB float 16 | 6144 | 5133 | 2541 | 50% |
| depth: float 32 | 4096 | 3312 | 1599 | 52% |
| normal: XYZ snorm 16 | 6144 | 5832 | 4129 | 29% |
| object id: uint 20 | 2560 | 20 | 20 | 0% |
| mask: uint 1 | 128 | 13 | 13 | 0% |
| packed: RGB unorm 10, A uint 2 | 4096 | 3826 | 1402 | 63% |
| sensor: unorm 12 | 1536 | 1495 | 687 | 54% |
| mixed planar: float 16, unorm 4, uint 20 | 5120 | 1768 | 770 | 56% |
| **all** | 33920 | 24035 | 12383 | 48% |

The noisy content with each codec, and the speed of the C++ library on one core (`-O3 -march=native`, a 2.1 GHz Xeon):

| Codec | Alone KiB | With filter KiB | Write MiB/s alone | Write MiB/s filter | Read MiB/s alone | Read MiB/s filter |
=======
| Noisy content, 1024 x 1024 | Raw KiB | zstd alone | predict + zstd | rANS | Automatic | Smaller than zstd alone |
>>>>>>> origin/master
|---|---:|---:|---:|---:|---:|---:|
| color: RGBA unorm 8 | 4096 | 2632 | 1219 | 1005 | 1005 | 62% |
| radiance: RGB float 16 | 6144 | 5133 | 2541 | 2524 | 2524 | 51% |
| depth: float 32 | 4096 | 3312 | 1599 | 1549 | 1549 | 53% |
| normal: XYZ snorm 16 | 6144 | 5832 | 4129 | 3853 | 3853 | 34% |
| object id: uint 20 | 2560 | 20 | 35 | 27 | 20 | 0% |
| mask: uint 1 | 128 | 13 | 16 | 12 | 12 | 6% |
| packed: RGB unorm 10, A uint 2 | 4096 | 3826 | 1402 | 1218 | 1218 | 68% |
| sensor: unorm 12 | 1536 | 1495 | 687 | 681 | 681 | 54% |
| mixed planar: float 16, unorm 4, uint 20 | 5120 | 1768 | 770 | 700 | 700 | 60% |
| **all** | 33920 | 24035 | 12400 | 11574 | 11567 | 52% |

<<<<<<< HEAD
lz4 behind the filter gives a smaller file than zstd alone. The write speed includes both encodings of each tile. A layer that sets `filter = Filter::Predict` skips the comparison and writes faster. Tiles are independent. A program can filter and compress them on several threads.
=======
Both sets together, with the speed of the C++ library on one core (`-O3 -march=native`, a 2.1 GHz Xeon):

| Coding | KiB | Write MiB/s | Read MiB/s |
|---|---:|---:|---:|
| zstd alone | 28597 | 505 | 1154 |
| lz4 alone | 35323 | 1352 | 3264 |
| predict + zstd | 15353 | 236 | 233 |
| predict + lz4 | 21760 | 319 | 259 |
| rANS | 14225 | 97 | 136 |
| automatic with zstd | 13962 | 60 | 172 |

The smaller codings cost speed. The automatic choice makes each candidate of each tile. It writes slowest. A layer that names its filter skips the comparison. The library runs on one core. Tiles are independent, and so are the blocks of a rANS tile.

A program can spread them over several threads.
>>>>>>> origin/master

The data is synthetic. `cpp/gbuffer.hpp` renders the G-buffer and `cpp/content.hpp` makes the noisy content. Neither is a capture from a real renderer. `make -C cpp bench` prints the tables. Speeds depend on the machine: read them as a ratio.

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
#include "refimg.hpp"
using namespace refimg;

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
opt.codec = binpazer::codec::Zstd;            // each tile takes the filter when it helps
opt.codecs = binpazer_codecs();
Writer w(file.writer(), img, opt, file.seeker());
```

A layer can name its coding in place of that choice. The rANS filter needs no codec library:

```cpp
color.filter = Filter::Rans;                  // rANS tiles: no codec, and a compute shader decodes them
```

Build with `-O3`. The filters are plain loops that the compiler turns into vector code at that level.

## GPU

`gpu/refimg.glsl` reads a file through an array of 32-bit words. Upload the file as it is, define one macro, and paste the library into the shader:

```glsl
layout(std430, binding = 0) readonly buffer File { uint words[]; } file;
#define REFIMG_WORD(i) file.words[i]
#include "refimg.glsl"

RefimgImage   img = refimg_open(directory_offset / 4u);   // Reader::directory_offset()
RefimgLayer   L   = refimg_layer(img, 0u);
RefimgChannel C   = refimg_channel(L, 3u);
uvec2 raw;                                           // low word, high word
uint status = refimg_sample(L, C, pixel, raw);
float value = refimg_to_float(C, raw);
```

With `REFIMG_ENCODE`, `refimg_encode_word` builds one word of tile data per invocation, so a compute shader writes a tile with no data race. The host first writes the file with the tiles present and zero, then the shader fills them. `REFIMG_FP64` adds the double conversions.

A shader samples in place a tile that has no filter and no Compression Envelope. It reports any other tile with a status code and never guesses.

A shader also decodes compressed tiles. With `REFIMG_RANS`, a compute shader reads a tile that has the rANS filter. Each block of each channel is one stream, and one invocation decodes one stream. The samples go to a function of yours, so they land in your own texture or buffer:

```glsl
#define REFIMG_RANS
#include "refimg.glsl"

void refimg_store(uint channel, ivec2 pixel, uvec2 raw) {       // yours: called once for each sample
    imageStore(target, pixel, vec4(refimg_to_float(C, raw)));
}

RefimgTile T = refimg_rans_tile(L, tile);                        // a tile of 64 x 64 blocks
uint status  = refimg_rans_stream(L, C, T, gl_GlobalInvocationID.xy);   // one block of channel C
```

Dispatch one invocation for each block that `refimg_rans_blocks(T)` counts, for each channel.

## Go

```go
opt := &refimg.WriterOptions{Codec: binpazer.CodecZstd}  // each tile takes the filter when it helps
w, _ := refimg.NewWriter(f, img, opt)          // f is an io.Writer, and an io.Seeker when it can be
w.WriteLayer(0, pixels, true)
w.Finish()

r, _ := refimg.NewReader(ra, size, nil)        // an io.ReaderAt: a file, an mmap, a bytes.Reader
data, _ := r.ReadLayer(0)
g := refimg.NewGrid(&r.Image().Layers[0], 1920, 1080)
red := refimg.ToFloat64(r.Image().Layers[0].Channels[0], g.Get(data, 0, x, y))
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
