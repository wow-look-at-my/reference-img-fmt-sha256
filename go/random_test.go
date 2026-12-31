// Round trips of random images.

package imgpazer

import (
	"bytes"
	"fmt"
	"testing"

	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

func randomImage(rng *testRand) Image {
	img := Image{Width: uint32(rng.below(50)), Height: uint32(rng.below(50))}
	count := int(rng.below(5))
	for i := 0; i < count; i++ {
		l := randomLayer(rng, 0)
		l.Name = fmt.Sprintf("layer%d", i)
		if rng.below(3) == 0 {
			l.Attributes = append(l.Attributes, U64Attr("n", rng.next(), rng.next()))
		}
		if rng.below(3) == 0 {
			l.Attributes = append(l.Attributes, StringAttr("empty", ""))
		}
		img.Layers = append(img.Layers, l)
	}
	if rng.below(2) == 1 {
		img.Attributes = append(img.Attributes, BytesAttr("b", []byte{9, 8, 7}))
	}
	return img
}

// randomData packs random samples. With sparse set, some whole tiles hold the fill.
func randomData(rng *testRand, l *Layer, g *Grid, sparse bool) []byte {
	data := make([]byte, g.Size())
	tw, th := l.TileSize()
	for y := uint32(0); y < l.Height; y++ {
		for x := uint32(0); x < l.Width; x++ {
			fill := sparse && (x/tw+y/th)%3 == 0
			for c := range l.Channels {
				ch := &l.Channels[c]
				v := ch.Fill
				if !fill && ch.Type != Pad {
					v = rng.next() & BitMask(uint(ch.Bits))
				}
				g.Set(data, c, x, y, v)
			}
		}
	}
	return data
}

func writeTiles(t *testing.T, w *Writer, li int, whole *Grid, data []byte, sparse bool) {
	t.Helper()
	l := &w.Image().Layers[li]
	for ty := uint32(0); ty < l.TilesY(); ty++ {
		for tx := uint32(0); tx < l.TilesX(); tx++ {
			r := l.TileRect(tx, ty)
			g := NewGrid(l, r.Width, r.Height)
			tile := make([]byte, g.Size())
			CopyRegion(g, tile, 0, 0, whole, data, r.X, r.Y, r.Width, r.Height)
			if sparse && bytes.Equal(tile, FillData(l, g)) {
				continue
			}
			require.NoError(t, w.WriteTile(li, tx, ty, tile))
			require.NotZero(t, w.TileOffset(li, tx, ty))
		}
	}
}

func TestRandomRoundTrips(t *testing.T) {
	rng := testRand{5}
	codecs := []uint16{0, 0, binpazer.CodecStored, binpazer.CodecDeflate, binpazer.CodecZstd, binpazer.CodecLZ4}
	for round := 0; round < 200; round++ {
		img := randomImage(&rng)
		f := &memFile{}
		opt := &WriterOptions{NoCRC: rng.below(2) == 0, Codec: codecs[rng.below(uint64(len(codecs)))]}
		w, err := NewWriter(f, img, opt)
		require.NoError(t, err)
		data := make([][]byte, len(img.Layers))
		for i := range img.Layers {
			l := &w.Image().Layers[i]
			g := NewGrid(l, l.Width, l.Height)
			sparse := rng.below(2) == 1
			data[i] = randomData(&rng, l, g, sparse)
			if rng.below(2) == 1 {
				require.NoError(t, w.WriteLayer(i, data[i], sparse))
			} else {
				writeTiles(t, w, i, g, data[i], sparse)
			}
		}
		require.NoError(t, w.Finish())

		r := mustOpen(t, f.bytes)
		requireSameImage(t, w.Image(), r.Image())
		requireSameImage(t, &img, r.Image())
		for i := range data {
			got, err := r.ReadLayer(i)
			require.NoError(t, err)
			require.True(t, bytes.Equal(data[i], got), "round %d layer %d", round, i)
		}
	}
}
