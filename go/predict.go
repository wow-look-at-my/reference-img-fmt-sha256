// The predict tile filter.

package imgpazer

import "math/bits"

const (
	predictNone = iota
	predictLeft
	predictUp
	predictGradient
	predictors
)

// decodeChunk bounds the row buffers, whatever row length a tile claims. Keep it a multiple of a byte width.
const decodeChunk = 1 << 14

// predictRowBytes is what a reader counts for each pixel of a row against its allocation limit.
const predictRowBytes = 24

// PredictSize returns the size of the predict-filtered data of a region, or TooLarge.
func PredictSize(l *Layer, w, h uint32) uint64 {
	var total uint64
	for i := range l.Channels {
		if c := &l.Channels[i]; c.Type != Pad {
			total = addSat(total, sectionSize(uint(c.Bits), w, h))
		}
	}
	return total
}

func topRowBytes(n uint, w uint32) uint64 { return (uint64(w)*uint64(n%8) + 7) / 8 }

func sectionSize(n uint, w, h uint32) uint64 {
	rows := uint64(h)
	size := addSat(rows, mulSat(uint64(n/8), uint64(w)*rows))
	return addSat(size, mulSat(rows, topRowBytes(n, w)))
}

// StoredSize returns the length of the logical payload of a tile block with this filter.
func StoredSize(l *Layer, g *Grid, filter Filter) uint64 {
	if filter == FilterPredict {
		return PredictSize(l, g.width, g.height)
	}
	return g.size
}

// orderKeys maps raw samples to integers that grow with the value of the sample.
func orderKeys(t SampleType, n uint, row []uint64) {
	top := uint64(1) << (n - 1)
	switch t {
	case Float:
		mask := BitMask(n)
		for i, raw := range row {
			if raw&top != 0 {
				row[i] = ^raw & mask
			} else {
				row[i] = raw | top
			}
		}
	case SInt, SNorm:
		for i := range row {
			row[i] ^= top
		}
	}
}

// orderRaws inverts orderKeys. dst can be keys itself.
func orderRaws(t SampleType, n uint, dst, keys []uint64) {
	dst = dst[:len(keys)]
	top := uint64(1) << (n - 1)
	switch t {
	case Float:
		mask := BitMask(n)
		for i, key := range keys {
			if key&top != 0 {
				dst[i] = key ^ top
			} else {
				dst[i] = ^key & mask
			}
		}
	case SInt, SNorm:
		for i, key := range keys {
			dst[i] = key ^ top
		}
	default:
		copy(dst, keys)
	}
}

// gradient predicts a key from the keys to the left, above, and above to the left.
func gradient(a, b, c uint64) uint64 {
	lo, hi := min(a, b), max(a, b)
	if c >= hi {
		return lo
	}
	if c <= lo {
		return hi
	}
	return a + b - c
}

// zigzag moves the sign of a masked residual to the low bit. sign is the
// position of the sign bit.
func zigzag(residual uint64, sign uint, mask uint64) uint64 {
	return (residual<<1 ^ -(residual >> (sign & 63))) & mask
}

func unzigzag(coded uint64) uint64 { return coded>>1 ^ -(coded & 1) }

// bestPredictor returns the predictor with the lowest cost for a row. An equal
// cost selects the lowest number. prev is the row above, or nil in the first
// row, where the later predictors all equal the left one.
func bestPredictor(cur, prev []uint64, n uint) int {
	sign, mask := n-1, BitMask(n)
	var cost [predictors]int
	last := predictLeft
	if prev == nil {
		var left uint64
		for _, v := range cur {
			cost[predictNone] += bits.Len64(zigzag(v, sign, mask))
			cost[predictLeft] += bits.Len64(zigzag((v-left)&mask, sign, mask))
			left = v
		}
	} else {
		last = predictGradient
		prev = prev[:len(cur)]
		left, corner := prev[0], prev[0]
		var none, west, north, slope int
		for x, v := range cur {
			up := prev[x]
			none += bits.Len64(zigzag(v, sign, mask))
			west += bits.Len64(zigzag((v-left)&mask, sign, mask))
			north += bits.Len64(zigzag((v-up)&mask, sign, mask))
			slope += bits.Len64(zigzag((v-gradient(left, up, corner))&mask, sign, mask))
			left, corner = v, up
		}
		cost = [predictors]int{none, west, north, slope}
	}
	best := predictNone
	for p := predictLeft; p <= last; p++ {
		if cost[p] < cost[best] {
			best = p
		}
	}
	return best
}

