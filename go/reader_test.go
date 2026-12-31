// Tests of the errors of the reader.

package refimg

import (
	"bytes"
	"encoding/binary"
	"io"
	"testing"
	"time"

	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
	binpazer "github.com/wow-look-at-my/bin-file-fmt/go"
)

const critical = binpazer.FlagCritical

// memReader is a stream with no seek and no known size.
type memReader struct{ data []byte }

func (m *memReader) Read(p []byte) (int, error) {
	if len(m.data) == 0 {
		return 0, io.EOF
	}
	n := copy(p, m.data)
	m.data = m.data[n:]
	return n, nil
}

// readFirstTile opens a file and reads its first tile. A failed read must
// leave the reader usable, so the second read gives the same result.
func readFirstTile(t *testing.T, file []byte) ([]byte, error) {
	t.Helper()
	r := mustOpen(t, file)
	got, err := r.ReadTile(0, 0, 0)
	again, err2 := r.ReadTile(0, 0, 0)
	require.Equal(t, got, again)
	require.Equal(t, err, err2)
	return got, err
}

func smallFile(t *testing.T, tileFlags uint16, tile []byte, directoryFlags uint16, directories int) []byte {
	t.Helper()
	f := newRawFile(t, imageDefs())
	at := f.block(TileTypeID, tileFlags, tile)
	for i := 0; i < directories; i++ {
		f.block(DirectoryTypeID, directoryFlags, smallDirectory(t, at))
	}
	return f.finish()
}

func TestSmallFile(t *testing.T) {
	got, err := readFirstTile(t, smallFile(t, critical, smallTile, critical, 1))
	require.NoError(t, err)
	assert.Equal(t, smallTile, got)
}

func TestTileBlockErrors(t *testing.T) {
	tiles := fieldAt(smallDirectory(t, 8), smallLayer+40)
	directory := patchedFile(t, func(d []byte) []byte {
		return put64(tiles, binary.LittleEndian.Uint64(d[tiles:])+16)(d)
	})
	_, err := readFirstTile(t, directory)
	require.ErrorIs(t, err, ErrFormat, "the entry names the directory")
	_, err = readFirstTile(t, patchedFile(t, func(d []byte) []byte {
		d[tiles] |= byte(entryPredict)
		return d
	}))
	require.ErrorIs(t, err, ErrFormat, "the entry gives a plain block the predict filter")
	_, err = readFirstTile(t, patchedFile(t, func(d []byte) []byte {
		d[tiles] |= byte(entryRans)
		return d
	}))
	require.ErrorIs(t, err, ErrFormat, "the entry gives a plain block the rANS filter")
	_, err = readFirstTile(t, patchedFile(t, put64(tiles, 80)))
	require.ErrorIs(t, err, ErrFormat, "the entry names the Block Type Table")
	_, err = readFirstTile(t, smallFile(t, critical, []byte{1, 2, 3}, critical, 1))
	require.ErrorIs(t, err, ErrFormat, "the length is wrong")
	_, err = readFirstTile(t, smallFile(t, critical|binpazer.FlagLargeMode, make([]byte, 4096), critical, 1))
	require.ErrorIs(t, err, ErrFormat, "the block is in large mode")

	// The length of the block runs past the end of the input.
	file := smallFile(t, critical, smallTile, critical, 1)
	put32(int(mustOpen(t, file).TileOffset(0, 0, 0))+4, 0x7FFFFFF0)(file)
	_, err = readFirstTile(t, file)
	require.ErrorIs(t, err, ErrFormat)
	require.ErrorIs(t, err, binpazer.ErrTruncated)
}

func TestAbsentTileReadsAsTheFill(t *testing.T) {
	img := smallImage()
	img.Layers[0].Channels[1].Fill = 0xEE
	d, err := BuildDirectory(&img, [][]uint64{{0}})
	require.NoError(t, err)
	f := newRawFile(t, imageDefs())
	f.block(DirectoryTypeID, critical, d)
	got, err := readFirstTile(t, f.finish())
	require.NoError(t, err)
	assert.Equal(t, []byte{0, 0xEE, 0, 0xEE, 0, 0xEE, 0, 0xEE}, got)
}

