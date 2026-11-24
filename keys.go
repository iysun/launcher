package main

import (
	"math"
	"unicode"

	"github.com/egoist/mygo/ui"
)

// lineEdit is an Emacs line-edit deferred from OnTextKey to the next frame.
// OnTextKey runs between frames, where an Element from the last build panics.
type lineEdit int

const (
	editBegin lineEdit = iota
	editEnd
	editFwd
	editBack
	editDel
	editKill
	editWordFwd
	editWordBack
	editWordDel
)

// noteEmacsShortcut records Alt word keys. On Windows those are treated as
// text and never reach OnTextKey, but a shortcut registered on the frame
// still sees them.
func (l *launcher) noteEmacsShortcut(c *ui.Context) {
	if c.Shortcut(ui.Alt, ui.KeyF) {
		l.edits = append(l.edits, editWordFwd)
	}
	if c.Shortcut(ui.Alt, ui.KeyB) {
		l.edits = append(l.edits, editWordBack)
	}
	if c.Shortcut(ui.Alt, ui.KeyD) {
		l.edits = append(l.edits, editWordDel)
	}
}

func (l *launcher) onTextKey(k ui.TextKey) bool {
	if k.Key == ui.KeyEnter && (k.Mods == 0 || k.Mods == ui.Ctrl) {
		l.flushAndOpen(k.Mods == ui.Ctrl)
		return true
	}
	if op, ok := emacsEdit(k); ok {
		l.edits = append(l.edits, op)
		return true
	}
	return false
}

func emacsEdit(k ui.TextKey) (lineEdit, bool) {
	if k.Mods == ui.Ctrl {
		switch k.Key {
		case ui.KeyA:
			return editBegin, true
		case ui.KeyE:
			return editEnd, true
		case ui.KeyF:
			return editFwd, true
		case ui.KeyB:
			return editBack, true
		case ui.KeyD:
			return editDel, true
		case ui.KeyK:
			return editKill, true
		}
	}
	if k.Mods == ui.Alt {
		switch k.Key {
		case ui.KeyF:
			return editWordFwd, true
		case ui.KeyB:
			return editWordBack, true
		case ui.KeyD:
			return editWordDel, true
		}
	}
	return 0, false
}

func (l *launcher) applyPendingEdits(in ui.Element) {
	if len(l.edits) == 0 || !in.Valid() {
		return
	}
	ops := l.edits
	l.edits = nil
	for _, op := range ops {
		l.applyEdit(in, op)
	}
}

func (l *launcher) applyEdit(in ui.Element, op lineEdit) {
	anchor, caret := in.TextAnchorCaret()
	switch op {
	case editBegin:
		in.SetTextSelection(0, 0)
	case editEnd:
		in.SetTextSelection(math.MaxInt, math.MaxInt)
	case editFwd:
		in.SetTextSelection(caret+1, caret+1)
	case editBack:
		if caret > 0 {
			caret--
		}
		in.SetTextSelection(caret, caret)
	case editDel:
		l.deleteSpan(in, anchor, caret, 1)
	case editKill:
		in.ReplaceText(caret, math.MaxInt, "")
	case editWordFwd:
		next := nextWord(l.query, caret)
		in.SetTextSelection(next, next)
	case editWordBack:
		prev := prevWord(l.query, caret)
		in.SetTextSelection(prev, prev)
	case editWordDel:
		in.ReplaceText(caret, nextWord(l.query, caret), "")
	}
}

func (l *launcher) deleteSpan(in ui.Element, anchor, caret, n int) {
	if anchor != caret {
		lo, hi := anchor, caret
		if lo > hi {
			lo, hi = hi, lo
		}
		in.ReplaceText(lo, hi, "")
		return
	}
	in.ReplaceText(caret, caret+n, "")
}

func nextWord(s string, i int) int {
	r := []rune(s)
	if i < 0 {
		i = 0
	}
	if i >= len(r) {
		return len(r)
	}
	if isWordRune(r[i]) {
		for i < len(r) && isWordRune(r[i]) {
			i++
		}
		return i
	}
	for i < len(r) && !isWordRune(r[i]) {
		i++
	}
	for i < len(r) && isWordRune(r[i]) {
		i++
	}
	return i
}

func prevWord(s string, i int) int {
	r := []rune(s)
	if i > len(r) {
		i = len(r)
	}
	if i <= 0 {
		return 0
	}
	i--
	if isWordRune(r[i]) {
		for i > 0 && isWordRune(r[i-1]) {
			i--
		}
		return i
	}
	for i > 0 && !isWordRune(r[i-1]) {
		i--
	}
	for i > 0 && isWordRune(r[i-1]) {
		i--
	}
	return i
}

func isWordRune(r rune) bool {
	return unicode.IsLetter(r) || unicode.IsDigit(r)
}
