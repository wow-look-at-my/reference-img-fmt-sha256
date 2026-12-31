// The read half of the Image Directory.

package imgpazer

import (
	"encoding/binary"
	"fmt"
	"unicode/utf8"

	"github.com/wow-look-at-my/go-containers/set"
)

func malformed(format string, args ...any) error {
	return fmt.Errorf("%w: "+format, append([]any{ErrFormat}, args...)...)
}

// directoryParser checks each region against the payload before it reads the region.
type directoryParser struct {
	p []byte
	// The regions of a directory do not overlap, so their sizes add up to the payload length at most.
	budget uint64

	layerStride, channelStride, attributeStride uint64
}

func (d *directoryParser) size() uint64 { return uint64(len(d.p)) }

func (d *directoryParser) u16(at uint64) uint16 { return binary.LittleEndian.Uint16(d.p[at:]) }

func (d *directoryParser) u32(at uint64) uint32 { return binary.LittleEndian.Uint32(d.p[at:]) }

func (d *directoryParser) u64(at uint64) uint64 { return binary.LittleEndian.Uint64(d.p[at:]) }

func (d *directoryParser) spend(size uint64) error {
	if size > d.budget {
		return malformed("directory regions overlap")
	}
	d.budget -= size
	return nil
}

func (d *directoryParser) region(off uint32, count, stride, align uint64, what string) error {
	if count == 0 {
		return nil
	}
	at := uint64(off)
	if at%align != 0 {
		return malformed("%s: the offset is not aligned", what)
	}
	if at > d.size() || count > (d.size()-at)/stride {
		return malformed("%s: the region is outside the directory", what)
	}
	return d.spend(count * stride)
}

func (d *directoryParser) name(off uint32, what string) (string, error) {
	if off == 0 {
		return "", nil
	}
	at := uint64(off)
	if at%4 != 0 {
		return "", malformed("%s: the name offset is not aligned", what)
	}
	if at > d.size() || d.size()-at < 5 {
		return "", malformed("%s: the name is outside the directory", what)
	}
	n := uint64(d.u32(at))
	if n > d.size()-at-5 {
		return "", malformed("%s: the name is outside the directory", what)
	}
	text := d.p[at+4 : at+4+n]
	if d.p[at+4+n] != 0 {
		return "", malformed("%s: the name has no terminator", what)
	}
	if !utf8.Valid(text) {
		return "", malformed("%s: the name is not UTF-8", what)
	}
	if err := d.spend(n + 5); err != nil {
		return "", err
	}
	return string(text), nil
}

func (d *directoryParser) attributes(off, count uint32, what string) ([]Attribute, error) {
	if count == 0 {
		return nil, nil
	}
	if err := d.region(off, uint64(count), d.attributeStride, 4, what); err != nil {
		return nil, err
	}
	out := make([]Attribute, count)
	seen := set.New[string]()
	for i := range out {
		a := &out[i]
		r := uint64(off) + uint64(i)*d.attributeStride
		var err error
		if a.Name, err = d.name(d.u32(r), what); err != nil {
			return nil, err
		}
		if !seen.Add(a.Name) {
			return nil, malformed("%s: an attribute name repeats", what)
		}
		a.Type = d.u32(r + 4)
		at, n := d.u32(r+8), uint64(d.u32(r+12))
		align := uint64(4)
		if wideAttr(a.Type) {
			align = 8
			if n%8 != 0 {
				return nil, malformed("%s: a value length is not a multiple of 8", what)
			}
		}
		if err := d.region(at, n, 1, align, what); err != nil {
			return nil, err
		}
		if n != 0 {
			a.Value = append([]byte(nil), d.p[uint64(at):uint64(at)+n]...)
		}
	}
	return out, nil
}

