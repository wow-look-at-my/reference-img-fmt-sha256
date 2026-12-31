// Tests of the tile geometry and the packing.

package imgpazer

import (
	"fmt"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

func randomChannel(rng *testRand, index int) Channel {
	c := Channel{Type: SampleType(rng.below(7))}
	switch c.Type {
	case Float:
		c.Bits = 16 << rng.below(3)
	case UFloat:
		c.Bits = uint16(10 + rng.below(2))
	case SNorm:
		c.Bits = uint16(rng.below(63) + 2)
	default:
		c.Bits = uint16(rng.below(64) + 1)
	}
	if c.Type != Pad {
		c.Name = fmt.Sprintf("c%d", index)
		c.SRGB = rng.below(4) == 0
		if rng.below(2) == 1 {
			c.Fill = rng.next() & BitMask(uint(c.Bits))
		}
	}
	return c
}

func randomLayer(rng *testRand, smallest uint32) Layer {
	l := Layer{
		X:      int32(rng.below(41)) - 20,
		Y:      int32(rng.below(41)) - 20,
		Width:  uint32(rng.below(23)) + smallest,
		Height: uint32(rng.below(19)) + smallest,
	}
	if rng.below(3) != 0 {
		l.TileWidth = uint32(rng.below(9)) + 1
		l.TileHeight = uint32(rng.below(9)) + 1
	}
	l.Planar = rng.below(2) == 1
	l.Filter = FilterNone + Filter(rng.below(2))
	count := int(rng.below(6)) + 1
	for c := 0; c < count; c++ {
		l.Channels = append(l.Channels, randomChannel(rng, c))
	}
	return l
}

func TestGridPositions(t *testing.T) {
	rng := testRand{3}
	for round := 0; round < 300; round++ {
		l := randomLayer(&rng, 1)
		w, h := uint64(l.Width), uint64(l.Height)
		g := NewGrid(&l, l.Width, l.Height)
		require.Equal(t, l.Width, g.Width())
		require.Equal(t, l.Height, g.Height())
		bpp := l.BitsPerPixel()
		row := (w*bpp + 7) / 8
		var shift, start uint64
		for c := range l.Channels {
			n := uint64(l.Channels[c].Bits)
			px, py := rng.below(w), rng.below(h)
			want := 8*py*row + px*bpp + shift
			if l.Planar {
				planeRow := (w*n + 7) / 8
				want = 8*(start+py*planeRow) + px*n
				start += planeRow * h
			}
			require.Equal(t, want, g.Position(c, uint32(px), uint32(py)))
			shift += n
		}
		if l.Planar {
			require.Equal(t, start, g.Size())
		} else {
			require.Equal(t, row*h, g.Size())
		}
	}
}

func TestTileGeometry(t *testing.T) {
	l := Layer{Width: 10, Height: 9, TileWidth: 4, TileHeight: 4, Channels: []Channel{{Name: "a", Type: UInt, Bits: 8}}}
	assert.Equal(t, uint32(3), l.TilesX())
	assert.Equal(t, uint32(3), l.TilesY())
	assert.Equal(t, Rect{X: 8, Y: 8, Width: 2, Height: 1}, l.TileRect(2, 2))

	l.TileWidth, l.TileHeight = 0, 0
	assert.Equal(t, uint32(1), l.TilesX())
	assert.Equal(t, uint32(10), l.TileRect(0, 0).Width)

	l.Width = 0
	w, h := l.TileSize()
	assert.Equal(t, uint32(1), w)
	assert.Equal(t, uint32(9), h)
	assert.Zero(t, l.TilesX())
}

// A size that does not fit saturates and does not wrap.
func TestGridSizeSaturates(t *testing.T) {
	pad := Channel{Type: Pad, Bits: 64}
	huge := Layer{Channels: []Channel{pad, pad, pad, pad}}
	assert.Equal(t, TooLarge, NewGrid(&huge, 0xFFFFFFFF, 0xFFFFFFFF).Size())
	huge.Planar = true
	assert.Equal(t, TooLarge, NewGrid(&huge, 0xFFFFFFFF, 0xFFFFFFFF).Size())
}

func TestFillData(t *testing.T) {
	rng := testRand{4}
	for round := 0; round < 100; round++ {
		l := randomLayer(&rng, 0)
		g := NewGrid(&l, l.Width, l.Height)
		want := make([]byte, g.Size())
		for c := range l.Channels {
			for y := uint32(0); y < l.Height; y++ {
				for x := uint32(0); x < l.Width; x++ {
					g.Set(want, c, x, y, l.Channels[c].Fill)
				}
			}
		}
		require.Equal(t, want, FillData(&l, g))
	}
}
