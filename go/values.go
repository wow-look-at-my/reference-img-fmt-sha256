// The conversion between raw samples and values.

package imgpazer

import "math"

// smallFloatDecode reads a float with a short exponent and a mantissa of k bits.
func smallFloatDecode(raw uint64, k uint, hasSign bool) float64 {
	m := raw & BitMask(k)
	e := int(raw>>k) & 31
	var v float64
	switch {
	case e == 0:
		v = math.Ldexp(float64(m), -14-int(k))
	case e == 31 && m != 0:
		v = math.NaN()
	case e == 31:
		v = math.Inf(1)
	default:
		v = math.Ldexp(float64(m|uint64(1)<<k), e-15-int(k))
	}
	if hasSign && raw>>(k+5)&1 != 0 {
		return -v
	}
	return v
}

// smallFloatEncode rounds to nearest, ties to even. A value past the largest
// finite one gives infinity.
func smallFloatEncode(v float64, k uint, hasSign bool) uint64 {
	bits := math.Float64bits(v)
	negative := bits>>63 != 0
	exp := int(bits>>52) & 0x7ff
	mant := bits & BitMask(52)
	var top uint64
	if hasSign && negative {
		top = uint64(1) << (k + 5)
	}
	inf := uint64(31) << k
	if exp == 0x7ff && mant != 0 {
		return top | inf | uint64(1)<<(k-1)
	}
	if !hasSign && negative {
		return 0
	}
	if exp == 0x7ff {
		return top | inf
	}
	if exp == 0 {
		return top
	}
	e := exp - 1023
	var full, base uint64
	var shift uint
	switch {
	case e > 15:
		return top | inf
	case e >= -14:
		full = mant
		base = uint64(e+15) << k
		shift = 52 - k
	case e >= -15-int(k):
		full = mant | uint64(1)<<52
		shift = 52 - k + uint(-14-e)
	default:
		return top
	}
	r := base + full>>shift
	rem := full & BitMask(shift)
	half := uint64(1) << (shift - 1)
	if rem > half || (rem == half && r&1 != 0) {
		r++ // a carry out of the mantissa raises the exponent
	}
	return top | r
}

// ToFloat64 returns the value of a raw sample.
func ToFloat64(c Channel, raw uint64) float64 {
	n := uint(c.Bits)
	switch c.Type {
	case UInt:
		return float64(raw)
	case SInt:
		return float64(SignExtend(raw, n))
	case UNorm:
		return float64(raw) / float64(BitMask(n))
	case SNorm:
		v := float64(SignExtend(raw, n)) / float64(BitMask(n-1))
		if v < -1 {
			return -1
		}
		return v
	case Float:
		switch n {
		case 16:
			return smallFloatDecode(raw, 10, true)
		case 32:
			return float64(math.Float32frombits(uint32(raw)))
		}
		return math.Float64frombits(raw)
	case UFloat:
		return smallFloatDecode(raw, n-5, false)
	}
	return 0
}

// FromFloat64 returns the raw sample nearest to v. An integer type rounds half
// away from zero and clamps to its range.
func FromFloat64(c Channel, v float64) uint64 {
	n := uint(c.Bits)
	mask := BitMask(n)
	switch c.Type {
	case UInt:
		if !(v > 0) {
			return 0
		}
		return clampUint(math.Round(v), n)
	case SInt:
		return fromSInt(v, n)
	case UNorm:
		if !(v > 0) {
			return 0
		}
		if v >= 1 {
			return mask
		}
		return clampUint(math.Round(float64(v*float64(mask))), n)
	case SNorm:
		return fromSNorm(v, n)
	case Float:
		switch n {
		case 16:
			return smallFloatEncode(v, 10, true)
		case 32:
			return uint64(math.Float32bits(float32(v)))
		}
		return math.Float64bits(v)
	case UFloat:
		return smallFloatEncode(v, n-5, false)
	}
	return 0
}

func clampUint(r float64, n uint) uint64 {
	if r >= math.Ldexp(1, int(n)) {
		return BitMask(n)
	}
	return uint64(r)
}

func fromSInt(v float64, n uint) uint64 {
	if math.IsNaN(v) {
		return 0
	}
	mask := BitMask(n)
	r := math.Round(v)
	lim := math.Ldexp(1, int(n)-1)
	if r >= lim {
		return mask >> 1
	}
	if r <= -lim {
		return uint64(1) << (n - 1)
	}
	return uint64(int64(r)) & mask
}

func fromSNorm(v float64, n uint) uint64 {
	if math.IsNaN(v) {
		return 0
	}
	mask := BitMask(n)
	top := mask >> 1
	r := math.Round(float64(v * float64(top)))
	lim := math.Ldexp(1, int(n)-1)
	if v >= 1 || r >= lim {
		return top
	}
	if v <= -1 || r <= -lim {
		return -top & mask
	}
	return uint64(int64(r)) & mask
}

func samples(g *Grid) uint64 { return uint64(g.width) * uint64(g.height) }

// UnpackRaw returns the raw samples of a channel, row by row.
func UnpackRaw(g *Grid, data []byte, c int) []uint64 {
	out := make([]uint64, 0, samples(g))
	for y := uint32(0); y < g.height; y++ {
		for x := uint32(0); x < g.width; x++ {
			out = append(out, g.Get(data, c, x, y))
		}
	}
	return out
}

// PackRaw stores the raw samples of a channel, row by row.
func PackRaw(g *Grid, data []byte, c int, raw []uint64) {
	i := 0
	for y := uint32(0); y < g.height; y++ {
		for x := uint32(0); x < g.width; x++ {
			g.Set(data, c, x, y, raw[i])
			i++
		}
	}
}

// Unpack returns the values of a channel, row by row.
func Unpack(l *Layer, g *Grid, data []byte, c int) []float64 {
	out := make([]float64, 0, samples(g))
	for y := uint32(0); y < g.height; y++ {
		for x := uint32(0); x < g.width; x++ {
			out = append(out, ToFloat64(l.Channels[c], g.Get(data, c, x, y)))
		}
	}
	return out
}

// Pack stores the values of a channel, row by row.
func Pack(l *Layer, g *Grid, data []byte, c int, values []float64) {
	i := 0
	for y := uint32(0); y < g.height; y++ {
		for x := uint32(0); x < g.width; x++ {
			g.Set(data, c, x, y, FromFloat64(l.Channels[c], values[i]))
			i++
		}
	}
}
