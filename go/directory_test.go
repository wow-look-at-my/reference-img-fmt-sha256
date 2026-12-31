// Tests of damaged directories.

package refimg

import (
	"encoding/binary"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// The offsets of the records of smallImage in its directory payload.
const (
	smallLayer     = 40
	smallFileAttr  = 96
	smallChannel   = 112
	smallLayerAttr = 160
)

var smallTile = []byte{1, 2, 3, 4, 5, 6, 7, 8}

func smallImage() Image {
	return Image{
		Width:  2,
		Height: 2,
		Layers: []Layer{{
			Name: "L", Width: 2, Height: 2,
			Channels:   []Channel{{Name: "a", Type: UInt, Bits: 8}, {Name: "b", Type: UInt, Bits: 8}},
			Attributes: []Attribute{StringAttr("note", "hi")},
		}},
		Attributes: []Attribute{U64Attr("n", 5)},
	}
}

func smallDirectory(t testing.TB, tileAt uint64) []byte {
	t.Helper()
	img := smallImage()
	d, err := BuildDirectory(&img, [][]uint64{{tileAt}})
	require.NoError(t, err)
	return d
}

// patchedFile writes a small image whose directory the patch changes.
func patchedFile(t testing.TB, patch func(d []byte) []byte) []byte {
	t.Helper()
	f := newRawFile(t, imageDefs())
	at := f.block(TileTypeID, binpazer.FlagCritical, smallTile)
	f.block(DirectoryTypeID, binpazer.FlagCritical, patch(smallDirectory(t, at)))
	return f.finish()
}

func put16(at int, v uint16) func([]byte) []byte {
	return func(d []byte) []byte {
		binary.LittleEndian.PutUint16(d[at:], v)
		return d
	}
}

func put32(at int, v uint32) func([]byte) []byte {
	return func(d []byte) []byte {
		binary.LittleEndian.PutUint32(d[at:], v)
		return d
	}
}

func put64(at int, v uint64) func([]byte) []byte {
	return func(d []byte) []byte {
		binary.LittleEndian.PutUint64(d[at:], v)
		return d
	}
}

func fieldAt(d []byte, at int) int { return int(binary.LittleEndian.Uint32(d[at:])) }

func TestPatchedDirectories(t *testing.T) {
	layer, channel := smallLayer, smallChannel
	good := smallDirectory(t, 8)
	name := fieldAt(good, layer)
	require.NotZero(t, name)
	tiles := fieldAt(good, layer+40)
	setByte := func(at int, v byte) func([]byte) []byte {
		return func(d []byte) []byte {
			d[at] = v
			return d
		}
	}
	for _, tc := range []struct {
		name  string
		patch func([]byte) []byte
		want  error
	}{
		{"no change", func(d []byte) []byte { return d }, nil},
		{"larger major version", put16(0, 2), ErrVersion},
		{"zero major version", put16(0, 0), ErrVersion},
		{"larger minor version", put16(2, 9), nil},
		{"short header", func(d []byte) []byte { return d[:39] }, ErrFormat},
		{"no bytes", func([]byte) []byte { return nil }, ErrFormat},
		{"small layer record", put16(32, 48), ErrFormat},
		{"odd channel record", put16(34, 28), ErrFormat},
		{"small attribute record", put16(36, 8), ErrFormat},
		{"layer count", put32(16, 1000000), ErrFormat},
		{"layers not aligned", put32(20, 42), ErrFormat},
		{"layers outside", put32(20, 0xFFFFFFF0), ErrFormat},
		{"attribute count", put32(24, 0x10000000), ErrFormat},
		{"zero tile width", put32(layer+24, 0), ErrFormat},
		{"zero tile height", put32(layer+28, 0), ErrFormat},
		{"no channels", put32(layer+32, 0), ErrFormat},
		{"channel count over the limit", put32(layer+32, 65536), ErrFormat},
		{"channel count outside", put32(layer+32, 60000), ErrFormat},
		{"tile table not aligned", put32(layer+40, 4), ErrFormat},
		{"tile table outside", put32(layer+16, 0xFFFFFFFF), ErrFormat},
		{"reserved field", put32(layer+52, 0xFFFFFFFF), nil},
		{"unknown sample type", put16(channel+4, 7), ErrFormat},
		{"zero width", put16(channel+6, 0), ErrFormat},
		{"large width", put16(channel+6, 65), ErrFormat},
		{"wide fill", put64(channel+16, 0x100), ErrFormat},
		{"odd word value", put32(smallFileAttr+12, 7), ErrFormat},
		{"word value not aligned", put32(smallFileAttr+8, 4), ErrFormat},
		{"value outside", put32(smallLayerAttr+12, 0x7FFFFFFF), ErrFormat},
		{"channel name repeats", put32(channel+24, uint32(fieldAt(good, channel))), ErrFormat},
		{"regions overlap", func(d []byte) []byte {
			return put32(layer+44, 3)(put32(layer+48, uint32(channel))(d))
		}, ErrFormat},
		{"name not UTF-8", setByte(name+4, 0xFF), ErrFormat},
		{"name with no terminator", setByte(name+5, 1), ErrFormat},
		{"name length", put32(name, 0xFFFFFF00), ErrFormat},
		{"name not aligned", put32(layer, 2), ErrFormat},
		{"name at the end", put32(layer, uint32(len(good))&^3), ErrFormat},
		{"name outside", put32(layer, 0xFFFFFFFC), ErrFormat},
		{"empty name", put32(layer, 0), nil},
		{"tile entry with an unknown filter", put64(tiles, 12), ErrFormat},
		{"tile entry with filter bits only", put64(tiles, 1), ErrFormat},
		{"tile entry with the next filter", func(d []byte) []byte { d[tiles] |= 3; return d }, ErrFormat},
		{"tile entry with a far filter", func(d []byte) []byte { d[tiles] |= 4; return d }, ErrFormat},
		{"tile entry with every filter bit", func(d []byte) []byte { d[tiles] |= 7; return d }, ErrFormat},
		{"tile entry with rANS bits only", put64(tiles, 2), ErrFormat},
		{"tile entry with the rANS filter", func(d []byte) []byte { d[tiles] |= 2; return d }, nil},
		{"tile entry with the predict filter", func(d []byte) []byte { d[tiles] |= 1; return d }, nil},
		{"tile entry outside", put64(tiles, 1<<20), ErrFormat},
		{"tile entry far outside", put64(tiles, 1<<60), ErrFormat},
		{"tile entry past every offset", put64(tiles, 1<<64-8), ErrFormat},
	} {
		t.Run(tc.name, func(t *testing.T) {
			_, err := openBytes(patchedFile(t, tc.patch), nil)
			if tc.want == nil {
				require.NoError(t, err)
			} else {
				require.ErrorIs(t, err, tc.want)
			}
		})
	}
}

func TestRepeatedNamesInADirectory(t *testing.T) {
	two := smallImage()
	second := two.Layers[0]
	second.Name = "M"
	two.Layers = append(two.Layers, second)
	two.Attributes = append(two.Attributes, U64Attr("o", 6))
	build := func(patch func([]byte) []byte) error {
		d, err := BuildDirectory(&two, [][]uint64{{0}, {0}})
		require.NoError(t, err)
		_, _, err = ParseDirectory(patch(d))
		return err
	}
	require.NoError(t, build(func(d []byte) []byte { return d }))
	copyName := func(from, to int) func([]byte) []byte {
		return func(d []byte) []byte { return put32(to, uint32(fieldAt(d, from)))(d) }
	}
	attrs := headerSize + 2*layerRecordSize
	assert.ErrorIs(t, build(copyName(headerSize, headerSize+layerRecordSize)), ErrFormat)
	assert.ErrorIs(t, build(copyName(attrs, attrs+attributeRecordSize)), ErrFormat)
}

// The reader ignores the fill of a pad channel and unknown flag bits.
func TestIgnoredFields(t *testing.T) {
	r := mustOpen(t, patchedFile(t, func(d []byte) []byte {
		put32(4, 0xFFFFFFFF)(d)
		put32(smallLayer+4, 0xFFFFFFFE)(d)
		put32(smallLayer+52, 7)(d)
		put32(smallChannel+8, 0xFFFFFFFE)(d)
		put16(smallChannel+4, uint16(Pad))(d)
		return put64(smallChannel+16, 0x55)(d)
	}))
	l := &r.Image().Layers[0]
	assert.False(t, l.Planar)
	assert.Equal(t, Channel{Name: "a", Type: Pad, Bits: 8}, l.Channels[0])
}

func TestUnknownAttributeTypeStaysAsBytes(t *testing.T) {
	r := mustOpen(t, patchedFile(t, put32(smallLayerAttr+4, 77)))
	assert.Equal(t, []Attribute{{Name: "note", Type: 77, Value: []byte("hi")}}, r.Image().Layers[0].Attributes)
}

// A reader steps by the stored record size, so a later minor version can add fields.
func TestLongerRecords(t *testing.T) {
	d := smallDirectory(t, 0)
	at := uint32(len(d)+7) &^ 7
	d = append(d, make([]byte, int(at)-len(d))...)
	d = append(d, d[smallLayer:smallLayer+layerRecordSize]...)
	d = append(d, make([]byte, 8)...)
	put32(20, at)(d)
	put16(32, layerRecordSize+8)(d)
	img, _, err := ParseDirectory(d)
	require.NoError(t, err)
	assert.Equal(t, "L", img.Layers[0].Name)
}
