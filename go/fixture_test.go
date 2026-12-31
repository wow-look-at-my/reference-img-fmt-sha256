// The recipe of the shared fixtures, and the helpers of every test.

package imgpazer

import (
	"bytes"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

const (
	maskLayer   = 2
	hdrLayer    = 4
	aliasLayer  = 7
	paddedLayer = 8
)

func splitmix64(x uint64) uint64 {
	x += 0x9E3779B97F4A7C15
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9
	x = (x ^ (x >> 27)) * 0x94D049BB133111EB
	return x ^ (x >> 31)
}

type testRand struct{ state uint64 }

func (r *testRand) next() uint64 {
	v := splitmix64(r.state)
	r.state++
	return v
}

func (r *testRand) below(n uint64) uint64 { return r.next() % n }

func (r *testRand) fill(b []byte) {
	for i := range b {
		b[i] = byte(r.next())
	}
}

// memFile is a growable file in memory.
type memFile struct {
	bytes []byte
	pos   int
}

func (f *memFile) Write(p []byte) (int, error) {
	if grow := f.pos + len(p) - len(f.bytes); grow > 0 {
		f.bytes = append(f.bytes, make([]byte, grow)...)
	}
	n := copy(f.bytes[f.pos:], p)
	f.pos += n
	return n, nil
}

func (f *memFile) Seek(offset int64, whence int) (int64, error) {
	switch whence {
	case io.SeekCurrent:
		offset += int64(f.pos)
	case io.SeekEnd:
		offset += int64(len(f.bytes))
	}
	if offset < 0 {
		return 0, fmt.Errorf("seek to %d", offset)
	}
	f.pos = int(offset)
	return offset, nil
}

// fixtureSample is the raw sample of a fixture pixel.
func fixtureSample(c Channel, layer, channel int, x, y uint32) uint64 {
	if c.Type == Pad {
		return 0
	}
	key := uint64(layer)<<48 | uint64(channel)<<32 | uint64(y)<<16 | uint64(x)
	return splitmix64(key) & BitMask(uint(c.Bits))
}

func sampleImage(filter Filter) Image {
	mask := Layer{Name: "mask", X: 4, Y: 2, Width: 7, Height: 5, Channels: []Channel{{Name: "m", Type: UInt, Bits: 1}}}
	alias := mask
	alias.Name = "alias"
	alias.X = 0
	alias.Y = 0
	img := Image{
		Width:  16,
		Height: 12,
		Attributes: []Attribute{
			StringAttr("title", "imgpazer sample"),
			F64Attr("gamma", 2.2),
			U64Attr("frame", 7),
			I64Attr("offset", -3, 4),
			BytesAttr("blob", []byte{1, 2, 3, 4, 5}),
		},
		Layers: []Layer{
			{
				Name: "color", Width: 16, Height: 12, TileWidth: 8, TileHeight: 8,
				Channels: []Channel{
					{Name: "R", Type: UNorm, Bits: 8, SRGB: true},
					{Name: "G", Type: UNorm, Bits: 8, SRGB: true},
					{Name: "B", Type: UNorm, Bits: 8, SRGB: true},
					{Name: "A", Type: UNorm, Bits: 8},
				},
				Attributes: []Attribute{StringAttr("space", "sRGB")},
			},
			{Name: "depth", Width: 16, Height: 12, Channels: []Channel{{Name: "Z", Type: Float, Bits: 32}}},
			mask,
			{
				Name: "packed", X: -2, Y: -1, Width: 5, Height: 3,
				Channels: []Channel{
					{Name: "B", Type: UNorm, Bits: 5},
					{Name: "G", Type: UNorm, Bits: 6},
					{Name: "R", Type: UNorm, Bits: 5},
				},
			},
			{
				Name: "hdr", X: 1, Y: 1, Width: 10, Height: 9, TileWidth: 4, TileHeight: 4, Planar: true,
				Channels: []Channel{
					{Name: "R", Type: Float, Bits: 16, Fill: 0x3C00},
					{Name: "G", Type: Float, Bits: 16},
					{Name: "B", Type: Float, Bits: 16},
					{Name: "id", Type: UInt, Bits: 12, Fill: 0xABC},
					{Type: Pad, Bits: 4},
				},
			},
			{
				Name: "wide", Width: 3, Height: 2,
				Channels: []Channel{
					{Name: "u", Type: UInt, Bits: 64},
					{Name: "s", Type: SInt, Bits: 33},
					{Name: "d", Type: Float, Bits: 64},
					{Name: "n", Type: SNorm, Bits: 7},
					{Name: "f11", Type: UFloat, Bits: 11},
					{Name: "f10", Type: UFloat, Bits: 10},
					{Name: "b", Type: UInt, Bits: 1},
				},
			},
			{Name: "empty", Channels: []Channel{{Name: "x", Type: UInt, Bits: 8}}},
			alias,
			// Most of each pixel is unused, so the predict filter gives the smaller tile with any codec.
			{Name: "padded", Width: 6, Height: 4, Channels: []Channel{{Name: "v", Type: UInt, Bits: 12}, {Type: Pad, Bits: 20}}},
		},
	}
	for i := range img.Layers {
		img.Layers[i].Filter = filter
	}
	return img
}

// layerData is the packed data of a whole fixture layer. In hdr, each tile
// with an odd coordinate sum holds only the fill.
func layerData(img *Image, li int) []byte {
	l := &img.Layers[li]
	src := li
	if li == aliasLayer {
		src = maskLayer
	}
	g := NewGrid(l, l.Width, l.Height)
	data := make([]byte, g.Size())
	tw, th := l.TileSize()
	for y := uint32(0); y < l.Height; y++ {
		for x := uint32(0); x < l.Width; x++ {
			fill := li == hdrLayer && (x/tw+y/th)&1 == 1
			for c := range l.Channels {
				v := l.Channels[c].Fill
				if !fill {
					v = fixtureSample(l.Channels[c], src, c, x, y)
				}
				g.Set(data, c, x, y, v)
			}
		}
	}
	return data
}

func writeSampleTo(t testing.TB, out io.Writer, opt *WriterOptions, filter Filter) {
	t.Helper()
	img := sampleImage(filter)
	w, err := NewWriter(out, img, opt)
	require.NoError(t, err)
	for li := range img.Layers {
		if li == aliasLayer {
			require.NoError(t, w.ShareTile(li, 0, 0, maskLayer, 0, 0))
			continue
		}
		require.NoError(t, w.WriteLayer(li, layerData(&img, li), li == hdrLayer))
	}
	require.NoError(t, w.Finish())
}

func writeSample(t testing.TB, codec uint16, filter Filter) []byte {
	t.Helper()
	f := &memFile{}
	writeSampleTo(t, f, &WriterOptions{Codec: codec}, filter)
	return f.bytes
}

// writeExample writes the file of the Example section of SPEC.md.
func writeExample(t testing.TB) []byte {
	t.Helper()
	f := &memFile{}
	img := Image{Width: 4, Height: 2, Layers: []Layer{
		{Name: "mask", Width: 4, Height: 2, Channels: []Channel{{Name: "m", Type: UInt, Bits: 1}}},
	}}
	w, err := NewWriter(f, img, &WriterOptions{NoCRC: true})
	require.NoError(t, err)
	require.NoError(t, w.WriteTile(0, 0, 0, []byte{0x0D, 0x02}))
	require.NoError(t, w.Finish())
	return f.bytes
}

func fixturePath(name string) string { return filepath.Join("..", "testdata", name) }

func readFixture(t testing.TB, name string) []byte {
	t.Helper()
	data, err := os.ReadFile(fixturePath(name))
	require.NoError(t, err)
	return data
}

func openBytes(data []byte, opt *ReaderOptions) (*Reader, error) {
	return NewReader(bytes.NewReader(data), int64(len(data)), opt)
}

func mustOpen(t testing.TB, data []byte) *Reader {
	t.Helper()
	r, err := openBytes(data, nil)
	require.NoError(t, err)
	return r
}

func requireSameAttrs(t testing.TB, want, got []Attribute) {
	t.Helper()
	require.Len(t, got, len(want))
	for i := range want {
		require.Equal(t, want[i].Name, got[i].Name)
		require.Equal(t, want[i].Type, got[i].Type)
		require.True(t, bytes.Equal(want[i].Value, got[i].Value), "attribute %q", want[i].Name)
	}
}

func requireSameImage(t testing.TB, want, got *Image) {
	t.Helper()
	require.Equal(t, [2]uint32{want.Width, want.Height}, [2]uint32{got.Width, got.Height})
	requireSameAttrs(t, want.Attributes, got.Attributes)
	require.Len(t, got.Layers, len(want.Layers))
	for i := range want.Layers {
		x, y := want.Layers[i], got.Layers[i]
		requireSameAttrs(t, x.Attributes, y.Attributes)
		x.Attributes, y.Attributes = nil, nil
		x.TileWidth, x.TileHeight = x.TileSize()
		x.Filter = FilterAuto // a file does not hold the policy
		require.Equal(t, x, y)
	}
}

// rawFile writes a container around hand-made blocks.
type rawFile struct {
	t    testing.TB
	file memFile
	w    *binpazer.Writer
}

func imageDefs() []binpazer.TypeDef {
	return []binpazer.TypeDef{
		{TypeID: DirectoryTypeID, GUID: DirectoryGUID, Name: "ImageDirectory"},
		{TypeID: TileTypeID, GUID: TileGUID, Name: "ImageTile"},
	}
}

func newRawFile(t testing.TB, defs []binpazer.TypeDef) *rawFile {
	t.Helper()
	f := &rawFile{t: t}
	var err error
	f.w, err = binpazer.NewWriter(&f.file, WriterGUID, "raw", defs)
	require.NoError(t, err)
	return f
}

// block writes a block and returns its offset.
func (f *rawFile) block(typeID, flags uint16, payload []byte) uint64 {
	f.t.Helper()
	at, err := f.w.Put(typeID, flags, payload)
	require.NoError(f.t, err)
	return at
}

func (f *rawFile) finish() []byte {
	f.t.Helper()
	require.NoError(f.t, f.w.Finish())
	return f.file.bytes
}
