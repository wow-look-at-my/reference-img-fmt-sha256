// Package refimg reads and writes refimg files: layered images on the
// binpazer container. SPEC.md at the repository root defines the format.
package refimg

import (
	"encoding/binary"
	"errors"
	"fmt"
	"math"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// The version of the Image Directory that this package writes.
const (
	VersionMajor     uint16 = 1
	VersionMinor     uint16 = 0
	VersionMinorRans uint16 = 1
)

// The type ids that Writer gives the image blocks.
const (
	DirectoryTypeID uint16 = 1
	TileTypeID      uint16 = 2
)

// The GUIDs of the format.
var (
	WriterGUID    = binpazer.GUID{'r', 'e', 'f', 'i', 'm', 'g', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
	DirectoryGUID = binpazer.GUID{'r', 'e', 'f', 'i', 'm', 'g', 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}
	TileGUID      = binpazer.GUID{'r', 'e', 'f', 'i', 'm', 'g', 0, 0, 0, 0, 0, 0, 0, 0, 0, 2}
)

// Match these with errors.Is. A checksum error is binpazer.ErrCRCMismatch, a
// missing codec is binpazer.ErrCodecUnavailable, and an IO error passes through.
var (
	// ErrNotImage means that the input is not a binpazer file, or has no Image Directory type.
	ErrNotImage = errors.New("refimg: not an image")
	// ErrVersion means a container or directory version that this package does not read.
	ErrVersion = errors.New("refimg: unsupported version")
	// ErrFormat means that the file breaks a rule of SPEC.md.
	ErrFormat = errors.New("refimg: invalid file")
	ErrLimit  = errors.New("refimg: allocation limit exceeded")
	// ErrInvalid means that the caller gave an image or an argument that SPEC.md does not allow.
	ErrInvalid = errors.New("refimg: invalid argument")
)

// SampleType says how the bits of a sample give its value.
type SampleType uint16

const (
	Pad SampleType = iota
	UInt
	SInt
	UNorm
	SNorm
	Float
	UFloat
)

// Channel is one named component of each pixel of a layer.
type Channel struct {
	Name string
	Type SampleType
	Bits uint16
	SRGB bool
	Fill uint64 // raw sample of this channel in an absent tile
}

// The value types of an attribute.
const (
	AttrBytes uint32 = iota
	AttrString
	AttrU64
	AttrI64
	AttrF64
)

// Attribute is a named value that the format does not interpret.
type Attribute struct {
	Name  string
	Type  uint32
	Value []byte
}

func BytesAttr(name string, v []byte) Attribute {
	return Attribute{Name: name, Type: AttrBytes, Value: append([]byte(nil), v...)}
}

func StringAttr(name, text string) Attribute {
	return Attribute{Name: name, Type: AttrString, Value: []byte(text)}
}

func U64Attr(name string, v ...uint64) Attribute {
	return wordsAttr(name, AttrU64, v, func(x uint64) uint64 { return x })
}

func I64Attr(name string, v ...int64) Attribute {
	return wordsAttr(name, AttrI64, v, func(x int64) uint64 { return uint64(x) })
}

func F64Attr(name string, v ...float64) Attribute {
	return wordsAttr(name, AttrF64, v, math.Float64bits)
}

func wordsAttr[T any](name string, typ uint32, v []T, bits func(T) uint64) Attribute {
	value := make([]byte, 0, len(v)*8)
	for _, x := range v {
		value = binary.LittleEndian.AppendUint64(value, bits(x))
	}
	return Attribute{Name: name, Type: typ, Value: value}
}

func fromWords[T any](value []byte, conv func(uint64) T) []T {
	out := make([]T, len(value)/8)
	for i := range out {
		out[i] = conv(binary.LittleEndian.Uint64(value[i*8:]))
	}
	return out
}

func (a Attribute) Text() string { return string(a.Value) }

func (a Attribute) U64s() []uint64 {
	return fromWords(a.Value, func(w uint64) uint64 { return w })
}

func (a Attribute) I64s() []int64 {
	return fromWords(a.Value, func(w uint64) int64 { return int64(w) })
}

func (a Attribute) F64s() []float64 { return fromWords(a.Value, math.Float64frombits) }

// A tile table entry is a block offset with the filter of the tile in its low bits.
const (
	entryFilterBits uint64 = 7
	entryPredict    uint64 = 1
	entryRans       uint64 = 2
)

func entryOffset(entry uint64) uint64 { return entry &^ entryFilterBits }

func entryFilter(entry uint64) Filter {
	switch entry & entryFilterBits {
	case entryPredict:
		return FilterPredict
	case entryRans:
		return FilterRans
	default:
		return FilterNone
	}
}

// Filter says how tile data is rewritten before the codec.
type Filter uint32

const (
	// FilterAuto is a policy for a writer. With a codec, each tile takes the smaller of its encodings.
	FilterAuto Filter = iota
	FilterNone
	FilterPredict
	FilterRans
)

func (f Filter) String() string {
	switch f {
	case FilterAuto:
		return "auto"
	case FilterNone:
		return "none"
	case FilterPredict:
		return "predict"
	case FilterRans:
		return "rans"
	}
	return fmt.Sprintf("filter %d", uint32(f))
}

// Layer is a named grid of pixels at a position on the canvas.
type Layer struct {
	Name          string
	X, Y          int32
	Width, Height uint32
	// A zero tile size means that the layer is not tiled.
	TileWidth, TileHeight uint32
	Planar                bool
	// Filter is the policy of a writer. A file holds the filter of each tile, so a reader leaves this at zero.
	Filter     Filter
	Channels   []Channel
	Attributes []Attribute
}

// Image describes the canvas and every layer. It holds no pixels.
type Image struct {
	Width, Height uint32
	Layers        []Layer
	Attributes    []Attribute
}

// FindLayer returns the index of the layer with this name.
func (img *Image) FindLayer(name string) (int, bool) {
	for i := range img.Layers {
		if img.Layers[i].Name == name {
			return i, true
		}
	}
	return 0, false
}

// FindChannel returns the index of the channel with this name. It skips pad channels.
func (l *Layer) FindChannel(name string) (int, bool) {
	for i := range l.Channels {
		if l.Channels[i].Type != Pad && l.Channels[i].Name == name {
			return i, true
		}
	}
	return 0, false
}

// Rect is a rectangle of pixels in a layer.
type Rect struct{ X, Y, Width, Height uint32 }

func tileSpan(tile, extent uint32) uint32 {
	if tile == 0 {
		return max(extent, 1)
	}
	return tile
}

func tileCount(extent, tile uint32) uint32 {
	return uint32((uint64(extent) + uint64(tile) - 1) / uint64(tile))
}

// TileSize returns the explicit tile size, which is never zero.
func (l *Layer) TileSize() (w, h uint32) {
	return tileSpan(l.TileWidth, l.Width), tileSpan(l.TileHeight, l.Height)
}

// TilesX returns the number of tile columns.
func (l *Layer) TilesX() uint32 { return tileCount(l.Width, tileSpan(l.TileWidth, l.Width)) }

// TilesY returns the number of tile rows.
func (l *Layer) TilesY() uint32 { return tileCount(l.Height, tileSpan(l.TileHeight, l.Height)) }

func (l *Layer) tileTotal() uint64 { return uint64(l.TilesX()) * uint64(l.TilesY()) }

func (l *Layer) hasTile(tx, ty uint32) bool { return tx < l.TilesX() && ty < l.TilesY() }

func (l *Layer) tileIndex(tx, ty uint32) uint64 { return uint64(ty)*uint64(l.TilesX()) + uint64(tx) }

// TileRect returns the pixels of the layer that a tile covers, clipped to the
// layer. The tile must exist.
func (l *Layer) TileRect(tx, ty uint32) Rect {
	tw, th := l.TileSize()
	x0, y0 := uint64(tx)*uint64(tw), uint64(ty)*uint64(th)
	return Rect{
		X:      uint32(x0),
		Y:      uint32(y0),
		Width:  uint32(min(x0+uint64(tw), uint64(l.Width)) - x0),
		Height: uint32(min(y0+uint64(th), uint64(l.Height)) - y0),
	}
}

// BitsPerPixel returns the sum of the channel widths.
func (l *Layer) BitsPerPixel() uint64 {
	var n uint64
	for i := range l.Channels {
		n += uint64(l.Channels[i].Bits)
	}
	return n
}

func cloneAttributes(attrs []Attribute) []Attribute {
	out := append([]Attribute(nil), attrs...)
	for i := range out {
		out[i].Value = append([]byte(nil), out[i].Value...)
	}
	return out
}

// clone returns a copy that shares no slice with the original.
func (img *Image) clone() Image {
	out := *img
	out.Attributes = cloneAttributes(img.Attributes)
	out.Layers = append([]Layer(nil), img.Layers...)
	for i := range out.Layers {
		l := &out.Layers[i]
		l.Channels = append([]Channel(nil), l.Channels...)
		l.Attributes = cloneAttributes(l.Attributes)
	}
	return out
}
