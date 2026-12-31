// The write half of the Image Directory.

package refimg

import (
	"encoding/binary"
	"math"
)

// The sizes of the directory records.
const (
	headerSize          = 40
	layerRecordSize     = 56
	channelRecordSize   = 24
	attributeRecordSize = 16
)

// directoryBuilder lays a directory out in the canonical order of SPEC.md.
type directoryBuilder struct {
	bytes []byte
	end   uint64
}

// reserve claims an aligned region. The bytes exist after the next grow.
func (d *directoryBuilder) reserve(size, align uint64) uint64 {
	at := (d.end + align - 1) / align * align
	d.end = at + size
	return at
}

// tooLarge reports a directory whose offsets do not fit their fields.
func (d *directoryBuilder) tooLarge() bool { return d.end > math.MaxUint32 }

func (d *directoryBuilder) grow() bool {
	if d.tooLarge() {
		return false
	}
	d.bytes = append(d.bytes, make([]byte, d.end-uint64(len(d.bytes)))...)
	return true
}

func (d *directoryBuilder) u16(at uint64, v uint16) { binary.LittleEndian.PutUint16(d.bytes[at:], v) }

func (d *directoryBuilder) u32(at uint64, v uint32) { binary.LittleEndian.PutUint32(d.bytes[at:], v) }

func (d *directoryBuilder) u64(at, v uint64) { binary.LittleEndian.PutUint64(d.bytes[at:], v) }

// name appends a string with its length and terminator, and returns its offset.
func (d *directoryBuilder) name(s string) uint32 {
	if s == "" {
		return 0
	}
	at := d.reserve(4+uint64(len(s))+1, 4)
	if !d.grow() {
		return 0
	}
	d.u32(at, uint32(len(s)))
	copy(d.bytes[at+4:], s)
	return uint32(at)
}

func (d *directoryBuilder) value(a *Attribute) uint32 {
	if len(a.Value) == 0 {
		return 0
	}
	align := uint64(4)
	if wideAttr(a.Type) {
		align = 8
	}
	at := d.reserve(uint64(len(a.Value)), align)
	if !d.grow() {
		return 0
	}
	copy(d.bytes[at:], a.Value)
	return uint32(at)
}

func (d *directoryBuilder) attributes(at uint64, attrs []Attribute) {
	for i := range attrs {
		a := &attrs[i]
		record := at + uint64(i)*attributeRecordSize
		d.u32(record, d.name(a.Name))
		d.u32(record+4, a.Type)
		d.u32(record+8, d.value(a))
		d.u32(record+12, uint32(len(a.Value)))
	}
}

// layerRegions holds the offsets of the arrays of one layer.
type layerRegions struct{ channels, attributes, tiles uint64 }

func (d *directoryBuilder) layer(record uint64, l *Layer, at layerRegions, tiles []uint64) {
	tw, th := l.TileSize()
	d.u32(record, d.name(l.Name))
	d.u32(record+4, flag(l.Planar))
	d.u32(record+8, uint32(l.X))
	d.u32(record+12, uint32(l.Y))
	d.u32(record+16, l.Width)
	d.u32(record+20, l.Height)
	d.u32(record+24, tw)
	d.u32(record+28, th)
	d.u32(record+32, uint32(len(l.Channels)))
	d.u32(record+36, uint32(at.channels))
	d.u32(record+40, uint32(at.tiles))
	d.u32(record+44, uint32(len(l.Attributes)))
	d.u32(record+48, arrayOffset(at.attributes, len(l.Attributes)))
	for i := range l.Channels {
		c := &l.Channels[i]
		cr := at.channels + uint64(i)*channelRecordSize
		d.u32(cr, d.name(c.Name))
		d.u16(cr+4, uint16(c.Type))
		d.u16(cr+6, c.Bits)
		d.u32(cr+8, flag(c.SRGB))
		d.u64(cr+16, c.Fill)
	}
	d.attributes(at.attributes, l.Attributes)
	for i, entry := range tiles {
		d.u64(at.tiles+uint64(i)*8, entry)
	}
}

func flag(set bool) uint32 {
	if set {
		return 1
	}
	return 0
}

// arrayOffset gives an empty array the offset zero.
func arrayOffset(at uint64, count int) uint32 {
	if count == 0 {
		return 0
	}
	return uint32(at)
}

// BuildDirectory returns the Image Directory payload. tiles holds the tile
// table of each layer. A directory that does not fit in a block is an ErrInvalid error.
func BuildDirectory(img *Image, tiles [][]uint64) ([]byte, error) {
	if len(tiles) != len(img.Layers) {
		return nil, invalid("%d tile tables for %d layers", len(tiles), len(img.Layers))
	}
	d := &directoryBuilder{}
	d.reserve(headerSize, 8)
	layersAt := d.reserve(uint64(len(img.Layers))*layerRecordSize, 8)
	attrsAt := d.reserve(uint64(len(img.Attributes))*attributeRecordSize, 8)
	regions := make([]layerRegions, len(img.Layers))
	for i := range img.Layers {
		regions[i].channels = d.reserve(uint64(len(img.Layers[i].Channels))*channelRecordSize, 8)
		regions[i].attributes = d.reserve(uint64(len(img.Layers[i].Attributes))*attributeRecordSize, 8)
	}
	usesRans := false
	for i := range tiles {
		if len(tiles[i]) != 0 {
			regions[i].tiles = d.reserve(uint64(len(tiles[i]))*8, 8)
		}
		for _, entry := range tiles[i] {
			if entry != 0 && entry&entryFilterBits == entryRans {
				usesRans = true
			}
		}
	}
	if !d.grow() {
		return nil, invalid("the directory is too large")
	}

	minor := VersionMinor
	if usesRans {
		minor = VersionMinorRans
	}
	d.u16(0, VersionMajor)
	d.u16(2, minor)
	d.u32(8, img.Width)
	d.u32(12, img.Height)
	d.u32(16, uint32(len(img.Layers)))
	d.u32(20, arrayOffset(layersAt, len(img.Layers)))
	d.u32(24, uint32(len(img.Attributes)))
	d.u32(28, arrayOffset(attrsAt, len(img.Attributes)))
	d.u16(32, layerRecordSize)
	d.u16(34, channelRecordSize)
	d.u16(36, attributeRecordSize)

	d.attributes(attrsAt, img.Attributes)
	for i := range img.Layers {
		d.layer(layersAt+uint64(i)*layerRecordSize, &img.Layers[i], regions[i], tiles[i])
	}
	if d.tooLarge() {
		return nil, invalid("the directory is too large")
	}
	return d.bytes, nil
}
