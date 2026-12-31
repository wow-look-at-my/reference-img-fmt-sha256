// The rans tile filter (filter 2), shared with reference-video-fmt.

package refimg

import (
	"encoding/binary"
	"math/bits"
)

const (
	ransBlock         = 16
	ransCtxs          = 8
	ransDirect        = 16
	ransMaxTokenCount = 72
	ransScaleBits     = 11
	ransScale         = 1 << ransScaleBits
	ransLow           = 1 << 15
	ransStates        = 32
)

// RansWorkBytes returns the decoder working memory bound for a FilterRans tile, or TooLarge.
func RansWorkBytes(l *Layer, width, height uint32) uint64 {
	var planes uint64
	for i := range l.Channels {
		if c := &l.Channels[i]; c.Type != Pad {
			if c.Bits > 32 {
				planes += 2
			} else {
				planes++
			}
		}
	}
	if planes == 0 || width == 0 || height == 0 {
		return 0
	}
	// 8 decode tables (64 KiB) + 17-row coded/key strips (136 bytes/col) per internal plane.
	perPlane := addSat(65536, mulSat(uint64(width), 136))
	return mulSat(planes, perPlane)
}

type ransPlane struct {
	chanIdx int
	typ     SampleType
	bits    uint
	mask    uint32
	ref     int
	splitLo bool
	splitHi bool
}

func ransPlanes(l *Layer) []ransPlane {
	out := make([]ransPlane, 0, len(l.Channels))
	for ci := range l.Channels {
		ch := &l.Channels[ci]
		if ch.Type == Pad {
			continue
		}
		if ch.Bits <= 32 {
			ref := -1
			for q := len(out) - 1; q >= 0; q-- {
				if !out[q].splitLo && !out[q].splitHi && out[q].typ == ch.Type && out[q].bits == uint(ch.Bits) {
					ref = q
					break
				}
			}
			out = append(out, ransPlane{
				chanIdx: ci,
				typ:     ch.Type,
				bits:    uint(ch.Bits),
				mask:    ransBitMask32(uint(ch.Bits)),
				ref:     ref,
			})
		} else {
			hiBits := uint(ch.Bits - 32)
			out = append(out,
				ransPlane{
					chanIdx: ci,
					typ:     ch.Type,
					bits:    32,
					mask:    0xFFFFFFFF,
					ref:     -1,
					splitLo: true,
				},
				ransPlane{
					chanIdx: ci,
					typ:     ch.Type,
					bits:    hiBits,
					mask:    ransBitMask32(hiBits),
					ref:     -1,
					splitHi: true,
				},
			)
		}
	}
	return out
}

func ransCompatible(a *Layer, aw, ah uint32, b *Layer, bw, bh uint32) bool {
	if aw != bw || ah != bh {
		return false
	}
	ia, ib := 0, 0
	for {
		for ia < len(a.Channels) && a.Channels[ia].Type == Pad {
			ia++
		}
		for ib < len(b.Channels) && b.Channels[ib].Type == Pad {
			ib++
		}
		if ia == len(a.Channels) || ib == len(b.Channels) {
			return ia == len(a.Channels) && ib == len(b.Channels)
		}
		if a.Channels[ia].Type != b.Channels[ib].Type || a.Channels[ia].Bits != b.Channels[ib].Bits {
			return false
		}
		ia++
		ib++
	}
}

func ransBitMask32(n uint) uint32 {
	if n >= 32 {
		return 0xFFFFFFFF
	}
	return uint32(1)<<n - 1
}

func ransWrapSigned(d uint32, n uint) int32 {
	if n >= 32 {
		return int32(d)
	}
	sign := uint32(1) << (n - 1)
	return int32((d ^ sign) - sign)
}

func ransUabs(v int32) uint32 {
	if v < 0 {
		return 0 - uint32(v)
	}
	return uint32(v)
}

func ransResCost(r int32) uint64 {
	if r == 0 {
		return 1
	}
	return 4 + 2*uint64(bits.Len32(ransUabs(r)))
}

