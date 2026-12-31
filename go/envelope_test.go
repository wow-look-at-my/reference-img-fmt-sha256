// Tests of the LZ4 frame walk.

package imgpazer

import (
	"bytes"
	"encoding/binary"
	"testing"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// lz4Frame is a frame with this flag byte around one block that is not compressed.
// Its checksums are zero, which the walk does not read.
func lz4Frame(flags byte, optional []byte, body []byte) []byte {
	f := binary.LittleEndian.AppendUint32(nil, lz4Magic)
	f = append(f, 0x40|flags, 0x40)
	f = append(f, optional...)
	f = append(f, 0)
	f = binary.LittleEndian.AppendUint32(f, uint32(len(body))|1<<31)
	f = append(f, body...)
	if flags&lz4BlockSums != 0 {
		f = append(f, 0, 0, 0, 0)
	}
	f = append(f, 0, 0, 0, 0)
	if flags&lz4Checksum != 0 {
		f = append(f, 0, 0, 0, 0)
	}
	return f
}

func TestWholeLZ4Frame(t *testing.T) {
	sized := binary.LittleEndian.AppendUint64(nil, 8)
	unknown := make([]byte, 8)
	for name, frame := range map[string][]byte{
		"plain":           lz4Frame(0, nil, smallTile),
		"checksums":       lz4Frame(lz4Checksum|lz4BlockSums, nil, smallTile),
		"content size":    lz4Frame(lz4ContentSize, sized, smallTile),
		"unknown size":    lz4Frame(lz4ContentSize, unknown, smallTile),
		"size and dict":   lz4Frame(lz4ContentSize|lz4DictID, append(bytes.Clone(sized), 1, 2, 3, 4), smallTile),
		"dictionary only": lz4Frame(lz4DictID, []byte{1, 2, 3, 4}, smallTile),
	} {
		assert.True(t, wholeLZ4Frame(frame, 8), name)
		for n := range frame {
			assert.False(t, wholeLZ4Frame(frame[:n], 8), "%s cut at %d", name, n)
		}
		assert.False(t, wholeLZ4Frame(append(bytes.Clone(frame), 0), 8), name)
		assert.False(t, wholeLZ4Frame(append(bytes.Clone(frame), frame...), 8), name)
	}
	assert.False(t, wholeLZ4Frame(lz4Frame(lz4ContentSize, sized, smallTile), 9), "the size is wrong")
	assert.False(t, wholeLZ4Frame(bytes.Repeat([]byte{0xFF}, 64), 8), "no magic")
}

// A second frame after a frame that already fills the tile is not part of the tile.
func TestTwoLZ4Frames(t *testing.T) {
	whole, err := binpazer.Compress(binpazer.CodecLZ4, smallTile)
	require.NoError(t, err)
	empty, err := binpazer.Compress(binpazer.CodecLZ4, nil)
	require.NoError(t, err)
	_, err = decodeEnvelope(envelope(binpazer.CodecLZ4, 8, whole...), 8)
	require.NoError(t, err)
	_, err = decodeEnvelope(envelope(binpazer.CodecLZ4, 8, append(whole, empty...)...), 8)
	require.ErrorIs(t, err, ErrFormat)
}
