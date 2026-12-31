// Tests of damaged files.

package refimg

import (
	"bytes"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

const smallAlloc = 1 << 16

// readAll reads every layer and returns the first error.
func readAll(data []byte) ([][]byte, error) {
	r, err := openBytes(data, &ReaderOptions{MaxAlloc: smallAlloc})
	if err != nil {
		return nil, err
	}
	layers := make([][]byte, len(r.Image().Layers))
	for i := range layers {
		got, readErr := r.ReadLayer(i)
		if readErr != nil && err == nil {
			err = readErr
		}
		layers[i] = got
	}
	return layers, err
}

// damageCases gives the tiles of each filter, with and without a CRC.
var damageCases = []struct {
	opt    WriterOptions
	filter Filter
}{
	{WriterOptions{NoCRC: true}, FilterNone},
	{WriterOptions{NoCRC: false}, FilterNone},
	{WriterOptions{NoCRC: true, Codec: binpazer.CodecStored}, FilterPredict},
	{WriterOptions{NoCRC: false, Codec: binpazer.CodecStored}, FilterPredict},
	{WriterOptions{NoCRC: true}, FilterRans},
	{WriterOptions{NoCRC: false}, FilterRans},
}

// The header holds the file length, so every proper prefix is an error.
func TestTruncation(t *testing.T) {
	for _, tc := range damageCases {
		f := &memFile{}
		writeSampleTo(t, f, &tc.opt, tc.filter)
		_, err := readAll(f.bytes)
		require.NoError(t, err)
		for n := range f.bytes {
			_, err := readAll(f.bytes[:n])
			require.Error(t, err, "cut at %d", n)
		}
		_, err = readAll(append(bytes.Clone(f.bytes), 0))
		require.ErrorIs(t, err, ErrFormat, "a byte follows the file")
	}
}

func TestBitFlips(t *testing.T) {
	for _, tc := range damageCases {
		f := &memFile{}
		writeSampleTo(t, f, &tc.opt, tc.filter)
		rng := testRand{6}
		survived := 0
		for round := 0; round < 6000; round++ {
			bad := bytes.Clone(f.bytes)
			bad[rng.below(uint64(len(bad)))] ^= 1 << rng.below(8)
			if _, err := readAll(bad); err == nil {
				survived++
			}
		}
		// With a CRC on each block, only damage outside the checked bytes goes unseen.
		if !tc.opt.NoCRC {
			assert.Less(t, survived, 1500)
		}
	}
}

// fuzzLayers covers each row path of the filters, and more than one rANS block.
func fuzzLayers() []Layer {
	return []Layer{
		{Width: 5, Height: 3, Channels: []Channel{{Type: UInt, Bits: 8}}},
		{Width: 5, Height: 3, Channels: []Channel{{Type: SNorm, Bits: 13}, {Type: Pad, Bits: 3}}},
		{Width: 3, Height: 4, Planar: true, Channels: []Channel{{Type: Float, Bits: 32}, {Type: UInt, Bits: 1}}},
		{Width: 2, Height: 2, Channels: []Channel{{Type: SInt, Bits: 64}, {Type: UInt, Bits: 63}}},
		{Width: 0, Height: 3, Channels: []Channel{{Type: UInt, Bits: 9}}},
		{Width: 66, Height: 65, Channels: []Channel{{Type: UInt, Bits: 2}}},
	}
}

func FuzzPredictDecode(f *testing.F) {
	layers := fuzzLayers()
	rng := testRand{7}
	for i := range layers {
		l := &layers[i]
		g := NewGrid(l, l.Width, l.Height)
		data := make([]byte, g.Size())
		rng.fill(data)
		coded := PredictEncode(l, g, data)
		noise := make([]byte, len(coded))
		rng.fill(noise)
		noisy := append(bytes.Clone(coded[:l.Height]), noise[l.Height:]...)
		for _, in := range [][]byte{coded, coded[:len(coded)-1], noise, noisy, make([]byte, len(coded))} {
			f.Add(uint8(i), in)
		}
	}
	f.Fuzz(func(t *testing.T, which uint8, in []byte) {
		l := &layers[int(which)%len(layers)]
		g := NewGrid(l, l.Width, l.Height)
		out, back := make([]byte, g.Size()), make([]byte, g.Size())
		if !PredictDecode(l, g, in, out) {
			return
		}
		require.True(t, PredictDecode(l, g, PredictEncode(l, g, out), back))
		require.Equal(t, out, back)
	})
}

func FuzzRansDecode(f *testing.F) {
	layers := fuzzLayers()
	rng := testRand{12}
	for i := range layers {
		l := &layers[i]
		g := NewGrid(l, l.Width, l.Height)
		data := make([]byte, g.Size())
		rng.fill(data)
		coded, ok := RansEncode(l, g, data)
		require.True(f, ok)
		noise := bytes.Clone(coded)
		rng.fill(noise[len(noise)/2:])
		for _, in := range [][]byte{coded, coded[:len(coded)-1], noise, make([]byte, len(coded)), nil} {
			f.Add(uint8(i), in)
		}
	}
	f.Fuzz(func(t *testing.T, which uint8, in []byte) {
		l := &layers[int(which)%len(layers)]
		g := NewGrid(l, l.Width, l.Height)
		out, back := make([]byte, g.Size()), make([]byte, g.Size())
		if !RansDecode(l, g, in, out) {
			return
		}
		coded, ok := RansEncode(l, g, out)
		require.True(t, ok)
		require.True(t, RansDecode(l, g, coded, back))
		require.Equal(t, out, back)
	})
}

func FuzzReader(f *testing.F) {
	for _, name := range []string{
		"example.refimg", "sample.refimg", "sample-stored.refimg", "sample-predict.refimg", "sample-auto.refimg",
		"sample-rans.refimg",
		"cpp-deflate.refimg", "cpp-zstd.refimg", "cpp-lz4.refimg",
	} {
		data := readFixture(f, name)
		f.Add(data)
		for _, n := range []int{0, 7, 56, 72, 208, len(data) / 2, len(data) - 16, len(data) - 1} {
			f.Add(data[:min(n, len(data))])
		}
	}
	f.Fuzz(func(t *testing.T, data []byte) {
		layers, err := readAll(data)
		if err != nil {
			return
		}
		r := mustOpen(t, data)
		for i := range layers {
			l := &r.Image().Layers[i]
			require.Equal(t, NewGrid(l, l.Width, l.Height).Size(), uint64(len(layers[i])))
		}
	})
}
