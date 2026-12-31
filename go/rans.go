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

// RansEncode encodes tile data with FilterRans (filter 2).
func RansEncode(l *Layer, g *Grid, data []byte) []byte {
	w, h := int(g.Width()), int(g.Height())
	planes := ransPlanes(l)
	P := len(planes)
	if w == 0 || h == 0 || P == 0 {
		return []byte{}
	}

	bxCount := (w + ransBlock - 1) / ransBlock
	byCount := (h + ransBlock - 1) / ransBlock

	prevKey := make([]uint32, P*w)
	curKey := make([]uint32, w)
	curKeyHi := make([]uint32, w)
	row64 := make([]uint64, w)
	stripRes := make([]int32, P*ransBlock*w)
	stripCoded := make([]int32, P*(ransBlock+1)*w)

	prevCoded := make([]uint8, P*bxCount)
	curCoded := make([]uint8, P*bxCount)
	curCross := make([]uint8, P*bxCount)
	probs := make([]ransProb, P*5)
	for i := range probs {
		probs[i] = newRansProb()
	}

	tableBase := make([]int, P*ransCtxs)
	planeNtok := make([]uint, P)
	totalBins := 0
	for p := range P {
		planeNtok[p] = ransMaxTokens(planes[p].bits)
		for c := range ransCtxs {
			tableBase[p*ransCtxs+c] = totalBins
			totalBins += int(planeNtok[p])
		}
	}
	counts := make([]uint32, totalBins)
	var symTable []uint32
	var symTok []uint8
	var symState []uint8

	rc := newRansRangeEncoder()
	var raw ransBitWriter

	computeMedRow := func(pidx, y, dy int, cur []uint32) {
		prev := prevKey[pidx*w : (pidx+1)*w]
		dst := stripRes[(pidx*ransBlock+dy)*w : (pidx*ransBlock+dy+1)*w]
		mask := planes[pidx].mask
		n := planes[pidx].bits
		if y == 0 {
			var left uint32
			for x := range w {
				k := cur[x]
				dst[x] = ransWrapSigned((k-left)&mask, n)
				left = k
			}
		} else {
			dst[0] = ransWrapSigned((cur[0]-prev[0])&mask, n)
			for x := 1; x < w; x++ {
				pred := ransMed(cur[x-1], prev[x], prev[x-1])
				dst[x] = ransWrapSigned((cur[x]-pred)&mask, n)
			}
		}
		copy(prev, cur)
	}

	for by := range byCount {
		y0 := by * ransBlock
		bh := min(ransBlock, h-y0)
		for dy := range bh {
			y := y0 + dy
			for p := 0; p < P; {
				pl := &planes[p]
				ch := &l.Channels[pl.chanIdx]
				g.loadRow(data, pl.chanIdx, 0, uint32(y), row64)
				orderKeys(ch.Type, uint(ch.Bits), row64)
				if !pl.splitLo {
					for x := range w {
						curKey[x] = uint32(row64[x])
					}
					computeMedRow(p, y, dy, curKey)
					p++
				} else {
					for x := range w {
						curKey[x] = uint32(row64[x])
						curKeyHi[x] = uint32(row64[x] >> 32)
					}
					computeMedRow(p, y, dy, curKey)
					computeMedRow(p+1, y, dy, curKeyHi)
					p += 2
				}
			}
		}

		for bx := range bxCount {
			x0 := bx * ransBlock
			bw := min(ransBlock, w-x0)
			for p := range P {
				isCoded := false
				for dy := 0; dy < bh && !isCoded; dy++ {
					rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
					for _, v := range rr {
						if v != 0 {
							isCoded = true
							break
						}
					}
				}
				cCtx := 0
				if bx > 0 {
					cCtx += int(curCoded[p*bxCount+bx-1])
				}
				if by > 0 {
					cCtx += int(prevCoded[p*bxCount+bx])
				}
				var codedBit uint32
				if isCoded {
					codedBit = 1
				}
				rc.encode(&probs[p*5+cCtx], codedBit)
				curCoded[p*bxCount+bx] = uint8(codedBit)

				isCross := false
				ref := planes[p].ref
				if isCoded && ref >= 0 && curCoded[ref*bxCount+bx] != 0 {
					var own, xcost uint64 = 0, 2
					mask := planes[p].mask
					n := planes[p].bits
					for dy := range bh {
						rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
						rq := stripRes[(ref*ransBlock+dy)*w+x0 : (ref*ransBlock+dy)*w+x0+bw]
						for k := range bw {
							own += ransResCost(rr[k])
							d := ransWrapSigned((uint32(rr[k])-uint32(rq[k]))&mask, n)
							xcost += ransResCost(d)
						}
					}
					isCross = xcost < own
					xCtx := 0
					if bx > 0 && curCross[p*bxCount+bx-1] != 0 {
						xCtx = 1
					}
					var crossBit uint32
					if isCross {
						crossBit = 1
					}
					rc.encode(&probs[p*5+3+xCtx], crossBit)
				}
				if isCross {
					curCross[p*bxCount+bx] = 1
				} else {
					curCross[p*bxCount+bx] = 0
				}
			}

			var up [ransBlock + 2]int32
			for dy := range bh {
				for p := range P {
					dstC := stripCoded[(p*(ransBlock+1)+dy+1)*w+x0 : (p*(ransBlock+1)+dy+1)*w+x0+bw]
					if curCoded[p*bxCount+bx] == 0 {
						clear(dstC)
						continue
					}
					aboveOff := (p*(ransBlock+1)+dy)*w + x0
					if bx > 0 {
						up[0] = stripCoded[aboveOff-1]
					} else {
						up[0] = 0
					}
					copy(up[1:1+bw], stripCoded[aboveOff:aboveOff+bw])
					up[bw+1] = up[bw]

					rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
					cross := curCross[p*bxCount+bx] != 0
					var rq []int32
					if cross {
						ref := planes[p].ref
						rq = stripRes[(ref*ransBlock+dy)*w+x0 : (ref*ransBlock+dy)*w+x0+bw]
					}
					mask := planes[p].mask
					n := planes[p].bits
					stateHi := uint8((p & 1) << 4)
					for k := range bw {
						val := rr[k]
						if cross {
							val = ransWrapSigned((uint32(val)-uint32(rq[k]))&mask, n)
						}
						dstC[k] = val
						side := (uint64(ransUabs(up[k])) + uint64(ransUabs(up[k+2])) + 1) >> 1
						ctx := ransValueCtx(side, ransUabs(up[k+1]))
						u := ransZigzag(val)
						tok, nbits := ransTokenOf(u)
						tidx := uint32(p*ransCtxs + int(ctx))
						counts[tableBase[tidx]+int(tok)]++
						symTable = append(symTable, tidx)
						symTok = append(symTok, uint8(tok))
						symState = append(symState, stateHi|uint8(k))
						if nbits > 0 {
							raw.put(u&((uint32(1)<<nbits)-1), nbits)
						}
					}
				}
			}
		}
		prevCoded, curCoded = curCoded, prevCoded
		for p := range P {
			dst := stripCoded[p*(ransBlock+1)*w : (p*(ransBlock+1)+1)*w]
			src := stripCoded[(p*(ransBlock+1)+bh)*w : (p*(ransBlock+1)+bh+1)*w]
			copy(dst, src)
		}
	}

	headBytes := rc.finish()
	rawBytes := raw.finish()

	out := make([]byte, 1, 64+len(headBytes)+len(rawBytes))
	out[0] = 0 // flags = 0
	encSyms := make([]ransEncSymbol, totalBins)
	for p := range P {
		ntok := planeNtok[p]
		for c := range ransCtxs {
			base := tableBase[p*ransCtxs+c]
			ft := ransNormalize(counts[base:base+int(ntok)], ntok)
			out = ransWriteTable(&ft, out, ntok)
			for t := uint(0); t < ntok; t++ {
				if ft.freq[t] != 0 {
					encSyms[base+int(t)].init(uint32(ft.start[t]), uint32(ft.freq[t]))
				}
			}
		}
	}

	var ransBytes []byte
	if len(symTok) > 0 {
		ransBuf := make([]byte, len(symTok)*2+ransStates*4)
		enc := newRansEncoder(ransBuf)
		for i := len(symTok) - 1; i >= 0; i-- {
			enc.put(&encSyms[tableBase[symTable[i]]+int(symTok[i])], symState[i])
		}
		enc.flush()
		ransBytes = ransBuf[enc.at:]
	}

	out = binary.LittleEndian.AppendUint32(out, uint32(len(headBytes)))
	out = binary.LittleEndian.AppendUint32(out, uint32(len(ransBytes)))
	out = binary.LittleEndian.AppendUint32(out, uint32(len(rawBytes)))
	out = append(out, headBytes...)
	out = append(out, ransBytes...)
	out = append(out, rawBytes...)
	return out
}

