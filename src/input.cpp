#include "input.hpp"
#include "terminal.hpp"
#include "utf8.hpp"
#include <unistd.h>
#include <poll.h>
#include <cerrno>
#include <string>
#include <cstdlib>

namespace {

std::string s_buf;
size_t s_pos = 0;

bool fillBuffer(int timeoutMs) {
    if (s_pos < s_buf.size()) return true;
    s_buf.clear();
    s_pos = 0;
    struct pollfd pfd{STDIN_FILENO, POLLIN, 0};
    int pr = poll(&pfd, 1, timeoutMs);
    if (pr <= 0) return false;
    char tmp[256];
    ssize_t n = read(STDIN_FILENO, tmp, sizeof(tmp));
    if (n <= 0) return false;
    s_buf.assign(tmp, static_cast<size_t>(n));
    return true;
}

int readByte(int timeoutMs) {
    if (!fillBuffer(timeoutMs)) return -1;
    return static_cast<unsigned char>(s_buf[s_pos++]);
}

InputEvent makeKey(KeyCode c, bool shift = false, bool ctrl = false, bool alt = false) {
    InputEvent e; e.kind = EventKind::Key;
    e.key.code = c; e.key.shift = shift; e.key.ctrl = ctrl; e.key.alt = alt;
    return e;
}

InputEvent makeChar(char32_t ch, bool ctrl = false, bool alt = false) {
    InputEvent e; e.kind = EventKind::Key;
    e.key.code = KeyCode::Char; e.key.ch = ch; e.key.ctrl = ctrl; e.key.alt = alt;
    return e;
}

void decodeModifier(int n, bool& shift, bool& alt, bool& ctrl) {
    int m = n - 1;
    shift = m & 1; alt = m & 2; ctrl = m & 4;
}

// Splits "a;b;c" into up to 3 ints (missing => 0).
void splitParams(const std::string& p, int out[3]) {
    out[0] = out[1] = out[2] = 0;
    int idx = 0;
    int cur = 0;
    bool any = false;
    for (char c : p) {
        if (c == ';') {
            if (idx < 3) out[idx] = cur;
            idx++; cur = 0; any = false;
        } else if (c >= '0' && c <= '9') {
            cur = cur * 10 + (c - '0');
            any = true;
        }
    }
    if (idx < 3) out[idx] = cur;
    (void)any;
}

InputEvent parseMouse(const std::string& params, char final) {
    int v[3];
    splitParams(params, v);
    int cb = v[0], x = v[1], y = v[2];
    InputEvent e; e.kind = EventKind::Mouse;
    e.mouse.x = x; e.mouse.y = y;
    if (cb & 64) {
        e.mouse.type = (cb & 1) ? MouseType::WheelDown : MouseType::WheelUp;
        e.mouse.button = -1;
    } else if (cb & 32) {
        e.mouse.type = MouseType::Drag;
        e.mouse.button = cb & 3;
    } else {
        e.mouse.type = (final == 'm') ? MouseType::Release : MouseType::Press;
        e.mouse.button = cb & 3;
    }
    return e;
}

InputEvent parseCSIFinal(const std::string& params, char final) {
    int v[3];
    splitParams(params, v);
    bool shift = false, alt = false, ctrl = false;
    if (v[1] > 0) decodeModifier(v[1], shift, alt, ctrl);

    switch (final) {
        case 'A': return makeKey(KeyCode::Up, shift, ctrl, alt);
        case 'B': return makeKey(KeyCode::Down, shift, ctrl, alt);
        case 'C': return makeKey(KeyCode::Right, shift, ctrl, alt);
        case 'D': return makeKey(KeyCode::Left, shift, ctrl, alt);
        case 'H': return makeKey(KeyCode::Home, shift, ctrl, alt);
        case 'F': return makeKey(KeyCode::End, shift, ctrl, alt);
        case 'Z': return makeKey(KeyCode::BackTab);
        case '~': {
            int code = v[0];
            switch (code) {
                case 1: case 7: return makeKey(KeyCode::Home, shift, ctrl, alt);
                case 4: case 8: return makeKey(KeyCode::End, shift, ctrl, alt);
                case 3: return makeKey(KeyCode::Delete, shift, ctrl, alt);
                case 5: return makeKey(KeyCode::PageUp, shift, ctrl, alt);
                case 6: return makeKey(KeyCode::PageDown, shift, ctrl, alt);
                case 11: return makeKey(KeyCode::F1);
                case 12: return makeKey(KeyCode::F2);
                case 13: return makeKey(KeyCode::F3);
                case 14: return makeKey(KeyCode::F4);
                case 15: return makeKey(KeyCode::F5);
                default: break;
            }
            break;
        }
        default: break;
    }
    InputEvent none; none.kind = EventKind::None;
    return none;
}

InputEvent parseEscape() {
    int b1 = readByte(25);
    if (b1 < 0) return makeKey(KeyCode::Escape);

    if (b1 == 'O') {
        int c = readByte(25);
        switch (c) {
            case 'A': return makeKey(KeyCode::Up);
            case 'B': return makeKey(KeyCode::Down);
            case 'C': return makeKey(KeyCode::Right);
            case 'D': return makeKey(KeyCode::Left);
            case 'H': return makeKey(KeyCode::Home);
            case 'F': return makeKey(KeyCode::End);
            case 'P': return makeKey(KeyCode::F1);
            case 'Q': return makeKey(KeyCode::F2);
            case 'R': return makeKey(KeyCode::F3);
            case 'S': return makeKey(KeyCode::F4);
            default: { InputEvent none; none.kind = EventKind::None; return none; }
        }
    }

    if (b1 != '[') {
        // ESC followed by a plain char: treat as Alt+char.
        return makeChar(static_cast<char32_t>(b1), false, true);
    }

    int c = readByte(25);
    if (c < 0) { InputEvent none; none.kind = EventKind::None; return none; }

    if (c == '<') {
        std::string p;
        int fc = -1;
        while (true) {
            fc = readByte(25);
            if (fc < 0 || fc == 'M' || fc == 'm') break;
            p.push_back(static_cast<char>(fc));
        }
        if (fc < 0) { InputEvent none; none.kind = EventKind::None; return none; }
        return parseMouse(p, static_cast<char>(fc));
    }

    std::string params;
    while (c >= 0 && ((c >= '0' && c <= '9') || c == ';')) {
        params.push_back(static_cast<char>(c));
        c = readByte(25);
    }
    if (c < 0) { InputEvent none; none.kind = EventKind::None; return none; }
    return parseCSIFinal(params, static_cast<char>(c));
}

} // namespace

