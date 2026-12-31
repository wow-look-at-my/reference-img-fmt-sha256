// Tests of the rANS filter.

package refimg

import (
	"bytes"
	"encoding/binary"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// naiveStream follows the stream operations of SPEC.md. It checks no bound.
type naiveStream struct {
	in   []byte
	at   uint64
	end  uint64
	used uint64
	x    uint64
}

func (s *naiveStream) takeWord() uint64 {
	v := binary.LittleEndian.Uint16(s.in[s.at:])
	s.at += 2
	return uint64(v)
}

func (s *naiveStream) renorm() {
	if s.x < 1<<15 {
		s.x = s.x*65536 + s.takeWord()
	}
}

func (s *naiveStream) bits(k uint) uint64 {
	slot, size := s.x%2048, uint64(1)<<(11-k)
	s.x = s.x/2048*size + slot%size
	s.renorm()
	return slot / size
}

// token reads with the table at an offset of the tile data.
func (s *naiveStream) token(table uint64) uint64 {
	end := func(t uint64) uint64 { return uint64(binary.LittleEndian.Uint16(s.in[table+2+2*t:])) }
	slot, start, t := s.x%2048, uint64(0), uint64(0)
	for end(t) <= slot {
		start = end(t)
		t++
	}
	s.x = (end(t)-start)*(s.x/2048) + slot - start
	s.renorm()
	return t
}

func (s *naiveStream) raw(m uint) uint64 {
	var v uint64
	for k := range m {
		word := binary.LittleEndian.Uint16(s.in[s.end-2*(s.used/16+1):])
		v |= uint64(word) >> (s.used % 16) & 1 << k
		s.used++
	}
	return v
}

// naiveRans is the decoder written from SPEC.md. It reads data that a writer made.
func naiveRans(t *testing.T, l *Layer, g *Grid, in []byte) []byte {
	t.Helper()
	u32 := func(at uint64) uint64 { return uint64(binary.LittleEndian.Uint32(in[at:])) }
	out := make([]byte, g.Size())
	w, h := uint64(g.Width()), uint64(g.Height())
	columns, rows := (w+63)/64, (h+63)/64
	coded := uint64(0)
	for ci, ch := range l.Channels {
		if ch.Type == Pad {
			continue
		}
		section := u32(4 * coded)
		coded++
		var table [16]uint64
		next := section + 4*(columns*rows+1)
		for k := range table {
			table[k] = next
			next += 2 + 2*uint64(binary.LittleEndian.Uint16(in[next:]))
		}
		for b := uint64(0); b < columns*rows; b++ {
			x0, y0 := b%columns*64, b/columns*64
			bw, bh := min(64, w-x0), min(64, h-y0)
			at := section + u32(section+4*b)
			s := &naiveStream{in: in, at: at + 4, end: section + u32(section+4*b+4), x: u32(at)}
			predictor := s.bits(2)
			tokens, keys := make([]uint64, bw*bh), make([]uint64, bw*bh)
			for i := range tokens {
				x, y := uint64(i)%bw, uint64(i)/bw
				token := s.token(table[naiveContext(tokens, bw, x, y)])
				v := token
				if token >= 16 {
					n := uint(4 + (token-16)/2)
					v = (2+token%2)<<(n-1) + s.raw(n-1)
				}
				tokens[i] = token
				keys[i] = naiveKey(keys, bw, x, y, predictor, v, BitMask(uint(ch.Bits)))
				raw := []uint64{keys[i]}
				orderRaws(ch.Type, uint(ch.Bits), raw, raw)
				g.Set(out, ci, uint32(x0+x), uint32(y0+y), raw[0])
			}
			require.Equal(t, uint64(1<<15), s.x)
			require.Equal(t, s.end-(s.used+15)/16*2, s.at)
			for s.used%16 != 0 {
				require.Zero(t, s.raw(1))
			}
		}
	}
	return out
}

// ransContent fills a layer with noise, one value, or a ramp with and without noise.
func ransContent(rng *testRand, l *Layer, g *Grid, mode int) []byte {
	data := make([]byte, g.Size())
	for y := uint32(0); y < l.Height; y++ {
		for x := uint32(0); x < l.Width; x++ {
			for c := range l.Channels {
				if l.Channels[c].Type == Pad {
					continue
				}
				v := uint64(5)
				switch mode {
				case 0:
					v = rng.next()
				case 2, 3:
					v = uint64(x)*uint64(c+1) + uint64(y)*3
					if mode == 2 {
						v += rng.below(9)
					}
					v <<= l.Channels[c].Bits / 3
				}
				g.Set(data, c, x, y, v)
			}
		}
	}
	return data
}

func TestRansRoundTrips(t *testing.T) {
	rng := testRand{11}
	for round := 0; round < 48; round++ {
		l := randomLayer(&rng, 1)
		l.Width = uint32(rng.below(150)) + 1
		l.Height = uint32(rng.below(150)) + 1
		g := NewGrid(&l, l.Width, l.Height)
		data := ransContent(&rng, &l, g, round%4)
		coded, ok := RansEncode(&l, g, data)
		require.True(t, ok)
		require.Zero(t, len(coded)%2)
		back := make([]byte, g.Size())
		require.True(t, RansDecode(&l, g, coded, back), "round %d", round)
		require.True(t, bytes.Equal(data, back), "round %d", round)
		require.True(t, bytes.Equal(data, naiveRans(t, &l, g, coded)), "round %d", round)
		assert.False(t, RansDecode(&l, g, coded, append(back, 0)), "the output has the wrong size")
		if len(coded) == 0 {
			assert.False(t, RansDecode(&l, g, []byte{0, 0}, back), "a layer of pad channels has no data")
			continue
		}
		// A cut or damaged section is an error or other samples. It is never a read outside the data.
		assert.False(t, RansDecode(&l, g, coded[:len(coded)-2], back))
		for flip := 0; flip < 24; flip++ {
			bad := bytes.Clone(coded)
			bad[rng.below(uint64(len(bad)))] ^= 1 << rng.below(8)
			clear(back)
			RansDecode(&l, g, bad, back)
		}
	}
}

// The encoder and the decoder agree on each token at the edges of its range.
func TestRansTokens(t *testing.T) {
	last := byte(0)
	for n := uint(1); n <= 64; n++ {
		for _, v := range []uint64{1 << (n - 1), 1<<(n-1) | 1<<(n-1)>>1, BitMask(n)} {
			token, raw := ransToken(v)
			assert.GreaterOrEqual(t, token, last)
			last = token
			assert.Less(t, int(token), ransTokenLimit(n))
			var back rawWriter
			back.put(v, raw)
			r := newRansReader(ransFlush(nil, nil, &back))
			assert.Equal(t, v, r.sample(token))
			assert.True(t, r.done())
		}
	}
	assert.Equal(t, byte(ransTokens-1), last)
}

func TestRansRawBits(t *testing.T) {
	l := Layer{Width: 3, Height: 1, Channels: []Channel{{Name: "v", Type: UInt, Bits: 16}}}
	g := NewGrid(&l, 3, 1)
	coded, ok := RansEncode(&l, g, []byte{0x34, 0x12, 0x78, 0x56, 0xBC, 0x1A})
	require.True(t, ok)
	back := make([]byte, g.Size())
	require.True(t, RansDecode(&l, g, coded, back))
	raw := 0
	for _, v := range naiveCoded([]uint64{0x1234, 0x5678, 0x1ABC}, 3, 1, 16, predictNone) {
		_, n := ransToken(v)
		raw += int(n)
	}
	require.NotZero(t, raw%16)
	for bit := range 16 {
		at := len(coded) - 2*(raw/16+1) + bit/8
		bad := bytes.Clone(coded)
		bad[at] ^= 1 << (bit % 8)
		clear(back)
		assert.Equal(t, bit < raw%16, RansDecode(&l, g, bad, back), "bit %d", bit)
	}
}

func TestRansNormalize(t *testing.T) {
	var counts [ransTokens]uint64
	assert.Nil(t, ransNormalize(&counts))
	counts[2], counts[5] = 1, 1
	assert.Equal(t, []uint16{0, 0, 1024, 1024, 1024, 2048}, ransNormalize(&counts))
	counts[5] = 2
	assert.Equal(t, []uint16{0, 0, 682, 682, 682, 2048}, ransNormalize(&counts), "the most frequent token takes the rest")
	// Each rare token takes one slot, and the most frequent token pays for it.
	for i := range counts {
		counts[i] = 1
	}
	counts[7] = 1 << 40
	end := ransNormalize(&counts)
	require.Len(t, end, ransTokens)
	assert.Equal(t, uint16(ransScale-ransTokens+1), end[7]-end[6])
	assert.Equal(t, uint16(ransScale), end[ransTokens-1])
}

// The tables and the offsets are checked before a stream uses them.
func TestRansTableErrors(t *testing.T) {
	l := Layer{Name: "one", Width: 70, Height: 3, Channels: []Channel{{Name: "v", Type: UInt, Bits: 3}}}
	g := NewGrid(&l, l.Width, l.Height)
	data := make([]byte, g.Size())
	for x := uint32(0); x < l.Width; x++ {
		g.Set(data, 0, x, 1, uint64(x%7))
	}
	coded, ok := RansEncode(&l, g, data)
	require.True(t, ok)
	back := make([]byte, g.Size())
	require.True(t, RansDecode(&l, g, coded, back))
	require.Equal(t, uint32(4), binary.LittleEndian.Uint32(coded))
	const table = 4 + 12 // the section offset, then the stream offsets of blocks and their end
	count := int(binary.LittleEndian.Uint16(coded[table:]))
	require.Positive(t, count)
	stream := 4 + int(binary.LittleEndian.Uint32(coded[4:]))
	for name, patch := range map[string]struct {
		at    int
		value byte
	}{
		"count over the limit":        {table, 9},
		"last end is not the scale":   {table + 2*count, 1},
		"end over the scale":          {table + 2*count + 1, 9},
		"first section offset":        {0, 6},
		"first section offset is odd": {0, 5},
		"first stream offset":         {4, coded[4] + 2},
		"second stream offset":        {8, coded[8] + 2},
		"stream past the section":     {8 + 3, 0xFF},
		"last stream offset":          {12, coded[12] + 2},
		"state at the start":          {stream, coded[stream] ^ 1},
		"last word":                   {len(coded) - 1, coded[len(coded)-1] ^ 0x40},
	} {
		bad := bytes.Clone(coded)
		bad[patch.at] = patch.value
		assert.False(t, RansDecode(&l, g, bad, back), name)
	}
	for n := range coded {
		require.False(t, RansDecode(&l, g, coded[:n], back), "cut at %d", n)
	}
	assert.False(t, RansDecode(&l, g, append(bytes.Clone(coded), 0, 0), back))
}

// A stream that takes a token from an empty table is an error.
func TestRansEmptyTable(t *testing.T) {
	l := Layer{Width: 1, Height: 1, Channels: []Channel{{Name: "v", Type: UInt, Bits: 8}}}
	g := NewGrid(&l, 1, 1)
	coded, ok := RansEncode(&l, g, []byte{3})
	require.True(t, ok)
	tables := 4 + 8
	count := int(binary.LittleEndian.Uint16(coded[tables:]))
	require.Equal(t, 7, count, "the coded sample of 3 is 6")
	bad := append(bytes.Clone(coded[:tables]), 0, 0)
	bad = append(bad, coded[tables+2+2*count:]...)
	put32(4, uint32(len(bad)-4-4))(bad)
	put32(8, uint32(len(bad)-4))(bad)
	assert.False(t, RansDecode(&l, g, bad, make([]byte, 1)))
}

func TestRansSizeEdges(t *testing.T) {
	l := Layer{Channels: []Channel{{Type: UInt, Bits: 12}, {Type: Pad, Bits: 4}}}
	for _, size := range [][2]uint32{{0, 0}, {0, 3}, {3, 0}} {
		g := NewGrid(&l, size[0], size[1])
		coded, ok := RansEncode(&l, g, nil)
		require.True(t, ok)
		assert.True(t, RansDecode(&l, g, coded, nil))
	}
	_, ok := RansEncode(&l, NewGrid(&l, 1<<16, 1<<16), nil)
	assert.False(t, ok, "the offsets have no room")
}

func ransImage() (Image, []byte) {
	img := Image{Width: 200, Height: 130, Layers: []Layer{{
		Name: "ramp", Width: 200, Height: 130, TileWidth: 96, TileHeight: 80, Filter: FilterRans,
		Channels: []Channel{{Name: "a", Type: UNorm, Bits: 8}, {Type: Pad, Bits: 3}, {Name: "z", Type: Float, Bits: 32}},
	}}}
	l := &img.Layers[0]
	g := NewGrid(l, l.Width, l.Height)
	data := make([]byte, g.Size())
	for y := uint32(0); y < l.Height; y++ {
		for x := uint32(0); x < l.Width; x++ {
			g.Set(data, 0, x, y, uint64(x+2*y))
			g.Set(data, 2, x, y, FromFloat64(l.Channels[2], 1/(1+float64(x)+float64(y))))
		}
	}
	return img, data
}

// A rANS tile has no envelope, and a reader finds the filter in the tile table.
func TestRansTilesInAFile(t *testing.T) {
	img, data := ransImage()
	for _, tc := range []struct {
		codec  uint16
		filter Filter
	}{{0, FilterRans}, {binpazer.CodecStored, FilterRans}, {binpazer.CodecZstd, FilterRans}, {binpazer.CodecStored, FilterAuto}} {
		img.Layers[0].Filter = tc.filter
		f := &memFile{}
		w, err := NewWriter(f, img, &WriterOptions{NoCRC: true, Codec: tc.codec})
		require.NoError(t, err)
		require.NoError(t, w.WriteLayer(0, data, false))
		require.NoError(t, w.Finish())
		r := mustOpen(t, f.bytes)
		for _, filter := range tileFilters(r, 0) {
			require.Equal(t, FilterRans, filter)
		}
		b, err := r.r.At(r.TileOffset(0, 0, 0))
		require.NoError(t, err)
		assert.Zero(t, b.Flags&binpazer.FlagCompressed)
		got, err := r.ReadLayer(0)
		require.NoError(t, err)
		require.True(t, bytes.Equal(data, got))
		assert.Less(t, len(f.bytes), len(data)/2)

		// The filter bits of an entry must agree with the block.
		bad := bytes.Clone(f.bytes)
		entry := r.DirectoryOffset() + headerSize + layerRecordSize + 3*channelRecordSize
		require.Equal(t, entryRans, uint64(bad[entry]&7))
		bad[entry] ^= 3
		_, err = readFirstTile(t, bad)
		require.ErrorIs(t, err, ErrFormat)
	}
}

// Tiles share a rANS block only when they hold the same samples.
func TestShareRansTile(t *testing.T) {
	img, data := ransImage()
	for _, name := range []string{"same", "bits", "type", "more", "pads"} {
		l := img.Layers[0]
		l.Name = name
		l.Channels = append([]Channel(nil), l.Channels...)
		img.Layers = append(img.Layers, l)
	}
	img.Layers[2].Channels[0].Bits = 7
	img.Layers[3].Channels[0].Type = UInt
	img.Layers[4].Channels[1] = Channel{Name: "b", Type: UInt, Bits: 3}
	img.Layers[5].Channels = append(img.Layers[5].Channels[2:], img.Layers[5].Channels[1], Channel{Name: "q", Type: UNorm, Bits: 8})
	img.Layers[5].Channels[0], img.Layers[5].Channels[2] = img.Layers[5].Channels[2], img.Layers[5].Channels[0]
	img.Layers[5].Channels[1].Bits = 24
	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.ShareTile(1, 0, 0, 0, 0, 0))
	require.ErrorIs(t, w.ShareTile(1, 2, 1, 0, 0, 0), ErrInvalid)
	for li := 2; li <= 4; li++ {
		require.ErrorIs(t, w.ShareTile(li, 0, 0, 0, 0, 0), ErrInvalid, img.Layers[li].Name)
	}
	require.NoError(t, w.ShareTile(5, 0, 0, 0, 0, 0), "pad channels do not count")
	require.NoError(t, w.Finish())
	r := mustOpen(t, f.bytes)
	first, err := r.ReadTile(0, 0, 0)
	require.NoError(t, err)
	shared, err := r.ReadTile(1, 0, 0)
	require.NoError(t, err)
	require.True(t, bytes.Equal(first, shared))
	padded, err := r.ReadTile(5, 0, 0)
	require.NoError(t, err)
	a, b := NewGrid(&img.Layers[0], 96, 80), NewGrid(&img.Layers[5], 96, 80)
	require.Equal(t, UnpackRaw(a, first, 0), UnpackRaw(b, padded, 0))
	require.Equal(t, UnpackRaw(a, first, 2), UnpackRaw(b, padded, 2))
}