// codeRow writes the coded samples of a row.
func codeRow(predictor int, coded, cur, prev []uint64, n uint) {
	sign, mask := n-1, BitMask(n)
	coded = coded[:len(cur)]
	var left uint64
	if prev != nil {
		prev = prev[:len(cur)]
		left = prev[0]
	}
	switch predictor {
	case predictNone:
		for x, v := range cur {
			coded[x] = zigzag(v, sign, mask)
		}
	case predictLeft:
		for x, v := range cur {
			coded[x] = zigzag((v-left)&mask, sign, mask)
			left = v
		}
	case predictUp:
		for x, v := range cur {
			coded[x] = zigzag((v-prev[x])&mask, sign, mask)
		}
	case predictGradient:
		corner := left
		for x, v := range cur {
			up := prev[x]
			coded[x] = zigzag((v-gradient(left, up, corner))&mask, sign, mask)
			left, corner = v, up
		}
	}
}

// decodeRow turns coded samples back into keys, in place, and returns the last
// key. left and corner are the keys before the first pixel. prev holds the
// pixels above, and only the up and gradient predictors read it.
func decodeRow(predictor byte, row, prev []uint64, left, corner, mask uint64) uint64 {
	switch predictor {
	case predictNone:
		for x, v := range row {
			row[x] = unzigzag(v) & mask
		}
	case predictLeft:
		for x, v := range row {
			left = (left + unzigzag(v)) & mask
			row[x] = left
		}
	case predictUp:
		prev = prev[:len(row)]
		for x, v := range row {
			row[x] = (prev[x] + unzigzag(v)) & mask
		}
	case predictGradient:
		prev = prev[:len(row)]
		for x, v := range row {
			up := prev[x]
			left = (gradient(left, up, corner) + unzigzag(v)) & mask
			corner = up
			row[x] = left
		}
	}
	return row[len(row)-1]
}

// packTop packs the bits of each coded sample from shift up, low bits first.
func packTop(dst []byte, coded []uint64, shift, rem uint) {
	var acc uint64
	var have uint
	at := 0
	for _, v := range coded {
		acc |= v >> (shift & 63) << (have & 63)
		have += rem
		if have >= 8 {
			dst[at] = byte(acc)
			at++
			acc >>= 8
			have -= 8
		}
	}
	if have != 0 {
		dst[at] = byte(acc)
	}
}

func unpackTop(coded []uint64, src []byte, shift, rem uint) {
	var acc uint64
	var have uint
	at := 0
	field := BitMask(rem)
	for x := range coded {
		if have < rem {
			acc |= uint64(src[at]) << (have & 63)
			at++
			have += 8
		}
		coded[x] |= acc & field << (shift & 63)
		acc >>= rem & 63
		have -= rem
	}
}

// PredictEncode applies the predict filter to tile data of the grid. Each row of
// each channel takes the predictor with the lowest cost.
func PredictEncode(l *Layer, g *Grid, data []byte) []byte {
	out := make([]byte, PredictSize(l, g.width, g.height))
	if g.width == 0 || g.height == 0 {
		return out
	}
	w := uint64(g.width)
	buf := make([]uint64, 3*w)
	rows := [3][]uint64{buf[:w], buf[w : 2*w], buf[2*w:]}
	at := uint64(0)
	for c := range l.Channels {
		if l.Channels[c].Type == Pad {
			continue
		}
		size := sectionSize(uint(l.Channels[c].Bits), g.width, g.height)
		encodeSection(out[at:at+size], &l.Channels[c], g, data, c, rows)
		at += size
	}
	return out
}

