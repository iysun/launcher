//go:build windows

package main

import (
	"log"
	"os"
	"path/filepath"

	"github.com/iysun/launcher/internal/core"
	"golang.org/x/sys/windows"
)

// redirectCrashLog keeps panics when the process has no console.
// A windowsgui build otherwise drops the stack that os.Stderr would show.
func redirectCrashLog() {
	var mode uint32
	if windows.GetConsoleMode(windows.Handle(os.Stderr.Fd()), &mode) == nil {
		return
	}
	dir := core.DataDir()
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return
	}
	f, err := os.OpenFile(filepath.Join(dir, "crash.log"), os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o644)
	if err != nil {
		return
	}
	os.Stderr = f
	log.SetOutput(f)
}
