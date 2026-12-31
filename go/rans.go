// The rANS tile filter: the parts that both directions share, and the encoder.

package refimg

import (
	"encoding/binary"
	"math"
	"math/bits"
	"slices"
)

const (
	ransSide      = 64 // the side of a block
	ransArea      = ransSide * ransSide
	ransContexts  = 16
	ransTokens    = 136
	ransScaleBits = 11
	ransScale     = 1 << ransScaleBits
	ransLow       = 1 << 15

	// ransColumnBytes is what a reader counts for each pixel of a tile width against its allocation limit.
	ransColumnBytes = 8 * ransSide
)

// ransToken returns the token of a coded sample and the count of raw bits that follow it.
func ransToken(coded uint64) (token byte, raw uint) {
	if coded < 16 {
		return byte(coded), 0
	}
	n := uint(bits.Len64(coded)) - 1
	return byte(16 + 2*(n-4) + uint(coded>>(n-1)&1)), n - 1
}

// ransTokenLimit returns the most tokens that a table of a channel of n bits can have.
func ransTokenLimit(n uint) int {
	if n < 4 {
		return 1 << n
	}
	return int(2*n + 8)
}

// ransContext returns the context of pixel (x, y) of a block of width w. It reads
// the row above, or the pixel to the left in the first row.
func ransContext(tokens []byte, w, x, y int) int {
	c := 0
	if y > 0 {
		above := tokens[(y-1)*w : y*w]
		u := int(above[x])
		left, right := u, u
		if x > 0 {
			left = int(above[x-1])
		}
		if x+1 < w {
			right = int(above[x+1])
		}
		c = max(u, (left+right+1)/2)
	} else if x > 0 {
		c = int(tokens[x-1])
	}
	if c < 8 {
		return c / 2
	}
	return min(ransContexts-1, 4+(c-8)/4)
}

// ransPredictor returns the predictor of row y. In the first row the later ones all equal left.
func ransPredictor(predictor, y int) int {
	if y == 0 {
		return min(predictor, predictLeft)
	}
	return predictor
}

func ransBlocks(extent uint32) uint64 { return (uint64(extent) + ransSide - 1) / ransSide }

// ransBlockRect returns the pixels of block b of the tile.
func ransBlockRect(g *Grid, b uint64) Rect {
	columns := ransBlocks(g.width)
	x, y := uint32(b%columns)*ransSide, uint32(b/columns)*ransSide
	return Rect{X: x, Y: y, Width: min(ransSide, g.width-x), Height: min(ransSide, g.height-y)}
}

// codedChannels lists the channels that are not pad.
func codedChannels(l *Layer) []int {
	var out []int
	for c := range l.Channels {
		if l.Channels[c].Type != Pad {
			out = append(out, c)
		}
	}
	return out
}

// ransNormalize turns the token counts of one context into running sums of
// frequencies that end at ransScale. It returns nil for a context with no token.
func ransNormalize(counts *[ransTokens]uint64) []uint16 {
	var total uint64
	used, most := 0, 0
	for t, n := range counts {
		total += n
		if n > 0 {
			used = t + 1
		}
		if n > counts[most] {
			most = t
		}
	}
	if total == 0 {
		return nil
	}
	freq := make([]int, used)
	spare := ransScale
	for t := range freq {
		if counts[t] > 0 {
			freq[t] = max(1, int(counts[t]*ransScale/total))
		}
		spare -= freq[t]
	}
	if spare > 0 {
		freq[most] += spare
	}
	for spare < 0 {
		top := 0
		for t := range freq {
			if freq[t] > freq[top] {
				top = t
			}
		}
		cut := min(-spare, freq[top]-1)
		freq[top] -= cut
		spare += cut
	}
	end := make([]uint16, used)
	sum := 0
	for t, f := range freq {
		sum += f
		end[t] = uint16(sum)
	}
	return end
}

// ransStep is one step of the state of a decoder.
type ransStep struct{ start, freq uint32 }

func ransSymbol(end []uint16, token byte) ransStep {
	start := uint32(0)
	if token > 0 {
		start = uint32(end[token-1])
	}
	return ransStep{start, uint32(end[token]) - start}
}

func ransBits(k uint, v uint64) ransStep {
	freq := uint32(1) << (ransScaleBits - k)
	return ransStep{uint32(v) * freq, freq}
}

// rawWriter collects the raw bits of a stream, lowest bit first.
type rawWriter struct {
	words []uint16
	size  uint
}

func (r *rawWriter) put(v uint64, n uint) {
	for i := range n {
		if r.size%16 == 0 {
			r.words = append(r.words, 0)
		}
		r.words[len(r.words)-1] |= uint16(v>>i&1) << (r.size % 16)
		r.size++
	}
}

