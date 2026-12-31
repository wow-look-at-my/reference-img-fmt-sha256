// Tests of damaged files.

package imgpazer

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

// damageOptions gives plain tiles and predict-filtered tiles, each with and without a CRC.
var damageOptions = []WriterOptions{
	{NoCRC: true},
	{NoCRC: false},
	{NoCRC: true, Codec: binpazer.CodecStored},
	{NoCRC: false, Codec: binpazer.CodecStored},
}

// The header holds the file length, so every proper prefix is an error.
func TestTruncation(t *testing.T) {
	for _, opt := range damageOptions {
		f := &memFile{}
		writeSampleTo(t, f, &opt, FilterAuto)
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
	for _, opt := range damageOptions {
		noCRC := opt.NoCRC
		f := &memFile{}
		writeSampleTo(t, f, &opt, FilterAuto)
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
		if !noCRC {
			assert.Less(t, survived, 1500)
		}
	}
}

func FuzzReader(f *testing.F) {
	for _, name := range []string{
		"example.imgpazer", "sample.imgpazer", "sample-stored.imgpazer", "sample-predict.imgpazer",
		"cpp-deflate.imgpazer", "cpp-zstd.imgpazer", "cpp-lz4.imgpazer",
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
