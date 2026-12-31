// Encode and decode paths for FilterRans (filter 2).

package refimg

import "encoding/binary"

// RansEncode encodes tile data with FilterRans (filter 2).
func RansEncode(l *Layer, g *Grid, data []byte) []byte {
	w, h := int(g.Width()), int(g.Height())
	planes := ransPlanes(l)
	P := len(planes)
	if w == 0 || h == 0 || P == 0 {
		return []byte{}
	}

	bxCount := (w + ransBlock - 1) / ransBlock
	byCount := (h + ransBlock - 1) / ransBlock

	prevKey := make([]uint32, P*w)
	curKey := make([]uint32, w)
	curKeyHi := make([]uint32, w)
	row64 := make([]uint64, w)
	stripRes := make([]int32, P*ransBlock*w)
	stripCoded := make([]int32, P*(ransBlock+1)*w)

	prevCoded := make([]uint8, P*bxCount)
	curCoded := make([]uint8, P*bxCount)
	curCross := make([]uint8, P*bxCount)
	probs := make([]ransProb, P*5)
	for i := range probs {
		probs[i] = newRansProb()
	}

	tableBase := make([]int, P*ransCtxs)
	planeNtok := make([]uint, P)
	totalBins := 0
	for p := range P {
		planeNtok[p] = ransMaxTokens(planes[p].bits)
		for c := range ransCtxs {
			tableBase[p*ransCtxs+c] = totalBins
			totalBins += int(planeNtok[p])
		}
	}
	counts := make([]uint32, totalBins)
	var symTable []uint32
	var symTok []uint8
	var symState []uint8

	rc := newRansRangeEncoder()
	var raw ransBitWriter

	computeMedRow := func(pidx, y, dy int, cur []uint32) {
		prev := prevKey[pidx*w : (pidx+1)*w]
		dst := stripRes[(pidx*ransBlock+dy)*w : (pidx*ransBlock+dy+1)*w]
		mask := planes[pidx].mask
		n := planes[pidx].bits
		if y == 0 {
			var left uint32
			for x := range w {
				k := cur[x]
				dst[x] = ransWrapSigned((k-left)&mask, n)
				left = k
			}
		} else {
			dst[0] = ransWrapSigned((cur[0]-prev[0])&mask, n)
			for x := 1; x < w; x++ {
				pred := ransMed(cur[x-1], prev[x], prev[x-1])
				dst[x] = ransWrapSigned((cur[x]-pred)&mask, n)
			}
		}
		copy(prev, cur)
	}

	for by := range byCount {
		y0 := by * ransBlock
		bh := min(ransBlock, h-y0)
		for dy := range bh {
			y := y0 + dy
			for p := 0; p < P; {
				pl := &planes[p]
				ch := &l.Channels[pl.chanIdx]
				g.loadRow(data, pl.chanIdx, 0, uint32(y), row64)
				orderKeys(ch.Type, uint(ch.Bits), row64)
				if !pl.splitLo {
					for x := range w {
						curKey[x] = uint32(row64[x])
					}
					computeMedRow(p, y, dy, curKey)
					p++
				} else {
					for x := range w {
						curKey[x] = uint32(row64[x])
						curKeyHi[x] = uint32(row64[x] >> 32)
					}
					computeMedRow(p, y, dy, curKey)
					computeMedRow(p+1, y, dy, curKeyHi)
					p += 2
				}
			}
		}

		for bx := range bxCount {
			x0 := bx * ransBlock
			bw := min(ransBlock, w-x0)
			for p := range P {
				isCoded := false
				for dy := 0; dy < bh && !isCoded; dy++ {
					rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
					for _, v := range rr {
						if v != 0 {
							isCoded = true
							break
						}
					}
				}
				cCtx := 0
				if bx > 0 {
					cCtx += int(curCoded[p*bxCount+bx-1])
				}
				if by > 0 {
					cCtx += int(prevCoded[p*bxCount+bx])
				}
				var codedBit uint32
				if isCoded {
					codedBit = 1
				}
				rc.encode(&probs[p*5+cCtx], codedBit)
				curCoded[p*bxCount+bx] = uint8(codedBit)

				isCross := false
				ref := planes[p].ref
				if isCoded && ref >= 0 && curCoded[ref*bxCount+bx] != 0 {
					var own, xcost uint64 = 0, 2
					mask := planes[p].mask
					n := planes[p].bits
					for dy := range bh {
						rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
						rq := stripRes[(ref*ransBlock+dy)*w+x0 : (ref*ransBlock+dy)*w+x0+bw]
						for k := range bw {
							own += ransResCost(rr[k])
							d := ransWrapSigned((uint32(rr[k])-uint32(rq[k]))&mask, n)
							xcost += ransResCost(d)
						}
					}
					isCross = xcost < own
					xCtx := 0
					if bx > 0 && curCross[p*bxCount+bx-1] != 0 {
						xCtx = 1
					}
					var crossBit uint32
					if isCross {
						crossBit = 1
					}
					rc.encode(&probs[p*5+3+xCtx], crossBit)
				}
				if isCross {
					curCross[p*bxCount+bx] = 1
				} else {
					curCross[p*bxCount+bx] = 0
				}
			}

			var up [ransBlock + 2]int32
			for dy := range bh {
				for p := range P {
					dstC := stripCoded[(p*(ransBlock+1)+dy+1)*w+x0 : (p*(ransBlock+1)+dy+1)*w+x0+bw]
					if curCoded[p*bxCount+bx] == 0 {
						clear(dstC)
						continue
					}
					aboveOff := (p*(ransBlock+1)+dy)*w + x0
					if bx > 0 {
						up[0] = stripCoded[aboveOff-1]
					} else {
						up[0] = 0
					}
					copy(up[1:1+bw], stripCoded[aboveOff:aboveOff+bw])
					up[bw+1] = up[bw]

					rr := stripRes[(p*ransBlock+dy)*w+x0 : (p*ransBlock+dy)*w+x0+bw]
					cross := curCross[p*bxCount+bx] != 0
					var rq []int32
					if cross {
						ref := planes[p].ref
						rq = stripRes[(ref*ransBlock+dy)*w+x0 : (ref*ransBlock+dy)*w+x0+bw]
					}
					mask := planes[p].mask
					n := planes[p].bits
					stateHi := uint8((p & 1) << 4)
					for k := range bw {
						val := rr[k]
						if cross {
							val = ransWrapSigned((uint32(val)-uint32(rq[k]))&mask, n)
						}
						dstC[k] = val
						side := (uint64(ransUabs(up[k])) + uint64(ransUabs(up[k+2])) + 1) >> 1
						ctx := ransValueCtx(side, ransUabs(up[k+1]))
						u := ransZigzag(val)
						tok, nbits := ransTokenOf(u)
						tidx := uint32(p*ransCtxs + int(ctx))
						counts[tableBase[tidx]+int(tok)]++
						symTable = append(symTable, tidx)
						symTok = append(symTok, uint8(tok))
						symState = append(symState, stateHi|uint8(k))
						if nbits > 0 {
							raw.put(u&((uint32(1)<<nbits)-1), nbits)
						}
					}
				}
			}
		}
		prevCoded, curCoded = curCoded, prevCoded
		for p := range P {
			dst := stripCoded[p*(ransBlock+1)*w : (p*(ransBlock+1)+1)*w]
			src := stripCoded[(p*(ransBlock+1)+bh)*w : (p*(ransBlock+1)+bh+1)*w]
			copy(dst, src)
		}
	}

	headBytes := rc.finish()
	rawBytes := raw.finish()

	out := make([]byte, 1, 64+len(headBytes)+len(rawBytes))
	out[0] = 0 // flags = 0
	encSyms := make([]ransEncSymbol, totalBins)
	for p := range P {
		ntok := planeNtok[p]
		for c := range ransCtxs {
			base := tableBase[p*ransCtxs+c]
			ft := ransNormalize(counts[base:base+int(ntok)], ntok)
			out = ransWriteTable(&ft, out, ntok)
			for t := uint(0); t < ntok; t++ {
				if ft.freq[t] != 0 {
					encSyms[base+int(t)].init(uint32(ft.start[t]), uint32(ft.freq[t]))
				}
			}
		}
	}

	var ransBytes []byte
	if len(symTok) > 0 {
		ransBuf := make([]byte, len(symTok)*2+ransStates*4)
		enc := newRansEncoder(ransBuf)
		for i := len(symTok) - 1; i >= 0; i-- {
			enc.put(&encSyms[tableBase[symTable[i]]+int(symTok[i])], symState[i])
		}
		enc.flush()
		ransBytes = ransBuf[enc.at:]
	}

	out = binary.LittleEndian.AppendUint32(out, uint32(len(headBytes)))
	out = binary.LittleEndian.AppendUint32(out, uint32(len(ransBytes)))
	out = binary.LittleEndian.AppendUint32(out, uint32(len(rawBytes)))
	out = append(out, headBytes...)
	out = append(out, ransBytes...)
	out = append(out, rawBytes...)
	return out
}

