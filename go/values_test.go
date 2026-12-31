// Tests of the sample conversions.

package imgpazer

import (
	"math"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

var (
	u8norm  = Channel{Type: UNorm, Bits: 8}
	u1norm  = Channel{Type: UNorm, Bits: 1}
	u64norm = Channel{Type: UNorm, Bits: 64}
	s8norm  = Channel{Type: SNorm, Bits: 8}
	s64norm = Channel{Type: SNorm, Bits: 64}
	uint12  = Channel{Type: UInt, Bits: 12}
	uint64c = Channel{Type: UInt, Bits: 64}
	sint5   = Channel{Type: SInt, Bits: 5}
	sint64c = Channel{Type: SInt, Bits: 64}
	half    = Channel{Type: Float, Bits: 16}
	single  = Channel{Type: Float, Bits: 32}
	double  = Channel{Type: Float, Bits: 64}
	ufloat1 = Channel{Type: UFloat, Bits: 11}
	ufloat0 = Channel{Type: UFloat, Bits: 10}
	padding = Channel{Type: Pad, Bits: 9}
)

func TestToFloat64(t *testing.T) {
	cases := []struct {
		name string
		c    Channel
		raw  uint64
		want float64
	}{
		{"u8norm", u8norm, 255, 1},
		{"u8norm", u8norm, 0, 0},
		{"u1norm", u1norm, 1, 1},
		{"u64norm", u64norm, ^uint64(0), 1},
		{"s8norm", s8norm, 127, 1},
		{"s8norm", s8norm, 0x81, -1},
		{"s8norm", s8norm, 0x80, -1},
		{"uint12", uint12, 4095, 4095},
		{"sint5", sint5, 0x1F, -1},
		{"sint5", sint5, 0x10, -16},
		{"half", half, 0x3C00, 1},
		{"half", half, 0xC000, -2},
		{"half", half, 0x0001, math.Ldexp(1, -24)},
		{"half", half, 0x7BFF, 65504},
		{"half", half, 0x7C00, math.Inf(1)},
		{"half", half, 0xFC00, math.Inf(-1)},
		{"single", single, 0x3F800000, 1},
		{"double", double, 0x3FF8000000000000, 1.5},
		{"ufloat11", ufloat1, 0x3C0, 1},
		{"ufloat10", ufloat0, 0x1E0, 1},
		{"ufloat11", ufloat1, 0x7BF, 65024},
		{"ufloat10", ufloat0, 0x3DF, 64512},
		{"ufloat11", ufloat1, 1, math.Ldexp(1, -20)},
		{"ufloat11", ufloat1, 0x7C0, math.Inf(1)},
		{"pad", padding, 77, 0},
	}
	for _, tc := range cases {
		assert.Equal(t, tc.want, ToFloat64(tc.c, tc.raw), "%s %#x", tc.name, tc.raw)
	}
	assert.True(t, math.IsNaN(ToFloat64(half, 0x7E00)))
	assert.True(t, math.IsNaN(ToFloat64(ufloat0, 0x3E1)))
}

func TestFromFloat64(t *testing.T) {
	nan := math.NaN()
	cases := []struct {
		name string
		c    Channel
		v    float64
		want uint64
	}{
		{"u8norm", u8norm, 1, 255},
		{"u8norm", u8norm, 0.5, 128},
		{"u8norm", u8norm, -3, 0},
		{"u8norm", u8norm, 7, 255},
		{"u8norm", u8norm, nan, 0},
		{"u1norm", u1norm, 0.6, 1},
		{"u64norm", u64norm, 1, ^uint64(0)},
		{"u64norm", u64norm, 0.5, 1 << 63},
		{"u64norm", u64norm, math.Nextafter(1, 0), 1<<64 - 1<<11},
		{"s8norm", s8norm, 1, 127},
		{"s8norm", s8norm, -1, 0x81},
		{"s8norm", s8norm, -9, 0x81},
		{"s8norm", s8norm, 0, 0},
		{"s8norm", s8norm, nan, 0},
		{"s8norm", s8norm, math.Inf(1), 127},
		{"s8norm", s8norm, math.Inf(-1), 0x81},
		{"s8norm", s8norm, -0.5, 0xC0},
		{"s64norm", s64norm, 1, 1<<63 - 1},
		{"s64norm", s64norm, -1, 1<<63 + 1},
		{"uint12", uint12, 4094.5, 4095},
		{"uint12", uint12, 1e9, 4095},
		{"uint12", uint12, -1, 0},
		{"uint12", uint12, nan, 0},
		{"uint64", uint64c, 1e30, ^uint64(0)},
		{"uint64", uint64c, 4096, 4096},
		{"uint64", uint64c, 0x1p63, 1 << 63},
		{"sint5", sint5, -1, 0x1F},
		{"sint5", sint5, -100, 0x10},
		{"sint5", sint5, 100, 0x0F},
		{"sint5", sint5, -2.5, 0x1D},
		{"sint5", sint5, nan, 0},
		{"sint64", sint64c, 1e30, 1<<63 - 1},
		{"sint64", sint64c, -1e30, 1 << 63},
		{"sint64", sint64c, -2, ^uint64(0) - 1},
		{"half", half, 1, 0x3C00},
		{"half", half, -2, 0xC000},
		{"half", half, 65504, 0x7BFF},
		{"half", half, 65520, 0x7C00},
		{"half", half, 1e10, 0x7C00},
		{"half", half, -1e10, 0xFC00},
		{"half", half, math.Inf(1), 0x7C00},
		{"half", half, math.Ldexp(1, -24), 0x0001},
		{"half", half, math.Ldexp(1, -25), 0x0000},
		{"half", half, math.Ldexp(1.5, -25), 0x0001},
		{"half", half, math.Ldexp(1, -30), 0x0000},
		{"half", half, math.Copysign(0, -1), 0x8000},
		{"half", half, 1 + math.Ldexp(1, -11), 0x3C00},
		{"half", half, 1 + math.Ldexp(3, -11), 0x3C02},
		{"single", single, -0.5, 0xBF000000},
		{"double", double, 1.5, 0x3FF8000000000000},
		{"ufloat11", ufloat1, 1, 0x3C0},
		{"ufloat10", ufloat0, 1, 0x1E0},
		{"ufloat11", ufloat1, -1, 0},
		{"ufloat11", ufloat1, 1e9, 0x7C0},
		{"pad", padding, 5, 0},
	}
	for _, tc := range cases {
		assert.Equal(t, tc.want, FromFloat64(tc.c, tc.v), "%s %g", tc.name, tc.v)
	}
	assert.Equal(t, uint64(0x7E00), FromFloat64(half, nan)&0x7E00)
	assert.True(t, math.IsNaN(ToFloat64(ufloat0, FromFloat64(ufloat0, nan))))
}

// Each finite small float survives a round trip.
func TestSmallFloatRoundTrip(t *testing.T) {
	for _, tc := range []struct {
		c     Channel
		k     uint
		count uint64
	}{{half, 10, 0x10000}, {ufloat1, 6, 0x7C0}, {ufloat0, 5, 0x3E0}} {
		for raw := uint64(0); raw < tc.count; raw++ {
			if raw>>tc.k&31 != 31 {
				require.Equal(t, raw, FromFloat64(tc.c, ToFloat64(tc.c, raw)))
			}
		}
	}
}

func TestPackUnpack(t *testing.T) {
	l := Layer{Width: 3, Height: 2, Channels: []Channel{u8norm, half}}
	g := NewGrid(&l, 3, 2)
	data := make([]byte, g.Size())
	in := []float64{0, 0.25, 0.5, 0.75, 1, 2}
	Pack(&l, g, data, 0, in)
	Pack(&l, g, data, 1, in)
	a := Unpack(&l, g, data, 0)
	assert.InDelta(t, 0.25, a[1], 0.003)
	assert.Equal(t, []float64{1, 1}, a[4:])
	assert.Equal(t, in, Unpack(&l, g, data, 1))

	raw := UnpackRaw(g, data, 1)
	assert.Equal(t, uint64(0x3C00), raw[4])
	raw[0] = 0x7BFF
	PackRaw(g, data, 1, raw)
	assert.Equal(t, 65504.0, Unpack(&l, g, data, 1)[0])
	assert.Equal(t, 0.0, Unpack(&l, g, data, 0)[0])
}