// RansDecode decodes FilterRans tile data into out (caller gives out zeroed). False means in is invalid.
func RansDecode(l *Layer, g *Grid, in, out []byte) bool {
	w, h := int(g.Width()), int(g.Height())
	planes := ransPlanes(l)
	P := len(planes)
	if w == 0 || h == 0 || P == 0 {
		return len(in) == 0
	}
	if len(in) < 1+12 || in[0] != 0 {
		return false
	}

	at := 1
	slots := make([]uint32, P*ransCtxs*ransScale)
	for p := range P {
		ntok := ransMaxTokens(planes[p].bits)
		for c := range ransCtxs {
			ft, used := ransReadTable(in[at:], ntok)
			if used == 0 {
				return false
			}
			slotOff := (p*ransCtxs + c) * ransScale
			ransFillSlots(&ft, slots[slotOff:slotOff+ransScale], ntok)
			at += used
		}
	}
	if len(in)-at < 12 {
		return false
	}
	headSize := uint64(binary.LittleEndian.Uint32(in[at:]))
	ransSize := uint64(binary.LittleEndian.Uint32(in[at+4:]))
	rawSize := uint64(binary.LittleEndian.Uint32(in[at+8:]))
	at += 12
	if headSize > uint64(len(in)-at) {
		return false
	}
	headBytes := in[at : at+int(headSize)]
	at += int(headSize)
	if ransSize > uint64(len(in)-at) {
		return false
	}
	ransBytes := in[at : at+int(ransSize)]
	at += int(ransSize)
	if rawSize != uint64(len(in)-at) {
		return false
	}
	rawBytes := in[at:]

	if ransSize != 0 && ransSize < ransStates*4 {
		return false
	}

	rc := newRansRangeDecoder(headBytes)
	rans := newRansDecoder(ransBytes)
	raw := ransBitReader{data: rawBytes}

	bxCount := (w + ransBlock - 1) / ransBlock
	byCount := (h + ransBlock - 1) / ransBlock
	stripCoded := make([]int32, P*(ransBlock+1)*w)
	stripKeys := make([]uint32, P*(ransBlock+1)*w)
	blockRes := make([]int32, P*ransBlock*ransBlock)
	prevCoded := make([]uint8, P*bxCount)
	curCoded := make([]uint8, P*bxCount)
	curCross := make([]uint8, P*bxCount)
	probs := make([]ransProb, P*5)
	for i := range probs {
		probs[i] = newRansProb()
	}
	row64 := make([]uint64, w)

	anyCoded := false
	var up [ransBlock + 2]int32
	for by := range byCount {
		y0 := by * ransBlock
		bh := min(ransBlock, h-y0)
		for bx := range bxCount {
			x0 := bx * ransBlock
			bw := min(ransBlock, w-x0)
			for p := range P {
				cCtx := 0
				if bx > 0 {
					cCtx += int(curCoded[p*bxCount+bx-1])
				}
				if by > 0 {
					cCtx += int(prevCoded[p*bxCount+bx])
				}
				isCoded := rc.decode(&probs[p*5+cCtx])
				curCoded[p*bxCount+bx] = uint8(isCoded)
				var isCross uint32
				if isCoded != 0 {
					anyCoded = true
					if ransSize == 0 {
						return false
					}
					ref := planes[p].ref
					if ref >= 0 && curCoded[ref*bxCount+bx] != 0 {
						xCtx := 0
						if bx > 0 && curCross[p*bxCount+bx-1] != 0 {
							xCtx = 1
						}
						isCross = rc.decode(&probs[p*5+3+xCtx])
					}
				}
				curCross[p*bxCount+bx] = uint8(isCross)
			}
			if rc.overrun() {
				return false
			}

			for dy := range bh {
				for p := range P {
					dstC := stripCoded[(p*(ransBlock+1)+dy+1)*w+x0 : (p*(ransBlock+1)+dy+1)*w+x0+bw]
					dstR := blockRes[(p*ransBlock+dy)*ransBlock : (p*ransBlock+dy)*ransBlock+bw]
					if curCoded[p*bxCount+bx] == 0 {
						clear(dstC)
						clear(dstR)
						continue
					}
					aboveOff := (p*(ransBlock+1)+dy)*w + x0
					if bx > 0 {
						up[0] = stripCoded[aboveOff-1]
					} else {
						up[0] = 0
					}
					copy(up[1:1+bw], stripCoded[aboveOff:aboveOff+bw])
					up[bw+1] = up[bw]

					stateBase := (p & 1) << 4
					pSlotBase := p * ransCtxs * ransScale
					for k := range bw {
						side := (uint64(ransUabs(up[k])) + uint64(ransUabs(up[k+2])) + 1) >> 1
						ctx := int(ransValueCtx(side, ransUabs(up[k+1])))
						sOff := pSlotBase + ctx*ransScale
						tok := rans.take(stateBase+k, slots[sOff:sOff+ransScale])
						nbits := ransTokenBits(tok)
						var rawBits uint32
						if nbits > 0 {
							rawBits = raw.get(nbits)
						}
						dstC[k] = ransUnzigzag(ransTokenValue(tok, rawBits))
					}
					if curCross[p*bxCount+bx] != 0 {
						ref := planes[p].ref
						rq := blockRes[(ref*ransBlock+dy)*ransBlock : (ref*ransBlock+dy)*ransBlock+bw]
						mask := planes[p].mask
						n := planes[p].bits
						for k := range bw {
							dstR[k] = ransWrapSigned((uint32(dstC[k])+uint32(rq[k]))&mask, n)
						}
					} else {
						copy(dstR, dstC)
					}
				}
			}
			if rans.overrun() || raw.overrun() {
				return false
			}

			// Reconstruct ordered keys for this block via MED.
			for p := range P {
				mask := planes[p].mask
				for dy := range bh {
					y := y0 + dy
					cur := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					prev := stripKeys[(p*(ransBlock+1)+dy)*w : (p*(ransBlock+1)+dy+1)*w]
					rr := blockRes[(p*ransBlock+dy)*ransBlock : (p*ransBlock+dy)*ransBlock+bw]
					if y == 0 {
						var left uint32
						if x0 > 0 {
							left = cur[x0-1]
						}
						for k := range bw {
							left = (left + uint32(rr[k])) & mask
							cur[x0+k] = left
						}
					} else {
						k := 0
						if x0 == 0 {
							cur[0] = (prev[0] + uint32(rr[0])) & mask
							k = 1
						}
						left := cur[x0+k-1]
						for ; k < bw; k++ {
							x := x0 + k
							pred := ransMed(left, prev[x], prev[x-1])
							left = (pred + uint32(rr[k])) & mask
							cur[x] = left
						}
					}
				}
			}
		}

		// Store completed strip rows to packed tile output.
		for p := 0; p < P; {
			pl := &planes[p]
			ch := &l.Channels[pl.chanIdx]
			if !pl.splitLo {
				for dy := range bh {
					krow := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					for x := range w {
						row64[x] = uint64(krow[x])
					}
					orderRaws(ch.Type, uint(ch.Bits), row64, row64)
					g.storeRow(out, pl.chanIdx, 0, uint32(y0+dy), row64)
				}
				p++
			} else {
				for dy := range bh {
					klo := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					khi := stripKeys[((p+1)*(ransBlock+1)+dy+1)*w : ((p+1)*(ransBlock+1)+dy+2)*w]
					for x := range w {
						row64[x] = uint64(klo[x]) | (uint64(khi[x]) << 32)
					}
					orderRaws(ch.Type, uint(ch.Bits), row64, row64)
					g.storeRow(out, pl.chanIdx, 0, uint32(y0+dy), row64)
				}
				p += 2
			}
		}

		prevCoded, curCoded = curCoded, prevCoded
		for p := range P {
			copy(stripCoded[p*(ransBlock+1)*w:(p*(ransBlock+1)+1)*w],
				stripCoded[(p*(ransBlock+1)+bh)*w:(p*(ransBlock+1)+bh+1)*w])
			copy(stripKeys[p*(ransBlock+1)*w:(p*(ransBlock+1)+1)*w],
				stripKeys[(p*(ransBlock+1)+bh)*w:(p*(ransBlock+1)+bh+1)*w])
		}
	}

	if rc.overrun() || rans.overrun() || raw.overrun() {
		return false
	}
	if (raw.pos+7)/8 != rawSize {
		return false
	}
	if !anyCoded {
		return ransSize == 0 && rawSize == 0
	}
	if uint64(rans.pos) != ransSize {
		return false
	}
	for k := range rans.xs {
		if rans.xs[k] != ransLow {
			return false
		}
	}
	return true
}
