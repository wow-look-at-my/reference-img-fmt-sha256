// Tests of the predict filter.

package imgpazer

import (
	"bytes"
	"math"
	"math/bits"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// naiveKeys applies the order map of SPEC.md to a channel.
func naiveKeys(l *Layer, g *Grid, data []byte, c int) []uint64 {
	keys := UnpackRaw(g, data, c)
	n := uint(l.Channels[c].Bits)
	for i, raw := range keys {
		negative := raw>>(n-1) == 1
		switch l.Channels[c].Type {
		case Float:
			if negative {
				keys[i] = raw ^ BitMask(n)
			} else {
				keys[i] = raw + 1<<(n-1)
			}
		case SInt, SNorm:
			keys[i] = raw ^ 1<<(n-1)
		}
	}
	return keys
}

// naiveCoded codes every pixel with one predictor.
func naiveCoded(keys []uint64, w, h, n uint, predictor int) []uint64 {
	coded := make([]uint64, len(keys))
	for y := uint(0); y < h; y++ {
		for x := uint(0); x < w; x++ {
			var a, b, c uint64
			switch at := y*w + x; {
			case y == 0 && x == 0:
			case y == 0:
				a, b, c = keys[at-1], keys[at-1], keys[at-1]
			case x == 0:
				a, b, c = keys[at-w], keys[at-w], keys[at-w]
			default:
				a, b, c = keys[at-1], keys[at-w], keys[at-w-1]
			}
			var pred uint64
			switch predictor {
			case 1:
				pred = a
			case 2:
				pred = b
			case 3:
				switch {
				case c >= max(a, b):
					pred = min(a, b)
				case c <= min(a, b):
					pred = max(a, b)
				default:
					pred = (a + b - c) & BitMask(n)
				}
			}
			s := SignExtend((keys[y*w+x]-pred)&BitMask(n), n)
			if s >= 0 {
				coded[y*w+x] = uint64(s) * 2
			} else {
				coded[y*w+x] = -uint64(s)*2 - 1
			}
		}
	}
	return coded
}

func naiveCost(row []uint64) int {
	cost := 0
	for _, v := range row {
		cost += bits.Len64(v)
	}
	return cost
}

// naivePredict is the predict filter written from SPEC.md with no short path.
// force selects a predictor for every row, and a negative one selects the lowest cost.
func naivePredict(l *Layer, g *Grid, data []byte, force int) []byte {
	w, h := uint(g.Width()), uint(g.Height())
	var out []byte
	for c := range l.Channels {
		if l.Channels[c].Type == Pad {
			continue
		}
		n := uint(l.Channels[c].Bits)
		keys := naiveKeys(l, g, data, c)
		var all [4][]uint64
		for p := range all {
			all[p] = naiveCoded(keys, w, h, n, p)
		}
		var coded []uint64
		for y := uint(0); y < h; y++ {
			best := max(force, 0)
			for p := 1; p < 4 && force < 0; p++ {
				if naiveCost(all[p][y*w:(y+1)*w]) < naiveCost(all[best][y*w:(y+1)*w]) {
					best = p
				}
			}
			out = append(out, byte(best))
			coded = append(coded, all[best][y*w:(y+1)*w]...)
		}
		full, rem := n/8, n%8
		for k := uint(0); k < full; k++ {
			for _, v := range coded {
				out = append(out, byte(v>>(8*k)))
			}
		}
		for y := uint(0); y < h && rem != 0; y++ {
			row := make([]byte, (w*rem+7)/8)
			for x := uint(0); x < w; x++ {
				WriteBits(row, uint64(x*rem), rem, coded[y*w+x]>>(8*full))
			}
			out = append(out, row...)
		}
	}
	return out
}

// predictContent fills a region with noise, a ramp along an axis, or a plane with a step in it.
func predictContent(rng *testRand, l *Layer, g *Grid, mode int) []byte {
	data := make([]byte, g.Size())
	for y := uint32(0); y < g.Height(); y++ {
		for x := uint32(0); x < g.Width(); x++ {
			for c := range l.Channels {
				if l.Channels[c].Type == Pad {
					continue
				}
				v := rng.next()
				switch mode {
				case 1:
					v = uint64(x)*3 + uint64(y*7919%5)
				case 2:
					v = uint64(y)*5 + uint64(x*104729%3)
				case 3:
					v = uint64(x)*2 + uint64(y)*3
					if x > g.Width()/2 {
						v += 40
					}
				}
				g.Set(data, c, x, y, v)
			}
		}
	}
	return data
}

func requireDecodes(t *testing.T, l *Layer, g *Grid, in, want []byte) {
	t.Helper()
	back := make([]byte, g.Size())
	require.True(t, PredictDecode(l, g, in, back))
	require.True(t, bytes.Equal(want, back))
}

func TestPredictMatchesTheSpec(t *testing.T) {
	rng := testRand{8}
	var chosen [4]bool
	for round := 0; round < 400; round++ {
		l := randomLayer(&rng, 1)
		l.Filter = FilterPredict
		g := NewGrid(&l, l.Width, l.Height)
		data := predictContent(&rng, &l, g, round%4)
		coded := PredictEncode(&l, g, data)
		require.Equal(t, PredictSize(&l, l.Width, l.Height), uint64(len(coded)))
		require.Equal(t, StoredSize(&l, g), uint64(len(coded)))
		require.Equal(t, naivePredict(&l, g, data, -1), coded)
		requireDecodes(t, &l, g, coded, data)
		if l.Channels[0].Type != Pad {
			for _, p := range coded[:l.Height] {
				chosen[p] = true
			}
		}
		for p := 0; p < 4; p++ {
			requireDecodes(t, &l, g, naivePredict(&l, g, data, p), data)
		}
		out := make([]byte, g.Size())
		assert.False(t, PredictDecode(&l, g, append(bytes.Clone(coded), 0), out))
		assert.False(t, PredictDecode(&l, g, coded, append(out, 0)))
		if len(coded) != 0 {
			assert.False(t, PredictDecode(&l, g, coded[:len(coded)-1], out))
			coded[0] = 4
			assert.False(t, PredictDecode(&l, g, coded, out))
		}
	}
	assert.Equal(t, [4]bool{true, true, true, true}, chosen)
}

// A row longer than the buffer of the decoder decodes in chunks, with the same result.
func TestPredictLongRows(t *testing.T) {
	rng := testRand{9}
	l := Layer{Channels: []Channel{
		{Name: "a", Type: UInt, Bits: 1}, {Name: "b", Type: SInt, Bits: 13},
		{Name: "c", Type: Float, Bits: 16}, {Type: Pad, Bits: 2}, {Name: "d", Type: UNorm, Bits: 8},
	}}
	for _, width := range []uint32{decodeChunk - 1, decodeChunk, decodeChunk + 1, 2*decodeChunk + 5} {
		for _, planar := range []bool{false, true} {
			l.Planar = planar
			g := NewGrid(&l, width, 3)
			for mode := 0; mode < 4; mode++ {
				data := predictContent(&rng, &l, g, mode)
				require.True(t, bytes.Equal(naivePredict(&l, g, data, -1), PredictEncode(&l, g, data)))
				for p := 0; p < 4; p++ {
					requireDecodes(t, &l, g, naivePredict(&l, g, data, p), data)
				}
			}
		}
	}
}

func TestPredictSizeEdges(t *testing.T) {
	l := Layer{Channels: []Channel{{Type: UInt, Bits: 12}, {Type: Pad, Bits: 4}}}
	assert.Equal(t, uint64(3+4*3+2*3), PredictSize(&l, 4, 3))
	for _, size := range [][2]uint32{{0, 0}, {0, 3}, {3, 0}} {
		g := NewGrid(&l, size[0], size[1])
		requireDecodes(t, &l, g, PredictEncode(&l, g, nil), []byte{})
	}
	pads := Layer{Channels: []Channel{{Type: Pad, Bits: 4}}}
	assert.Zero(t, PredictSize(&pads, 9, 9))
	huge := Layer{Channels: []Channel{{Type: UInt, Bits: 64}, {Type: UInt, Bits: 64}}}
	assert.Equal(t, TooLarge, PredictSize(&huge, 0xFFFFFFFF, 0xFFFFFFFF))
}

// The key of a sample grows with its value.
func TestOrderKeys(t *testing.T) {
	inf := math.Inf(1)
	var integers []float64
	for v := -256.0; v < 256; v++ {
		integers = append(integers, v)
	}
	for _, tc := range []struct {
		c      Channel
		values []float64
	}{
		{single, []float64{-inf, -1e30, -2.5, -1, -1e-30, math.Copysign(0, -1), 0, 1e-30, 1, 2.5, 1e30, inf}},
		{Channel{Type: SInt, Bits: 9}, integers},
	} {
		n := uint(tc.c.Bits)
		raw := make([]uint64, len(tc.values))
		for i, v := range tc.values {
			raw[i] = FromFloat64(tc.c, v)
		}
		keys := append([]uint64(nil), raw...)
		orderKeys(tc.c.Type, n, keys)
		require.IsIncreasing(t, keys)
		orderRaws(tc.c.Type, n, keys, keys)
		require.Equal(t, raw, keys)
	}
}

func predictImage() Image {
	return Image{Layers: []Layer{{
		Name: "p", Width: 4, Height: 3,
		Channels: []Channel{{Name: "v", Type: UInt, Bits: 12}, {Type: Pad, Bits: 4}},
	}}}
}

func TestPredictedTileInAFile(t *testing.T) {
	data := bytes.Repeat([]byte{0xFF}, 24)
	want := bytes.Repeat([]byte{0xFF, 0x0F}, 12) // the filter drops the bits of the pad channel
	f := &memFile{}
	w, err := NewWriter(f, predictImage(), &WriterOptions{NoCRC: true, Codec: binpazer.CodecStored})
	require.NoError(t, err)
	require.Equal(t, FilterPredict, w.Image().Layers[0].Filter)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.Finish())
	r := mustOpen(t, f.bytes)
	got, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, want, got)

	bad := bytes.Clone(f.bytes)
	bad[r.TileOffset(0, 0, 0)+8+16] = 9
	_, err = readFirstTile(t, bad)
	require.ErrorIs(t, err, ErrFormat, "the predictor is not in the list")

	// Tile data with no filter has another length than the filter gives.
	img := predictImage()
	img.Layers[0].Filter = FilterPredict
	d, err := BuildDirectory(&img, [][]uint64{{208}})
	require.NoError(t, err)
	raw := newRawFile(t, imageDefs())
	require.Equal(t, uint64(208), raw.block(TileTypeID, critical, data))
	raw.block(DirectoryTypeID, critical, d)
	_, err = readFirstTile(t, raw.finish())
	require.ErrorIs(t, err, ErrFormat)
}

