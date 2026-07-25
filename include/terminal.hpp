// terminal.hpp -- raw-mode terminal control, sized via ioctl, output batched
// into a single write() per frame to avoid tearing/flicker.
#pragma once
#include <string>
#include <cstdint>
#include <termios.h>
#include <csignal>

// Set by the SIGWINCH handler. Checked by the main loop each wake-up.
extern volatile sig_atomic_t g_resizePending;
// Set by SIGINT/SIGTERM handlers so we can shut down cleanly (restore
// terminal state) instead of leaving the user's shell in raw/alt-screen mode.
extern volatile sig_atomic_t g_quitSignal;

struct TermSize {
    int rows = 24;
    int cols = 80;
};

class Terminal {
public:
    Terminal();
    ~Terminal();

    // Enters raw mode + alternate screen + mouse reporting. Returns false
    // (and leaves the terminal untouched) if stdin/stdout are not a TTY.
    bool init();
    void shutdown(); // idempotent; also called from destructor

    // Temporarily leaves raw/alt-screen mode (e.g. to hand the terminal to a
    // child process like a shell) and restores it afterwards.
    void suspend();
    void resume();

    TermSize size() const { return size_; }
    // Re-reads the size from the OS. Call after a resize notification.
    TermSize refreshSize();

    // Queue raw bytes for the current frame.
    void out(const std::string& s) { outbuf_ += s; }
    // Flush queued bytes to the terminal in one write().
    void flush();

    bool isTty() const { return isTty_; }

private:
    struct termios orig_{};
    struct termios raw_{};
    bool rawModeActive_ = false;
    bool altScreenActive_ = false;
    bool isTty_ = false;
    TermSize size_{};
    std::string outbuf_;
};