func TestDirectoryBlockErrors(t *testing.T) {
	for name, file := range map[string][]byte{
		"two directories": smallFile(t, critical, smallTile, critical, 2),
		"no directory":    smallFile(t, critical, smallTile, critical, 0),
		"compressed":      smallFile(t, critical, smallTile, critical|binpazer.FlagCompressed, 1),
	} {
		_, err := openBytes(file, nil)
		assert.ErrorIs(t, err, ErrFormat, name)
	}

	f := newRawFile(t, imageDefs())
	f.block(DirectoryTypeID, critical|binpazer.FlagLargeMode, make([]byte, 4096))
	_, err := openBytes(f.finish(), nil)
	assert.ErrorIs(t, err, ErrFormat, "large mode")
}

func TestChecksumErrors(t *testing.T) {
	sealed := critical | binpazer.FlagHasCRC
	good := smallFile(t, sealed, smallTile, sealed, 1)
	_, err := readFirstTile(t, good)
	require.NoError(t, err)
	r := mustOpen(t, good)

	bad := bytes.Clone(good)
	bad[r.TileOffset(0, 0, 0)+9] ^= 0x40
	_, err = readFirstTile(t, bad)
	require.ErrorIs(t, err, binpazer.ErrCRCMismatch)

	bad = bytes.Clone(good)
	bad[r.DirectoryOffset()+12] ^= 0x01
	_, err = openBytes(bad, nil)
	require.ErrorIs(t, err, binpazer.ErrCRCMismatch)
}

// envelope is the Compression Envelope header of a hand-made tile.
func envelope(codec uint16, claimed uint64, body ...byte) []byte {
	e := binary.LittleEndian.AppendUint16(nil, codec)
	e = append(e, 0, 0, 0, 0, 0, 0)
	e = binary.LittleEndian.AppendUint64(e, claimed)
	return append(e, body...)
}

func TestEnvelopes(t *testing.T) {
	reserved := envelope(binpazer.CodecStored, 8, smallTile...)
	reserved[2] = 1
	long, err := binpazer.Compress(binpazer.CodecDeflate, make([]byte, 9))
	require.NoError(t, err)
	for _, tc := range []struct {
		name    string
		payload []byte
		want    error
	}{
		{"stored", envelope(binpazer.CodecStored, 8, smallTile...), nil},
		{"wrong claim", envelope(binpazer.CodecStored, 9, smallTile...), ErrFormat},
		{"huge claim", envelope(binpazer.CodecZstd, 1<<62, smallTile...), ErrFormat},
		{"short body", envelope(binpazer.CodecStored, 8, 1, 2, 3), ErrFormat},
		{"garbage", envelope(binpazer.CodecZstd, 8, smallTile...), ErrFormat},
		{"too much data", envelope(binpazer.CodecDeflate, 8, long...), ErrFormat},
		{"short envelope", []byte{1, 0, 0}, ErrFormat},
		{"codec zero", envelope(binpazer.CodecInvalid, 8, smallTile...), ErrFormat},
		{"reserved field", reserved, ErrFormat},
		{"unknown codec", envelope(999, 8, smallTile...), binpazer.ErrCodecUnavailable},
		{"short GUID envelope", envelope(binpazer.CodecByGUID, 8, smallTile...), ErrFormat},
		{"unknown GUID codec", envelope(binpazer.CodecByGUID, 8, make([]byte, 24)...), binpazer.ErrCodecUnavailable},
	} {
		t.Run(tc.name, func(t *testing.T) {
			got, err := readFirstTile(t, smallFile(t, critical|binpazer.FlagCompressed, tc.payload, critical, 1))
			if tc.want != nil {
				require.ErrorIs(t, err, tc.want)
				return
			}
			require.NoError(t, err)
			assert.Equal(t, smallTile, got)
		})
	}
}

