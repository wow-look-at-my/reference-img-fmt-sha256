// Tests of FilterRans (filter 2).

package refimg

import (
	"bytes"
	"encoding/binary"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

func TestRansGoldenMatchesCPP(t *testing.T) {
	l := Layer{
		Name: "g", Width: 4, Height: 4, Filter: FilterRans,
		Channels: []Channel{
			{Name: "R", Type: UInt, Bits: 8},
			{Name: "G", Type: UInt, Bits: 8},
		},
	}
	g := NewGrid(&l, 4, 4)
	data := make([]byte, g.Size())
	for y := uint32(0); y < 4; y++ {
		for x := uint32(0); x < 4; x++ {
			g.Set(data, 0, x, y, uint64((x*7+y*13)&0xFF))
			g.Set(data, 1, x, y, uint64((x*7+y*13+3)&0xFF))
		}
	}
	want := []byte{
		0x00, 0x0f, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06,
		0x00, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x07, 0x6e, 0x07,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x92, 0x00, 0x00, 0x01, 0x00, 0x08,
		0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x02,
		0x00, 0x00, 0x00, 0x00, 0xdf, 0xff, 0xc0, 0x00, 0x00, 0x30, 0x08, 0x00, 0x00, 0xac, 0x02, 0x00,
		0x00, 0xac, 0x00, 0x00, 0x00, 0xac, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0xae, 0x1f, 0x08, 0x00, 0xcc, 0x9e, 0x00, 0x00,
		0xc6, 0xaa, 0x00, 0x00, 0xc6, 0xaa, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00,
		0x00, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x92, 0x00,
	}
	got := RansEncode(&l, g, data)
	require.Equal(t, want, got)
	back := make([]byte, len(data))
	require.True(t, RansDecode(&l, g, got, back))
	require.Equal(t, data, back)
}

func TestRansRoundTripRandom(t *testing.T) {
	rng := &testRand{state: 42}
	for round := range 120 {
		l := randomLayer(rng, 1)
		l.Filter = FilterRans
		switch round % 5 {
		case 0:
			l.Width, l.Height = 1, 1
		case 1:
			l.Width, l.Height = 17, 13
		case 2:
			l.Width, l.Height = 35, 33
		}
		l.TileWidth, l.TileHeight = l.Width, l.Height
		g := NewGrid(&l, l.Width, l.Height)
		data := make([]byte, g.Size())
		mode := round % 5
		for y := uint32(0); y < l.Height; y++ {
			for x := uint32(0); x < l.Width; x++ {
				base := uint64(x)*3 + uint64(y)*5
				for c := range l.Channels {
					ch := l.Channels[c]
					if ch.Type == Pad {
						continue
					}
					var v uint64
					switch mode {
					case 0:
						v = 0
					case 1:
						v = 0x5555555555555555
					case 2:
						v = base + uint64(c)*2
					case 3:
						if x > l.Width/2 {
							v = base * 7
						} else {
							v = 12
						}
					default:
						v = rng.next()
					}
					g.Set(data, c, x, y, v&BitMask(uint(ch.Bits)))
				}
			}
		}
		enc := RansEncode(&l, g, data)
		back := make([]byte, len(data))
		require.True(t, RansDecode(&l, g, enc, back))
		require.Equal(t, data, back)
		if len(enc) > 0 {
			out := make([]byte, len(data))
			assert.False(t, RansDecode(&l, g, enc[:len(enc)-1], out))
			bad := bytes.Clone(enc)
			bad[0] = 1
			assert.False(t, RansDecode(&l, g, bad, out))
			bad = append(bytes.Clone(enc), 0)
			assert.False(t, RansDecode(&l, g, bad, out))
		}
	}
}

func TestRansFileVersionShareAndLimit(t *testing.T) {
	f16 := Channel{Type: Float, Bits: 16}
	rgba := Layer{
		Name: "hdr", Width: 48, Height: 40, TileWidth: 32, TileHeight: 32, Filter: FilterRans,
		Channels: []Channel{
			{Name: "R", Type: Float, Bits: 16},
			{Name: "G", Type: Float, Bits: 16},
			{Name: "B", Type: Float, Bits: 16},
			{Name: "A", Type: Float, Bits: 16, Fill: FromFloat64(f16, 1.0)},
		},
	}
	mixed := Layer{
		Name: "mixed", Width: 48, Height: 40, Planar: true, Filter: FilterRans,
		Channels: []Channel{
			{Name: "mask", Type: UInt, Bits: 1},
			{Type: Pad, Bits: 7},
			{Name: "u10", Type: UNorm, Bits: 10},
			{Name: "uf10", Type: UFloat, Bits: 10},
			{Name: "uf11", Type: UFloat, Bits: 11},
			{Name: "s16", Type: SInt, Bits: 16},
			{Name: "depth", Type: Float, Bits: 32},
			{Name: "d64", Type: Float, Bits: 64},
			{Name: "u48", Type: UInt, Bits: 48},
		},
	}
	padOnly := Layer{
		Name: "pads", Width: 12, Height: 9, Filter: FilterRans,
		Channels: []Channel{{Type: Pad, Bits: 8}},
	}
	rgbaPlanar := rgba
	rgbaPlanar.Name = "hdr_planar"
	rgbaPlanar.Planar = true
	rgbaPlanar.Channels = append([]Channel(nil), rgba.Channels...)

	wrong := rgba
	wrong.Name = "wrong"
	wrong.Channels = append([]Channel(nil), rgba.Channels...)
	wrong.Channels[0].Bits = 32

	img := Image{Width: 48, Height: 40, Layers: []Layer{rgba, mixed, padOnly, rgbaPlanar, wrong}}

	g0 := NewGrid(&rgba, rgba.Width, rgba.Height)
	d0 := make([]byte, g0.Size())
	for y := uint32(0); y < rgba.Height; y++ {
		for x := uint32(0); x < rgba.Width; x++ {
			base := 0.05 + 0.01*float64(x) + 0.008*float64(y)
			g0.Set(d0, 0, x, y, FromFloat64(rgba.Channels[0], base))
			g0.Set(d0, 1, x, y, FromFloat64(rgba.Channels[1], base*1.05+0.01))
			g0.Set(d0, 2, x, y, FromFloat64(rgba.Channels[2], base*0.95+0.02))
			g0.Set(d0, 3, x, y, FromFloat64(rgba.Channels[3], 1.0))
		}
	}
	g1 := NewGrid(&mixed, mixed.Width, mixed.Height)
	d1 := make([]byte, g1.Size())
	for y := uint32(0); y < mixed.Height; y++ {
		for x := uint32(0); x < mixed.Width; x++ {
			g1.Set(d1, 0, x, y, uint64((x/4+y/4)&1))
			g1.Set(d1, 2, x, y, uint64((x*13+y*7)&1023))
			g1.Set(d1, 3, x, y, FromFloat64(mixed.Channels[3], 0.1*float64(x+1)))
			g1.Set(d1, 4, x, y, FromFloat64(mixed.Channels[4], 0.2*float64(y+1)))
			g1.Set(d1, 5, x, y, uint64(int64(int(x)*40-int(y)*30-500))&0xFFFF)
			g1.Set(d1, 6, x, y, FromFloat64(mixed.Channels[6], 0.01*float64(x)+0.005*float64(y)-1.5))
			g1.Set(d1, 7, x, y, FromFloat64(mixed.Channels[7], float64(x)*0.125-float64(y)*0.25))
			g1.Set(d1, 8, x, y, (uint64(x)<<20)+uint64(y)*1000)
		}
	}
	d2 := make([]byte, NewGrid(&padOnly, padOnly.Width, padOnly.Height).Size())

	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, d0, false))
	require.NoError(t, w.WriteLayer(1, d1, false))
	require.NoError(t, w.WriteLayer(2, d2, false))
	for ty := uint32(0); ty < w.Image().Layers[0].TilesY(); ty++ {
		for tx := uint32(0); tx < w.Image().Layers[0].TilesX(); tx++ {
			require.NoError(t, w.ShareTile(3, tx, ty, 0, tx, ty))
		}
	}
	assert.ErrorIs(t, w.ShareTile(4, 0, 0, 0, 0, 0), ErrInvalid)
	assert.ErrorIs(t, w.ShareTile(3, 1, 0, 0, 0, 0), ErrInvalid)
	require.NoError(t, w.Finish())

	r := mustOpen(t, f.bytes)
	assert.Equal(t, VersionMinorRans, binary.LittleEndian.Uint16(f.bytes[r.DirectoryOffset()+2:]))
	assert.Equal(t, FilterRans, r.TileFilter(0, 0, 0))
	assert.Equal(t, FilterRans, r.TileFilter(1, 0, 0))
	assert.Equal(t, FilterRans, r.TileFilter(2, 0, 0))
	assert.Equal(t, FilterRans, r.TileFilter(3, 0, 0))

	out0, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, d0, out0)
	out1, err := r.ReadLayer(1)
	require.NoError(t, err)
	assert.Equal(t, d1, out1)
	out2, err := r.ReadLayer(2)
	require.NoError(t, err)
	assert.Equal(t, d2, out2)
	out3, err := r.ReadLayer(3)
	require.NoError(t, err)
	g3 := NewGrid(&rgbaPlanar, rgbaPlanar.Width, rgbaPlanar.Height)
	for y := uint32(0); y < rgba.Height; y++ {
		for x := uint32(0); x < rgba.Width; x++ {
			for c := range 4 {
				assert.Equal(t, g0.Get(d0, c, x, y), g3.Get(out3, c, x, y))
			}
		}
	}
	assert.Less(t, len(f.bytes), (len(d0)+len(d1))/2)

	rl, err := openBytes(f.bytes, &ReaderOptions{MaxAlloc: 100 * 1024})
	require.NoError(t, err)
	_, err = rl.ReadTile(1, 0, 0)
	assert.ErrorIs(t, err, ErrLimit)
	_, err = rl.ReadTile(2, 0, 0)
	assert.NoError(t, err)

	// FilterRans also works inside a Compression Envelope (stored and zstd).
	for _, codec := range []uint16{0, binpazer.CodecStored, binpazer.CodecZstd} {
		data := writeSample(t, codec, FilterRans)
		sr := mustOpen(t, data)
		want := sampleImage(FilterRans)
		for li := range want.Layers {
			got, err := sr.ReadLayer(li)
			require.NoError(t, err)
			assert.Equal(t, layerData(&want, li), got)
		}
	}
}
