// Tests of the filter policy of a layer and the filter of each tile.

package refimg

import (
	"bytes"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

var everyCodec = []uint16{binpazer.CodecStored, binpazer.CodecDeflate, binpazer.CodecZstd, binpazer.CodecLZ4}

// tileFilters lists the filter of each tile that is present.
func tileFilters(r *Reader, layer int) []Filter {
	var out []Filter
	l := &r.Image().Layers[layer]
	for ty := uint32(0); ty < l.TilesY(); ty++ {
		for tx := uint32(0); tx < l.TilesX(); tx++ {
			if r.TileOffset(layer, tx, ty) != 0 {
				out = append(out, r.TileFilter(layer, tx, ty))
			}
		}
	}
	return out
}

func TestSampleTileFilters(t *testing.T) {
	for name, padded := range map[string]Filter{
		"sample.refimg": FilterNone, "sample-stored.refimg": FilterNone, "sample-predict.refimg": FilterPredict,
		"sample-auto.refimg": FilterPredict, "cpp-deflate.refimg": FilterPredict,
		"cpp-zstd.refimg": FilterPredict, "cpp-lz4.refimg": FilterPredict, "sample-rans.refimg": FilterRans,
	} {
		r := mustOpen(t, readFixture(t, name))
		assert.Equal(t, []Filter{padded}, tileFilters(r, paddedLayer), name)
		for li := range r.Image().Layers {
			assert.Equal(t, FilterAuto, r.Image().Layers[li].Filter, "a file has no policy")
			switch name {
			case "sample-predict.refimg":
				assert.NotContains(t, tileFilters(r, li), FilterNone, li)
				assert.NotContains(t, tileFilters(r, li), FilterRans, li)
			case "sample-rans.refimg":
				assert.NotContains(t, tileFilters(r, li), FilterNone, li)
				assert.NotContains(t, tileFilters(r, li), FilterPredict, li)
			case "sample.refimg", "sample-stored.refimg":
				assert.NotContains(t, tileFilters(r, li), FilterPredict, li)
				assert.NotContains(t, tileFilters(r, li), FilterRans, li)
			case "sample-auto.refimg":
				if li != paddedLayer {
					assert.NotContains(t, tileFilters(r, li), FilterPredict, li)
				}
			}
		}
	}
}

// Auto gives no filter when the tiles get no codec, and a layer can ask for one all the same.
func TestPolicyWithoutACodec(t *testing.T) {
	img := predictImage()
	for _, name := range []string{"q", "shared"} {
		l := img.Layers[0]
		l.Name = name
		l.Filter = FilterPredict
		img.Layers = append(img.Layers, l)
	}
	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	data := bytes.Repeat([]byte{0xFF}, 24)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.WriteLayer(1, data, false))
	require.ErrorIs(t, w.ShareTile(1, 0, 0, 0, 0, 0), ErrInvalid)
	require.NoError(t, w.ShareTile(2, 0, 0, 1, 0, 0))
	require.NoError(t, w.Finish())
	want := []Filter{FilterNone, FilterPredict, FilterPredict}
	r := mustOpen(t, f.bytes)
	for i, filter := range want {
		assert.Equal(t, filter, w.TileFilter(i, 0, 0))
		assert.Equal(t, filter, r.TileFilter(i, 0, 0))
		assert.Equal(t, w.TileOffset(i, 0, 0), r.TileOffset(i, 0, 0))
	}
	assert.Equal(t, r.TileOffset(1, 0, 0), r.TileOffset(2, 0, 0))
	plain, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, data, plain)
	for i := 1; i < 3; i++ {
		filtered, err := r.ReadLayer(i)
		require.NoError(t, err)
		assert.Equal(t, bytes.Repeat([]byte{0xFF, 0x0F}, 12), filtered)
	}
}

