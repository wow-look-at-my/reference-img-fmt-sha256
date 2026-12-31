// The file writer.

package refimg

import (
	"bytes"
	"fmt"
	"io"
	"slices"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// maxTileTable is the most tiles whose table fits in a directory.
const maxTileTable = 0x1FFFFFFF

// WriterOptions tunes a Writer. The zero value writes plain tiles with a CRC on each block.
type WriterOptions struct {
	WriterGUID binpazer.GUID // the zero value selects WriterGUID
	WriterName string        // an empty name selects "reference-img-fmt"
	// NoCRC leaves the checksum out. Set it for a file whose tiles a shader writes.
	NoCRC bool
	// Codec is a binpazer codec id. Zero stores plain tiles with no envelope.
	Codec uint16
}

// Writer writes one refimg file. It is not safe for concurrent use.
type Writer struct {
	image      Image
	opt        WriterOptions
	w          *binpazer.Writer
	tiles      [][]uint64
	err        error // the first failure of the output; it stops the writer
	finished   bool
	compressed bool // the container knows that the file holds a compressed block
}

// NewWriter checks the image and starts the file. The tiles follow in the order
// of the calls, and Finish writes the directory. An output that also
// implements io.Seeker gets its exact length in the file header.
func NewWriter(w io.Writer, img Image, opt *WriterOptions) (*Writer, error) {
	out := &Writer{image: img.clone()}
	if opt != nil {
		out.opt = *opt
	}
	if out.opt.WriterGUID == (binpazer.GUID{}) {
		out.opt.WriterGUID = WriterGUID
	}
	if out.opt.WriterName == "" {
		out.opt.WriterName = "reference-img-fmt"
	}
	for i := range out.image.Layers {
		l := &out.image.Layers[i]
		l.TileWidth, l.TileHeight = l.TileSize()
	}
	if err := CheckImage(&out.image); err != nil {
		return nil, err
	}
	out.tiles = make([][]uint64, len(out.image.Layers))
	for i := range out.image.Layers {
		count := out.image.Layers[i].tileTotal()
		if count > maxTileTable {
			return nil, invalid("layer %d: the tile table is too large", i)
		}
		out.tiles[i] = make([]uint64, count)
	}

	defs := []binpazer.TypeDef{
		{TypeID: DirectoryTypeID, GUID: DirectoryGUID, Name: "ImageDirectory"},
		{TypeID: TileTypeID, GUID: TileGUID, Name: "ImageTile"},
	}
	var err error
	if _, seekable := w.(io.Seeker); out.opt.Codec != 0 && !seekable {
		// The header is out of reach later, so it declares the compression version now.
		out.w, err = binpazer.NewWriterVersion(w, out.opt.WriterGUID, out.opt.WriterName, defs, binpazer.VersionMinorCompression)
	} else {
		out.w, err = binpazer.NewWriter(w, out.opt.WriterGUID, out.opt.WriterName, defs)
	}
	if err != nil {
		return nil, fmt.Errorf("refimg: write the header: %w", err)
	}
	return out, nil
}

// Image returns the image with each tile size made explicit. Do not change it.
func (w *Writer) Image() *Image { return &w.image }

// TileOffset returns the file offset of the block of a tile, or zero for a tile
// that is not written. The tile must exist.
func (w *Writer) TileOffset(layer int, tx, ty uint32) uint64 {
	return entryOffset(w.tiles[layer][w.image.Layers[layer].tileIndex(tx, ty)])
}

// TileFilter returns the filter of a tile that is written.
func (w *Writer) TileFilter(layer int, tx, ty uint32) Filter {
	return entryFilter(w.tiles[layer][w.image.Layers[layer].tileIndex(tx, ty)])
}

func (w *Writer) ready() error {
	if w.err != nil {
		return w.err
	}
	if w.finished {
		return invalid("the file is finished")
	}
	return nil
}

func (w *Writer) fail(err error) error {
	w.err = err
	return err
}

func (w *Writer) blockFlags() uint16 {
	if w.opt.NoCRC {
		return binpazer.FlagCritical
	}
	return binpazer.FlagCritical | binpazer.FlagHasCRC
}

// slot returns the tile table entry of a tile.
func (w *Writer) slot(layer int, tx, ty uint32) (*uint64, error) {
	if err := w.ready(); err != nil {
		return nil, err
	}
	if layer < 0 || layer >= len(w.image.Layers) || !w.image.Layers[layer].hasTile(tx, ty) {
		return nil, invalid("layer %d has no tile (%d, %d)", layer, tx, ty)
	}
	return &w.tiles[layer][w.image.Layers[layer].tileIndex(tx, ty)], nil
}

func tileGrid(l *Layer, tx, ty uint32) *Grid {
	r := l.TileRect(tx, ty)
	return NewGrid(l, r.Width, r.Height)
}

// WriteTile writes one tile. data is the packed tile data of SPEC.md at its exact size.
func (w *Writer) WriteTile(layer int, tx, ty uint32, data []byte) error {
	entry, err := w.slot(layer, tx, ty)
	if err != nil {
		return err
	}
	if *entry != 0 {
		return invalid("the tile is already written")
	}
	l := &w.image.Layers[layer]
	g := tileGrid(l, tx, ty)
	if uint64(len(data)) != g.Size() {
		return invalid("the tile data has %d bytes and needs %d", len(data), g.Size())
	}
	written, err := w.putTile(l, g, data)
	if err != nil {
		return w.fail(fmt.Errorf("refimg: write a tile: %w", err))
	}
	*entry = written
	return nil
}

// putTile writes tile data with the filter that the policy of the layer
// selects, and returns the tile table entry.
func (w *Writer) putTile(l *Layer, g *Grid, data []byte) (uint64, error) {
	switch {
	case l.Filter == FilterNone, l.Filter == FilterAuto && w.opt.Codec == 0:
		return w.putPayload(data)
	case l.Filter == FilterPredict:
		at, err := w.putPayload(PredictEncode(l, g, data))
		return at | entryPredict, err
	case l.Filter == FilterRans:
		coded, ok := RansEncode(l, g, data)
		if !ok {
			return 0, fmt.Errorf("%w: the tile is too large for the rANS filter", ErrLimit)
		}
		return w.putRans(coded)
	}
	return w.putSmallest(l, g, data)
}

func (w *Writer) putPayload(payload []byte) (uint64, error) {
	if w.opt.Codec == 0 {
		return w.w.Put(TileTypeID, w.blockFlags(), payload)
	}
	w.compressed = true
	return w.w.PutCompressed(TileTypeID, w.blockFlags(), w.opt.Codec, payload)
}

// putRans writes a tile with the rANS filter, which takes no envelope.
func (w *Writer) putRans(coded []byte) (uint64, error) {
	at, err := w.w.Put(TileTypeID, w.blockFlags(), coded)
	return at | entryRans, err
}

// putSmallest encodes a tile with each filter and writes the smallest result.
// The size counts the envelope, which a rANS tile does not have. The lower filter wins a tie.
func (w *Writer) putSmallest(l *Layer, g *Grid, data []byte) (uint64, error) {
	payload, filter := data, uint64(0)
	body, err := w.compress(data)
	if err != nil {
		return 0, err
	}
	filtered := PredictEncode(l, g, data)
	other, err := w.compress(filtered)
	if err != nil {
		return 0, err
	}
	if len(other) < len(body) {
		payload, body, filter = filtered, other, entryPredict
	}
	// A tile that is too large for the rANS filter keeps the other choices.
	if coded, ok := RansEncode(l, g, data); ok && len(coded) < envelopeFixedSize+len(body) {
		return w.putRans(coded)
	}
	var at uint64
	if w.compressed {
		at, err = w.w.Put(TileTypeID, w.blockFlags()|binpazer.FlagCompressed, buildEnvelope(w.opt.Codec, len(payload), body))
	} else {
		// Only PutCompressed makes the container declare its compression version, so the first block takes that path.
		at, err = w.putPayload(payload)
	}
	return at | filter, err
}

func (w *Writer) compress(payload []byte) ([]byte, error) {
	if w.opt.Codec == binpazer.CodecStored {
		return payload, nil
	}
	return binpazer.Compress(w.opt.Codec, payload)
}

// sameSamples reports whether layers have equal channels, apart from names and pad channels.
func sameSamples(a, b *Layer) bool {
	return slices.EqualFunc(codedChannels(a), codedChannels(b), func(i, j int) bool {
		return a.Channels[i].Type == b.Channels[j].Type && a.Channels[i].Bits == b.Channels[j].Bits
	})
}

// ShareTile points a tile at the block of a tile that is already written. Both
// tiles then hold the same data.
func (w *Writer) ShareTile(layer int, tx, ty uint32, fromLayer int, fromTx, fromTy uint32) error {
	entry, err := w.slot(layer, tx, ty)
	if err != nil {
		return err
	}
	from, err := w.slot(fromLayer, fromTx, fromTy)
	if err != nil {
		return err
	}
	if *entry != 0 {
		return invalid("the tile is already written")
	}
	if *from == 0 {
		return invalid("the source tile is not written")
	}
	to, src := &w.image.Layers[layer], &w.image.Layers[fromLayer]
	a, b := tileGrid(to, tx, ty), tileGrid(src, fromTx, fromTy)
	filter := entryFilter(*from)
	if filter == FilterRans { // a rANS block decodes by channel, and its length does not show the layout
		if a.Width() != b.Width() || a.Height() != b.Height() || !sameSamples(to, src) {
			return invalid("the two tiles have different samples")
		}
	} else if a.Size() != b.Size() || StoredSize(to, a, filter) != StoredSize(src, b, filter) {
		return invalid("the two tiles have different data sizes")
	}
	*entry = *from
	return nil
}

// WriteLayer splits the packed data of a whole layer into its tiles and writes
// each tile that is not written yet. With sparse set, a tile in which every
// sample is the fill stays absent.
func (w *Writer) WriteLayer(layer int, data []byte, sparse bool) error {
	if err := w.ready(); err != nil {
		return err
	}
	if layer < 0 || layer >= len(w.image.Layers) {
		return invalid("no layer %d", layer)
	}
	l := &w.image.Layers[layer]
	whole := NewGrid(l, l.Width, l.Height)
	if uint64(len(data)) != whole.Size() {
		return invalid("the layer data has %d bytes and needs %d", len(data), whole.Size())
	}
	if len(data) == 0 {
		return nil // an empty layer can still claim billions of tile rows
	}
	for ty := uint32(0); ty < l.TilesY(); ty++ {
		for tx := uint32(0); tx < l.TilesX(); tx++ {
			if w.TileOffset(layer, tx, ty) != 0 {
				continue
			}
			r := l.TileRect(tx, ty)
			g := NewGrid(l, r.Width, r.Height)
			tile := make([]byte, g.Size())
			CopyRegion(g, tile, 0, 0, whole, data, r.X, r.Y, r.Width, r.Height)
			if sparse && bytes.Equal(tile, FillData(l, g)) {
				continue
			}
			if err := w.WriteTile(layer, tx, ty, tile); err != nil {
				return err
			}
		}
	}
	return nil
}

// Finish writes the Image Directory, the Block Index and the footer. A tile
// that was never written is absent. Finish does not close the output.
func (w *Writer) Finish() error {
	if err := w.ready(); err != nil {
		return err
	}
	dir, err := BuildDirectory(&w.image, w.tiles)
	if err != nil {
		return w.fail(err)
	}
	if err := w.w.Block(DirectoryTypeID, w.blockFlags(), dir); err != nil {
		return w.fail(fmt.Errorf("refimg: write the directory: %w", err))
	}
	if err := w.w.Finish(); err != nil {
		return w.fail(fmt.Errorf("refimg: finish the file: %w", err))
	}
	w.finished = true
	return nil
}