func ransMed(a, b, c uint32) uint32 {
	lo, hi := min(a, b), max(a, b)
	if c >= hi {
		return lo
	}
	if c <= lo {
		return hi
	}
	return a + b - c
}

func ransZigzag(v int32) uint32 {
	if v < 0 {
		return (uint32(v) << 1) ^ ^uint32(0)
	}
	return uint32(v) << 1
}

func ransUnzigzag(u uint32) int32 {
	return int32((u >> 1) ^ (0 - (u & 1)))
}

func ransTokenOf(u uint32) (tok uint, extra uint) {
	if u < ransDirect {
		return uint(u), 0
	}
	n := uint(bits.Len32(u)) - 1
	extra = n - 1
	tok = ransDirect + (n-4)*2 + uint((u>>(n-1))&1)
	return tok, extra
}

func ransTokenBits(tok uint) uint {
	if tok < ransDirect {
		return 0
	}
	return 3 + ((tok - ransDirect) >> 1)
}

func ransTokenValue(tok uint, raw uint32) uint32 {
	if tok < ransDirect {
		return uint32(tok)
	}
	t := tok - ransDirect
	n := 4 + (t >> 1)
	return (uint32(1) << n) | (uint32(t&1) << (n - 1)) | raw
}

func ransMaxTokens(n uint) uint {
	tok, _ := ransTokenOf(ransBitMask32(n))
	return tok + 1
}

func ransValueCtx(side uint64, up uint32) uint {
	t := side + uint64(up)
	if t < 3 {
		return uint(t)
	}
	c := 1 + uint(bits.Len64(t-1))
	if c >= ransCtxs {
		return ransCtxs - 1
	}
	return c
}

type ransProb struct {
	fast uint16
	slow uint16
}

func newRansProb() ransProb { return ransProb{fast: 1 << 15, slow: 1 << 15} }

func (p *ransProb) p15() uint32 { return (uint32(p.fast) + uint32(p.slow)) >> 2 }

func (p *ransProb) update(bit uint32) {
	if bit == 0 {
		p.fast += uint16((65536 - uint32(p.fast)) >> 4)
		p.slow += uint16((65536 - uint32(p.slow)) >> 7)
	} else {
		p.fast -= p.fast >> 4
		p.slow -= p.slow >> 7
	}
}

type ransRangeEncoder struct {
	low       uint64
	rng       uint32
	cache     byte
	cacheSize uint64
	out       []byte
}

func newRansRangeEncoder() ransRangeEncoder {
	return ransRangeEncoder{rng: 0xFFFFFFFF, cacheSize: 1}
}

func (e *ransRangeEncoder) shiftLow() {
	if uint32(e.low) < 0xFF000000 || (e.low>>32) != 0 {
		carry := byte(e.low >> 32)
		b := e.cache
		for {
			e.out = append(e.out, b+carry)
			b = 0xFF
			e.cacheSize--
			if e.cacheSize == 0 {
				break
			}
		}
		e.cache = byte(e.low >> 24)
	}
	e.cacheSize++
	e.low = (e.low & 0x00FFFFFF) << 8
}

func (e *ransRangeEncoder) encode(p *ransProb, bit uint32) {
	bound := (e.rng >> 15) * p.p15()
	if bit == 0 {
		e.rng = bound
	} else {
		e.low += uint64(bound)
		e.rng -= bound
	}
	p.update(bit)
	for e.rng < (1 << 24) {
		e.rng <<= 8
		e.shiftLow()
	}
}

func (e *ransRangeEncoder) finish() []byte {
	for range 5 {
		e.shiftLow()
	}
	return e.out
}

type ransRangeDecoder struct {
	data []byte
	pos  int
	rng  uint32
	code uint32
}

func newRansRangeDecoder(data []byte) ransRangeDecoder {
	d := ransRangeDecoder{data: data, rng: 0xFFFFFFFF}
	for range 5 {
		d.code = (d.code << 8) | d.next()
	}
	return d
}

