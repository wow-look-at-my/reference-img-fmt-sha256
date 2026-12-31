// The decoding of compressed tiles.

package imgpazer

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"io"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

const (
	envelopeFixedSize = 16
	envelopeGUIDSize  = 32
)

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
		return nil, fmt.Errorf("imgpazer: tile block: codec %d: %w", c.CodecID, binpazer.ErrCodecUnavailable)
	}
	out := make([]byte, size)
	if err := decodeExact(codec, out, body); err != nil {
		return nil, malformed("codec %d did not decode the tile: %w", c.CodecID, err)
	}
	return out, nil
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
