// Tests of the errors of the writer.

package imgpazer

import (
	"errors"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

func tiledImage() Image {
	return Image{Layers: []Layer{{
		Name: "a", Width: 4, Height: 4, TileWidth: 2, TileHeight: 2,
		Channels: []Channel{{Name: "v", Type: UInt, Bits: 8}},
	}}}
}

func TestWriterRefusesBadImages(t *testing.T) {
	setChannel := func(c Channel) func(*Image) {
		return func(img *Image) { img.Layers[0].Channels[0] = c }
	}
	for name, breakIt := range map[string]func(*Image){
		"no channels":       func(img *Image) { img.Layers[0].Channels = nil },
		"too many channels": func(img *Image) { img.Layers[0].Channels = make([]Channel, maxChannels+1) },
		"wide uint":         setChannel(Channel{Name: "v", Type: UInt, Bits: 65}),
		"odd float":         setChannel(Channel{Name: "v", Type: Float, Bits: 24}),
		"narrow snorm":      setChannel(Channel{Name: "v", Type: SNorm, Bits: 1}),
		"wide ufloat":       setChannel(Channel{Name: "v", Type: UFloat, Bits: 12}),
		"unknown type":      setChannel(Channel{Name: "v", Type: UFloat + 1, Bits: 8}),
		"wide fill":         setChannel(Channel{Name: "v", Type: UInt, Bits: 8, Fill: 0x100}),
		"channel name":      setChannel(Channel{Name: "\xff", Type: UInt, Bits: 8}),
		"pad fill": func(img *Image) {
			img.Layers[0].Channels = append(img.Layers[0].Channels, Channel{Type: Pad, Bits: 4, Fill: 1})
		},
		"channel repeats": func(img *Image) {
			img.Layers[0].Channels = append(img.Layers[0].Channels, img.Layers[0].Channels[0])
		},
		"layer repeats": func(img *Image) { img.Layers = append(img.Layers, img.Layers[0]) },
		"layer name":    func(img *Image) { img.Layers[0].Name = "\xff" },
		"attribute repeats": func(img *Image) {
			img.Attributes = []Attribute{U64Attr("k", 1), StringAttr("k", "v")}
		},
		"attribute name": func(img *Image) { img.Attributes = []Attribute{StringAttr("\xff", "v")} },
		"attribute length": func(img *Image) {
			img.Layers[0].Attributes = []Attribute{{Name: "k", Type: AttrF64, Value: []byte{1, 2, 3}}}
		},
		"unknown filter": func(img *Image) { img.Layers[0].Filter = FilterPredict + 1 },
		"large filtered tile": func(img *Image) { // the predictor bytes put it over the limit
			l := &img.Layers[0]
			l.Width, l.Height, l.TileWidth, l.TileHeight = 1, 0x80000000, 0, 0
		},
		"large tile": func(img *Image) {
			l := &img.Layers[0]
			l.Width, l.Height, l.TileWidth, l.TileHeight = 0x10000, 0x10000, 0, 0
		},
		"large tile table": func(img *Image) {
			l := &img.Layers[0]
			l.Width, l.Height, l.TileWidth, l.TileHeight = 0x10000, 0x10000, 1, 1
		},
	} {
		t.Run(name, func(t *testing.T) {
			img := tiledImage()
			breakIt(&img)
			f := &memFile{}
			w, err := NewWriter(f, img, nil)
			require.ErrorIs(t, err, ErrInvalid)
			assert.Nil(t, w)
			assert.Empty(t, f.bytes)
		})
	}
}

// A misuse is an error and leaves the writer usable.
func TestWriterMisuse(t *testing.T) {
	f := &memFile{}
	w, err := NewWriter(f, tiledImage(), nil)
	require.NoError(t, err)
	tile := []byte{1, 2, 3, 4}
	assert.ErrorIs(t, w.WriteTile(0, 0, 0, tile[:3]), ErrInvalid)
	assert.ErrorIs(t, w.WriteTile(0, 2, 0, tile), ErrInvalid)
	assert.ErrorIs(t, w.WriteTile(1, 0, 0, tile), ErrInvalid)
	assert.ErrorIs(t, w.WriteTile(-1, 0, 0, tile), ErrInvalid)
	require.NoError(t, w.WriteTile(0, 0, 0, tile))
	assert.ErrorIs(t, w.WriteTile(0, 0, 0, tile), ErrInvalid)
	assert.ErrorIs(t, w.ShareTile(0, 1, 0, 0, 1, 1), ErrInvalid)
	assert.ErrorIs(t, w.ShareTile(0, 0, 0, 0, 0, 0), ErrInvalid)
	assert.ErrorIs(t, w.ShareTile(0, 5, 0, 0, 0, 0), ErrInvalid)
	assert.ErrorIs(t, w.ShareTile(0, 1, 0, 0, 5, 0), ErrInvalid)
	require.NoError(t, w.ShareTile(0, 1, 0, 0, 0, 0))
	assert.ErrorIs(t, w.WriteLayer(0, tile, false), ErrInvalid)
	assert.ErrorIs(t, w.WriteLayer(3, tile, false), ErrInvalid)
	require.NoError(t, w.Finish())
	assert.ErrorIs(t, w.Finish(), ErrInvalid)
	assert.ErrorIs(t, w.WriteTile(0, 1, 1, tile), ErrInvalid)
	assert.ErrorIs(t, w.WriteLayer(0, make([]byte, 16), false), ErrInvalid)

	r := mustOpen(t, f.bytes)
	assert.Equal(t, r.TileOffset(0, 0, 0), r.TileOffset(0, 1, 0))
	assert.Zero(t, r.TileOffset(0, 0, 1))
	got, err := r.ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, []byte{1, 2, 1, 2, 3, 4, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0}, got)
	_, err = r.ReadTile(0, 2, 0)
	assert.ErrorIs(t, err, ErrInvalid)
	_, err = r.ReadLayer(1)
	assert.ErrorIs(t, err, ErrInvalid)
}