// Equal plain sizes are not enough to share a filtered tile.
func TestShareTileNeedsEqualFilteredSizes(t *testing.T) {
	img := Image{Layers: []Layer{
		{Name: "a", Width: 4, Height: 2, Filter: FilterPredict, Channels: []Channel{{Name: "v", Type: UInt, Bits: 16}}},
		{Name: "b", Width: 4, Height: 2, Channels: []Channel{{Name: "v", Type: UInt, Bits: 8}, {Name: "w", Type: UInt, Bits: 8}}},
		{Name: "c", Width: 4, Height: 2, Filter: FilterNone, Channels: []Channel{{Name: "v", Type: UInt, Bits: 16}}},
	}}
	w, err := NewWriter(&memFile{}, img, nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, make([]byte, 16), false))
	require.ErrorIs(t, w.ShareTile(1, 0, 0, 0, 0, 0), ErrInvalid)
	require.NoError(t, w.WriteLayer(2, make([]byte, 16), false))
	require.NoError(t, w.ShareTile(1, 0, 0, 2, 0, 0))
}

// policyFile has a tile of noise, then a tile of a smooth ramp, then a repeat of both.
func policyFile(t *testing.T, codec uint16, filter Filter) (file, data []byte) {
	t.Helper()
	const side = 64
	img := Image{Layers: []Layer{{
		Name: "v", Width: 4 * side, Height: side, TileWidth: side, TileHeight: side, Filter: filter,
		Channels: []Channel{{Name: "v", Type: UInt, Bits: 16}},
	}}}
	g := NewGrid(&img.Layers[0], 4*side, side)
	data = make([]byte, g.Size())
	rng := testRand{10}
	for y := uint32(0); y < side; y++ {
		for x := uint32(0); x < 4*side; x++ {
			v := rng.next()
			if x/side%2 == 1 {
				v = uint64(x)*37 + uint64(y)*91 + v&1
			}
			g.Set(data, 0, x, y, v)
		}
	}
	f := &memFile{}
	w, err := NewWriter(f, img, &WriterOptions{Codec: codec})
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.Finish())
	return f.bytes, data
}

// blockSizes returns the payload length of each tile block of a file.
func blockSizes(t *testing.T, file []byte) []uint64 {
	t.Helper()
	r := mustOpen(t, file)
	var out []uint64
	for tx := uint32(0); tx < r.Image().Layers[0].TilesX(); tx++ {
		b, err := r.r.At(r.TileOffset(0, tx, 0))
		require.NoError(t, err)
		out = append(out, b.PayloadLen)
	}
	return out
}

// With a codec, Auto keeps the smallest block of each tile.
func TestAutoKeepsTheSmallerBlock(t *testing.T) {
	for _, codec := range everyCodec {
		auto, data := policyFile(t, codec, FilterAuto)
		none, _ := policyFile(t, codec, FilterNone)
		predict, _ := policyFile(t, codec, FilterPredict)
		require.LessOrEqual(t, len(auto), min(len(none), len(predict)), "codec %d", codec)
		r := mustOpen(t, auto)
		got, err := r.ReadLayer(0)
		require.NoError(t, err)
		require.True(t, bytes.Equal(data, got))
		rans, _ := policyFile(t, codec, FilterRans)
		sizes := [][]uint64{blockSizes(t, none), blockSizes(t, predict), blockSizes(t, rans)}
		filters := tileFilters(r, 0)
		for tile, filter := range filters {
			want := 0
			for i := range sizes {
				if sizes[i][tile] < sizes[want][tile] {
					want = i
				}
			}
			assert.Equal(t, FilterNone+Filter(want), filter, "codec %d tile %d", codec, tile)
		}
		if codec == binpazer.CodecStored {
			assert.Equal(t, []Filter{FilterNone, FilterRans, FilterNone, FilterRans}, filters)
		}
		c, err := binpazer.NewReader(bytes.NewReader(auto))
		require.NoError(t, err)
		assert.Equal(t, uint16(binpazer.VersionMinorCompression), c.VersionMinor)
	}
}

