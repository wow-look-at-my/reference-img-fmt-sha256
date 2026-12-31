// The fixture with several rANS blocks in a tile. `cpp/fixture.hpp` holds the recipe.

package refimg

import (
	"bytes"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func blocksImage() Image {
	return Image{Width: 150, Height: 100, Layers: []Layer{{
		Name: "blocks", Width: 150, Height: 100, TileWidth: 136, TileHeight: 70, Filter: FilterRans,
		Channels: []Channel{
			{Name: "a", Type: UNorm, Bits: 8},
			{Name: "z", Type: Float, Bits: 32},
			{Name: "s", Type: SInt, Bits: 12},
			{Type: Pad, Bits: 3},
			{Name: "w", Type: UInt, Bits: 64, Fill: 7},
			{Name: "h", Type: Float, Bits: 16},
			{Name: "m", Type: UInt, Bits: 1},
			{Name: "n", Type: SNorm, Bits: 33},
		},
	}}}
}

// blocksSample is a ramp with some noise. A few samples take each bit from the noise.
func blocksSample(c Channel, channel int, x, y uint32) uint64 {
	if c.Type == Pad {
		return 0
	}
	noise := splitmix64(uint64(channel)<<32 | uint64(y)<<16 | uint64(x))
	v := (uint64(x)*uint64(channel+2) + uint64(y)*3 + noise&3) << (c.Bits / 3)
	if (noise>>8)%29 == 0 {
		v = splitmix64(noise)
	}
	return v & BitMask(uint(c.Bits))
}

func TestBlocksMatchTheFixture(t *testing.T) {
	img := blocksImage()
	l := &img.Layers[0]
	g := NewGrid(l, l.Width, l.Height)
	data := make([]byte, g.Size())
	for y := uint32(0); y < l.Height; y++ {
		for x := uint32(0); x < l.Width; x++ {
			for c := range l.Channels {
				g.Set(data, c, x, y, blocksSample(l.Channels[c], c, x, y))
			}
		}
	}
	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.Finish())
	require.True(t, bytes.Equal(readFixture(t, "blocks-rans.refimg"), f.bytes), "the bytes differ from the fixture")

	r := mustOpen(t, f.bytes)
	requireSameImage(t, &img, r.Image())
	got, err := r.ReadLayer(0)
	require.NoError(t, err)
	require.True(t, bytes.Equal(data, got))
	assert.Equal(t, []Filter{FilterRans, FilterRans, FilterRans, FilterRans}, tileFilters(r, 0))
	assert.Less(t, len(f.bytes), len(data))
}