InputEvent waitForEvent(int timeoutMs) {
    if (g_resizePending) { g_resizePending = 0; InputEvent e; e.kind = EventKind::Resize; return e; }

    int b = readByte(timeoutMs);
    if (b < 0) {
        if (g_resizePending) { g_resizePending = 0; InputEvent e; e.kind = EventKind::Resize; return e; }
        InputEvent e; e.kind = EventKind::Tick; return e;
    }

    if (b == 0x1b) return parseEscape();
    if (b == '\r' || b == '\n') return makeKey(KeyCode::Enter);
    if (b == 127 || b == 8) return makeKey(KeyCode::Backspace);
    if (b == '\t') return makeKey(KeyCode::Tab);
    if (b >= 1 && b <= 26) {
        char32_t letter = static_cast<char32_t>('a' + (b - 1));
        return makeChar(letter, true, false);
    }
    if (b < 0x80) return makeChar(static_cast<char32_t>(b));

    // Multi-byte UTF-8 sequence.
    int need = utf8::seqLen(static_cast<unsigned char>(b));
    std::string seq(1, static_cast<char>(b));
    for (int i = 1; i < need; ++i) {
        int nb = readByte(25);
        if (nb < 0) break;
        seq.push_back(static_cast<char>(nb));
    }
    int len;
    char32_t cp = utf8::decodeAt(seq, 0, len);
    return makeChar(cp);
}
