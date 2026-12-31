# reference-img-fmt -- a layered image format with free sample formats

reference-img-fmt stores an image as named layers of named channels. Each channel selects its own sample type and its own bit width. A layer covers any rectangle of the canvas, and a layer can leave tiles out.

A reference-img-fmt file is a [binpazer](https://github.com/wow-look-at-my/bin-file-fmt/blob/master/SPEC.md) file. binpazer gives the file header, the block walk, the checksums, the compression and the index. This document defines the image blocks and nothing else.

_Headings in this document are unnumbered on purpose. Refer to a section by its name._

## Design goals

- **No floor on the sample size.** A channel holds any width from one bit up to a full machine word. A mask does not pay for a half float.
- **Layers are independent.** Each layer has its own rectangle, its own tile grid, its own channel list and its own packing.
- **Sparse by construction.** A layer stores only the tiles that a writer gives it. An absent tile reads as a fill value.
- **Compression that knows it holds pixels.** One filter predicts each sample from its neighbors and sorts the result by bit significance before a general codec runs. A second filter codes the predicted samples itself, in small blocks that decode on their own. A compute shader can decode those blocks. 238
- **A GPU reads the file as it is.** Every record is a fixed size and every field sits on a word boundary. A shader finds a sample with integer arithmetic on the file bytes.
- **One container for the org.** The file is a normal binpazer file. Every binpazer tool walks it, lists it and validates its blocks.

## Conventions

The conventions of binpazer apply: little-endian integers, natural alignment, the `u8` to `u64`, `i32` and `string` types. This document adds the terms below.

| Term | Meaning |
|---|---|
| canvas | the rectangle `[0, width) x [0, height)` that the image shows |
| layer | a named grid of pixels at a position on the canvas |
| channel | one named component of each pixel of a layer |
| sample | the value of one channel at one pixel |
| raw sample | the bits of a sample as an unsigned integer |
| tile | a rectangle of a layer whose samples are stored together in one block |
| directory offset | a byte offset from the start of the Image Directory payload |

The x axis goes right and the y axis goes down. The top left pixel of the canvas is `(0, 0)`.

## File layout

```
+-------------------------------+
| binpazer file header          |
+-------------------------------+
| Block: Block Type Table       |  names the two image block types
+-------------------------------+
| Block: Image Tile             |  one per stored tile
| Block: Image Tile             |
| ...                           |
+-------------------------------+
| Block: Image Directory        |  exactly one
+-------------------------------+
| Block: Block Index            |  recommended
+-------------------------------+
| binpazer footer               |  recommended
+-------------------------------+
```

The Image Directory holds absolute file offsets of the tile blocks. A writer that streams therefore writes the tiles first and the directory after them. A reader finds the directory through the Block Index, or it walks the blocks.

A file can hold other block types too. A reader of this format ignores an unknown block by the rules of binpazer.

The recommended file name extension is `.refimg`.

## Block types

GUIDs of this format live in the namespace `72656669-6d67-0000-0000-*`. The leading bytes spell `refimg` in a hex dump. Other programs MUST NOT mint GUIDs in this namespace.

| GUID | Name in the Block Type Table | Block |
|---|---|---|
| `72656669-6d67-0000-0000-000000000001` | `ImageDirectory` | [Image Directory](#image-directory) |
| `72656669-6d67-0000-0000-000000000002` | `ImageTile` | [Image Tile](#image-tile) |

The Block Type Table MUST list both GUIDs. The `type_id` of each is the choice of the writer.

| Rule | Image Directory | Image Tile |
|---|---|---|
| count per file | exactly one | zero or more |
| nesting | top level, not in a Group | top level, not in a Group |
| `critical` | set | set |
| `safe_to_copy` | clear | clear |
| `compressed` | clear | optional |
| `has_crc` | optional | optional |
| `large_mode` | clear | clear |

Both blocks stay in small mode. A tile that needs more than the small mode limit is too large: the writer selects a smaller tile size.

A reference-img-fmt file is not an appendable file.

## Image Directory

The directory describes the canvas, every layer, every channel, every tile and every attribute. It is one flat payload of fixed-size records that refer to each other by directory offset.

Rules for every directory offset:

- It is a multiple of 4. An offset of a tile table, or of a value with a 64-bit type, is a multiple of 8.
- The region that it names lies inside the payload.
- When the count of a record array is 0, the reader ignores the offset. A writer sets it to 0.
- No two regions overlap. Each byte of the payload belongs to at most one record array, table, name or value.

The last rule bounds the work of a reader. The sizes of all regions add up to the payload length at most, so a small directory cannot describe a large one.

### Header

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 2 | `version_major` | u16 | `1`. A reader refuses a larger value. |
| 2 | 2 | `version_minor` | u16 | `0`. A reader accepts a larger value. |
| 4 | 4 | `flags` | u32 | reserved, must be 0 |
| 8 | 4 | `width` | u32 | canvas width in pixels |
| 12 | 4 | `height` | u32 | canvas height in pixels |
| 16 | 4 | `layer_count` | u32 | number of Layer records |
| 20 | 4 | `layers_offset` | u32 | directory offset of the first Layer record |
| 24 | 4 | `attribute_count` | u32 | number of file Attribute records |
| 28 | 4 | `attributes_offset` | u32 | directory offset of the first file Attribute record |
| 32 | 2 | `layer_record_size` | u16 | `56` |
| 34 | 2 | `channel_record_size` | u16 | `24` |
| 36 | 2 | `attribute_record_size` | u16 | `16` |
| 38 | 2 | `reserved` | u16 | must be 0 |

The header is 40 bytes.

The three record sizes are the stride of each record array. A later minor version can add fields at the end of a record and raise its size. A reader steps by the stored size and ignores the bytes it does not know. A stored size below the value in this table is an error. Each size is a multiple of 8.

A canvas dimension can be 0.

### Name

A name is a binpazer `string`: a `u32` byte length, the UTF-8 bytes, and a `0x00` terminator. A record holds the directory offset of that string. A name offset of 0 means the empty name.

### Layer record

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 4 | `name_offset` | u32 | [name](#name) of the layer |
| 4 | 4 | `flags` | u32 | see below |
| 8 | 4 | `x` | i32 | canvas x of the left column of the layer |
| 12 | 4 | `y` | i32 | canvas y of the top row of the layer |
| 16 | 4 | `width` | u32 | layer width in pixels |
| 20 | 4 | `height` | u32 | layer height in pixels |
| 24 | 4 | `tile_width` | u32 | at least 1 |
| 28 | 4 | `tile_height` | u32 | at least 1 |
| 32 | 4 | `channel_count` | u32 | from 1 to 65535 |
| 36 | 4 | `channels_offset` | u32 | directory offset of the first Channel record |
| 40 | 4 | `tiles_offset` | u32 | directory offset of the [tile table](#tile-table) |
| 44 | 4 | `attribute_count` | u32 | number of layer Attribute records |
| 48 | 4 | `attributes_offset` | u32 | directory offset of the first layer Attribute record |
| 52 | 4 | `reserved` | u32 | must be 0 |

| Flag bit | Name | Meaning |
|---|---|---|
| 0 | `planar` | The tile data is [planar](#planar-packing). Clear means [interleaved](#interleaved-packing). |
| 1.. | reserved | must be 0; a reader ignores unknown bits |

The rectangle of a layer is free. It can lie inside the canvas, cross its edge, or lie outside it. A layer dimension can be 0, and such a layer has no tile.

Layer names are unique in a file. A `.` in a name is a plain character. Writers use it by convention to group layers, for example `light.diffuse`.

A layer that is not tiled uses its own width and height as the tile size. Its whole rectangle is then one tile. A tile size is never 0, also when the layer dimension is 0.

### Channel record

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 4 | `name_offset` | u32 | [name](#name) of the channel |
| 4 | 2 | `type` | u16 | [sample type](#sample-types) |
| 6 | 2 | `bits` | u16 | width of one sample in bits, from 1 to 64 |
| 8 | 4 | `flags` | u32 | see below |
| 12 | 4 | `reserved` | u32 | must be 0 |
| 16 | 8 | `fill` | u64 | raw sample of this channel in an absent tile |

| Flag bit | Name | Meaning |
|---|---|---|
| 0 | `srgb` | The sample is encoded with the sRGB transfer function. It applies to `unorm` only. |
| 1.. | reserved | must be 0; a reader ignores unknown bits |

The bits of `fill` above the width of the channel are 0.

The order of the Channel records is the order of the channels in the tile data. Names are unique among the channels of one layer. A `pad` channel is exempt, and its name is usually empty.

### Sample types

| `type` | Name | Legal `bits` | Value of a raw sample `r` of `n` bits |
|---|---|---|---|
| 0 | `pad` | 1 to 64 | none: the bits are unused |
| 1 | `uint` | 1 to 64 | `r` |
| 2 | `sint` | 1 to 64 | `r` as a two's complement integer of `n` bits |
| 3 | `unorm` | 1 to 64 | `r / (2^n - 1)` |
| 4 | `snorm` | 2 to 64 | `max(s / (2^(n-1) - 1), -1)`, with `s` the two's complement integer |
| 5 | `float` | 16, 32, 64 | IEEE 754 binary16, binary32 or binary64 |
| 6 | `ufloat` | 10, 11 | unsigned float, see below |

A `ufloat` sample has a 5-bit exponent `e` in its top bits and a mantissa `m` of `k = n - 5` bits below it. It has no sign bit. These are the 10-bit and 11-bit floats of the packed GPU formats.

```
e == 0           value = (m / 2^k) * 2^-14
0 < e < 31       value = (1 + m / 2^k) * 2^(e - 15)
e == 31, m == 0  value = +infinity
e == 31, m != 0  value = NaN
```

A writer sets the bits of a `pad` channel to 0, and its `fill` to 0. A reader ignores them. A `pad` channel is how a layer matches a packed format that has unused bits.

A reader that finds a type or a width outside this table refuses the file.

### Attribute record

An attribute is a named value that the format does not interpret. The header owns the file attributes, and each layer owns its own.

| Offset | Size | Field | Type | Notes |
|---|---|---|---|---|
| 0 | 4 | `name_offset` | u32 | [name](#name) of the attribute |
| 4 | 4 | `type` | u32 | value type, see below |
| 8 | 4 | `value_offset` | u32 | directory offset of the value bytes |
| 12 | 4 | `value_length` | u32 | size of the value in bytes |

| `type` | Name | Value |
|---|---|---|
| 0 | `bytes` | opaque bytes |
| 1 | `string` | UTF-8 text, no terminator |
| 2 | `u64` | array of `u64` |
| 3 | `i64` | array of `i64` |
| 4 | `f64` | array of IEEE 754 binary64 |

A value of a 64-bit type has a length that is a multiple of 8. Its count is the length divided by 8, so a single number is an array of one.

Attribute names are unique within their owner. A reader keeps an attribute whose type it does not know as opaque bytes.

### Tile table

The tile grid of a layer starts at the top left pixel of the layer.

```
tiles_x = ceil(width  / tile_width)
tiles_y = ceil(height / tile_height)
```

The tile table is an array of `tiles_x * tiles_y` entries of type `u64`. The entry of tile `(tx, ty)` is at index `ty * tiles_x + tx`.

| Entry | Meaning |
|---|---|
| 0 | The tile is absent. Each sample in it is the `fill` of its channel. |
| other | Bits 3 to 63 are the absolute file offset of the 8-byte header of an [Image Tile](#image-tile) block, with bits 0 to 2 of that offset as 0. A block starts on a multiple of 8, so the offset loses nothing. Bits 0 to 2 are the [filter](#tile-filters) of the tile: `0` none, `1` predict, `2` rANS. |

More than one entry can name the same block, in one layer or across layers. Each entry that names a block needs the data size that the block holds, with the filter of that entry.

```
offset = entry with bits 0 to 2 cleared
filter = entry mod 8
```

An entry with a filter and an offset of 0 is not legal.

## Image Tile

The logical payload of an Image Tile block is the tile data and nothing else. When the block is `compressed`, the logical payload is what the Compression Envelope decodes to.

A tile at an edge of the layer is clipped to the layer. Tile `(tx, ty)` covers these layer pixels:

```
x0 = tx * tile_width      x1 = min(x0 + tile_width,  width)
y0 = ty * tile_height     y1 = min(y0 + tile_height, height)
w  = x1 - x0              h  = y1 - y0
```

### Bit order

The tile data is a string of bits. Bit `k` of the data is bit `k mod 8` of byte `floor(k / 8)`, and bit 0 of a byte is its least significant bit.

A sample of `n` bits at bit position `p` holds bit `i` of its raw value at data bit `p + i`. A sample that starts on a byte boundary with a width of 8, 16, 32 or 64 bits is therefore a plain little-endian integer.

Each row of pixels starts on a byte boundary. The bits between the end of a row and the next byte boundary are padding. A writer sets padding to 0 and a reader ignores it.

### Interleaved packing

Each pixel is the samples of all channels, one after the other, in channel order. The rows follow each other from the top.

```
bits_per_pixel = sum of bits over all channels
row_bytes      = ceil(w * bits_per_pixel / 8)
data_size      = h * row_bytes
channel_shift  = sum of bits over the channels before this one

position of the sample of pixel (px, py) in the tile, in bits:
    8 * py * row_bytes + px * bits_per_pixel + channel_shift
```

The first channel sits in the lowest bits of the pixel. A layer with the channels `B`, `G`, `R` of 5, 6 and 5 bits is the 16-bit packed format with red in the top bits.

### Planar packing

Each channel has its own plane. The planes follow each other in channel order. A plane holds the rows of one channel from the top.

```
row_bytes(c)   = ceil(w * bits(c) / 8)
plane_size(c)  = h * row_bytes(c)
plane_start(c) = sum of plane_size over the channels before c
data_size      = sum of plane_size over all channels

position of the sample of pixel (px, py) in the tile, in bits:
    8 * (plane_start(c) + py * row_bytes(c)) + px * bits(c)
```

A `pad` channel has a plane like every other channel.

### Tile filters

A general codec sees a tile as bytes. It does not know that a pixel looks like its neighbors, that a sample has a width, or that the top bits of a sample change less than its low bits. A tile filter rewrites the tile data so that a codec finds that structure. The filter is lossless and it runs before the Compression Envelope:

```
write:  tile data  ->  filter  ->  codec of the envelope  ->  block payload
read:   block payload  ->  codec of the envelope  ->  inverse filter  ->  tile data
```

Each tile selects its own filter. Bits 0 to 2 of its [tile table](#tile-table) entry hold the choice, so a writer can filter the tiles that gain from it and leave the others alone. A tile with filter `0` stores the tile data as it is. A reader that finds a filter it does not know refuses the file.

The predict filter and the codec are independent choices. A filtered tile without an envelope is legal, and so is an envelope around tile data with no filter. The rANS filter is a compression of its own, so a writer gives a rANS tile no envelope. A reader decodes an envelope around a rANS tile all the same.

### Predict filter

Filter `1` stores each channel on its own. It replaces each sample with its difference from a prediction, and it splits the differences into byte planes.

The filtered data holds one section for each channel that is not `pad`, in channel order. A `pad` channel has no section, and its bits decode as 0.

```
n    = bits of the channel
full = floor(n / 8)
rem  = n mod 8

section:
    u8 predictor[h]                 one for each row: 0 none, 1 left, 2 up, 3 gradient
    plane 0 .. plane full-1         w * h bytes each
    top plane, when rem != 0        h rows of ceil(w * rem / 8) bytes

section_size  = h + full * w * h + (rem != 0 ? h * ceil(w * rem / 8) : 0)
filtered_size = sum of section_size over the channels that are not pad
```

Plane `k` holds bits `8k` to `8k + 7` of the coded sample of each pixel, one byte for each pixel, row after row from the top. The top plane holds the top `rem` bits of each coded sample as fields of `rem` bits. It follows [Bit order](#bit-order), and each of its rows starts on a byte boundary.

The coded sample of a pixel comes from its raw sample in four steps:

```
key      = order(raw)
pred     = predict(a, b, c)
residual = (key - pred) mod 2^n
coded    = zigzag(residual)
```

`order` maps the raw sample to an integer that grows with the value of the sample, so that close values give small differences:

```
float           raw with the top bit set       ->  all n bits of raw inverted
                raw with the top bit clear     ->  raw with the top bit set
sint, snorm     raw xor 2^(n-1)
other types     raw
```

`a`, `b` and `c` are the keys of the pixels to the left, above, and above to the left, in the same tile. At an edge of the tile they are:

```
first row, first column     a = b = c = 0
first row, other columns    b = c = a
first column, other rows    a = c = b
```

The predictors work on keys as unsigned integers:

```
none        pred = 0
left        pred = a
up          pred = b
gradient    pred = min(a, b)             when c >= max(a, b)
            pred = max(a, b)             when c <= min(a, b)
            pred = (a + b - c) mod 2^n   in each other case
```

`zigzag` reads the residual as a two's complement integer `s` of `n` bits and moves its sign to the low bit, so a residual near zero in either direction has zero top bits:

```
s >= 0      coded = 2 * s
s <  0      coded = -2 * s - 1
```

A reader inverts the four steps for each pixel, row after row. A reader refuses a section that holds a predictor outside the list.

Each row of each section selects its own predictor, so the filter follows the content as it changes down the tile. Every selection decodes to the same samples, so the choice is the business of the writer.

### rANS filter

Filter `2` is a compression of its own. It predicts each sample as the predict filter does, and it codes the result with a static rANS coder. A tile with this filter needs no codec.

The filter cuts the tile into square blocks. Each block of each channel is one stream. A stream reads no sample outside its block. A reader can decode the streams in any order, and many at a time. A compute shader can decode one stream in each invocation.

```
block_side = 64
blocks_x   = ceil(w / block_side)
blocks_y   = ceil(h / block_side)
blocks     = blocks_x * blocks_y
block b    is at column (b mod blocks_x), row floor(b / blocks_x), of the grid of blocks
coded      = the count of channels that are not pad
```

A block at the right edge or the bottom edge of the tile is smaller than `block_side`.

The filtered data starts with one offset for each channel that is not `pad`, in channel order. The sections follow in the same order, with no gap between them. A `pad` channel has no section, and its bits decode as 0.

```
filtered data:
    u32 section_offset[coded]       from the start of the filtered data
    section 0 .. section coded-1    section_offset[0] = 4 * coded

section:
    u32 stream_offset[blocks + 1]   from the start of the section
    table 0 .. table 15
    stream 0 .. stream blocks-1

table:
    u16 count                       0 for a table that no sample uses
    u16 end[count]                  end[s] = the sum of the frequencies of tokens 0 .. s
                                    end[count-1] = 2048

stream:
    u32 x                           the state at the start
    u16 word[]                      the words that the decoder takes, in order
    u16 raw[]                       the raw bits of the stream, from the end of the stream toward its front
```

`stream_offset[0]` is the end of the tables. `stream_offset[b + 1]` is the end of stream `b`, and `stream_offset[blocks]` is the length of the section. Each offset is even, so each `u16` and each `u32` of the filter sits on an even offset of the tile data.

A decoder holds one state `x` for each stream, an unsigned integer of 32 bits. Operations read from the stream:

```
take_word()    the next u16 of the stream
renorm()       if x < 2^15:  x = x * 2^16 + take_word()

bits(k)        for 1 <= k <= 11
    slot = x mod 2048
    v    = floor(slot / 2^(11-k))
    x    = floor(x / 2048) * 2^(11-k) + slot mod 2^(11-k)
    renorm()
    gives v

token(table)
    slot = x mod 2048
    s    = the token with start(s) <= slot < end[s]
           start(0) = 0, start(s) = end[s-1]
    x    = (end[s] - start(s)) * floor(x / 2048) + slot - start(s)
    renorm()
    gives s

raw(m)         the next m bits of the raw bits of the stream, lowest bit first
```

The raw bits of a stream are one string of bits. They do not pass through the state. The string starts in the last `u16` of the stream and grows toward the front:

```
bit i of the string = bit (i mod 16) of the u16 at stream_end - 2 * (floor(i / 16) + 1)
raw words           = ceil(total raw bits / 16)
```

The bits of the last raw word that the string does not use are 0.

A stream holds the predictor of its block, then the coded samples of the block, row after row from the top:

```
predictor = bits(2)                 0 none, 1 left, 2 up, 3 gradient
for each pixel of the block:
    t = token(table[context])
    coded = t                                   when t < 16
    coded = (2 + t mod 2) * 2^(n-1) + raw(n-1)  otherwise, with n = 4 + floor((t - 16) / 2)
```

The context of a pixel comes from the tokens of its neighbors in the same block:

```
first row of the block:
    c   = the token of the pixel to the left, or 0 at the first pixel
other rows:
    u   = the token of the pixel above
    ul  = the token of the pixel above to the left, or u in the first column of the block
    ur  = the token of the pixel above to the right, or u in the last column of the block
    c   = max(u, floor((ul + ur + 1) / 2))
context = floor(c / 2)                      when c < 8
context = min(15, 4 + floor((c - 8) / 4))   otherwise
```

After the first row, no token of the same row takes part. A decoder therefore knows each context of a row before it reads the first token of that row.

After the last pixel, `x` equals `2^15`. The words that `take_word()` gave end where the raw words start, so the stream has no byte that the decoder did not use.

A coded sample turns into a raw sample as in the [predict filter](#predict-filter), with the block in the place of the tile:

```
predictor    the predictor of the stream, for each row of the block
a, b, c      keys of pixels of the same block
edge rules   apply at the first row and the first column of the block
```

The tables of a section serve each stream of the section. A channel of `n` bits has a limit on the tokens of its tables, so that a coded sample always fits the channel:

```
count <= 2^n        when n < 4
count <= 2n + 8     otherwise
```

A writer builds a stream backward. It starts with `x = 2^15`. It takes the steps of the decoder from the last to the first. A token `s` is a step with `start(s)` and `freq = end[s] - start(s)`. A call `bits(k)` that gives `v` is a step with `freq = 2^(11-k)` and `start = v * freq`.

```
step with start and freq:
    if x >= freq * 2^20:  put_word(x mod 2^16)    x = floor(x / 2^16)
    x = floor(x / freq) * 2048 + x mod freq + start
```

The last `x` is the state at the start of the stream. The words follow it in the reverse of the order in which the writer put them. The raw words follow those, and the raw word with bit 0 of the string is the last `u16` of the stream.

A reader refuses a tile when:

- an offset does not match the layout above,
- a table has a `count` over the limit, an `end` below the one before it, or a last `end` that is not 2048,
- a stream takes a token from a table with a `count` of 0,
- a stream runs out of words or of raw bits, or does not end as above,
- an unused bit of the last raw word is not 0.

### Size

The logical payload length of a tile block is fixed by the layer, the size of the tile and the filter of the tile. It equals `data_size` when the tile has no filter, and `filtered_size` when the tile has the predict filter. This holds for every tile table entry that names the block. `data_size` and `filtered_size` are less than `2^32`.

A tile with the rANS filter has no fixed length. Its offsets give its layout, and its length is less than `2^32`. Each entry that names its block needs the same tile size and the same list of channels that are not `pad`.

## Reader algorithm

1. Open the file as a binpazer file. Stop if the Block Type Table does not list the Image Directory GUID.
2. Find the Image Directory block. Use the Block Index when the file has one. Walk the top-level blocks when it does not.
3. Check `version_major`, then the three record sizes.
4. Read the Layer records, the Channel records, the Attribute records and the names. Check each offset and each count against the payload length before any allocation.
5. To read a tile, take its entry from the tile table. An entry of 0 gives the fill. For any other entry, split it into the offset and the filter. Read the block at that offset, check that its type is Image Tile, decode the envelope when the block is `compressed`, and check the length against the [size](#size) that the layer and the filter imply. Then invert the filter.
6. Find each sample with the formula of the packing of the layer.

A reader MUST ignore reserved fields and unknown flag bits.

## Writer rules

- List both image GUIDs in the Block Type Table.
- Write each tile as one Image Tile block and record the offset of its header.
- Write one Image Directory block. Set `critical` on it.
- Write the Block Index and the footer, so a reader finds the directory with one seek.
- Set padding bits, `pad` channels and reserved fields to 0.
- Leave the directory uncompressed. A program can then map it and a shader can read it.
- With a codec, encode each tile with each filter and with none, and keep the smallest block. Each filter gains a lot on some image data and loses on other data, and a writer cannot know which before it tries.
- Leave a tile without a filter and without an envelope when a shader must sample it in place or write it.
- Use the rANS filter for a tile that a shader decodes.

### Canonical layout

The format lets a writer place the tiles and the parts of the directory in any order. The implementations in this repository all use the layout below, so they write byte-identical files for the same input.

File:

1. The Block Type Table lists `ImageDirectory` with `type_id` 1, then `ImageTile` with `type_id` 2.
2. The tile blocks follow in the order in which the caller gives the tiles.
3. The Image Directory block follows the last tile.
4. The Block Index lists every block. The footer ends the file.

Directory payload:

1. the header
2. the Layer records, in layer order
3. the file Attribute records
4. for each layer: its Channel records, then its Attribute records
5. for each layer that has tiles: its tile table
6. the names and the values, in this order: the name then the value of each file attribute, then for each layer its name, the names of its channels, and the name then the value of each of its attributes

Each record array and each tile table starts on a multiple of 8. Each name and each value starts on a multiple of 4, and a value of a 64-bit type on a multiple of 8. An empty array, an empty name and an empty value take no bytes and have the offset 0. All padding is `0x00`. The payload ends at the last byte of the last item.

Tile filter: a layer has a policy. With `none`, no tile has a filter. With `predict` or `rANS`, each tile has that filter. With the automatic policy, a writer that has no codec uses no filter. A writer that has a codec makes a block for each choice and keeps the smallest. On a tie the lower filter value wins.

```
choice     block payload                         length of the payload
none       an envelope around the tile data      16 + the bytes of the codec    stored codec: 16 + data_size
predict    an envelope around the filtered data  16 + the bytes of the codec    stored codec: 16 + filtered_size
rANS       the filtered data, with no envelope   the bytes of the filtered data
```

The 16 bytes are the header of the Compression Envelope. A rANS block has no envelope under any policy and any codec, and it needs no codec.

A writer makes no rANS block for a tile whose streams could pass the 32-bit offsets of the filter. With the automatic policy the other choices remain. With the `rANS` policy the writer refuses the tile.

```
samples = w * h * coded
worst   = 2 * data_size + 4 * samples + coded * (8 * blocks + 8192)
no rANS block when worst > 2^32 - 1
```

rANS filter:

Each block of each channel takes the predictor with the lowest cost, and the lowest number among equal costs. The cost is the sum of `bit_length` of the coded samples of the block. In a block of one row, each predictor but `none` equals `left`.

Each table comes from the counts of its tokens over the whole tile:

```
count[t]  = the samples of the channel with this context and token t
total     = the sum of count[t]
count     = 1 + the highest t with count[t] > 0, or 0 when total = 0
freq[t]   = 0                                         when count[t] = 0
freq[t]   = max(1, floor(count[t] * 2048 / total))    otherwise
spare     = 2048 - the sum of freq[t]
if spare > 0:     freq[m] = freq[m] + spare     m = the t with the highest count[t], the lowest such t
while spare < 0:  m = the t with the highest freq[t], the lowest such t
                  cut = min(-spare, freq[m] - 1)
                  freq[m] = freq[m] - cut       spare = spare + cut
```

A stream holds each word that its decoder takes, and no other word.

Predict filter:

Each row takes the predictor with the lowest cost, and the lowest number among equal costs. The cost of a predictor is the sum, over the pixels of the row, of the bit length of the coded sample.

```
bit_length(0) = 0
bit_length(v) = 1 + floor(log2(v))    for v > 0
```

## Validation

- The file is a valid binpazer file, and it is not appendable.
- The Block Type Table lists both image GUIDs.
- Exactly one Image Directory block exists. It is at the top level, and it is not `compressed` and not in `large_mode`.
- `version_major` is `1`. Each record size is at least the size in this document and is a multiple of 8.
- Each directory offset obeys the rules of [Image Directory](#image-directory), and no two regions overlap.
- Each name is a whole binpazer `string` inside the payload, and it is valid UTF-8.
- Layer names are unique. Channel names are unique in their layer, apart from `pad` channels. Attribute names are unique in their owner.
- `tile_width` and `tile_height` are at least 1. `channel_count` is from 1 to 65535.
- Each channel has a type and a width from [Sample types](#sample-types). Its `fill` has no bit above its width. The `fill` of a `pad` channel is 0.
- A value of a 64-bit attribute type has a length that is a multiple of 8.
- Each tile table entry is 0, or it is the offset of a top-level Image Tile block that is not in `large_mode`.
- The filter bits of each tile table entry hold a value from the tile table section.
- The logical payload length of each tile block equals the [size](#size) that every entry that names it implies.
- In a tile with the predict filter, each predictor of each section is in the list.
- A tile with the rANS filter passes each check that the [rANS filter](#rans-filter) section lists.
- Reserved fields and reserved flag bits are 0.
- Padding bits and the bits of `pad` channels are 0.

## GPU access

A shader reads a file through an array of 32-bit words. Word `i` holds file bytes `4i` to `4i + 3` in little-endian order, so data bit `k` of a tile is bit `k mod 32` of word `floor(k / 32)` counted from the first word of the tile.

The format keeps this path free of byte work:

- A block payload starts on a multiple of 8, so the directory and each tile start on a word boundary.
- Each directory field is a whole number of 16-bit or 32-bit units at an aligned offset.
- Record arrays have a fixed stride. No name has to be read to find a sample.

A shader cannot run a general compression codec and cannot check a CRC, and the predict filter needs each pixel before the next one. A shader therefore samples in place only a tile with no filter and no envelope. It decodes a tile with the rANS filter and no envelope stream by stream, one stream in each invocation. A shader that writes tile data leaves `has_crc` clear on those tile blocks.

A host that wants a shader to write a file first writes the file with every tile present and zero. The shader then replaces the words of each tile payload. The bytes after the payload up to the next multiple of 8 are block padding and stay 0.

## Example

A file with a canvas of 4 by 2 pixels and one layer `mask`. The layer has one channel `m` of type `uint` and a width of 1 bit, it is not tiled, and its pixels are:

```
row 0:  1 0 1 1
row 1:  0 1 0 0
```

Tile data, 2 bytes, one row per byte:

```
0D 02
```

Row 0 packs to `0b1101` because pixel 0 is bit 0. The writer is `reference-img-fmt` with the writer GUID `72656669-6d67-0000-0000-000000000000`, and no block has a CRC.

| Offset | Size | Region | Detail |
|---|---|---|---|
| 0 | 80 | binpazer file header | `writer_name` = `reference-img-fmt`, `first_block_offset` = 80 |
| 80 | 136 | Block Type Table block | three entries: the table itself, `ImageDirectory` = 1, `ImageTile` = 2 |
| 216 | 8 | tile block header | `type_id` = 2, `flags` = `critical`, `length` = 2 |
| 224 | 2 | tile data | `0D 02` |
| 226 | 6 | padding | zero, to offset 232 |
| 232 | 8 | directory block header | `type_id` = 1, `flags` = `critical`, `length` = 146 |
| 240 | 40 | directory header | 4 by 2 canvas, one layer at directory offset 40 |
| 280 | 56 | Layer record | name at 128, one channel at 96, tile table at 120 |
| 336 | 24 | Channel record | name at 140, `uint`, 1 bit |
| 360 | 8 | tile table | one entry: `216` |
| 368 | 9 | name `mask` | `04 00 00 00` + `mask` + `00` |
| 377 | 3 | padding | zero, to directory offset 140 |
| 380 | 6 | name `m` | `01 00 00 00` + `m` + `00` |
| 386 | 6 | padding | zero, to offset 392 |
| 392 | 48 | Block Index block | one entry for the tile block, one for the directory block |
| 440 | 16 | footer | `index_block_offset` = 392, then `rezapnib` |
| 456 | -- | end | `= file_length` |

The tile block header is `02 00 01 00 02 00 00 00`, and the directory block header is `01 00 01 00 92 00 00 00`.

The file is `testdata/example.refimg` in this repository.
