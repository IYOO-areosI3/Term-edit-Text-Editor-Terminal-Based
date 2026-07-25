#include "terminal.hpp"
#include <unistd.h>
#include <sys/ioctl.h>
#include <cstring>
#include <cstdio>

volatile sig_atomic_t g_resizePending = 0;
volatile sig_atomic_t g_quitSignal = 0;

static void onWinch(int) { g_resizePending = 1; }
static void onQuitSignal(int) { g_quitSignal = 1; }

Terminal::Terminal() {
    isTty_ = (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO));
}

Terminal::~Terminal() { shutdown(); }

bool Terminal::init() {
    if (!isTty_) return false;

    if (tcgetattr(STDIN_FILENO, &orig_) != 0) return false;

    struct termios raw = orig_;
    raw.c_iflag &= ~(unsigned long)(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
    raw.c_oflag &= ~(unsigned long)(OPOST);
    raw.c_cflag |= CS8;
    raw.c_lflag &= ~(unsigned long)(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1; // 100ms granularity; real waiting is done via poll()

    raw_ = raw;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return false;
    rawModeActive_ = true;

    // Alternate screen buffer so we never disturb the user's shell scrollback,
    // hide cursor until first frame is drawn, enable SGR mouse tracking
    // (button-event + any-motion reporting) for touch/drag/scroll support.
    out("\x1b[?1049h");
    out("\x1b[?25l");
    out("\x1b[?1000h\x1b[?1002h\x1b[?1006h");
    flush();
    altScreenActive_ = true;

    struct sigaction sa{};
    sa.sa_handler = onWinch;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGWINCH, &sa, nullptr);

    struct sigaction sq{};
    sq.sa_handler = onQuitSignal;
    sigemptyset(&sq.sa_mask);
    sq.sa_flags = 0;
    sigaction(SIGINT, &sq, nullptr);
    sigaction(SIGTERM, &sq, nullptr);

    size_ = refreshSize();
    return true;
}

void Terminal::shutdown() {
    if (altScreenActive_) {
        out("\x1b[?1000l\x1b[?1002l\x1b[?1006l");
        out("\x1b[?25h");
        out("\x1b[?1049l");
        flush();
        altScreenActive_ = false;
    }
    if (rawModeActive_) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_);
        rawModeActive_ = false;
    }
}

void Terminal::suspend() {
    if (altScreenActive_) {
        out("\x1b[?1000l\x1b[?1002l\x1b[?1006l");
        out("\x1b[?25h");
        out("\x1b[?1049l");
        flush();
        altScreenActive_ = false;
    }
    if (rawModeActive_) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_);
        rawModeActive_ = false;
    }
}

void Terminal::resume() {
    if (!isTty_) return;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw_);
    rawModeActive_ = true;
    out("\x1b[?1049h");
    out("\x1b[?25l");
    out("\x1b[?1000h\x1b[?1002h\x1b[?1006h");
    flush();
    altScreenActive_ = true;
}

TermSize Terminal::refreshSize() {
    struct winsize ws{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        size_.rows = ws.ws_row;
        size_.cols = ws.ws_col;
    } else {
        const char* c = getenv("COLUMNS");
        const char* r = getenv("LINES");
        if (c) size_.cols = atoi(c);
        if (r) size_.rows = atoi(r);
    }
    if (size_.rows < 3) size_.rows = 3;
    if (size_.cols < 10) size_.cols = 10;
    return size_;
}

void Terminal::flush() {
    if (outbuf_.empty()) return;
    size_t off = 0;
    while (off < outbuf_.size()) {
        ssize_t n = write(STDOUT_FILENO, outbuf_.data() + off, outbuf_.size() - off);
        if (n <= 0) break;
        off += static_cast<size_t>(n);
    }
    outbuf_.clear();
}
