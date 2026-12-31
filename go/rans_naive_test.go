// The context and the prediction of the rANS filter, written from SPEC.md with no short path.

package refimg

// naiveContext gives the context of pixel (x, y) from the tokens before it.
func naiveContext(tokens []uint64, w, x, y uint64) uint64 {
	var c uint64
	switch at := y*w + x; {
	case y == 0 && x > 0:
		c = tokens[at-1]
	case y > 0:
		u := tokens[at-w]
		ul, ur := u, u
		if x > 0 {
			ul = tokens[at-w-1]
		}
		if x < w-1 {
			ur = tokens[at-w+1]
		}
		c = max(u, (ul+ur+1)/2)
	}
	if c < 8 {
		return c / 2
	}
	return min(15, 4+(c-8)/4)
}

// naiveKey adds the prediction of SPEC.md to a coded sample.
func naiveKey(keys []uint64, w, x, y, predictor, coded, mask uint64) uint64 {
	var a, b, c uint64
	switch at := y*w + x; {
	case y == 0 && x == 0:
	case y == 0:
		a = keys[at-1]
		b, c = a, a
	case x == 0:
		b = keys[at-w]
		a, c = b, b
	default:
		a, b, c = keys[at-1], keys[at-w], keys[at-w-1]
	}
	var pred uint64
	switch predictor {
	case 1:
		pred = a
	case 2:
		pred = b
	case 3:
		switch {
		case c >= max(a, b):
			pred = min(a, b)
		case c <= min(a, b):
			pred = max(a, b)
		default:
			pred = a + b - c
		}
	}
	residual := coded / 2
	if coded%2 == 1 {
		residual = ^residual
	}
	return (pred + residual) & mask
}