// ransFlush appends the stream of the steps and the raw bits. It takes the steps
// from the last to the first, so a decoder meets them from the first to the last.
func ransFlush(out []byte, steps []ransStep, raw *rawWriter) []byte {
	x := uint32(ransLow)
	words := slices.Clone(raw.words)
	for i := len(steps) - 1; i >= 0; i-- {
		s := steps[i]
		if uint64(x) >= uint64(s.freq)<<20 {
			words = append(words, uint16(x))
			x >>= 16
		}
		x = x/s.freq*ransScale + x%s.freq + s.start
	}
	out = binary.LittleEndian.AppendUint32(out, x)
	for _, word := range slices.Backward(words) {
		out = binary.LittleEndian.AppendUint16(out, word)
	}
	return out
}

// ransEncoder codes the blocks of one channel.
type ransEncoder struct {
	g       *Grid
	data    []byte
	channel int
	ch      *Channel

	keys, coded [ransArea]uint64
	tokens      [ransArea]byte
}

// code fills coded with one predictor and returns the cost.
func (e *ransEncoder) code(predictor, w, h int) int {
	cost := 0
	var prev []uint64
	for y := 0; y < h; y++ {
		row, coded := e.keys[y*w:(y+1)*w], e.coded[y*w:(y+1)*w]
		codeRow(ransPredictor(predictor, y), coded, row, prev, uint(e.ch.Bits))
		for _, v := range coded {
			cost += bits.Len64(v)
		}
		prev = row
	}
	return cost
}

// block codes a block with its best predictor, which it returns, and fills the tokens.
func (e *ransEncoder) block(r Rect) int {
	w, h := int(r.Width), int(r.Height)
	for y := 0; y < h; y++ {
		row := e.keys[y*w : (y+1)*w]
		e.g.loadRow(e.data, e.channel, r.X, r.Y+uint32(y), row)
		orderKeys(e.ch.Type, uint(e.ch.Bits), row)
	}
	best, cost := predictNone, e.code(predictNone, w, h)
	for p := predictLeft; p < predictors; p++ {
		if c := e.code(p, w, h); c < cost {
			best, cost = p, c
		}
	}
	e.code(best, w, h)
	for i, v := range e.coded[:w*h] {
		e.tokens[i], _ = ransToken(v)
	}
	return best
}

// section appends the stream offsets, the tables and the streams of the channel.
func (e *ransEncoder) section(out []byte) []byte {
	base := len(out)
	blocks := ransBlocks(e.g.width) * ransBlocks(e.g.height)
	var counts [ransContexts][ransTokens]uint64
	for b := uint64(0); b < blocks; b++ {
		r := ransBlockRect(e.g, b)
		e.block(r)
		w := int(r.Width)
		for i, token := range e.tokens[:w*int(r.Height)] {
			counts[ransContext(e.tokens[:], w, i%w, i/w)][token]++
		}
	}

	out = append(out, make([]byte, 4*(blocks+1))...)
	var tables [ransContexts][]uint16
	for k := range tables {
		tables[k] = ransNormalize(&counts[k])
		out = binary.LittleEndian.AppendUint16(out, uint16(len(tables[k])))
		for _, end := range tables[k] {
			out = binary.LittleEndian.AppendUint16(out, end)
		}
	}
	var steps []ransStep
	for b := uint64(0); b < blocks; b++ {
		r := ransBlockRect(e.g, b)
		steps = append(steps[:0], ransBits(2, uint64(e.block(r))))
		w := int(r.Width)
		var raw rawWriter
		for i, v := range e.coded[:w*int(r.Height)] {
			token, n := ransToken(v)
			steps = append(steps, ransSymbol(tables[ransContext(e.tokens[:], w, i%w, i/w)], token))
			raw.put(v, n)
		}
		binary.LittleEndian.PutUint32(out[uint64(base)+4*b:], uint32(len(out)-base))
		out = ransFlush(out, steps, &raw)
	}
	binary.LittleEndian.PutUint32(out[uint64(base)+4*blocks:], uint32(len(out)-base))
	return out
}

// ransWorst bounds the size of the filtered data. A stream holds less than twice
// the bytes of its samples, plus its state and its tables.
func ransWorst(g *Grid, coded uint64) uint64 {
	blocks := ransBlocks(g.width) * ransBlocks(g.height)
	samples := mulSat(uint64(g.width)*uint64(g.height), coded)
	fixed := mulSat(coded, addSat(mulSat(blocks, 8), 8192))
	return addSat(addSat(mulSat(g.size, 2), mulSat(samples, 4)), fixed)
}

// RansEncode applies the rANS filter to tile data of the grid. False means that
// the result can pass the 32-bit offsets of the filter.
func RansEncode(l *Layer, g *Grid, data []byte) ([]byte, bool) {
	coded := codedChannels(l)
	if ransWorst(g, uint64(len(coded))) > math.MaxUint32 {
		return nil, false
	}
	out := make([]byte, 4*len(coded))
	for k, c := range coded {
		binary.LittleEndian.PutUint32(out[4*k:], uint32(len(out)))
		e := &ransEncoder{g: g, data: data, channel: c, ch: &l.Channels[c]}
		out = e.section(out)
	}
	return out, true
}