// The envelope of a plain tile counts against it, and an equal size keeps the plain tile.
func TestAutoCountsTheEnvelope(t *testing.T) {
	decided, tied := 0, 0
	for width := uint32(1); width < 100; width++ {
		img := Image{Layers: []Layer{{Name: "v", Width: width, Height: 1, Channels: []Channel{{Name: "v", Type: UInt, Bits: 8}}}}}
		data := make([]byte, width)
		coded, ok := RansEncode(&img.Layers[0], NewGrid(&img.Layers[0], width, 1), data)
		require.True(t, ok)
		want := FilterNone
		switch plain := len(data) + 16; {
		case len(coded) < plain:
			want = FilterRans
			if len(coded) >= len(data) {
				decided++
			}
		case len(coded) == plain:
			tied++
		}
		w, err := NewWriter(&memFile{}, img, &WriterOptions{Codec: binpazer.CodecStored})
		require.NoError(t, err)
		require.NoError(t, w.WriteLayer(0, data, false))
		assert.Equal(t, want, w.TileFilter(0, 0, 0), "width %d", width)
	}
	assert.Positive(t, decided, "no tile needs the envelope to select rANS")
	assert.Positive(t, tied, "no tile has a tie")
}

// Each block of an Auto file is the block that the fixed policy writes.
func TestAutoBlocksEqualFixedBlocks(t *testing.T) {
	for _, codec := range everyCodec {
		auto, _ := policyFile(t, codec, FilterAuto)
		r := mustOpen(t, auto)
		for tx := uint32(0); tx < 4; tx++ {
			fixed, _ := policyFile(t, codec, r.TileFilter(0, tx, 0))
			fr := mustOpen(t, fixed)
			a, err := r.r.At(r.TileOffset(0, tx, 0))
			require.NoError(t, err)
			got, err := r.r.ReadPayload(a)
			require.NoError(t, err)
			b, err := fr.r.At(fr.TileOffset(0, tx, 0))
			require.NoError(t, err)
			want, err := fr.r.ReadPayload(b)
			require.NoError(t, err)
			assert.Equal(t, b.Flags, a.Flags)
			require.True(t, bytes.Equal(want, got), "codec %d tile %d", codec, tx)
		}
	}
}

// A layer of pad channels alone has an empty tile after a filter.
func TestFilteredPadLayer(t *testing.T) {
	for _, filter := range []Filter{FilterPredict, FilterRans} {
		img := Image{Layers: []Layer{{
			Name: "pads", Width: 3, Height: 2, Filter: filter, Channels: []Channel{{Type: Pad, Bits: 8}},
		}}}
		for _, codec := range append([]uint16{0}, everyCodec...) {
			f := &memFile{}
			w, err := NewWriter(f, img, &WriterOptions{Codec: codec})
			require.NoError(t, err)
			require.NoError(t, w.WriteLayer(0, make([]byte, 6), false))
			require.NoError(t, w.Finish())
			r := mustOpen(t, f.bytes)
			require.Equal(t, filter, r.TileFilter(0, 0, 0))
			got, err := r.ReadLayer(0)
			require.NoError(t, err, "codec %d", codec)
			assert.Equal(t, make([]byte, 6), got)
		}
	}
	got, err := decodeEnvelope(envelope(999, 0, 1, 2, 3), 0)
	require.NoError(t, err, "no codec runs for an empty tile")
	assert.Empty(t, got)
}

// The rows of the filter count against the allocation limit.
func TestPredictRowLimit(t *testing.T) {
	const width = 4096
	limit := &ReaderOptions{MaxAlloc: width*predictRowBytes - 1}
	for _, tc := range []struct {
		filter Filter
		want   error
	}{{FilterNone, nil}, {FilterPredict, ErrLimit}} {
		f := &memFile{}
		w, err := NewWriter(f, Image{Layers: []Layer{{
			Name: "row", Width: width, Height: 1, Filter: tc.filter, Channels: []Channel{{Name: "v", Type: UInt, Bits: 1}},
		}}}, nil)
		require.NoError(t, err)
		require.NoError(t, w.WriteLayer(0, make([]byte, width/8), false))
		require.NoError(t, w.Finish())
		r, err := openBytes(f.bytes, limit)
		require.NoError(t, err)
		_, err = r.ReadLayer(0)
		require.ErrorIs(t, err, tc.want)
		_, err = mustOpen(t, f.bytes).ReadLayer(0)
		require.NoError(t, err)
	}
}