func TestShareTileNeedsEqualSizes(t *testing.T) {
	img := tiledImage()
	img.Layers[0].Width = 3
	w, err := NewWriter(&memFile{}, img, nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteTile(0, 0, 0, []byte{1, 2, 3, 4}))
	assert.ErrorIs(t, w.ShareTile(0, 1, 0, 0, 0, 0), ErrInvalid)
}

// WriteLayer keeps the tiles that are already written.
func TestWriteLayerSkipsWrittenTiles(t *testing.T) {
	f := &memFile{}
	w, err := NewWriter(f, tiledImage(), nil)
	require.NoError(t, err)
	require.NoError(t, w.WriteTile(0, 0, 0, []byte{9, 9, 9, 9}))
	require.NoError(t, w.WriteLayer(0, []byte{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, false))
	require.NoError(t, w.Finish())
	got, err := mustOpen(t, f.bytes).ReadLayer(0)
	require.NoError(t, err)
	assert.Equal(t, []byte{9, 9, 2, 3, 9, 9, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, got)
}

// A codec that does not exist is an error, not a tile that is silently not compressed.
func TestWriterWithAnUnknownCodec(t *testing.T) {
	w, err := NewWriter(&memFile{}, tiledImage(), &WriterOptions{Codec: 999})
	require.NoError(t, err)
	assert.ErrorIs(t, w.WriteLayer(0, make([]byte, 16), false), binpazer.ErrCodecUnavailable)
	assert.ErrorIs(t, w.Finish(), binpazer.ErrCodecUnavailable)
}

var errDisk = errors.New("disk error")

type brokenDisk struct{}

func (brokenDisk) Write([]byte) (int, error) { return 0, errDisk }

func (brokenDisk) ReadAt([]byte, int64) (int, error) { return 0, errDisk }

// An output that refuses bytes stops the writer.
func TestWriterPassesOutputErrors(t *testing.T) {
	w, err := NewWriter(brokenDisk{}, tiledImage(), nil)
	require.NoError(t, err)
	require.ErrorIs(t, w.Finish(), errDisk)
	require.ErrorIs(t, w.Finish(), errDisk)
	require.ErrorIs(t, w.WriteTile(0, 0, 0, []byte{1, 2, 3, 4}), errDisk)
}

// The writer takes a copy, so a later change to the caller's image does not reach the file.
func TestWriterCopiesTheImage(t *testing.T) {
	img := sampleImage(FilterNone)
	f := &memFile{}
	w, err := NewWriter(f, img, &WriterOptions{WriterGUID: TileGUID, WriterName: "other"})
	require.NoError(t, err)
	require.Zero(t, img.Layers[maskLayer].TileWidth)
	img.Layers[0].Name = "changed"
	img.Layers[0].Channels[0].Name = "changed"
	img.Attributes[0].Value[0] = 'X'
	require.NoError(t, w.Finish())
	want := sampleImage(FilterNone)
	requireSameImage(t, &want, mustOpen(t, f.bytes).Image())

	c, err := binpazer.NewReader(&memReader{data: f.bytes})
	require.NoError(t, err)
	assert.Equal(t, TileGUID, c.WriterGUID)
	assert.Equal(t, "other", c.WriterName)
}

func TestBuildDirectoryNeedsATablePerLayer(t *testing.T) {
	img := tiledImage()
	_, err := BuildDirectory(&img, nil)
	require.ErrorIs(t, err, ErrInvalid)
}
