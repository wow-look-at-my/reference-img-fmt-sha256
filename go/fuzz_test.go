// Tests of damaged files.

package imgpazer

import (
	"bytes"
	"encoding/binary"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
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

// Every prefix that cuts a tile or the directory is an error. The Block Index and
// the footer are only recommended, so a cut at a block boundary after the
// directory leaves a whole image behind. The C++ reader accepts the same prefixes.
func TestTruncation(t *testing.T) {
	for _, noCRC := range []bool{false, true} {
		f := &memFile{}
		writeSampleTo(t, f, &WriterOptions{NoCRC: noCRC})
		good := f.bytes
		want, err := readAll(good)
		require.NoError(t, err)
		index := int(binary.LittleEndian.Uint64(good[len(good)-16:]))
		var accepted []int
		for n := range good {
			got, err := readAll(good[:n])
			if err == nil {
				accepted = append(accepted, n)
				require.Equal(t, want, got)
			}
		}
		assert.Equal(t, []int{index, len(good) - 16, len(good) - 8}, accepted)
	}
}

func TestBitFlips(t *testing.T) {
	for _, noCRC := range []bool{false, true} {
		f := &memFile{}
		writeSampleTo(t, f, &WriterOptions{NoCRC: noCRC})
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
		"example.imgpazer", "sample.imgpazer", "sample-stored.imgpazer",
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