// RansDecode decodes FilterRans tile data into out (caller gives out zeroed). False means in is invalid.
func RansDecode(l *Layer, g *Grid, in, out []byte) bool {
	w, h := int(g.Width()), int(g.Height())
	planes := ransPlanes(l)
	P := len(planes)
	if w == 0 || h == 0 || P == 0 {
		return len(in) == 0
	}
	if len(in) < 1+12 || in[0] != 0 {
		return false
	}

	at := 1
	slots := make([]uint32, P*ransCtxs*ransScale)
	for p := range P {
		ntok := ransMaxTokens(planes[p].bits)
		for c := range ransCtxs {
			ft, used := ransReadTable(in[at:], ntok)
			if used == 0 {
				return false
			}
			slotOff := (p*ransCtxs + c) * ransScale
			ransFillSlots(&ft, slots[slotOff:slotOff+ransScale], ntok)
			at += used
		}
	}
	if len(in)-at < 12 {
		return false
	}
	headSize := uint64(binary.LittleEndian.Uint32(in[at:]))
	ransSize := uint64(binary.LittleEndian.Uint32(in[at+4:]))
	rawSize := uint64(binary.LittleEndian.Uint32(in[at+8:]))
	at += 12
	if headSize > uint64(len(in)-at) {
		return false
	}
	headBytes := in[at : at+int(headSize)]
	at += int(headSize)
	if ransSize > uint64(len(in)-at) {
		return false
	}
	ransBytes := in[at : at+int(ransSize)]
	at += int(ransSize)
	if rawSize != uint64(len(in)-at) {
		return false
	}
	rawBytes := in[at:]

	if ransSize != 0 && ransSize < ransStates*4 {
		return false
	}

	rc := newRansRangeDecoder(headBytes)
	rans := newRansDecoder(ransBytes)
	raw := ransBitReader{data: rawBytes}

	bxCount := (w + ransBlock - 1) / ransBlock
	byCount := (h + ransBlock - 1) / ransBlock
	stripCoded := make([]int32, P*(ransBlock+1)*w)
	stripKeys := make([]uint32, P*(ransBlock+1)*w)
	blockRes := make([]int32, P*ransBlock*ransBlock)
	prevCoded := make([]uint8, P*bxCount)
	curCoded := make([]uint8, P*bxCount)
	curCross := make([]uint8, P*bxCount)
	probs := make([]ransProb, P*5)
	for i := range probs {
		probs[i] = newRansProb()
	}
	row64 := make([]uint64, w)

	anyCoded := false
	var up [ransBlock + 2]int32
	for by := range byCount {
		y0 := by * ransBlock
		bh := min(ransBlock, h-y0)
		for bx := range bxCount {
			x0 := bx * ransBlock
			bw := min(ransBlock, w-x0)
			for p := range P {
				cCtx := 0
				if bx > 0 {
					cCtx += int(curCoded[p*bxCount+bx-1])
				}
				if by > 0 {
					cCtx += int(prevCoded[p*bxCount+bx])
				}
				isCoded := rc.decode(&probs[p*5+cCtx])
				curCoded[p*bxCount+bx] = uint8(isCoded)
				var isCross uint32
				if isCoded != 0 {
					anyCoded = true
					if ransSize == 0 {
						return false
					}
					ref := planes[p].ref
					if ref >= 0 && curCoded[ref*bxCount+bx] != 0 {
						xCtx := 0
						if bx > 0 && curCross[p*bxCount+bx-1] != 0 {
							xCtx = 1
						}
						isCross = rc.decode(&probs[p*5+3+xCtx])
					}
				}
				curCross[p*bxCount+bx] = uint8(isCross)
			}
			if rc.overrun() {
				return false
			}

			for dy := range bh {
				for p := range P {
					dstC := stripCoded[(p*(ransBlock+1)+dy+1)*w+x0 : (p*(ransBlock+1)+dy+1)*w+x0+bw]
					dstR := blockRes[(p*ransBlock+dy)*ransBlock : (p*ransBlock+dy)*ransBlock+bw]
					if curCoded[p*bxCount+bx] == 0 {
						clear(dstC)
						clear(dstR)
						continue
					}
					aboveOff := (p*(ransBlock+1)+dy)*w + x0
					if bx > 0 {
						up[0] = stripCoded[aboveOff-1]
					} else {
						up[0] = 0
					}
					copy(up[1:1+bw], stripCoded[aboveOff:aboveOff+bw])
					up[bw+1] = up[bw]

					stateBase := (p & 1) << 4
					pSlotBase := p * ransCtxs * ransScale
					for k := range bw {
						side := (uint64(ransUabs(up[k])) + uint64(ransUabs(up[k+2])) + 1) >> 1
						ctx := int(ransValueCtx(side, ransUabs(up[k+1])))
						sOff := pSlotBase + ctx*ransScale
						tok := rans.take(stateBase+k, slots[sOff:sOff+ransScale])
						nbits := ransTokenBits(tok)
						var rawBits uint32
						if nbits > 0 {
							rawBits = raw.get(nbits)
						}
						dstC[k] = ransUnzigzag(ransTokenValue(tok, rawBits))
					}
					if curCross[p*bxCount+bx] != 0 {
						ref := planes[p].ref
						rq := blockRes[(ref*ransBlock+dy)*ransBlock : (ref*ransBlock+dy)*ransBlock+bw]
						mask := planes[p].mask
						n := planes[p].bits
						for k := range bw {
							dstR[k] = ransWrapSigned((uint32(dstC[k])+uint32(rq[k]))&mask, n)
						}
					} else {
						copy(dstR, dstC)
					}
				}
			}
			if rans.overrun() || raw.overrun() {
				return false
			}

			// Reconstruct ordered keys for this block via MED.
			for p := range P {
				mask := planes[p].mask
				for dy := range bh {
					y := y0 + dy
					cur := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					prev := stripKeys[(p*(ransBlock+1)+dy)*w : (p*(ransBlock+1)+dy+1)*w]
					rr := blockRes[(p*ransBlock+dy)*ransBlock : (p*ransBlock+dy)*ransBlock+bw]
					if y == 0 {
						var left uint32
						if x0 > 0 {
							left = cur[x0-1]
						}
						for k := range bw {
							left = (left + uint32(rr[k])) & mask
							cur[x0+k] = left
						}
					} else {
						k := 0
						if x0 == 0 {
							cur[0] = (prev[0] + uint32(rr[0])) & mask
							k = 1
						}
						left := cur[x0+k-1]
						for ; k < bw; k++ {
							x := x0 + k
							pred := ransMed(left, prev[x], prev[x-1])
							left = (pred + uint32(rr[k])) & mask
							cur[x] = left
						}
					}
				}
			}
		}

		// Store completed strip rows to packed tile output.
		for p := 0; p < P; {
			pl := &planes[p]
			ch := &l.Channels[pl.chanIdx]
			if !pl.splitLo {
				for dy := range bh {
					krow := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					for x := range w {
						row64[x] = uint64(krow[x])
					}
					orderRaws(ch.Type, uint(ch.Bits), row64, row64)
					g.storeRow(out, pl.chanIdx, 0, uint32(y0+dy), row64)
				}
				p++
			} else {
				for dy := range bh {
					klo := stripKeys[(p*(ransBlock+1)+dy+1)*w : (p*(ransBlock+1)+dy+2)*w]
					khi := stripKeys[((p+1)*(ransBlock+1)+dy+1)*w : ((p+1)*(ransBlock+1)+dy+2)*w]
					for x := range w {
						row64[x] = uint64(klo[x]) | (uint64(khi[x]) << 32)
					}
					orderRaws(ch.Type, uint(ch.Bits), row64, row64)
					g.storeRow(out, pl.chanIdx, 0, uint32(y0+dy), row64)
				}
				p += 2
			}
		}

		prevCoded, curCoded = curCoded, prevCoded
		for p := range P {
			copy(stripCoded[p*(ransBlock+1)*w:(p*(ransBlock+1)+1)*w],
				stripCoded[(p*(ransBlock+1)+bh)*w:(p*(ransBlock+1)+bh+1)*w])
			copy(stripKeys[p*(ransBlock+1)*w:(p*(ransBlock+1)+1)*w],
				stripKeys[(p*(ransBlock+1)+bh)*w:(p*(ransBlock+1)+bh+1)*w])
		}
	}

	if rc.overrun() || rans.overrun() || raw.overrun() {
		return false
	}
	if (raw.pos+7)/8 != rawSize {
		return false
	}
	if !anyCoded {
		return ransSize == 0 && rawSize == 0
	}
	if uint64(rans.pos) != ransSize {
		return false
	}
	for k := range rans.xs {
		if rans.xs[k] != ransLow {
			return false
		}
	}
	return true
}
