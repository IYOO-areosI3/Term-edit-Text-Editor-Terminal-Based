# termedit

A small, fast, dependency-free terminal text editor in modern C++17. No
ncurses — it talks directly to the terminal via POSIX termios + ANSI/VT
escape sequences, which keeps it portable (verified building clean on
x86_64 and arm64 Linux — including Termux on Android, a common touch
terminal) and gives full control over resize/redraw behavior.

## 1. Design overview

Four ideas drive the architecture:

- **No TUI library.** ncurses' resize story (stale `stdscr`, `endwin()`
  dances) is exactly the failure mode this editor needs to avoid, and it's
  an extra native dependency that may be missing on minimal ARM/mobile
  images. Raw escape sequences + termios are always available.
- **Document/View separation.** `Document` (the text + undo history) knows
  nothing about the screen. `View` (scroll offsets, viewport size) knows
  nothing about the document's content. `Editor` is the only place that
  knows about both. This makes resize handling trivial: a resize only ever
  touches `View`, never `Document`.
- **Full-row rendering, not selective erasing.** Every visible row is
  composed to *exactly* the terminal's current column count (padded with
  spaces) before being written. There is no code path that "erases part of
  a row" and might forget a cell — a row is always fully overwritten. On
  `SIGWINCH` the whole screen is cleared once and completely redrawn, so a
  shrink can never leave stale glyphs behind.
- **One event loop, one event type.** Keyboard, mouse/touch, and resize
  notifications all normalize into a single `InputEvent` consumed by one
  `handleEvent()` dispatcher, exactly as requested — no separate polling
  paths to keep in sync.

Touch works by riding on the standard xterm **SGR mouse protocol**
(`ESC[<...`). There is no POSIX "touch" API in a terminal; every touch
terminal app (Termux, Blink, iSH, Windows Terminal, most SSH clients on
tablets) already translates taps/drags/swipes into these same mouse escape
sequences. Supporting SGR mouse *is* supporting touch, portably, with zero
platform-specific code.

Rendering is **damage-based at line granularity**: the last fully-composed
frame (one string per terminal row) is kept, the next frame is built the
same way, and only rows that actually changed are re-emitted. This avoids
full-screen flicker on ordinary keystrokes while staying simple to reason
about (no cell-grid diffing needed).

## 2. Project structure

```
termedit/
├── CMakeLists.txt
├── include/
│   ├── utf8.hpp      -- UTF-8 decode/encode/width helpers (header-only)
│   ├── terminal.hpp  -- raw mode, alt screen, sizing, signal flags
│   ├── document.hpp  -- text buffer model + undo/redo
│   ├── view.hpp       -- viewport/scroll state (header-only)
│   ├── input.hpp      -- key/mouse event types + parser entry point
│   └── editor.hpp     -- ties everything together; owns the renderer
└── src/
    ├── terminal.cpp
    ├── document.cpp
    ├── input.cpp
    ├── editor.cpp      -- includes rendering (see note below)
    └── main.cpp
```

Note on scope: the renderer (`Editor::render()`) is implemented as part of
`editor.cpp` rather than a separate `render.*` pair for this first version,
since it's tightly coupled to `Document`+`View`+selection+search state.
Extracting it into its own `Renderer` class that takes read-only
references is the natural next refactor (see §6).

## 3. Source code

The full source is in the attached `termedit/` folder (also summarized
below by file). It has been **compiled clean with `-Wall -Wextra`** and
exercised through a real pseudo-terminal harness covering: resize down to
4 rows × 20 cols mid-session, mouse clicks, incremental search, UTF-8
multi-byte typing/backspace across `café — 日本語`, undo/redo, selection,
cut/copy/paste, save, and a clean quit (mouse tracking + alt screen +
raw mode all correctly restored on exit).

- `utf8.hpp` — codepoint decode/encode, UTF-8 boundary walking (prev/next),
  and display-width computation via `wcwidth`. Deliberately codepoint-level,
  not full grapheme-cluster level (see limitations).
- `terminal.hpp/.cpp` — `termios` raw mode, alternate screen buffer, SGR
  mouse enable/disable, `ioctl(TIOCGWINSZ)` sizing, `SIGWINCH`/`SIGINT`/
  `SIGTERM` handlers (as `sig_atomic_t` flags only — signal-safe), and a
  single batched `write()` per frame.