// A codec stream must end where the tile ends, with a good trailer and nothing after it.
func TestDamagedCodecStreams(t *testing.T) {
	tile := smallFile(t, critical, smallTile, critical, 1)
	want, err := readFirstTile(t, tile)
	require.NoError(t, err)
	for name, codec := range map[string]uint16{
		"deflate": binpazer.CodecDeflate, "zstd": binpazer.CodecZstd, "lz4": binpazer.CodecLZ4,
	} {
		t.Run(name, func(t *testing.T) {
			body, err := binpazer.Compress(codec, smallTile)
			require.NoError(t, err)
			read := func(body []byte) ([]byte, error) {
				payload := envelope(codec, uint64(len(smallTile)), body...)
				return readFirstTile(t, smallFile(t, critical|binpazer.FlagCompressed, payload, critical, 1))
			}
			got, err := read(body)
			require.NoError(t, err)
			require.Equal(t, want, got)
			for n := range body {
				_, err := read(body[:n])
				require.ErrorIs(t, err, ErrFormat, "cut at %d", n)
			}
			_, err = read(append(bytes.Clone(body), 0x5A))
			require.ErrorIs(t, err, ErrFormat, "a byte follows the stream")
			if codec != binpazer.CodecDeflate { // the others end with a checksum
				bad := bytes.Clone(body)
				bad[len(bad)-1] ^= 1
				_, err = read(bad)
				require.ErrorIs(t, err, ErrFormat, "bad checksum")
			}
		})
	}
}

func TestFilesThatAreNotImages(t *testing.T) {
	_, err := openBytes(nil, nil)
	assert.ErrorIs(t, err, binpazer.ErrTruncated)
	_, err = openBytes(bytes.Repeat([]byte{0x41}, 600), nil)
	assert.ErrorIs(t, err, ErrNotImage)

	_, err = openBytes(newRawFile(t, []binpazer.TypeDef{{TypeID: 1, GUID: WriterGUID, Name: "x"}}).finish(), nil)
	assert.ErrorIs(t, err, ErrNotImage)
	_, err = openBytes(newRawFile(t, imageDefs()[:1]).finish(), nil)
	assert.ErrorIs(t, err, ErrFormat)

	f := &memFile{}
	w, err := binpazer.NewAppendWriter(f, WriterGUID, "raw", imageDefs())
	require.NoError(t, err)
	require.NoError(t, w.End())
	_, err = openBytes(f.bytes, nil)
	assert.ErrorIs(t, err, ErrFormat)

	file := writeExample(t)
	put16(12, 2)(file)
	_, err = openBytes(file, nil)
	assert.ErrorIs(t, err, ErrVersion)

	file = writeExample(t)
	put16(80, 9)(file)
	_, err = openBytes(file, nil)
	assert.ErrorIs(t, err, ErrFormat, "the first block is not the Block Type Table")
}

// A reader that knows the size of the input finds the footer of a file with no
// length in its header. The same damage gives the same result in both files.
func TestIndexOfAFileWithNoLength(t *testing.T) {
	sized := writeExample(t)
	streamed := put64(32, uint64(binpazer.FileLengthUnknown))(bytes.Clone(sized))
	for _, tc := range []struct {
		name       string
		at         int
		value      byte
		open, read error
	}{
		{"no damage", 226, 0, nil, nil},
		{"length of the tile block", 223, 0x7F, nil, ErrFormat},
		{"length of the index block", 399, 0x7F, nil, nil},
		{"type of the directory entry", 425, 0x77, ErrFormat, nil},
		{"offset of the directory entry", 437, 1, binpazer.ErrTruncated, nil},
		{"index offset in the footer", 440, 0x80, binpazer.ErrTruncated, nil},
	} {
		for _, file := range [][]byte{sized, streamed} {
			bad := bytes.Clone(file)
			bad[tc.at] = tc.value
			r, err := openBytes(bad, nil)
			require.ErrorIs(t, err, tc.open, tc.name)
			if tc.open != nil {
				continue
			}
			_, err = r.ReadTile(0, 0, 0)
			require.ErrorIs(t, err, tc.read, tc.name)
		}
	}
}