func encodeSection(out []byte, ch *Channel, g *Grid, data []byte, c int, rows [3][]uint64) {
	w, h, n := uint64(g.width), uint64(g.height), uint(ch.Bits)
	full, rem := n/8, n%8
	planes := out[h:]
	top := planes[uint64(full)*w*h:]
	topRow := topRowBytes(n, g.width)
	cur, spare, coded := rows[0], rows[1], rows[2]
	var prev []uint64
	for y := uint64(0); y < h; y++ {
		g.loadRow(data, c, 0, uint32(y), cur)
		orderKeys(ch.Type, n, cur)
		best := bestPredictor(cur, prev, n)
		out[y] = byte(best)
		codeRow(best, coded, cur, prev, n)
		for k := uint(0); k < full; k++ {
			dst := planes[(uint64(k)*h+y)*w:][:len(coded)]
			for x, v := range coded {
				dst[x] = byte(v >> (8 * k & 63))
			}
		}
		if rem != 0 {
			packTop(top[y*topRow:(y+1)*topRow], coded, 8*full, rem)
		}
		prev, cur, spare = cur, spare, cur
	}
}

// PredictDecode inverts the predict filter into out, which the caller gives with
// each byte clear and at the size of the grid. False means that in is not legal.
func PredictDecode(l *Layer, g *Grid, in []byte, out []byte) bool {
	if uint64(len(in)) != PredictSize(l, g.width, g.height) || uint64(len(out)) != g.size {
		return false
	}
	chunk := min(int64(g.width), decodeChunk)
	buf := make([]uint64, 3*chunk)
	rows := [3][]uint64{buf[:chunk], buf[chunk : 2*chunk], buf[2*chunk:]}
	at := uint64(0)
	for c := range l.Channels {
		if l.Channels[c].Type == Pad {
			continue
		}
		size := sectionSize(uint(l.Channels[c].Bits), g.width, g.height)
		if !decodeSection(in[at:at+size], &l.Channels[c], g, out, c, rows) {
			return false
		}
		at += size
	}
	return true
}

func decodeSection(in []byte, ch *Channel, g *Grid, out []byte, c int, rows [3][]uint64) bool {
	w, h, n := uint64(g.width), uint64(g.height), uint(ch.Bits)
	for _, p := range in[:h] {
		if p >= predictors {
			return false
		}
	}
	full, rem, mask := n/8, n%8, BitMask(n)
	planes := in[h:]
	top := planes[uint64(full)*w*h:]
	topRow := topRowBytes(n, g.width)
	cur, prev, raw := rows[0], rows[1], rows[2]
	step := uint64(len(cur))
	for y := uint64(0); y < h; y++ {
		predictor := in[y]
		if y == 0 {
			predictor = min(predictor, predictLeft)
		}
		var left, corner uint64
		for x := uint64(0); x < w; x += step {
			row := cur[:min(step, w-x)]
			above := prev[:len(row)]
			if y > 0 {
				if step < w { // the buffer holds another chunk, so the keys come from the output
					g.loadRow(out, c, uint32(x), uint32(y-1), above)
					orderKeys(ch.Type, n, above)
				}
				if x == 0 {
					left, corner = above[0], above[0]
				}
			}
			clear(row)
			for k := uint(0); k < full; k++ {
				src := planes[(uint64(k)*h+y)*w+x:][:len(row)]
				for i, b := range src {
					row[i] |= uint64(b) << (8 * k & 63)
				}
			}
			if rem != 0 {
				unpackTop(row, top[y*topRow+x/8*uint64(rem):(y+1)*topRow], 8*full, rem)
			}
			left = decodeRow(predictor, row, above, left, corner, mask)
			corner = above[len(above)-1]
			orderRaws(ch.Type, n, raw[:len(row)], row)
			g.storeRow(out, c, uint32(x), uint32(y), raw[:len(row)])
		}
		cur, prev = prev, cur
	}
	return true
}
