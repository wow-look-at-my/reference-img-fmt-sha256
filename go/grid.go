// The packing of tile data.

package imgpazer

import (
	"encoding/binary"
	"math/bits"
)

// TooLarge is the size of a region that does not fit in an integer.
const TooLarge = ^uint64(0)

func mulSat(a, b uint64) uint64 {
	hi, lo := bits.Mul64(a, b)
	if hi != 0 {
		return TooLarge
	}
	return lo
}

func addSat(a, b uint64) uint64 {
	sum, carry := bits.Add64(a, b, 0)
	if carry != 0 {
		return TooLarge
	}
	return sum
}

// gridRun is a block of rows. A row holds one unit per pixel and is padded to a whole byte.
type gridRun struct {
	start    uint64 // byte offset in the data
	rowBytes uint64
	unitBits uint32
}

// position returns the bit position of the unit at a pixel.
func (r *gridRun) position(px, py uint32) uint64 {
	return 8*(r.start+uint64(py)*r.rowBytes) + uint64(px)*uint64(r.unitBits)
}

type gridChannel struct {
	run   int
	shift uint32
	bits  uint16
}

// Grid is the packing of a region of a layer: a tile, or the whole layer.
type Grid struct {
	width, height uint32
	size          uint64
	runs          []gridRun
	channels      []gridChannel
}

// NewGrid returns the packing of a region of this size.
func NewGrid(l *Layer, width, height uint32) *Grid {
	g := &Grid{width: width, height: height, channels: make([]gridChannel, len(l.Channels))}
	if l.Planar {
		g.runs = make([]gridRun, len(l.Channels))
		for i := range l.Channels {
			n := l.Channels[i].Bits
			r := gridRun{start: g.size, rowBytes: (uint64(width)*uint64(n) + 7) / 8, unitBits: uint32(n)}
			g.size = addSat(g.size, mulSat(r.rowBytes, uint64(height)))
			g.channels[i] = gridChannel{run: i, bits: n}
			g.runs[i] = r
		}
		return g
	}
	var r gridRun
	for i := range l.Channels {
		n := l.Channels[i].Bits
		g.channels[i] = gridChannel{shift: r.unitBits, bits: n}
		r.unitBits += uint32(n)
	}
	r.rowBytes = (uint64(width)*uint64(r.unitBits) + 7) / 8
	g.size = mulSat(r.rowBytes, uint64(height))
	g.runs = []gridRun{r}
	return g
}

func (g *Grid) Width() uint32 { return g.width }

func (g *Grid) Height() uint32 { return g.height }

// Size returns the data size in bytes, or TooLarge.
func (g *Grid) Size() uint64 { return g.size }

// Position returns the bit position of a sample in the data.
func (g *Grid) Position(c int, px, py uint32) uint64 {
	ch := &g.channels[c]
	return g.runs[ch.run].position(px, py) + uint64(ch.shift)
}

// Get returns the raw sample of a channel at a pixel.
func (g *Grid) Get(data []byte, c int, px, py uint32) uint64 {
	return ReadBits(data, g.Position(c, px, py), uint(g.channels[c].bits))
}

// Set stores the raw sample of a channel at a pixel.
func (g *Grid) Set(data []byte, c int, px, py uint32, raw uint64) {
	WriteBits(data, g.Position(c, px, py), uint(g.channels[c].bits), raw)
}

// wholeBytes reports whether every sample of a row from pos starts on a byte.
func wholeBytes(pos, step uint64) bool { return (pos|step)&7 == 0 }

// loadRow reads the raw samples of a channel from pixel x of a row.
func (g *Grid) loadRow(data []byte, c int, x, y uint32, out []uint64) {
	ch := &g.channels[c]
	pos, step := g.Position(c, x, y), uint64(g.runs[ch.run].unitBits)
	if wholeBytes(pos, step) {
		p, stride := data[pos/8:], int(step/8)
		switch ch.bits {
		case 8:
			for i := range out {
				out[i] = uint64(p[i*stride])
			}
			return
		case 16:
			for i := range out {
				out[i] = uint64(binary.LittleEndian.Uint16(p[i*stride:]))
			}
			return
		case 32:
			for i := range out {
				out[i] = uint64(binary.LittleEndian.Uint32(p[i*stride:]))
			}
			return
		case 64:
			for i := range out {
				out[i] = binary.LittleEndian.Uint64(p[i*stride:])
			}
			return
		}
	}
	for i := range out {
		out[i] = ReadBits(data, pos, uint(ch.bits))
		pos += step
	}
}

// storeRow stores the raw samples of a channel from pixel x of a row.
func (g *Grid) storeRow(data []byte, c int, x, y uint32, in []uint64) {
	ch := &g.channels[c]
	pos, step := g.Position(c, x, y), uint64(g.runs[ch.run].unitBits)
	if wholeBytes(pos, step) {
		p, stride := data[pos/8:], int(step/8)
		switch ch.bits {
		case 8:
			for i, v := range in {
				p[i*stride] = byte(v)
			}
			return
		case 16:
			for i, v := range in {
				binary.LittleEndian.PutUint16(p[i*stride:], uint16(v))
			}
			return
		case 32:
			for i, v := range in {
				binary.LittleEndian.PutUint32(p[i*stride:], uint32(v))
			}
			return
		case 64:
			for i, v := range in {
				binary.LittleEndian.PutUint64(p[i*stride:], v)
			}
			return
		}
	}
	for _, v := range in {
		WriteBits(data, pos, uint(ch.bits), v)
		pos += step
	}
}

// CopyRegion copies a rectangle between grids of the same layer.
func CopyRegion(dstGrid *Grid, dst []byte, dx, dy uint32, srcGrid *Grid, src []byte, sx, sy, w, h uint32) {
	for i := range dstGrid.runs {
		d, s := &dstGrid.runs[i], &srcGrid.runs[i]
		for row := uint32(0); row < h; row++ {
			CopyBits(dst, d.position(dx, dy+row), src, s.position(sx, sy+row), uint64(w)*uint64(d.unitBits))
		}
	}
}

// FillData returns the data of a region in which every sample is the fill of its channel.
func FillData(l *Layer, g *Grid) []byte {
	out := make([]byte, g.size)
	if g.width == 0 || g.height == 0 {
		return out
	}
	filled := false
	for c := range l.Channels {
		fill := l.Channels[c].Fill
		if fill == 0 {
			continue
		}
		filled = true
		for x := uint32(0); x < g.width; x++ {
			g.Set(out, c, x, 0, fill)
		}
	}
	if !filled {
		return out
	}
	for i := range g.runs {
		r := &g.runs[i]
		first := out[r.start : r.start+r.rowBytes]
		for y := uint64(1); y < uint64(g.height); y++ {
			copy(out[r.start+y*r.rowBytes:], first)
		}
	}
	return out
}
