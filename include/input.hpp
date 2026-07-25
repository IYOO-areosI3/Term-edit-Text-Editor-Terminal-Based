// input.hpp -- reads raw stdin bytes and turns them into structured events:
// character input, named keys (with modifiers), mouse/touch events, or a
// "resize" / "tick" pseudo-event. Keyboard, mouse and resize all flow
// through the same InputEvent so the main loop can treat them uniformly.
#pragma once
#include <cstdint>
#include <string>

enum class KeyCode {
    None, Char, Enter, Backspace, Delete, Tab, BackTab, Escape,
    Up, Down, Left, Right, Home, End, PageUp, PageDown,
    F1, F2, F3, F4, F5,
};

struct KeyEvent {
    KeyCode code = KeyCode::None;
    char32_t ch = 0;      // valid when code == Char
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
};

enum class MouseType { Press, Drag, Release, WheelUp, WheelDown };

struct MouseEvent {
    MouseType type = MouseType::Press;
    int x = 0; // 1-based terminal column
    int y = 0; // 1-based terminal row
    int button = 0;
};

enum class EventKind { Key, Mouse, Resize, Tick, None };

struct InputEvent {
    EventKind kind = EventKind::None;
    KeyEvent key;
    MouseEvent mouse;
};

// Blocks (with a timeout so resize/autosave ticks are noticed) waiting for
// the next input event on fd 0. Returns EventKind::None on bare timeout.
InputEvent waitForEvent(int timeoutMs);
