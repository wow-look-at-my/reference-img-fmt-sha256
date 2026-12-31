// The file reader.

package imgpazer

import (
	"encoding/binary"
	"errors"
	"fmt"
	"io"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// DefaultMaxAlloc is the allocation limit of a reader that does not set one.
const DefaultMaxAlloc int64 = 1 << 30

const (
	blockHeaderSize   = 8
	envelopeFixedSize = 16
	envelopeGUIDSize  = 32

	// Type ids are short integers, so no conformant Block Type Table holds more entries.
	maxTypeEntries = 65536
)

// ReaderOptions tunes a Reader.
type ReaderOptions struct {
	// MaxAlloc is the largest buffer that the reader allocates for file data. A codec adds its own working memory to that.
	MaxAlloc int64
}

// Reader reads one imgpazer file. It is not safe for concurrent use.
type Reader struct {
	in              *inputReader
	size            uint64
	maxAlloc        uint64
	r               *binpazer.Reader
	image           *Image
	tiles           [][]uint64
	directoryOffset uint64
}

// inputReader keeps the first real failure of the input, which tells an IO
// error from an error that the binpazer reader found in the bytes.
type inputReader struct {
	ra  io.ReaderAt
	err error
}

func (in *inputReader) ReadAt(p []byte, off int64) (int, error) {
	n, err := in.ra.ReadAt(p, off)
	if err != nil && !errors.Is(err, io.EOF) && in.err == nil {
		in.err = err
	}
	return n, err
}

// containerError gives an error of the binpazer reader its place among the
// errors of this package. It clears the input error, so the next read starts clean.
func (r *Reader) containerError(what string, err error) error {
	ioErr := r.in.err
	r.in.err = nil
	switch {
	case ioErr != nil,
		errors.Is(err, binpazer.ErrTruncated),
		errors.Is(err, binpazer.ErrCRCMismatch):
		return fmt.Errorf("imgpazer: %s: %w", what, err)
	case errors.Is(err, binpazer.ErrBadMagic):
		return fmt.Errorf("%w: %s: %w", ErrNotImage, what, err)
	}
	return fmt.Errorf("%w: %s: %w", ErrFormat, what, err)
}

// blockAt reads a block header. A block that runs past the end of the input is
// both an ErrFormat and a binpazer.ErrTruncated error.
func (r *Reader) blockAt(what string, at uint64) (*binpazer.Block, error) {
	b, err := r.r.At(at)
	if err == nil {
		return b, nil
	}
	if r.in.err == nil && errors.Is(err, binpazer.ErrTruncated) && r.holdsHeader(at) {
		return nil, fmt.Errorf("%w: %s: %w", ErrFormat, what, err)
	}
	return nil, r.containerError(what, err)
}

func (r *Reader) holdsHeader(at uint64) bool {
	return at <= r.size && r.size-at >= blockHeaderSize
}

// NewReader reads the container header and the Image Directory.
func NewReader(ra io.ReaderAt, size int64, opt *ReaderOptions) (*Reader, error) {
	if ra == nil || size < 0 {
		return nil, invalid("the reader needs an input with a size")
	}
	r := &Reader{in: &inputReader{ra: ra}, size: uint64(size), maxAlloc: uint64(DefaultMaxAlloc)}
	if opt != nil && opt.MaxAlloc > 0 {
		r.maxAlloc = uint64(opt.MaxAlloc)
	}
	var err error
	if r.r, err = binpazer.NewReaderAt(r.in, size); err != nil {
		if r.r != nil && r.r.VersionMajor > binpazer.VersionMajor {
			return nil, fmt.Errorf("%w: %w", ErrVersion, err)
		}
		return nil, r.containerError("binpazer header", err)
	}
	r.in.err = nil // the search for a footer ignores its failures
	payload, err := r.readDirectory()
	if err != nil {
		return nil, err
	}
	if r.image, r.tiles, err = ParseDirectory(payload); err != nil {
		return nil, err
	}
	for _, table := range r.tiles {
		for _, at := range table {
			if at != 0 && !r.holdsHeader(at) {
				return nil, malformed("a tile table entry is outside the input")
			}
		}
	}
	return r, nil
}

// directoryType returns the type id of the Image Directory. It checks that the
// Block Type Table lists both image types.
func (r *Reader) directoryType() (uint16, error) {
	if len(r.r.Types) > maxTypeEntries {
		return 0, malformed("the Block Type Table has too many entries")
	}
	if r.r.Appendable() {
		return 0, malformed("an imgpazer file is not appendable")
	}
	haveDirectory, haveTile := false, false
	var id uint16
	for i := range r.r.Types {
		e := &r.r.Types[i]
		if !haveDirectory && e.GUID == DirectoryGUID {
			haveDirectory = true
			id = e.TypeID
		}
		haveTile = haveTile || e.GUID == TileGUID
	}
	if !haveDirectory {
		return 0, fmt.Errorf("%w: the Block Type Table has no Image Directory type", ErrNotImage)
	}
	if !haveTile {
		return 0, malformed("the Block Type Table has no Image Tile type")
	}
	return id, nil
}

func (r *Reader) readDirectory() ([]byte, error) {
	id, err := r.directoryType()
	if err != nil {
		return nil, err
	}
	found, err := r.r.Find(id)
	if err != nil {
		return nil, r.containerError("find the Image Directory", err)
	}
	if len(found) != 1 {
		return nil, malformed("the file holds %d Image Directory blocks", len(found))
	}
	b, err := r.blockAt("Image Directory", found[0])
	if err != nil {
		return nil, err
	}
	if b.TypeID != id || b.Flags&(binpazer.FlagCompressed|binpazer.FlagLargeMode) != 0 {
		return nil, malformed("the Image Directory block has an illegal type or flag")
	}
	if b.PayloadLen > r.maxAlloc {
		return nil, fmt.Errorf("%w: the Image Directory has %d bytes", ErrLimit, b.PayloadLen)
	}
	r.directoryOffset = b.Offset() + blockHeaderSize
	payload, err := r.r.ReadPayload(b)
	if err != nil {
		return nil, r.containerError("Image Directory", err)
	}
	return payload, nil
}

// Image returns the image description. Each tile size in it is explicit. Do not change it.
func (r *Reader) Image() *Image { return r.image }

// DirectoryOffset returns the file offset of the Image Directory payload.
func (r *Reader) DirectoryOffset() uint64 { return r.directoryOffset }

// TileOffset returns the file offset of the block of a tile, or zero for an
// absent tile. The tile must exist.
func (r *Reader) TileOffset(layer int, tx, ty uint32) uint64 {
	return r.tiles[layer][r.image.Layers[layer].tileIndex(tx, ty)]
}

// ReadTile returns the data of one tile. An absent tile gives its fill. The
// reader stays usable after an error.
func (r *Reader) ReadTile(layer int, tx, ty uint32) ([]byte, error) {
	if layer < 0 || layer >= len(r.image.Layers) || !r.image.Layers[layer].hasTile(tx, ty) {
		return nil, invalid("layer %d has no tile (%d, %d)", layer, tx, ty)
	}
	l := &r.image.Layers[layer]
	g := tileGrid(l, tx, ty)
	if g.Size() > r.maxAlloc {
		return nil, fmt.Errorf("%w: the tile has %d bytes", ErrLimit, g.Size())
	}
	at := r.TileOffset(layer, tx, ty)
	if at == 0 {
		return FillData(l, g), nil
	}
	return r.readBlock(at, g.Size())
}

// ReadLayer returns the packed data of a whole layer. Absent tiles give their fill.
func (r *Reader) ReadLayer(layer int) ([]byte, error) {
	if layer < 0 || layer >= len(r.image.Layers) {
		return nil, invalid("no layer %d", layer)
	}
	l := &r.image.Layers[layer]
	whole := NewGrid(l, l.Width, l.Height)
	if whole.Size() > r.maxAlloc {
		return nil, fmt.Errorf("%w: the layer has %d bytes", ErrLimit, whole.Size())
	}
	out := make([]byte, whole.Size())
	if len(out) == 0 {
		return out, nil // an empty layer can still claim billions of tile rows
	}
	for ty := uint32(0); ty < l.TilesY(); ty++ {
		for tx := uint32(0); tx < l.TilesX(); tx++ {
			tile, err := r.ReadTile(layer, tx, ty)
			if err != nil {
				return nil, err
			}
			rect := l.TileRect(tx, ty)
			CopyRegion(whole, out, rect.X, rect.Y, NewGrid(l, rect.Width, rect.Height), tile, 0, 0, rect.Width, rect.Height)
		}
	}
	return out, nil
}

// readBlock returns the logical payload of a tile block, which must have this size.
func (r *Reader) readBlock(at, size uint64) ([]byte, error) {
	b, err := r.blockAt("tile block", at)
	if err != nil {
		return nil, err
	}
	if !b.Known || b.GUID != TileGUID {
		return nil, malformed("a tile table entry does not name an Image Tile block")
	}
	if b.Flags&binpazer.FlagLargeMode != 0 {
		return nil, malformed("a tile block is in large mode")
	}
	compressed := b.Flags&binpazer.FlagCompressed != 0
	if !compressed && b.PayloadLen != size {
		return nil, malformed("a tile block has %d bytes and needs %d", b.PayloadLen, size)
	}
	if b.PayloadLen > r.maxAlloc {
		return nil, fmt.Errorf("%w: a tile block has %d bytes", ErrLimit, b.PayloadLen)
	}
	payload, err := r.r.ReadPayload(b)
	if err != nil {
		return nil, r.containerError("tile block", err)
	}
	if !compressed {
		return payload, nil
	}
	return decodeEnvelope(payload, size)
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
	out := make([]byte, size)
	if _, err := binpazer.DecompressInto(c, out, body); err != nil {
		if errors.Is(err, binpazer.ErrCodecUnavailable) {
			return nil, fmt.Errorf("imgpazer: tile block: %w", err)
		}
		return nil, malformed("codec %d did not decode the tile: %w", c.CodecID, err)
	}
	return out, nil
}
