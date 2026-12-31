# reference-img-fmt -- developer notes

The reference-img-fmt image format (SPEC.md, the contract) with implementations that stay in step. README.md is the user story. This file is for work on the code.

## The invariant: every CPU implementation writes byte-identical output

C++ and Go write the same bytes for the same calls. `cpp/fixture.hpp` is the recipe of the shared fixtures. `cpp/gen.cpp` writes them to `testdata/`, and the Go tests build the same images from their own port of the recipe. Each suite compares its own writer with the files, so no CI step holds an assertion.

A change to writer bytes changes every writer and the fixtures in one commit: `make -C cpp fixtures`.

| Fixture | Written by | Checked how |
|---|---|---|
| each fixture with no language in its name | `cpp/gen.cpp` | each writer reproduces the bytes |
| `cpp-*.refimg` | `cpp/gen.cpp`, with the system codec libraries | Go decodes them |
| `go-*.refimg` | the Go tests, with `REFIMG_UPDATE_GOLDEN=1` | C++ decodes them |

Codec output depends on the encoder. The codec fixtures are decoded and never compared.

## Build and test

```sh
make -C cpp test        # test_core links binpazer.c alone, test_codec adds the codec libraries. It also runs a small bench.
make -C cpp test-san    # both suites under ASan and UBSan
make -C gpu test        # GLSL on llvmpipe in both GL dialects, then glslangValidator for Vulkan GLSL
cd go && go-toolchain   # never a bare `go` command, never piped
```

Packages on Ubuntu: `zlib1g-dev libzstd-dev liblz4-dev` for the codec suite, and `libegl1-mesa-dev libgles2-mesa-dev libgl1-mesa-dri glslang-tools` for the GPU suite.

## The binpazer dependency

- C++ and the GPU harness take the binpazer C core from a checkout of `wow-look-at-my/bin-file-fmt`. The Makefiles clone its default branch into `deps/` when `BINPAZER` names no other checkout.
- It is not a git submodule. This repository uses SHA-256 object names and bin-file-fmt uses SHA-1, and git cannot link the two.
- Go takes `github.com/wow-look-at-my/bin-file-fmt/go` through go-toolchain, with the branch marker on the `require` line.
- The core library must work with the binpazer core alone. `test_core` proves it: it links no codec library. Codec calls go through the `Codecs` hooks, and `binpazer_codecs()` is the function that names `binpazer_codec.c`.

## Parity

Anything one CPU implementation can express. The other one must. The reader of each accepts and rejects the same inputs: by case the reader-error cases of `cpp/test.cpp` are ported to Go case.

| Capability | C++ | Go |
|---|---|---|
| bit access | `read_bits` / `write_bits` / `copy_bits` | `ReadBits` / `WriteBits` / `CopyBits` |
| packing of a region | `Grid` | `Grid` |
| raw sample to number | `to_double` / `from_double` | `ToFloat64` / `FromFloat64` |
| directory codec | `build_directory` / `parse_directory` | `BuildDirectory` / `ParseDirectory` |
| predict filter | `predict_encode` / `predict_decode` / `predict_size` | `PredictEncode` / `PredictDecode` / `PredictSize` |
| rANS filter | `rans_encode` / `rans_decode` | `RansEncode` / `RansDecode` |

The GLSL library has the read path, the conversions (`refimg_to_float`, `refimg_from_float`, and the double forms), `refimg_encode_word`, and the rANS decoder `refimg_rans_stream`. It has no container code: the host finds the directory and passes its offset.

## Invariants worth knowing

- **The directory parser has a budget.** The regions of a directory do not overlap, so their sizes add up to the payload length at most. `DirectoryParser::spend` enforces it. Without it a small file can describe an unbounded number of records.
- **Every untrusted size is checked before an allocation.** A tile length is compared with the size that the directory implies. `max_alloc` bounds a tile, a layer and the directory.
- **A failed tile read leaves the reader usable.** The C++ reader clears the sticky error of the binpazer reader after it reports it.
- **The predict filter is part of the byte contract.** Each row takes the predictor with the lowest cost, with ties to the lowest id, so every writer selects the same one. `naive_predict` in `cpp/test.cpp` is a plain transcription of SPEC.md. The fast code must equal it. `sample-predict.refimg` pins the bytes across implementations.
- **The rANS filter is part of the byte contract too.** The predictor of each block and the frequency tables follow the rules of SPEC.md, so every writer gives the same streams. `naive_rans` in `cpp/test.cpp` is a plain transcription of the decoder of SPEC.md. It must read what the fast code writes. `sample-rans.refimg` pins the bytes across implementations.
- **A rANS stream reads nothing outside its block.** Prediction and contexts stop at the edge of a block, and after the first row a context uses the row above alone. That is what lets a shader decode one stream in each invocation, and what lets the C++ reader run several streams side by side. A change that reaches across a block breaks both.
- **The filter never costs space.** The filter flag is per tile, in the low bits of the tile table entry. With the automatic policy and a codec, a writer encodes each tile both ways and keeps the smaller block. A tie goes to no filter. `test_codec` fails when that gives a larger file than the codec alone on any content of `cpp/content.hpp` and `cpp/gbuffer.hpp`. When the gain on the noisy content drops. `make -C cpp bench` prints the README tables.
- **The caller clears unused bits.** `write_tile` and `WriteTile` store the bytes they get. Padding bits and `pad` channels that are not 0 survive in a plain tile. They are lost in a filtered one, so with the automatic policy the result depends on which block was smaller. A fix belongs in both writers at once.
- **A truncated file is an error.** The reader compares the input size with the file length of the header. Without that, a file that lost its index or its footer still reads.
- **Conversions are exact and shared.** Integer types round half away from zero, the small floats round to nearest even. The Go port keeps `math.Round(v * scale)` in one expression shape so no fused multiply-add changes a result.
- **The GLSL text is one dialect.** It has no implicit conversions, no `#version` and no buffer declaration, so it compiles as GLSL ES, desktop GLSL and Vulkan GLSL. A new function must keep all three green in `make -C gpu test`.
- **A shader trusts the file.** It cannot bound a read by the buffer length. The host checks an unknown file with a CPU reader first.

## Prose

`slopfix` rewrites comments and markdown on every write and CI runs the same check. Accept its output. Put a number that matters in code, a table or a code block.
