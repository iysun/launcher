package main

import (
	"testing"

	"github.com/egoist/mygo/ui"
)

func newKeyTester(l *launcher) *ui.Tester {
	return ui.NewTester(func(c *ui.Context) {
		l.noteEmacsShortcut(c)
		in := ui.TextInputBase(c, &l.query).Bind(&l.input).AutoFocus()
		l.applyPendingEdits(in)
		in.OnTextKey(func(k ui.TextKey) bool { return l.onTextKey(k) })
	}, 400, 80)
}

func TestEmacsKeysMoveCaretWithoutPanic(t *testing.T) {
	t.Run("beginning", func(t *testing.T) {
		l := &launcher{}
		tt := newKeyTester(l)
		tt.Type("ab")
		tt.Key(ui.Ctrl, ui.KeyA)
		tt.Type("X")
		if l.query != "Xab" {
			t.Fatalf("Ctrl+A then type: got %q, want %q", l.query, "Xab")
		}
	})

	t.Run("delete forward", func(t *testing.T) {
		l := &launcher{}
		tt := newKeyTester(l)
		tt.Type("hello")
		tt.Key(ui.Ctrl, ui.KeyB)
		tt.Key(ui.Ctrl, ui.KeyD)
		if l.query != "hell" {
			t.Fatalf("Ctrl+B Ctrl+D: got %q, want %q", l.query, "hell")
		}
	})

	t.Run("delete word", func(t *testing.T) {
		l := &launcher{}
		tt := newKeyTester(l)
		tt.Type("foo bar")
		tt.Key(ui.Alt, ui.KeyB)
		tt.Key(ui.Alt, ui.KeyD)
		if l.query != "foo " {
			t.Fatalf("Alt+B Alt+D: got %q, want %q", l.query, "foo ")
		}
	})
}
