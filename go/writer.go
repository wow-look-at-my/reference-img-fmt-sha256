// The file writer.

package imgpazer

import (
	"bytes"
	"fmt"
	"io"

	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

// maxTileTable is the most tiles whose table fits in a directory.
const maxTileTable = 0x1FFFFFFF

// WriterOptions tunes a Writer. The zero value writes plain tiles with a CRC on each block.
type WriterOptions struct {
	WriterGUID binpazer.GUID // the zero value selects WriterGUID
	WriterName string        // an empty name selects "imgpazer"
	// NoCRC leaves the checksum out. Set it for a file whose tiles a shader writes.
	NoCRC bool
	// Codec is a binpazer codec id. Zero stores plain tiles with no envelope.
	Codec uint16
}

// Writer writes one imgpazer file. It is not safe for concurrent use.
type Writer struct {
	image    Image
	opt      WriterOptions
	w        *binpazer.Writer
	tiles    [][]uint64
	err      error // the first failure of the output; it stops the writer
	finished bool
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
		out.opt.WriterName = "imgpazer"
	}
	for i := range out.image.Layers {
		l := &out.image.Layers[i]
		l.TileWidth, l.TileHeight = l.TileSize()
		if l.Filter == FilterAuto {
			l.Filter = FilterNone
			if out.opt.Codec != 0 {
				l.Filter = FilterPredict
			}
		}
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
		return nil, fmt.Errorf("imgpazer: write the header: %w", err)
	}
	return out, nil
}

// Image returns the image with each tile size and filter made explicit. Do not change it.
func (w *Writer) Image() *Image { return &w.image }

// TileOffset returns the file offset of the block of a tile, or zero for a tile
// that is not written. The tile must exist.
func (w *Writer) TileOffset(layer int, tx, ty uint32) uint64 {
	return w.tiles[layer][w.image.Layers[layer].tileIndex(tx, ty)]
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
	if l.Filter == FilterPredict {
		data = PredictEncode(l, g, data)
	}
	var at uint64
	if w.opt.Codec == 0 {
		at, err = w.w.Put(TileTypeID, w.blockFlags(), data)
	} else {
		at, err = w.w.PutCompressed(TileTypeID, w.blockFlags(), w.opt.Codec, data)
	}
	if err != nil {
		return w.fail(fmt.Errorf("imgpazer: write a tile: %w", err))
	}
	*entry = at
	return nil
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
	if to.Filter != src.Filter || a.Size() != b.Size() || StoredSize(to, a) != StoredSize(src, b) {
		return invalid("the two tiles have different filters or data sizes")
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
		return w.fail(fmt.Errorf("imgpazer: write the directory: %w", err))
	}
	if err := w.w.Finish(); err != nil {
		return w.fail(fmt.Errorf("imgpazer: finish the file: %w", err))
	}
	w.finished = true
	return nil
}
