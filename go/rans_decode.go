// The decoder of the rANS tile filter.

package refimg

import "encoding/binary"

// ransReader decodes one stream. The state takes words from the front, and
// the raw bits come from the back.
type ransReader struct {
	in   []byte // the words that the front did not take
	back []byte // the words of the stream after the state
	x    uint32
	used uint // the raw bits that are read
	ok   bool
}

func newRansReader(stream []byte) *ransReader {
	return &ransReader{in: stream[4:], back: stream[4:], x: binary.LittleEndian.Uint32(stream), ok: true}
}

func (r *ransReader) word() uint32 {
	if len(r.in) < 2 {
		r.ok = false
		return 0
	}
	v := binary.LittleEndian.Uint16(r.in)
	r.in = r.in[2:]
	return uint32(v)
}

// step leaves the interval of the slot and takes a word when the state is low.
func (r *ransReader) step(start, freq uint32) {
	r.x = freq*(r.x/ransScale) + r.x%ransScale - start
	if r.x < ransLow {
		r.x = r.x<<16 | r.word()
	}
}

func (r *ransReader) bits(k uint) uint64 {
	freq := uint32(1) << (ransScaleBits - k)
	v := r.x % ransScale / freq
	r.step(v*freq, freq)
	return uint64(v)
}

// token reads a token with a table that is not empty.
func (r *ransReader) token(end []uint16) byte {
	slot := r.x % ransScale
	start, t := uint32(0), 0
	for uint32(end[t]) <= slot {
		start = uint32(end[t])
		t++
	}
	r.step(start, uint32(end[t])-start)
	return byte(t)
}

// raw reads the next n raw bits.
func (r *ransReader) raw(n uint) uint64 {
	var v uint64
	for i := range n {
		at := len(r.back) - 2*int(r.used/16+1)
		if at < 0 {
			r.ok = false
			return 0
		}
		v |= uint64(binary.LittleEndian.Uint16(r.back[at:])>>(r.used%16)&1) << i
		r.used++
	}
	return v
}

func (r *ransReader) done() bool {
	return r.ok && r.x == ransLow && len(r.in) == 2*int((r.used+15)/16) && r.raw(-r.used%16) == 0
}

func (r *ransReader) sample(token byte) uint64 {
	if token < 16 {
		return uint64(token)
	}
	n := 4 + uint(token-16)/2
	return uint64(2+token%2)<<(n-1) | r.raw(n-1)
}

// ransTables reads the tables from pos and returns the offset after them. False means that a table is not legal.
func ransTables(in []byte, pos uint64, limit int) (tables [ransContexts][]uint16, end uint64, ok bool) {
	size := uint64(len(in))
	for k := range tables {
		if size-pos < 2 {
			return tables, 0, false
		}
		count := int(binary.LittleEndian.Uint16(in[pos:]))
		pos += 2
		if count > limit || size-pos < 2*uint64(count) {
			return tables, 0, false
		}
		last := uint16(0)
		for range count {
			stop := binary.LittleEndian.Uint16(in[pos:])
			pos += 2
			if stop < last || stop > ransScale {
				return tables, 0, false
			}
			tables[k] = append(tables[k], stop)
			last = stop
		}
		if count > 0 && last != ransScale {
			return tables, 0, false
		}
	}
	return tables, pos, true
}

// ransDecoder decodes the blocks of one channel.
type ransDecoder struct {
	g       *Grid
	out     []byte
	channel int
	ch      *Channel
	tables  [ransContexts][]uint16

	keys   [ransArea]uint64
	tokens [ransArea]byte
}

func (d *ransDecoder) block(stream []byte, r Rect) bool {
	if len(stream) < 4 {
		return false
	}
	in := newRansReader(stream)
	predictor := int(in.bits(2))
	w, h := int(r.Width), int(r.Height)
	for i := range w * h {
		table := d.tables[ransContext(d.tokens[:], w, i%w, i/w)]
		if len(table) == 0 {
			return false
		}
		d.tokens[i] = in.token(table)
		d.keys[i] = in.sample(d.tokens[i])
	}
	if !in.done() {
		return false
	}
	n := uint(d.ch.Bits)
	var prev []uint64
	var raw [ransSide]uint64
	for y := 0; y < h; y++ {
		row := d.keys[y*w : (y+1)*w]
		var edge uint64
		if y > 0 {
			edge = prev[0]
		}
		decodeRow(byte(ransPredictor(predictor, y)), row, prev, edge, edge, BitMask(n))
		orderRaws(d.ch.Type, n, raw[:w], row)
		d.g.storeRow(d.out, d.channel, r.X, r.Y+uint32(y), raw[:w])
		prev = row
	}
	return true
}

func (d *ransDecoder) section(in []byte) bool {
	size := uint64(len(in))
	blocks := ransBlocks(d.g.width) * ransBlocks(d.g.height)
	if size/4 < blocks+1 {
		return false
	}
	tables, pos, ok := ransTables(in, 4*(blocks+1), ransTokenLimit(uint(d.ch.Bits)))
	if !ok || uint64(binary.LittleEndian.Uint32(in)) != pos || uint64(binary.LittleEndian.Uint32(in[4*blocks:])) != size {
		return false
	}
	d.tables = tables
	for b := uint64(0); b < blocks; b++ {
		from := uint64(binary.LittleEndian.Uint32(in[4*b:]))
		to := uint64(binary.LittleEndian.Uint32(in[4*b+4:]))
		if from > to || to > size || !d.block(in[from:to], ransBlockRect(d.g, b)) {
			return false
		}
	}
	return true
}

// RansDecode inverts the rANS filter into out, which the caller gives with each
// byte clear and at the size of the grid. False means that in is not legal.
func RansDecode(l *Layer, g *Grid, in []byte, out []byte) bool {
	coded := codedChannels(l)
	size, at := uint64(len(in)), 4*uint64(len(coded))
	if size < at || uint64(len(out)) != g.size {
		return false
	}
	if len(coded) == 0 {
		return size == 0
	}
	if uint64(binary.LittleEndian.Uint32(in)) != at {
		return false
	}
	for k, c := range coded {
		to := size
		if k+1 < len(coded) {
			to = uint64(binary.LittleEndian.Uint32(in[4*k+4:]))
		}
		if at > to || to > size {
			return false
		}
		d := &ransDecoder{g: g, out: out, channel: c, ch: &l.Channels[c]}
		if !d.section(in[at:to]) {
			return false
		}
		at = to
	}
	return true
}