// Auto gives no filter when the tiles get no codec, and a layer can ask for one all the same.
func TestAutoFilter(t *testing.T) {
	img := predictImage()
	second := img.Layers[0]
	second.Name = "q"
	second.Filter = FilterPredict
	img.Layers = append(img.Layers, second)
	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	require.Equal(t, FilterAuto, img.Layers[0].Filter)
	assert.Equal(t, FilterNone, w.Image().Layers[0].Filter)
	assert.Equal(t, FilterPredict, w.Image().Layers[1].Filter)
	data := bytes.Repeat([]byte{0xFF}, 24)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.ErrorIs(t, w.ShareTile(1, 0, 0, 0, 0, 0), ErrInvalid)
	require.NoError(t, w.WriteLayer(1, data, false))
	require.NoError(t, w.Finish())
	r := mustOpen(t, f.bytes)
	assert.Equal(t, FilterNone, r.Image().Layers[0].Filter)
	assert.Equal(t, FilterPredict, r.Image().Layers[1].Filter)
	plain, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, data, plain)
	filtered, err := r.ReadLayer(1)
	require.NoError(t, err)
	assert.Equal(t, bytes.Repeat([]byte{0xFF, 0x0F}, 12), filtered)

	d, err := BuildDirectory(&img, [][]uint64{{0}, {0}})
	require.NoError(t, err)
	parsed, _, err := ParseDirectory(d)
	require.NoError(t, err)
	assert.Equal(t, FilterNone, parsed.Layers[0].Filter, "a directory has no value for auto")
}

func TestFilterNames(t *testing.T) {
	assert.Equal(t, "auto none predict", FilterAuto.String()+" "+FilterNone.String()+" "+FilterPredict.String())
	assert.Equal(t, "filter 7", Filter(7).String())
}

// A layer of pad channels alone has an empty tile after the filter.
func TestPredictPadLayer(t *testing.T) {
	img := Image{Layers: []Layer{{Name: "pads", Width: 3, Height: 2, Channels: []Channel{{Type: Pad, Bits: 8}}}}}
	for _, codec := range []uint16{binpazer.CodecStored, binpazer.CodecDeflate, binpazer.CodecZstd, binpazer.CodecLZ4} {
		f := &memFile{}
		w, err := NewWriter(f, img, &WriterOptions{Codec: codec})
		require.NoError(t, err)
		require.NoError(t, w.WriteLayer(0, make([]byte, 6), false))
		require.NoError(t, w.Finish())
		got, err := mustOpen(t, f.bytes).ReadLayer(0)
		require.NoError(t, err, "codec %d", codec)
		assert.Equal(t, make([]byte, 6), got)
	}
}
