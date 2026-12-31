// The decoding of compressed tiles.

package refimg

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"math"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

const (
	envelopeFixedSize = 16
	envelopeGUIDSize  = 32
)

// buildEnvelope puts the Compression Envelope of a registry codec before the codec bytes.
func buildEnvelope(codec uint16, size int, body []byte) []byte {
	out := make([]byte, envelopeFixedSize, envelopeFixedSize+len(body))
	binary.LittleEndian.PutUint16(out, codec)
	binary.LittleEndian.PutUint64(out[8:], uint64(size))
	return append(out, body...)
}

// parseEnvelope splits a compressed payload into its Compression Envelope and the codec bytes.
func parseEnvelope(payload []byte) (binpazer.Compression, []byte, error) {
	var c binpazer.Compression
	if len(payload) < envelopeFixedSize {
		return c, nil, malformed("a tile block is shorter than a Compression Envelope")
	}
	c.CodecID = binary.LittleEndian.Uint16(payload)
	if c.CodecID == binpazer.CodecInvalid || binary.LittleEndian.Uint16(payload[2:]) != 0 ||
		binary.LittleEndian.Uint32(payload[4:]) != 0 {
		return c, nil, malformed("a tile block has a bad Compression Envelope")
	}
	c.UncompressedLen = binary.LittleEndian.Uint64(payload[8:])
	body := payload[envelopeFixedSize:]
	if c.CodecID == binpazer.CodecByGUID {
		if len(payload) < envelopeGUIDSize {
			return c, nil, malformed("a tile block is shorter than a Compression Envelope")
		}
		copy(c.CodecGUID[:], body)
		body = payload[envelopeGUIDSize:]
	}
	c.StoredLen = uint64(len(body))
	return c, body, nil
}

// decodeEnvelope returns the logical payload of a compressed tile block, which must have this size.
func decodeEnvelope(payload []byte, size uint64) ([]byte, error) {
	c, body, err := parseEnvelope(payload)
	if err != nil {
		return nil, err
	}
	// This check comes before the codec runs, so a hostile length costs nothing.
	if c.UncompressedLen != size {
		return nil, malformed("a tile decodes to %d bytes and needs %d", c.UncompressedLen, size)
	}
	return decodeEnvelopeBody(c, body)
}

// decodeEnvelopeVar returns the logical payload of a variable-length compressed tile block bounded by maxAlloc.
func decodeEnvelopeVar(payload []byte, maxAlloc uint64) ([]byte, error) {
	c, body, err := parseEnvelope(payload)
	if err != nil {
		return nil, err
	}
	if c.UncompressedLen > math.MaxUint32 {
		return nil, malformed("a tile decodes to too many bytes")
	}
	if c.UncompressedLen > maxAlloc {
		return nil, fmt.Errorf("%w: a tile decodes to %d bytes", ErrLimit, c.UncompressedLen)
	}
	return decodeEnvelopeBody(c, body)
}

func decodeEnvelopeBody(c binpazer.Compression, body []byte) ([]byte, error) {
	size := c.UncompressedLen
	// A tile of pad channels alone filters to no bytes, and a codec has nothing to decode.
	if size == 0 {
		return []byte{}, nil
	}
	if c.CodecID == binpazer.CodecStored {
		if c.StoredLen != size {
			return nil, malformed("a stored tile has %d bytes and needs %d", c.StoredLen, size)
		}
		return body, nil
	}
	codec, ok := binpazer.LookupCodec(c.CodecID)
	if c.CodecID == binpazer.CodecByGUID {
		codec, ok = binpazer.LookupCodecGUID(c.CodecGUID)
	}
	if !ok {
		return nil, fmt.Errorf("refimg: tile block: codec %d: %w", c.CodecID, binpazer.ErrCodecUnavailable)
	}
	if c.CodecID == binpazer.CodecLZ4 && !wholeLZ4Frame(body, size) {
		return nil, malformed("the tile is not one whole LZ4 frame")
	}
	out := make([]byte, size)
	if err := decodeExact(codec, out, body); err != nil {
		return nil, malformed("codec %d did not decode the tile: %w", c.CodecID, err)
	}
	return out, nil
}

const (
	lz4Magic       = 0x184D2204
	lz4DictID      = 1 << 0
	lz4Checksum    = 1 << 2
	lz4ContentSize = 1 << 3
	lz4BlockSums   = 1 << 4
)

// wholeLZ4Frame walks the blocks of an LZ4 frame and reports whether the frame
// has its end mark and fills p exactly. The LZ4 decoder needs this help: it
// accepts a frame with no end mark, and more frames after the first.
func wholeLZ4Frame(p []byte, size uint64) bool {
	total, at := uint64(len(p)), uint64(7)
	if total < at || binary.LittleEndian.Uint32(p) != lz4Magic {
		return false
	}
	flags := p[4]
	if flags&lz4ContentSize != 0 {
		if total < 14 {
			return false
		}
		if want := binary.LittleEndian.Uint64(p[6:]); want != 0 && want != size {
			return false
		}
		at += 8
	}
	if flags&lz4DictID != 0 {
		at += 4
	}
	for {
		if at+4 > total {
			return false
		}
		block := binary.LittleEndian.Uint32(p[at:])
		at += 4
		if block == 0 {
			break
		}
		at += uint64(block & 0x7FFFFFFF) // the top bit marks a block that is not compressed
		if flags&lz4BlockSums != 0 {
			at += 4
		}
	}
	if flags&lz4Checksum != 0 {
		at += 4
	}
	return at == total
}

// decodeExact fills out from a codec stream. The stream must end after the last
// byte of out and use all of src. binpazer.DecompressInto is not enough here: it
// drops the error of a bad stream trailer.
func decodeExact(codec binpazer.Codec, out, src []byte) error {
	in := bytes.NewReader(src)
	r, err := codec.NewReader(in)
	if err != nil {
		return err
	}
	defer r.Close()
	if _, err := io.ReadFull(r, out); err != nil {
		return err
	}
	var extra [1]byte
	n, err := io.ReadFull(r, extra[:])
	if n != 0 {
		return errors.New("the stream decodes to too many bytes")
	}
	if err != io.EOF {
		return err
	}
	if in.Len() != 0 {
		return errors.New("bytes follow the end of the stream")
	}
	return nil
}