func TestReaderInput(t *testing.T) {
	_, err := NewReader(nil, 0, nil)
	require.ErrorIs(t, err, ErrInvalid)
	_, err = NewReader(bytes.NewReader(nil), -1, nil)
	require.ErrorIs(t, err, ErrInvalid)
	_, err = NewReader(brokenDisk{}, 1000, nil)
	require.ErrorIs(t, err, errDisk)
}

// flakyDisk fails while its flag is set.
type flakyDisk struct {
	data   []byte
	broken bool
}

func (d *flakyDisk) ReadAt(p []byte, off int64) (int, error) {
	if d.broken {
		return 0, errDisk
	}
	return bytes.NewReader(d.data).ReadAt(p, off)
}

func TestReaderRecoversFromAnInputError(t *testing.T) {
	d := &flakyDisk{data: writeSample(t, 0, FilterNone)}
	r, err := NewReader(d, int64(len(d.data)), nil)
	require.NoError(t, err)
	d.broken = true
	_, err = r.ReadLayer(0)
	require.ErrorIs(t, err, errDisk)
	require.NotErrorIs(t, err, ErrFormat)
	d.broken = false
	got, err := r.ReadLayer(0)
	require.NoError(t, err)
	img := sampleImage(FilterNone)
	assert.Equal(t, layerData(&img, 0), got)
}

// A layer with no columns has no tile, whatever its height claims.
func TestEmptyLayerWithManyRows(t *testing.T) {
	img := Image{Layers: []Layer{{
		Name: "rows", Height: 0xFFFFFFFF, TileWidth: 1, TileHeight: 1,
		Channels: []Channel{{Name: "v", Type: UInt, Bits: 8}},
	}}}
	f := &memFile{}
	w, err := NewWriter(f, img, nil)
	require.NoError(t, err)
	start := time.Now()
	require.NoError(t, w.WriteLayer(0, nil, false))
	require.NoError(t, w.Finish())
	got, err := mustOpen(t, f.bytes).ReadLayer(0)
	require.NoError(t, err)
	assert.Empty(t, got)
	assert.Less(t, time.Since(start), time.Second)
}

func TestMaxAlloc(t *testing.T) {
	big := Image{Layers: []Layer{{
		Name: "big", Width: 60000, Height: 60000, TileWidth: 30000, TileHeight: 30000,
		Channels: []Channel{{Name: "v", Type: UInt, Bits: 1, Fill: 1}},
	}}}
	f := &memFile{}
	w, err := NewWriter(f, big, nil)
	require.NoError(t, err)
	require.NoError(t, w.Finish())
	r, err := openBytes(f.bytes, &ReaderOptions{MaxAlloc: 1 << 20})
	require.NoError(t, err)
	_, err = r.ReadTile(0, 0, 0)
	assert.ErrorIs(t, err, ErrLimit)
	_, err = r.ReadLayer(0)
	assert.ErrorIs(t, err, ErrLimit)
	_, err = openBytes(f.bytes, &ReaderOptions{MaxAlloc: 64})
	assert.ErrorIs(t, err, ErrLimit)

	// The limit holds for the stored bytes of a compressed tile too.
	payload := envelope(binpazer.CodecZstd, 8, make([]byte, 4096)...)
	file := smallFile(t, critical|binpazer.FlagCompressed, payload, critical, 1)
	r, err = openBytes(file, &ReaderOptions{MaxAlloc: 1024})
	require.NoError(t, err)
	_, err = r.ReadTile(0, 0, 0)
	assert.ErrorIs(t, err, ErrLimit)
}
