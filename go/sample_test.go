// Tests against the shared fixtures.

package refimg

import (
	"bytes"
	"os"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

func TestExample(t *testing.T) {
	file := writeExample(t)
	require.Equal(t, readFixture(t, "example.refimg"), file)
	require.Len(t, file, 456)

	r := mustOpen(t, file)
	img := r.Image()
	assert.Equal(t, uint32(4), img.Width)
	assert.Equal(t, uint32(2), img.Height)
	require.Len(t, img.Layers, 1)
	assert.Equal(t, "mask", img.Layers[0].Name)
	assert.Equal(t, uint64(216), r.TileOffset(0, 0, 0))
	assert.Equal(t, uint64(240), r.DirectoryOffset())
	data, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, []byte{0x0D, 0x02}, data)
	assert.Equal(t, []uint64{1, 0, 1, 1, 0, 1, 0, 0}, UnpackRaw(NewGrid(&img.Layers[0], 4, 2), data, 0))
}

func checkSample(t *testing.T, file []byte, filter Filter) {
	t.Helper()
	want := sampleImage(filter)
	r := mustOpen(t, file)
	img := r.Image()
	requireSameImage(t, &want, img)
	for li := range want.Layers {
		data, err := r.ReadLayer(li)
		require.NoError(t, err)
		require.Equal(t, layerData(&want, li), data, "layer %d", li)
	}
	hdr := &want.Layers[hdrLayer]
	for ty := uint32(0); ty < hdr.TilesY(); ty++ {
		for tx := uint32(0); tx < hdr.TilesX(); tx++ {
			assert.Equal(t, (tx+ty)&1 == 1, r.TileOffset(hdrLayer, tx, ty) == 0)
		}
	}
	assert.Equal(t, r.TileOffset(maskLayer, 0, 0), r.TileOffset(aliasLayer, 0, 0))
	assert.NotZero(t, r.TileOffset(maskLayer, 0, 0))

	assert.Equal(t, "refimg sample", img.Attributes[0].Text())
	assert.Equal(t, []float64{2.2}, img.Attributes[1].F64s())
	assert.Equal(t, []uint64{7}, img.Attributes[2].U64s())
	assert.Equal(t, []int64{-3, 4}, img.Attributes[3].I64s())

	at, ok := img.FindLayer("hdr")
	assert.True(t, ok)
	assert.Equal(t, hdrLayer, at)
	_, ok = img.FindLayer("nope")
	assert.False(t, ok)
	at, ok = img.Layers[hdrLayer].FindChannel("id")
	assert.True(t, ok)
	assert.Equal(t, 3, at)
	_, ok = img.Layers[hdrLayer].FindChannel("")
	assert.False(t, ok)
}

func TestSampleMatchesTheFixtures(t *testing.T) {
	for _, tc := range []struct {
		name   string
		codec  uint16
		filter Filter
	}{
		{"sample.refimg", 0, FilterNone},
		{"sample-stored.refimg", binpazer.CodecStored, FilterNone},
		{"sample-predict.refimg", binpazer.CodecStored, FilterPredict},
		{"sample-auto.refimg", binpazer.CodecStored, FilterAuto},
		{"sample-rans.refimg", 0, FilterRans},
	} {
		t.Run(tc.name, func(t *testing.T) {
			file := writeSample(t, tc.codec, tc.filter)
			require.True(t, bytes.Equal(readFixture(t, tc.name), file), "the bytes differ from the fixture")
			checkSample(t, file, tc.filter)
		})
	}
}

// A writer that cannot seek leaves the file length unknown, and the file still reads.
func TestSampleToAStream(t *testing.T) {
	var plain bytes.Buffer
	writeSampleTo(t, &plain, nil, FilterAuto)
	require.Len(t, readFixture(t, "sample.refimg"), plain.Len())
	checkSample(t, plain.Bytes(), FilterNone)

	var packed bytes.Buffer
	writeSampleTo(t, &packed, &WriterOptions{Codec: binpazer.CodecZstd}, FilterAuto)
	checkSample(t, packed.Bytes(), FilterAuto)
	r, err := binpazer.NewReader(&packed)
	require.NoError(t, err)
	assert.Equal(t, uint16(binpazer.VersionMinorCompression), r.VersionMinor)
	assert.Equal(t, uint64(binpazer.FileLengthUnknown), r.FileLength)
}

func TestReadCppFixtures(t *testing.T) {
	for _, name := range []string{"cpp-deflate.refimg", "cpp-zstd.refimg", "cpp-lz4.refimg"} {
		t.Run(name, func(t *testing.T) { checkSample(t, readFixture(t, name), FilterAuto) })
	}
}

// The bytes of a codec depend on its library, so the fixtures are decoded and never compared.
func TestGoCodecFixtures(t *testing.T) {
	update := os.Getenv("REFIMG_UPDATE_GOLDEN") == "1"
	for name, codec := range map[string]uint16{
		"go-deflate.refimg": binpazer.CodecDeflate,
		"go-zstd.refimg":    binpazer.CodecZstd,
		"go-lz4.refimg":     binpazer.CodecLZ4,
	} {
		t.Run(name, func(t *testing.T) {
			file := writeSample(t, codec, FilterAuto)
			checkSample(t, file, FilterAuto)
			if update {
				require.NoError(t, os.WriteFile(fixturePath(name), file, 0o644))
			}
			checkSample(t, readFixture(t, name), FilterAuto)
		})
	}
}

func flatFile(t *testing.T, codec uint16) (file, data []byte) {
	t.Helper()
	img := Image{Layers: []Layer{{Name: "flat", Width: 256, Height: 256, Channels: []Channel{{Name: "v", Type: UInt, Bits: 16}}}}}
	data = bytes.Repeat([]byte{0x11}, 256*256*2)
	f := &memFile{}
	w, err := NewWriter(f, img, &WriterOptions{Codec: codec})
	require.NoError(t, err)
	require.NoError(t, w.WriteLayer(0, data, false))
	require.NoError(t, w.Finish())
	return f.bytes, data
}

// A layer of one value compresses, and damage in it is an error and not wrong pixels.
func TestCompression(t *testing.T) {
	file, want := flatFile(t, binpazer.CodecZstd)
	assert.Less(t, len(file), len(want)/4)
	r := mustOpen(t, file)
	got, err := r.ReadLayer(0)
	require.NoError(t, err)
	require.True(t, bytes.Equal(want, got))

	bad := append([]byte(nil), file...)
	bad[r.TileOffset(0, 0, 0)+8+16+4] ^= 0xFF
	_, err = mustOpen(t, bad).ReadLayer(0)
	require.ErrorIs(t, err, binpazer.ErrCRCMismatch)
}