func TestRansWriterLimit(t *testing.T) {
	const side = 1 << 15
	w, err := NewWriter(&memFile{}, Image{Layers: []Layer{{
		Name: "big", Width: side, Height: side, Filter: FilterRans, Channels: []Channel{{Name: "v", Type: UInt, Bits: 1}},
	}}}, nil)
	require.NoError(t, err)
	require.ErrorIs(t, w.WriteTile(0, 0, 0, make([]byte, side/8*side)), ErrLimit)
	require.ErrorIs(t, w.Finish(), ErrLimit)
}

// ransFile holds one tile with the rANS filter in the block that the caller gives.
func ransFile(t *testing.T, img Image, flags uint16, payload []byte) []byte {
	t.Helper()
	raw := newRawFile(t, imageDefs())
	d, err := BuildDirectory(&img, [][]uint64{{raw.block(TileTypeID, flags, payload) | entryRans}})
	require.NoError(t, err)
	raw.block(DirectoryTypeID, critical, d)
	return raw.finish()
}

// A reader decodes an envelope around a rANS tile, and its limit holds for each length that the file gives.
func TestRansReaderLimits(t *testing.T) {
	img := smallImage()
	l := &img.Layers[0]
	coded, ok := RansEncode(l, NewGrid(l, 2, 2), smallTile)
	require.True(t, ok)
	packed, err := binpazer.Compress(binpazer.CodecZstd, coded)
	require.NoError(t, err)
	size := uint64(len(coded))
	for _, tc := range []struct {
		name    string
		flags   uint16
		payload []byte
		limit   int64
		want    error
	}{
		{"plain", critical, coded, 0, nil},
		{"stored", critical | binpazer.FlagCompressed, envelope(binpazer.CodecStored, size, coded...), 0, nil},
		{"zstd", critical | binpazer.FlagCompressed, envelope(binpazer.CodecZstd, size, packed...), 0, nil},
		{"wrong claim", critical | binpazer.FlagCompressed, envelope(binpazer.CodecStored, size+2, coded...), 0, ErrFormat},
		{"huge claim", critical | binpazer.FlagCompressed, envelope(binpazer.CodecZstd, 1<<62, packed...), 0, ErrLimit},
		{"all bits claim", critical | binpazer.FlagCompressed, envelope(binpazer.CodecZstd, 1<<64-1, packed...), 0, ErrLimit},
		{"short envelope", critical | binpazer.FlagCompressed, coded[:8], 0, ErrFormat},
		{"empty", critical, nil, 0, ErrFormat},
		{"empty in an envelope", critical | binpazer.FlagCompressed, envelope(binpazer.CodecStored, 0), 0, ErrFormat},
		{"long block", critical, make([]byte, 2000), 2*ransColumnBytes + 1, ErrLimit},
		{"columns", critical, coded, 2*ransColumnBytes - 1, ErrLimit},
		{"columns fit", critical, coded, 2 * ransColumnBytes, nil},
	} {
		r, err := openBytes(ransFile(t, img, tc.flags, tc.payload), &ReaderOptions{MaxAlloc: tc.limit})
		require.NoError(t, err, tc.name)
		got, err := r.ReadTile(0, 0, 0)
		require.ErrorIs(t, err, tc.want, tc.name)
		if tc.want == nil {
			assert.Equal(t, smallTile, got, tc.name)
		}
	}
}
