// The rules that an image description obeys.

package imgpazer

import (
	"fmt"
	"math"
	"unicode/utf8"
)

const maxChannels = 65535

func invalid(format string, args ...any) error {
	return fmt.Errorf("%w: "+format, append([]any{ErrInvalid}, args...)...)
}

func legalBits(t SampleType, bits uint16) bool {
	switch t {
	case Pad, UInt, SInt, UNorm:
		return bits >= 1 && bits <= 64
	case SNorm:
		return bits >= 2 && bits <= 64
	case Float:
		return bits == 16 || bits == 32 || bits == 64
	case UFloat:
		return bits == 10 || bits == 11
	}
	return false
}

func wideAttr(t uint32) bool { return t == AttrU64 || t == AttrI64 || t == AttrF64 }

// nameSet records names and reports a repeat.
type nameSet map[string]struct{}

func (s nameSet) add(name string) bool {
	if _, dup := s[name]; dup {
		return false
	}
	s[name] = struct{}{}
	return true
}

func checkAttributes(attrs []Attribute, owner string) error {
	seen := nameSet{}
	for i := range attrs {
		a := &attrs[i]
		if !utf8.ValidString(a.Name) {
			return invalid("%s: an attribute name is not UTF-8", owner)
		}
		if !seen.add(a.Name) {
			return invalid("%s: attribute name %q repeats", owner, a.Name)
		}
		if wideAttr(a.Type) && len(a.Value)%8 != 0 {
			return invalid("%s: attribute %q has a length that is not a multiple of 8", owner, a.Name)
		}
		if uint64(len(a.Value)) > math.MaxUint32 {
			return invalid("%s: attribute %q is too large", owner, a.Name)
		}
	}
	return nil
}

func checkChannels(channels []Channel, who string) error {
	if len(channels) == 0 || len(channels) > maxChannels {
		return invalid("%s: the channel count is out of range", who)
	}
	names := nameSet{}
	for i := range channels {
		c := &channels[i]
		if !utf8.ValidString(c.Name) {
			return invalid("%s: a channel name is not UTF-8", who)
		}
		if !legalBits(c.Type, c.Bits) {
			return invalid("%s: channel %q has a type or a width that SPEC.md does not list", who, c.Name)
		}
		if c.Fill&^BitMask(uint(c.Bits)) != 0 {
			return invalid("%s: channel %q has fill bits above its width", who, c.Name)
		}
		if c.Type == Pad {
			if c.Fill != 0 {
				return invalid("%s: a pad channel has a fill that is not 0", who)
			}
		} else if !names.add(c.Name) {
			return invalid("%s: channel name %q repeats", who, c.Name)
		}
	}
	return nil
}

// CheckImage returns an ErrInvalid error with the first rule of SPEC.md that the image breaks.
func CheckImage(img *Image) error {
	if err := checkAttributes(img.Attributes, "image"); err != nil {
		return err
	}
	names := nameSet{}
	for i := range img.Layers {
		l := &img.Layers[i]
		who := fmt.Sprintf("layer %d", i)
		if !utf8.ValidString(l.Name) {
			return invalid("%s: the name is not UTF-8", who)
		}
		if !names.add(l.Name) {
			return invalid("%s: layer name %q repeats", who, l.Name)
		}
		if err := checkChannels(l.Channels, who); err != nil {
			return err
		}
		if l.Width != 0 && l.Height != 0 {
			tw, th := l.TileSize()
			if NewGrid(l, min(l.Width, tw), min(l.Height, th)).Size() > math.MaxUint32 {
				return invalid("%s: a tile is too large, use a smaller tile size", who)
			}
		}
		if err := checkAttributes(l.Attributes, who); err != nil {
			return err
		}
	}
	return nil
}