func (d *ransRangeDecoder) next() uint32 {
	var b byte
	if d.pos < len(d.data) {
		b = d.data[d.pos]
	}
	d.pos++
	return uint32(b)
}

func (d *ransRangeDecoder) decode(p *ransProb) uint32 {
	bound := (d.rng >> 15) * p.p15()
	var bit uint32
	if d.code < bound {
		d.rng = bound
	} else {
		d.code -= bound
		d.rng -= bound
		bit = 1
	}
	p.update(bit)
	for d.rng < (1 << 24) {
		d.rng <<= 8
		d.code = (d.code << 8) | d.next()
	}
	return bit
}

func (d *ransRangeDecoder) overrun() bool { return d.pos > len(d.data) }

type ransBitWriter struct {
	acc  uint64
	fill uint
	out  []byte
}

func (w *ransBitWriter) put(v uint32, n uint) {
	w.acc |= uint64(v) << w.fill
	w.fill += n
	if w.fill >= 32 {
		w.out = binary.LittleEndian.AppendUint32(w.out, uint32(w.acc))
		w.acc >>= 32
		w.fill -= 32
	}
}

func (w *ransBitWriter) finish() []byte {
	for w.fill > 0 {
		w.out = append(w.out, byte(w.acc))
		w.acc >>= 8
		if w.fill > 8 {
			w.fill -= 8
		} else {
			w.fill = 0
		}
	}
	w.acc = 0
	return w.out
}

type ransBitReader struct {
	data []byte
	pos  uint64
}

func (r *ransBitReader) get(n uint) uint32 {
	at := r.pos >> 3
	var v uint64
	if at+8 <= uint64(len(r.data)) {
		v = binary.LittleEndian.Uint64(r.data[at:])
	} else {
		for i := at; i < uint64(len(r.data)) && i < at+8; i++ {
			v |= uint64(r.data[i]) << (8 * (i - at))
		}
	}
	v = (v >> (r.pos & 7)) & ((uint64(1) << n) - 1)
	r.pos += uint64(n)
	return uint32(v)
}

func (r *ransBitReader) overrun() bool { return r.pos > uint64(len(r.data))*8 }

type ransFreqTable struct {
	freq  [ransMaxTokenCount]uint16
	start [ransMaxTokenCount]uint16
	used  bool
}

func ransNormalize(counts []uint32, ntok uint) ransFreqTable {
	var total uint64
	for i := uint(0); i < ntok; i++ {
		total += uint64(counts[i])
	}
	var t ransFreqTable
	if total == 0 {
		return t
	}
	t.used = true
	sum := 0
	top := uint(0)
	for i := uint(0); i < ntok; i++ {
		if counts[i] == 0 {
			continue
		}
		f := max(uint64(1), (uint64(counts[i])*ransScale+total/2)/total)
		t.freq[i] = uint16(f)
		sum += int(t.freq[i])
		if t.freq[i] > t.freq[top] {
			top = i
		}
	}
	excess := sum - ransScale
	if excess < int(t.freq[top]) {
		t.freq[top] = uint16(int(t.freq[top]) - excess)
	} else {
		for i := uint(0); excess > 0; i = (i + 1) % ntok {
			if t.freq[i] > 1 {
				t.freq[i]--
				excess--
			}
		}
	}
	var at uint32
	for i := uint(0); i < ntok; i++ {
		t.start[i] = uint16(at)
		at += uint32(t.freq[i])
	}
	return t
}

type ransEncSymbol struct {
	xMax  uint32
	rcp   uint32
	bias  uint32
	cmpl  uint16
	shift uint16
}