- `document.hpp/.cpp` — line-oriented UTF-8 text buffer
  (`std::vector<std::string>`), file load/save, a unified
  insert/erase-range API used for every edit (typing, paste, line
  join/split, undo, redo), and an undo stack that **coalesces consecutive
  character insertions** into one undo step (so undo feels like "undo a
  word/sentence you typed", not "undo one keystroke").
- `view.hpp` — scroll offsets and viewport size; `ensureLineVisible` /
  `ensureColVisible` / `clampTop`.
- `input.hpp/.cpp` — a `poll()`-based raw-byte reader that assembles CSI/SS3
  escape sequences (arrows, Home/End/PageUp/PageDown/Delete, function keys,
  shift/alt/ctrl modifiers) and SGR mouse reports (press/drag/release/wheel)
  into structured events. Falls back to a bare `Escape` key if a lone ESC
  isn't followed by more bytes within ~25ms.
- `editor.hpp/.cpp` — modes, cursor/selection, clipboard (in-process +
  OSC 52 system-clipboard export so copy works over SSH/mobile too), search,
  a `:`-style command bar, autosave/recovery, and the renderer.
- `main.cpp` — wires up locale (needed for correct `wcwidth`), `Terminal`,
  and `Editor`.

## 4. Build & run instructions

Requires a C++17 compiler and POSIX (Linux, macOS, Termux/Android, WSL).
No third-party libraries.

**With CMake:**
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/termedit path/to/file.txt
```

**Direct g++/clang++ (no CMake needed):**
```sh
g++ -std=c++17 -O2 -Wall -Wextra -Iinclude src/*.cpp -o termedit
./termedit path/to/file.txt
# or with no argument, opens a scratch buffer:
./termedit
```

Works unmodified on `x86_64` and `arm64` (tested build target; relies only
on POSIX termios/ioctl/poll and the C++ standard library).

### Default keybindings

| Key | Action |
|---|---|
| Arrows, Home/End, PageUp/PageDown | Move cursor |
| Shift + any of the above | Extend selection |
| Ctrl+S | Save (prompts for a path via the command bar if new file) |
| Ctrl+Q | Quit (confirms if unsaved changes) |
| Ctrl+X / Ctrl+C / Ctrl+V | Cut / copy / paste |
| Ctrl+Z / Ctrl+Y | Undo / redo |
| Ctrl+A | Select all |
| Ctrl+F | Find (incremental; Enter jumps to next match) |
| Ctrl+G | Go to line |
| Ctrl+L | Toggle line numbers |
| Ctrl+P | Command bar (`save <path>`, `quit`, `quit!`, `find <term>`, `goto <n>`, `linenumbers off`) |
| F1 | Toggle quick help overlay |
| Esc | Clear selection / cancel a prompt |

Mouse/touch: tap to place the cursor, drag to select, release to finalize,
wheel/swipe to scroll.

## 5. Touch support and resize handling — how they actually work

**Touch.** On startup the editor enables `\x1b[?1000h\x1b[?1002h\x1b[?1006h`
(button-event tracking, drag/motion reporting, SGR extended coordinates).
Any terminal/SSH app that translates touch into mouse events — which is
effectively all of them on mobile — now sends this editor standard
`ESC[<Cb;Cx;CyM`/`m` sequences for tap, drag, and release, plus wheel codes
for swipe-to-scroll. `input.cpp` parses these into `MouseEvent{type, x, y,
button}`; `Editor::handleMouse` maps the reported terminal row/column back
to a document line/byte-offset (`posFromScreen`), accounting for the
gutter width and horizontal scroll, and walking the line's UTF-8 codepoints
by display width so taps land on the right character even with tabs or
wide glyphs present. A press sets the cursor (and selection anchor on
drag); release finalizes the selection or, if the release position equals
the press position, treats it as a plain tap.

**Resize.** `SIGWINCH` only ever sets a `sig_atomic_t` flag
(`g_resizePending`) — nothing signal-unsafe happens inside the handler.
The event loop's `poll()` call either returns because that flag caused an
`EINTR`, or times out after 200ms and notices the flag on its own; either
way `Editor::handleResize()` runs on the main thread, re-reads the size
via `ioctl(TIOCGWINSZ)`, and sets `forceFullRedraw_`. The very next
`render()` call then: (1) clears the whole alternate-screen buffer once,
(2) recomputes `View::textRows/textCols/gutterWidth` from the *new*
dimensions, (3) re-clamps the scroll offset so it can never point past the
end of the (unchanged) document, and (4) rebuilds every row from scratch,
each row padded to exactly the new column count. Because rows are always
written in full rather than selectively patched, a shrink can never leave
old, wider content on screen, and cursor visibility is re-checked every
frame (`ensureLineVisible`/`ensureColVisible`) so the cursor is always
either shown at its correct new screen position or the hardware cursor is
hidden (never left stale) if it's currently scrolled out of view.

## 6. Suggestions for future improvements

- **Piece-table or rope buffer** instead of `vector<string>` for editing
  very large files (currently whole-file-in-memory, adequate for typical
  source files/notes but not multi-GB logs).
- **Extract `Renderer` into its own class** taking `const Document&`,
  `const View&`, and a read-only selection/search view, for testability.
- **True cell-grid diffing** (not just line-level) if profiling shows large
  single-line edits (e.g. a very long line) causing more redraw than
  needed.
- **Grapheme-cluster-aware cursor movement** (currently codepoint-level —
  combining marks and emoji ZWJ sequences aren't merged for cursor
  purposes) via a small ICU-free grapheme-break table.
- **Syntax highlighting** via a pluggable tokenizer per file extension.
- **Multiple buffers/tabs and a split view.**
- **Regex search/replace**, currently plain substring search only.
- **True bracketed-paste handling** (`ESC[200~`/`ESC[201~`) to avoid
  auto-indent-style surprises if that's ever added.
- **On-screen touch toolbar** (a row of tappable action glyphs) for
  save/undo/redo/find on touch-only devices with no physical keyboard —
  the mouse-event plumbing already needed for this is in place.

## Known limitations (by design, for a first version)

- Codepoint-level UTF-8 handling, not full Unicode grapheme clusters.
- Double-width (e.g. CJK) characters are measured correctly for layout,
  but if one would be split exactly at the right edge of the viewport it's
  replaced with a single space rather than rendered half-cut — a safe
  fallback rather than a crash or corrupted column count.
- No line wrapping (horizontal scroll instead, like `nano`/`vim`
  default) — long lines scroll rather than reflow.
- Undo/redo history is kept in memory for the life of the process (not
  persisted across restarts).
