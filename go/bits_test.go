// Tests of the bit operations.

package imgpazer

import (
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

// setBit is the plain model that the bit operations are compared with.
func setBit(b []byte, k uint64, bit byte) {
	b[k/8] = b[k/8]&^(1<<(k%8)) | bit<<(k%8)
}

func TestReadWriteBits(t *testing.T) {
	rng := testRand{1}
	buf, ref := make([]byte, 64), make([]byte, 64)
	for round := 0; round < 20000; round++ {
		n := uint(rng.below(64)) + 1
		pos := rng.below(64*8 - uint64(n))
		v := rng.next()
		WriteBits(buf, pos, n, v)
		for i := uint64(0); i < uint64(n); i++ {
			setBit(ref, pos+i, byte(v>>i&1))
		}
		require.Equal(t, ref, buf)
		require.Equal(t, v&BitMask(n), ReadBits(buf, pos, n))
	}
}

func TestBitsAtTheEndOfABuffer(t *testing.T) {
	buf := []byte{0, 0, 0xA0}
	assert.Equal(t, uint64(5), ReadBits(buf, 21, 3))
	assert.Zero(t, ReadBits(buf, 24, 0))
	WriteBits(buf, 23, 1, 0)
	assert.Equal(t, []byte{0, 0, 0x20}, buf)
	nine := []byte{0x80, 0, 0, 0, 0, 0, 0, 0, 0x7F}
	assert.Equal(t, uint64(0xFE00000000000001), ReadBits(nine, 7, 64))
}

func TestCopyBits(t *testing.T) {
	rng := testRand{2}
	for round := 0; round < 2000; round++ {
		src, dst := make([]byte, 40), make([]byte, 40)
		rng.fill(src)
		rng.fill(dst)
		n := rng.below(200)
		sp, dp := rng.below(40*8-n+1), rng.below(40*8-n+1)
		if round%4 == 0 {
			sp &^= 7
			dp &^= 7
			n &^= 7
		}
		want := append([]byte(nil), dst...)
		for i := uint64(0); i < n; i++ {
			setBit(want, dp+i, src[(sp+i)/8]>>((sp+i)%8)&1)
		}
		CopyBits(dst, dp, src, sp, n)
		require.Equal(t, want, dst)
	}
}

func TestSignExtend(t *testing.T) {
	assert.Equal(t, int64(-1), SignExtend(0x1FF, 9))
	assert.Equal(t, int64(255), SignExtend(0x0FF, 9))
	assert.Equal(t, int64(-1), SignExtend(1, 1))
	assert.Equal(t, int64(-1), SignExtend(^uint64(0), 64))
}