func (s *ransEncSymbol) init(start, freq uint32) {
	s.xMax = ((ransLow >> ransScaleBits) << 16) * freq
	s.cmpl = uint16(ransScale - freq)
	if freq < 2 {
		s.rcp = ^uint32(0)
		s.shift = 0
		s.bias = start + ransScale - 1
	} else {
		var sh uint32
		for freq > (uint32(1) << sh) {
			sh++
		}
		s.rcp = uint32(((uint64(1) << (sh + 31)) + uint64(freq) - 1) / uint64(freq))
		s.shift = uint16(sh - 1)
		s.bias = start
	}
}

type ransEncoder struct {
	xs  [ransStates]uint32
	buf []byte
	at  int
}

func newRansEncoder(buf []byte) ransEncoder {
	e := ransEncoder{buf: buf, at: len(buf)}
	for i := range e.xs {
		e.xs[i] = ransLow
	}
	return e
}

func (e *ransEncoder) put(s *ransEncSymbol, state uint8) {
	v := e.xs[state]
	if v >= s.xMax {
		e.at -= 2
		binary.LittleEndian.PutUint16(e.buf[e.at:], uint16(v))
		v >>= 16
	}
	q := uint32((uint64(v)*uint64(s.rcp))>>32) >> s.shift
	e.xs[state] = v + s.bias + q*uint32(s.cmpl)
}

func (e *ransEncoder) flush() {
	for k := ransStates - 1; k >= 0; k-- {
		e.at -= 4
		binary.LittleEndian.PutUint32(e.buf[e.at:], e.xs[k])
	}
}

type ransDecoder struct {
	xs   [ransStates]uint32
	data []byte
	pos  int
}

func newRansDecoder(data []byte) ransDecoder {
	d := ransDecoder{data: data}
	if len(data) > 0 {
		for k := range d.xs {
			lo := d.next()
			hi := d.next()
			d.xs[k] = lo | (hi << 16)
		}
	}
	return d
}

func (d *ransDecoder) next() uint32 {
	var w uint32
	if d.pos+2 <= len(d.data) {
		w = uint32(binary.LittleEndian.Uint16(d.data[d.pos:]))
	}
	d.pos += 2
	return w
}

func (d *ransDecoder) take(state int, slots []uint32) uint {
	x := d.xs[state]
	s := slots[x&(ransScale-1)]
	x = (((s>>7)&(ransScale-1))+1)*(x>>ransScaleBits) + (s >> 18)
	if x < ransLow {
		x = (x << 16) | d.next()
	}
	d.xs[state] = x
	return uint(s & 127)
}

func (d *ransDecoder) overrun() bool { return d.pos > len(d.data) }

func ransWriteTable(t *ransFreqTable, out []byte, ntok uint) []byte {
	n := uint(0)
	if t.used {
		for i := uint(0); i < ntok; i++ {
			if t.freq[i] != 0 {
				n = i + 1
			}
		}
	}
	out = append(out, byte(n))
	for i := uint(0); i < n; i++ {
		out = binary.LittleEndian.AppendUint16(out, t.freq[i])
	}
	return out
}

func ransReadTable(p []byte, ntok uint) (ransFreqTable, int) {
	var t ransFreqTable
	if len(p) < 1 {
		return t, 0
	}
	n := uint(p[0])
	if n > ntok || len(p) < int(1+2*n) {
		return t, 0
	}
	var at uint32
	for i := uint(0); i < n; i++ {
		t.freq[i] = binary.LittleEndian.Uint16(p[1+2*i:])
		t.start[i] = uint16(at)
		at += uint32(t.freq[i])
		if at > ransScale {
			return t, 0
		}
	}
	if n > 0 && at != ransScale {
		return t, 0
	}
	t.used = n > 0
	if !t.used {
		t.freq[0] = ransScale
	}
	return t, int(1 + 2*n)
}

func ransFillSlots(t *ransFreqTable, slots []uint32, ntok uint) {
	at := 0
	for i := uint(0); i < ntok; i++ {
		f := uint32(t.freq[i])
		for s := uint32(0); s < f; s++ {
			slots[at] = uint32(i) | ((f - 1) << 7) | (s << 18)
			at++
		}
	}
}
