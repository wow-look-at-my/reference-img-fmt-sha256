// bits.go holds BitMask.

package imgpazer

import "encoding/binary"

// BitMask returns a value with the low n bits set.
func BitMask(n uint) uint64 {
	if n >= 64 {
		return ^uint64(0)
	}
	return uint64(1)<<n - 1
}

// ReadBits reads n bits at bit position pos, least significant bit first.
func ReadBits(data []byte, pos uint64, n uint) uint64 {
	if n == 0 {
		return 0
	}
	at := pos >> 3
	shift := uint(pos & 7)
	bytes := (shift + n + 7) / 8
	var v uint64
	if uint64(len(data))-at >= 8 {
		v = binary.LittleEndian.Uint64(data[at:])
	} else {
		for i := uint(0); i < bytes; i++ {
			v |= uint64(data[at+uint64(i)]) << (8 * i)
		}
	}
	v >>= shift
	if bytes == 9 {
		v |= uint64(data[at+8]) << (64 - shift)
	}
	return v & BitMask(n)
}

// WriteBits replaces n bits at bit position pos. It keeps every other bit.
func WriteBits(data []byte, pos uint64, n uint, v uint64) {
	at := pos >> 3
	bit := uint(pos & 7)
	for done := uint(0); done < n; {
		take := min(8-bit, n-done)
		mask := byte((uint(1)<<take - 1) << bit)
		data[at] = data[at]&^mask | byte(v>>done<<bit)&mask
		done += take
		bit = 0
		at++
	}
}

// CopyBits copies n bits between buffers that do not overlap.
func CopyBits(dst []byte, dstPos uint64, src []byte, srcPos, n uint64) {
	if (dstPos|srcPos|n)&7 == 0 {
		copy(dst[dstPos>>3:(dstPos+n)>>3], src[srcPos>>3:(srcPos+n)>>3])
		return
	}
	for n > 0 {
		take := min(n, 64)
		WriteBits(dst, dstPos, uint(take), ReadBits(src, srcPos, uint(take)))
		dstPos += take
		srcPos += take
		n -= take
	}
}

// SignExtend reads the low n bits of raw as a signed integer.
func SignExtend(raw uint64, n uint) int64 {
	if n >= 64 {
		return int64(raw)
	}
	sign := uint64(1) << (n - 1)
	return int64((raw ^ sign) - sign)
}