func (d *directoryParser) channels(off, count uint32) ([]Channel, error) {
	if count == 0 || count > maxChannels {
		return nil, malformed("layer: the channel count is out of range")
	}
	if err := d.region(off, uint64(count), d.channelStride, 4, "channels"); err != nil {
		return nil, err
	}
	out := make([]Channel, count)
	names := set.New[string]()
	for i := range out {
		c := &out[i]
		r := uint64(off) + uint64(i)*d.channelStride
		var err error
		if c.Name, err = d.name(d.u32(r), "channel"); err != nil {
			return nil, err
		}
		c.Type = SampleType(d.u16(r + 4))
		c.Bits = d.u16(r + 6)
		if !legalBits(c.Type, c.Bits) {
			return nil, malformed("channel: the type or the width is not in SPEC.md")
		}
		c.SRGB = d.u32(r+8)&1 != 0
		if c.Type == Pad {
			continue // a reader ignores the fill
		}
		c.Fill = d.u64(r + 16)
		if c.Fill&^BitMask(uint(c.Bits)) != 0 {
			return nil, malformed("channel: fill has bits above the width")
		}
		if !names.Add(c.Name) {
			return nil, malformed("a channel name repeats")
		}
	}
	return out, nil
}

func (d *directoryParser) tileTable(off uint32, count uint64) ([]uint64, error) {
	if err := d.region(off, count, 8, 8, "tile table"); err != nil {
		return nil, err
	}
	if count == 0 {
		return nil, nil
	}
	out := make([]uint64, count)
	for i := range out {
		out[i] = d.u64(uint64(off) + uint64(i)*8)
		if out[i]%8 != 0 {
			return nil, malformed("tile table: an entry is not a multiple of 8")
		}
	}
	return out, nil
}

func (d *directoryParser) layer(r uint64, l *Layer, names *set.Set[string]) ([]uint64, error) {
	var err error
	if l.Name, err = d.name(d.u32(r), "layer"); err != nil {
		return nil, err
	}
	if !names.Add(l.Name) {
		return nil, malformed("a layer name repeats")
	}
	l.Planar = d.u32(r+4)&1 != 0
	l.X = int32(d.u32(r + 8))
	l.Y = int32(d.u32(r + 12))
	l.Width = d.u32(r + 16)
	l.Height = d.u32(r + 20)
	l.TileWidth = d.u32(r + 24)
	l.TileHeight = d.u32(r + 28)
	if l.TileWidth == 0 || l.TileHeight == 0 {
		return nil, malformed("layer: a tile size is 0")
	}
	switch d.u32(r + 52) {
	case 0:
		l.Filter = FilterNone
	case 1:
		l.Filter = FilterPredict
	default:
		return nil, malformed("layer: the filter is not known")
	}
	if l.Channels, err = d.channels(d.u32(r+36), d.u32(r+32)); err != nil {
		return nil, err
	}
	if l.Attributes, err = d.attributes(d.u32(r+48), d.u32(r+44), "layer attributes"); err != nil {
		return nil, err
	}
	return d.tileTable(d.u32(r+40), l.tileTotal())
}

func (d *directoryParser) parse() (*Image, [][]uint64, error) {
	if d.size() < headerSize {
		return nil, nil, malformed("the directory is shorter than its header")
	}
	if err := d.spend(headerSize); err != nil {
		return nil, nil, err
	}
	if v := d.u16(0); v != VersionMajor {
		return nil, nil, fmt.Errorf("%w: directory version %d", ErrVersion, v)
	}
	img := &Image{Width: d.u32(8), Height: d.u32(12)}
	d.layerStride = uint64(d.u16(32))
	d.channelStride = uint64(d.u16(34))
	d.attributeStride = uint64(d.u16(36))
	if d.layerStride < layerRecordSize || d.channelStride < channelRecordSize || d.attributeStride < attributeRecordSize ||
		(d.layerStride|d.channelStride|d.attributeStride)%8 != 0 {
		return nil, nil, malformed("a record size is not legal")
	}
	var err error
	if img.Attributes, err = d.attributes(d.u32(28), d.u32(24), "image attributes"); err != nil {
		return nil, nil, err
	}
	count, at := d.u32(16), d.u32(20)
	if err := d.region(at, uint64(count), d.layerStride, 4, "layers"); err != nil {
		return nil, nil, err
	}
	img.Layers = make([]Layer, count)
	tiles := make([][]uint64, count)
	names := set.New[string]()
	for i := range img.Layers {
		if tiles[i], err = d.layer(uint64(at)+uint64(i)*d.layerStride, &img.Layers[i], &names); err != nil {
			return nil, nil, err
		}
	}
	return img, tiles, nil
}

// ParseDirectory reads an Image Directory payload. It returns the image and the
// tile table of each layer.
func ParseDirectory(payload []byte) (*Image, [][]uint64, error) {
	d := &directoryParser{p: payload, budget: uint64(len(payload))}
	return d.parse()
}
