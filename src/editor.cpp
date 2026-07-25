#include "editor.hpp"
#include "utf8.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <sys/stat.h>

namespace {

std::string base64(const std::string& in) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < in.size()) {
        uint32_t n = (static_cast<unsigned char>(in[i]) << 16) |
                     (static_cast<unsigned char>(in[i+1]) << 8) |
                     static_cast<unsigned char>(in[i+2]);
        out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63];
        out += tbl[(n >> 6) & 63]; out += tbl[n & 63];
        i += 3;
    }
    size_t rem = in.size() - i;
    if (rem == 1) {
        uint32_t n = static_cast<unsigned char>(in[i]) << 16;
        out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63]; out += "==";
    } else if (rem == 2) {
        uint32_t n = (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i+1]) << 8);
        out += tbl[(n >> 18) & 63]; out += tbl[(n >> 12) & 63]; out += tbl[(n >> 6) & 63]; out += "=";
    }
    return out;
}

bool fileExists(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0;
}

} // namespace

Editor::Editor(Terminal& term) : term_(term) {
    lastAutosave_ = std::chrono::steady_clock::now();
}

std::string Editor::recoveryPath() const {
    std::string p = doc_.path();
    if (p.empty()) p = "untitled";
    return p + ".swp";
}

bool Editor::openFile(const std::string& path) {
    if (path.empty()) return true;
    std::string err;
    bool recovered = false;
    std::string rec = path + ".swp";
    if (fileExists(rec)) {
        // A recovery file exists from a previous crash/unclean exit.
        Document tmp;
        if (tmp.loadFromFile(rec, err)) {
            doc_ = std::move(tmp);
            doc_.setPath(path);
            hadRecoveryPrompt_ = true;
            recovered = true;
        }
    }
    if (!recovered) {
        if (!fileExists(path)) {
            doc_.setPath(path); // new file
        } else if (!doc_.loadFromFile(path, err)) {
            std::fprintf(stderr, "termedit: %s: %s\n", path.c_str(), err.c_str());
            return false;
        }
    }
    cursor_ = {0, 0};
    return true;
}

// ---------------------------------------------------------------- run loop

void Editor::run() {
    while (running_ && !g_quitSignal) {
        render();
        InputEvent e = waitForEvent(200);
        if (g_quitSignal) break;
        handleEvent(e);
        autosaveTick();
    }
}

void Editor::handleEvent(const InputEvent& e) {
    switch (e.kind) {
        case EventKind::Key: handleKey(e.key); break;
        case EventKind::Mouse: handleMouse(e.mouse); break;
        case EventKind::Resize: handleResize(); break;
        case EventKind::Tick: handleTick(); break;
        default: break;
    }
}

void Editor::handleTick() {}

void Editor::handleResize() {
    term_.refreshSize();
    forceFullRedraw_ = true;
    lastFrame_.clear();
}

// -------------------------------------------------------------- key input

void Editor::handleKey(const KeyEvent& k) {
    if (mode_ == Mode::Help) {
        mode_ = Mode::Edit;
        return;
    }
    if (mode_ == Mode::ConfirmQuit) {
        if (k.code == KeyCode::Char && (k.ch == 'y' || k.ch == 'Y')) { running_ = false; }
        else { mode_ = Mode::Edit; setStatus(""); }
        return;
    }
    if (mode_ == Mode::Search || mode_ == Mode::Command || mode_ == Mode::GotoLine ||
        mode_ == Mode::Helper || mode_ == Mode::Word) {
        handleKeyPrompt(k);
        return;
    }
    handleKeyEdit(k);
}

void Editor::handleKeyPrompt(const KeyEvent& k) {
    // Ctrl+C toggles Command Mode closed again; Ctrl+E leaves Helper mode.
    if (mode_ == Mode::Command && k.code == KeyCode::Char && k.ctrl && k.ch == 'c') {
        cancelPrompt(); return;
    }
    if (mode_ == Mode::Helper && k.code == KeyCode::Char && k.ctrl && k.ch == 'e') {
        cancelPrompt(); return;
    }
    if (mode_ == Mode::Command && k.code == KeyCode::PageDown) {
        cmdListPage_++; forceFullRedraw_ = true; return;
    }
    if (mode_ == Mode::Command && k.code == KeyCode::PageUp) {
        if (cmdListPage_ > 0) cmdListPage_--;
        forceFullRedraw_ = true;
        return;
    }
    if (k.code == KeyCode::Escape) { cancelPrompt(); return; }
    if (k.code == KeyCode::Enter) { submitPrompt(); return; }
    if (k.code == KeyCode::Backspace) {
        if (!prompt_.empty()) {
            size_t nb = utf8::prevBoundary(prompt_, prompt_.size());
            prompt_.erase(nb);
            if (mode_ == Mode::Search) doFindNext(false); // live search feedback
        }
        return;
    }
    if (k.code == KeyCode::Char) {
        std::string enc; utf8::encode(k.ch, enc);
        prompt_ += enc;
        if (mode_ == Mode::Search) doFindNext(false);
        return;
    }
}

void Editor::handleKeyEdit(const KeyEvent& k) {
    bool shift = k.shift;
    switch (k.code) {
        case KeyCode::Up: moveUp(shift); return;
        case KeyCode::Down: moveDown(shift); return;
        case KeyCode::Left: moveLeft(shift); return;
        case KeyCode::Right: moveRight(shift); return;
        case KeyCode::Home:
            if (k.ctrl) moveBufferStart(shift); else moveHome(shift);
            return;
        case KeyCode::End:
            if (k.ctrl) moveBufferEnd(shift); else moveEnd(shift);
            return;
        case KeyCode::PageUp: movePageUp(shift); return;
        case KeyCode::PageDown: movePageDown(shift); return;
        case KeyCode::Enter: typeNewline(); return;
        case KeyCode::Backspace: doBackspace(); return;
        case KeyCode::Delete: doDelete(); return;
        case KeyCode::Tab: typeChar('\t'); return;
        case KeyCode::Escape: clearSelection(); setStatus(""); return;
        case KeyCode::F1: mode_ = Mode::Help; return;
        default: break;
    }

    if (k.code == KeyCode::Char) {
        if (k.ctrl) {
            switch (k.ch) {
                case 's': case 'w':
                          doSave(doc_.path().empty() ? std::string() : doc_.path());
                          if (doc_.path().empty()) enterMode(Mode::Command, "save ");
                          return;
                case 'q':
                    if (doc_.modified()) { mode_ = Mode::ConfirmQuit; setStatus("Unsaved changes -- quit anyway? (y/n)"); }
                    else running_ = false;
                    return;
                case 'x': doCut(); return;
                case 'v': doPaste(); return;
                case 'z': doUndo(); return;
                case 'y': doRedo(); return;
                case 'f': enterMode(Mode::Search, searchTerm_); return;
                case 'g': enterMode(Mode::GotoLine); return;
                case 'a': case 'p': selectAll(); return;
                case 'd':
                    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
                    if (hasSelection()) { deleteSelectionIfAny(); editsSinceAutosave_++; }
                    else doDelete();
                    ensureCursorVisible();
                    return;
                case 'l': showLineNumbers_ = !showLineNumbers_; forceFullRedraw_ = true; return;
                case 'c': cmdListPage_ = 0; enterMode(Mode::Command); return;
                case 'h':
                    if (extHelpEnabled_) enterMode(Mode::Helper);
                    else setStatus("Helper not enabled -- Command Mode: ext help");
                    return;
                case 'o':
                    if (extWordEnabled_) enterMode(Mode::Word);
                    else setStatus("Word extension not enabled -- Command Mode: ext word");
                    return;
                default: return;
            }
        }
        if (k.alt) {
            if (k.ch == 'w') {
                if (filePerm_ == FilePerm::ReadOnly) { setStatus("Readonly: cannot save"); return; }
                bool ok = doSave(doc_.path());
                if (ok) running_ = false;
                return;
            }
            return; // reserved for future
        }
        typeChar(k.ch);
        return;
    }
}

// -------------------------------------------------------------- movement

void Editor::moveTo(Pos p, bool extendSelection) {
    p = doc_.clampPos(p);
    if (extendSelection) {
        if (!selAnchor_) selAnchor_ = cursor_;
    } else {
        selAnchor_.reset();
    }
    cursor_ = p;
    ensureCursorVisible();
}

void Editor::moveLeft(bool sel) {
    Pos p = cursor_;
    if (p.col > 0) p.col = utf8::prevBoundary(doc_.line(p.line), p.col);
    else if (p.line > 0) { p.line--; p.col = doc_.line(p.line).size(); }
    moveTo(p, sel);
}
void Editor::moveRight(bool sel) {
    Pos p = cursor_;
    const std::string& ln = doc_.line(p.line);
    if (p.col < ln.size()) p.col = utf8::nextBoundary(ln, p.col);
    else if (p.line + 1 < doc_.lineCount()) { p.line++; p.col = 0; }
    moveTo(p, sel);
}
void Editor::moveUp(bool sel) {
    if (cursor_.line == 0) { moveTo({0, 0}, sel); return; }
    int wantCol = cursorVisualCol();
    Pos p{cursor_.line - 1, 0};
    const std::string& ln = doc_.line(p.line);
    // map wantCol back to a byte offset on the target line
    int acc = 0; size_t bcol = 0;
    while (bcol < ln.size() && acc < wantCol) {
        int len; char32_t cp = utf8::decodeAt(ln, bcol, len);
        int w = (cp == '\t') ? (4 - (acc % 4)) : utf8::codepointWidth(cp);
        if (acc + w > wantCol) break;
        acc += w; bcol += static_cast<size_t>(len);
    }
    p.col = bcol;
    moveTo(p, sel);
}
void Editor::moveDown(bool sel) {
    if (cursor_.line + 1 >= doc_.lineCount()) { moveTo({cursor_.line, doc_.line(cursor_.line).size()}, sel); return; }
    int wantCol = cursorVisualCol();
    Pos p{cursor_.line + 1, 0};
    const std::string& ln = doc_.line(p.line);
    int acc = 0; size_t bcol = 0;
    while (bcol < ln.size() && acc < wantCol) {
        int len; char32_t cp = utf8::decodeAt(ln, bcol, len);
        int w = (cp == '\t') ? (4 - (acc % 4)) : utf8::codepointWidth(cp);
        if (acc + w > wantCol) break;
        acc += w; bcol += static_cast<size_t>(len);
    }
    p.col = bcol;
    moveTo(p, sel);
}
void Editor::moveHome(bool sel) { moveTo({cursor_.line, 0}, sel); }
void Editor::moveEnd(bool sel) { moveTo({cursor_.line, doc_.line(cursor_.line).size()}, sel); }
void Editor::movePageUp(bool sel) {
    size_t d = static_cast<size_t>(view_.textRows);
    size_t nl = cursor_.line > d ? cursor_.line - d : 0;
    view_.topLine = view_.topLine > d ? view_.topLine - d : 0;
    moveTo({nl, cursor_.col}, sel);
}
void Editor::movePageDown(bool sel) {
    size_t d = static_cast<size_t>(view_.textRows);
    size_t nl = std::min(cursor_.line + d, doc_.lineCount() - 1);
    view_.topLine = std::min(view_.topLine + d, doc_.lineCount() > 0 ? doc_.lineCount() - 1 : 0);
    moveTo({nl, cursor_.col}, sel);
}
void Editor::moveBufferStart(bool sel) { moveTo({0, 0}, sel); }
void Editor::moveBufferEnd(bool sel) { moveTo(doc_.endPos(), sel); }

void Editor::ensureCursorVisible() {
    if (skipEnsureVisible_) { skipEnsureVisible_ = false; return; }
    view_.ensureLineVisible(cursor_.line, doc_.lineCount());
    view_.ensureColVisible(cursorVisualCol());
}

int Editor::cursorVisualCol() const {
    const std::string& ln = doc_.line(cursor_.line);
    std::string prefix = ln.substr(0, cursor_.col);
    return utf8::displayWidth(prefix);
}

// -------------------------------------------------------------- selection

bool Editor::hasSelection() const { return selAnchor_.has_value() && *selAnchor_ != cursor_; }

std::pair<Pos, Pos> Editor::selectionRange() const {
    if (!selAnchor_) return {cursor_, cursor_};
    return { minPos(*selAnchor_, cursor_), maxPos(*selAnchor_, cursor_) };
}

void Editor::clearSelection() { selAnchor_.reset(); }

void Editor::deleteSelectionIfAny() {
    if (!hasSelection()) return;
    auto [a, b] = selectionRange();
    doc_.eraseRange(a, b);
    cursor_ = a;
    clearSelection();
}

void Editor::selectAll() {
    selAnchor_ = Pos{0, 0};
    cursor_ = doc_.endPos();
    ensureCursorVisible();
}

// ---------------------------------------------------------------- editing

void Editor::typeChar(char32_t cp) {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    deleteSelectionIfAny();
    cursor_ = doc_.insertChar(cursor_, cp, /*coalesce=*/true);
    tryExpandWordAtCursor();
    ensureCursorVisible();
    editsSinceAutosave_++;
}

void Editor::typeNewline() {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    deleteSelectionIfAny();
    cursor_ = doc_.insertText(cursor_, "\n");
    ensureCursorVisible();
    editsSinceAutosave_++;
}

void Editor::doBackspace() {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    if (hasSelection()) { deleteSelectionIfAny(); ensureCursorVisible(); editsSinceAutosave_++; return; }
    cursor_ = doc_.backspace(cursor_);
    ensureCursorVisible();
    editsSinceAutosave_++;
}

void Editor::doDelete() {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    if (hasSelection()) { deleteSelectionIfAny(); ensureCursorVisible(); editsSinceAutosave_++; return; }
    cursor_ = doc_.del(cursor_);
    ensureCursorVisible();
    editsSinceAutosave_++;
}

void Editor::doCopy() {
    if (!hasSelection()) { setStatus("Nothing selected"); return; }
    auto [a, b] = selectionRange();
    clipboard_ = doc_.getRange(a, b);
    copyToSystemClipboard(clipboard_);
    setStatus("Copied");
}

void Editor::doCut() {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    if (!hasSelection()) { setStatus("Nothing selected"); return; }
    auto [a, b] = selectionRange();
    clipboard_ = doc_.getRange(a, b);
    copyToSystemClipboard(clipboard_);
    doc_.eraseRange(a, b);
    cursor_ = a;
    clearSelection();
    ensureCursorVisible();
    editsSinceAutosave_++;
    setStatus("Cut");
}

void Editor::doPaste() {
    if (!isEditable()) { setStatus("File is not editable (see perm)"); return; }
    if (clipboard_.empty()) { setStatus("Clipboard empty"); return; }
    deleteSelectionIfAny();
    cursor_ = doc_.insertText(cursor_, clipboard_);
    ensureCursorVisible();
    editsSinceAutosave_++;
    setStatus("Pasted");
}

void Editor::doUndo() {
    Pos c;
    if (doc_.undo(c)) { cursor_ = doc_.clampPos(c); clearSelection(); ensureCursorVisible(); setStatus("Undo"); }
    else setStatus("Nothing to undo");
}

void Editor::doRedo() {
    Pos c;
    if (doc_.redo(c)) { cursor_ = doc_.clampPos(c); clearSelection(); ensureCursorVisible(); setStatus("Redo"); }
    else setStatus("Nothing to redo");
}

void Editor::copyToSystemClipboard(const std::string& text) {
    // OSC 52: works over SSH and in most modern terminal emulators (and is
    // how touch-terminal apps typically expose "copy" to the host clipboard).
    term_.out("\x1b]52;c;" + base64(text) + "\x07");
}

// ------------------------------------------------------------------ mouse

Pos Editor::posFromScreen(int termX, int termY) const {
    int row = termY - 1;
    int col = termX - 1;
    if (row < 0) row = 0;
    if (row >= view_.textRows) row = view_.textRows - 1;
    size_t line = view_.topLine + static_cast<size_t>(row);
    if (line >= doc_.lineCount()) line = doc_.lineCount() - 1;
    int targetVisual = (col - view_.gutterWidth) + view_.leftCol;
    if (targetVisual < 0) targetVisual = 0;

    const std::string& ln = doc_.line(line);
    int acc = 0; size_t bcol = 0;
    while (bcol < ln.size()) {
        int len; char32_t cp = utf8::decodeAt(ln, bcol, len);
        int w = (cp == '\t') ? (4 - (acc % 4)) : utf8::codepointWidth(cp);
        if (acc + w > targetVisual) break;
        acc += w; bcol += static_cast<size_t>(len);
    }
    return { line, bcol };
}

void Editor::handleMouse(const MouseEvent& m) {
    if (mode_ != Mode::Edit) return; // ignore touch while a prompt is open
    switch (m.type) {
        case MouseType::Press: {
            if (m.button == 0) {
                Pos p = posFromScreen(m.x, m.y);
                selAnchor_.reset();
                cursor_ = p;
                mouseSelecting_ = true;
            }
            break;
        }
        case MouseType::Drag: {
            if (mouseSelecting_) {
                Pos p = posFromScreen(m.x, m.y);
                if (!selAnchor_) selAnchor_ = cursor_;
                cursor_ = p;
                ensureCursorVisible();
            }
            break;
        }
        case MouseType::Release: {
            mouseSelecting_ = false;
            if (selAnchor_ && *selAnchor_ == cursor_) selAnchor_.reset();
            break;
        }
        case MouseType::WheelUp: {
            size_t d = 3;
            view_.topLine = view_.topLine > d ? view_.topLine - d : 0;
            skipEnsureVisible_ = true;
            break;
        }
        case MouseType::WheelDown: {
            view_.clampTop(doc_.lineCount());
            size_t maxTop = doc_.lineCount() > static_cast<size_t>(view_.textRows)
                ? doc_.lineCount() - static_cast<size_t>(view_.textRows) : 0;
            view_.topLine = std::min(view_.topLine + 3, maxTop);
            skipEnsureVisible_ = true;
            break;
        }
    }
}

// -------------------------------------------------------------- save/load

bool Editor::doSave(const std::string& asPath) {
    if (filePerm_ == FilePerm::ReadOnly) { setStatus("File is readonly (see perm)"); return false; }
    std::string target = asPath.empty() ? doc_.path() : asPath;
    if (target.empty()) { enterMode(Mode::Command, "save "); return false; }
    std::string err;
    if (!doc_.saveToFile(target, err)) { setStatus("Save failed: " + err); return false; }
    std::remove(recoveryPath().c_str());
    editsSinceAutosave_ = 0;
    setStatus("Saved " + target);
    return true;
}

void Editor::autosaveTick() {
    if (!doc_.modified() || editsSinceAutosave_ == 0) return;
    auto now = std::chrono::steady_clock::now();
    if (now - lastAutosave_ < std::chrono::seconds(15)) return;
    lastAutosave_ = now;
    editsSinceAutosave_ = 0;
    doc_.saveToFileRaw(recoveryPath());
}

// ------------------------------------------------------------ search/cmd

void Editor::enterMode(Mode m, const std::string& initialPrompt) {
    mode_ = m;
    prompt_ = initialPrompt;
    forceFullRedraw_ = true;
}

void Editor::cancelPrompt() {
    mode_ = Mode::Edit;
    prompt_.clear();
    forceFullRedraw_ = true;
    setStatus("");
}

void Editor::doFindNext(bool wrap) {
    if (prompt_.empty()) return;
    searchTerm_ = prompt_;
    size_t startLine = cursor_.line;
    size_t startCol = cursor_.col + 1;
    for (size_t pass = 0; pass < 2; ++pass) {
        for (size_t l = (pass == 0 ? startLine : 0); l < doc_.lineCount(); ++l) {
            const std::string& ln = doc_.line(l);
            size_t from = (pass == 0 && l == startLine) ? startCol : 0;
            if (from > ln.size()) continue;
            size_t pos = ln.find(searchTerm_, from);
            if (pos != std::string::npos) {
                cursor_ = { l, pos };
                clearSelection();
                selAnchor_ = Pos{ l, pos + searchTerm_.size() };
                std::swap(cursor_, *selAnchor_); // keep cursor at match end, anchor at start
                ensureCursorVisible();
                return;
            }
            if (pass == 0 && l == startLine) continue;
        }
        if (!wrap && pass == 0) { startLine = 0; continue; }
        if (pass == 0) startLine = 0;
    }
    setStatus("Not found: " + searchTerm_);
}

void Editor::submitPrompt() {
    if (mode_ == Mode::Search) {
        doFindNext(true);
        mode_ = Mode::Edit;
        forceFullRedraw_ = true;
        return;
    }
    if (mode_ == Mode::GotoLine) {
        try {
            long n = std::stol(prompt_);
            if (n > 0) n--;
            size_t target = static_cast<size_t>(std::max<long>(0, n));
            cursor_ = doc_.clampPos({ target, 0 });
            ensureCursorVisible();
        } catch (...) { setStatus("Invalid line number"); }
        mode_ = Mode::Edit;
        prompt_.clear();
        forceFullRedraw_ = true;
        return;
    }
    if (mode_ == Mode::Command) {
        std::string cmd = prompt_;
        prompt_.clear();
        runCommand(cmd);
        // Stays in Command Mode (per spec) unless the command itself moved us
        // elsewhere (help/quit); close explicitly with Ctrl+C.
        forceFullRedraw_ = true;
        return;
    }
    if (mode_ == Mode::Helper) {
        std::string cmd = prompt_;
        prompt_.clear();
        runHelperCommand(cmd);
        forceFullRedraw_ = true;
        return;
    }
    if (mode_ == Mode::Word) {
        std::string cmd = prompt_;
        prompt_.clear();
        runWordCommand(cmd);
        forceFullRedraw_ = true;
        return;
    }
}

void Editor::runCommand(const std::string& cmdline) {
    std::istringstream ss(cmdline);
    std::string cmd; ss >> cmd;
    std::string rest;
    std::getline(ss, rest);
    while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());

    if (cmd.empty()) return;

    if (cmd == "save" || cmd == "w") { doSave(rest); }
    else if (cmd == "quit" || cmd == "q") {
        if (doc_.modified() && rest != "!") { mode_ = Mode::ConfirmQuit; setStatus("Unsaved changes -- quit anyway? (y/n)"); }
        else running_ = false;
    }
    else if (cmd == "find" || cmd == "f") { searchTerm_ = rest; prompt_ = rest; doFindNext(true); }
    else if (cmd == "goto" || cmd == "g") {
        try { size_t n = static_cast<size_t>(std::max(0L, std::stol(rest) - 1)); cursor_ = doc_.clampPos({n,0}); ensureCursorVisible(); }
        catch (...) { setStatus("Invalid line number"); }
    }
    else if (cmd == "linenumbers") { showLineNumbers_ = (rest != "off"); forceFullRedraw_ = true; }
    else if (cmd == "help") { mode_ = Mode::Help; }
    else if (cmd == "perm") {
        if (rest == "+e") { filePerm_ = FilePerm::Editable; setStatus("perm: editable"); }
        else if (rest == "-e") { filePerm_ = FilePerm::NotEditable; setStatus("perm: not editable"); }
        else if (rest == "-r") { filePerm_ = FilePerm::ReadOnly; setStatus("perm: readonly"); }
        else setStatus("perm: expected +e, -e or -r");
    }
    else if (cmd == "ext") {
        if (rest == "help") { extHelpEnabled_ = true; setStatus("ext: helper enabled -- Ctrl+H to open, Ctrl+E to exit"); }
        else if (rest == "word") { extWordEnabled_ = true; setStatus("ext: word enabled -- Ctrl+O to open"); }
        else setStatus("ext: expected help or word");
    }
    else {
        setStatus("\"" + cmdline + "\" was not found as a existing command, try again or try other commands!");
    }
}

// ------------------------------------------------------------ ext help/word

void Editor::runHelperCommand(const std::string& cmdline) {
    std::string c = cmdline;
    while (!c.empty() && c.back() == ' ') c.pop_back();
    while (!c.empty() && c.front() == ' ') c.erase(c.begin());
    if (c == ":term") { openTerminal(); }
    else if (c == ":cpile") { compileFile(); }
    else setStatus("\"" + cmdline + "\" was not found as a existing command, try again or try other commands!");
}

void Editor::runWordCommand(const std::string& cmdline) {
    std::string c = cmdline;
    while (!c.empty() && c.front() == ' ') c.erase(c.begin());
    if (c.rfind(":add", 0) == 0) {
        std::vector<std::string> quoted;
        size_t pos = 0;
        while (true) {
            size_t q1 = c.find('"', pos);
            if (q1 == std::string::npos) break;
            size_t q2 = c.find('"', q1 + 1);
            if (q2 == std::string::npos) break;
            quoted.push_back(c.substr(q1 + 1, q2 - q1 - 1));
            pos = q2 + 1;
        }
        if (quoted.size() >= 2) {
            addWord(quoted[0], quoted[1]);
            setStatus("Saved word \"" + quoted[1] + "\" -> " + quoted[0]);
        } else {
            setStatus("Usage: :add \"word\" -way \"code\"");
        }
        return;
    }
    setStatus("\"" + cmdline + "\" was not found as a existing command, try again or try other commands!");
}

void Editor::tryExpandWordAtCursor() {
    if (!extWordEnabled_) return;
    
    const std::string& line = doc_.line(cursor_.line);
    if (cursor_.col < 3) return; // Need at least "\c" + 1 char
    
    // Skip backwards past any separators to find where the identifier ends
    size_t identEnd = cursor_.col;
    while (identEnd > 0 && !std::isalnum(static_cast<unsigned char>(line[identEnd-1])) && line[identEnd-1] != '_') {
        identEnd--;
    }
    
    if (identEnd >= cursor_.col) return; // Nothing typed or only separators
    
    // Skip backwards through the identifier to find where it starts
    size_t identStart = identEnd;
    while (identStart > 0 && (std::isalnum(static_cast<unsigned char>(line[identStart-1])) || line[identStart-1] == '_')) {
        identStart--;
    }
    
    // Check if there's \c before this identifier
    if (identStart < 1 || line[identStart] != 'c' || line[identStart-1] != '\\') return;
    
    // The actual code starts AFTER the 'c'
    size_t codeStart = identStart + 1;
    std::string code = line.substr(codeStart, identEnd - codeStart);
    if (code.empty()) return;
    
    // Find the replacement word
    std::string replacement;
    for (auto& kv : savedWords_) {
        if (kv.first == code) {
            replacement = kv.second;
            break;
        }
    }
    
    if (replacement.empty()) return; // No saved word for this code
    
    // Replace \cCODE with the replacement text
    Pos startPos{cursor_.line, identStart - 1}; // Position of the backslash
    Pos endPos{cursor_.line, identEnd};
    
    // Delete the \cCODE text
    doc_.eraseRange(startPos, endPos);
    
    // Insert the replacement
    cursor_ = doc_.insertText(startPos, replacement);
    
    clearSelection();
    ensureCursorVisible();
    editsSinceAutosave_++;
    setStatus("Expanded: \\c" + code + " -> " + replacement);
}


void Editor::addWord(const std::string& word, const std::string& code) {
    for (auto& kv : savedWords_) {
        if (kv.first == code) { kv.second = word; return; }
    }
    savedWords_.push_back({code, word});
}

void Editor::openTerminal() {
    term_.suspend();
    const char* shellEnv = std::getenv("SHELL");
    std::string shell = shellEnv && *shellEnv ? shellEnv : "/bin/sh";
    if (std::system(shell.c_str()) != 0) { /* shell exit status is not actionable here */ }
    term_.resume();
    forceFullRedraw_ = true;
    lastFrame_.clear();
    setStatus("");
}

void Editor::compileFile() {
    if (doc_.path().empty()) { setStatus("Save the file first (ext help: :cpile needs a saved file)"); return; }
    if (doc_.modified()) { setStatus("File has unsaved changes -- save first, then :cpile"); return; }
    std::string path = doc_.path();
    size_t dot = path.find_last_of('.');
    std::string ext = dot != std::string::npos ? path.substr(dot + 1) : "";
    std::string gccName, clangName;
    if (ext == "c") { gccName = "gcc"; clangName = "clang"; }
    else if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp") { gccName = "g++"; clangName = "clang++"; }
    else { setStatus("No compiler mapping for ." + ext + " files"); return; }

    std::string compiler;
    if (std::system(("command -v " + gccName + " >/dev/null 2>&1").c_str()) == 0) compiler = gccName;
    else if (std::system(("command -v " + clangName + " >/dev/null 2>&1").c_str()) == 0) compiler = clangName;
    else { setStatus("Error: no compiler found (" + gccName + "/" + clangName + " not installed)"); return; }

    std::string outPath = path + ".out";
    std::string cmdline = compiler + " \"" + path + "\" -o \"" + outPath + "\"";

    term_.suspend();
    std::printf("\ntermedit :cpile -- running: %s\n", cmdline.c_str());
    int rc = std::system(cmdline.c_str());
    if (rc == 0) std::printf("\nCompile succeeded -> %s\nPress Enter to return to termedit...\n", outPath.c_str());
    else std::printf("\nCompile failed (exit %d).\nPress Enter to return to termedit...\n", rc);
    std::fflush(stdout);
    std::string dummy;
    std::getline(std::cin, dummy);
    term_.resume();

    forceFullRedraw_ = true;
    lastFrame_.clear();
    setStatus(rc == 0 ? "Compiled -> " + outPath : "Compile failed");
}

// -------------------------------------------------------------- rendering

namespace {

struct Cell { std::string bytes; int width; size_t byteCol; };

std::vector<Cell> buildCells(const std::string& line, int tabw = 4) {
    std::vector<Cell> cells;
    size_t pos = 0; int col = 0;
    while (pos < line.size()) {
        int len; char32_t cp = utf8::decodeAt(line, pos, len);
        if (len <= 0) len = 1;
        if (cp == '\t') {
            int n = tabw - (col % tabw);
            for (int i = 0; i < n; ++i) { cells.push_back({" ", 1, pos}); col++; }
        } else {
            int w = utf8::codepointWidth(cp);
            if (w <= 0) w = 1;
            cells.push_back({ line.substr(pos, static_cast<size_t>(len)), w, pos });
            col += w;
        }
        pos += static_cast<size_t>(len);
    }
    return cells;
}

int digitCount(size_t n) {
    int d = 1;
    while (n >= 10) { n /= 10; d++; }
    return d;
}

std::string padOrTrim(const std::string& s, int visualWidth, int targetCols) {
    if (visualWidth >= targetCols) return s;
    return s + std::string(static_cast<size_t>(targetCols - visualWidth), ' ');
}

} // namespace

void Editor::render() {
    TermSize ts = term_.size();
    int rows = ts.rows, cols = ts.cols;
    bool promptActive = (mode_ == Mode::Search || mode_ == Mode::Command ||
                          mode_ == Mode::GotoLine || mode_ == Mode::ConfirmQuit ||
                          mode_ == Mode::Helper || mode_ == Mode::Word);
    bool wordHeaderActive = extWordEnabled_ && !savedWords_.empty() && mode_ != Mode::Command;
    int headerRows = wordHeaderActive ? 1 : 0;

    view_.gutterWidth = showLineNumbers_ ? (digitCount(doc_.lineCount()) + 1) : 0;
    view_.textRows = std::max(1, rows - 1 - headerRows - (promptActive ? 1 : 0));
    view_.textCols = std::max(1, cols - view_.gutterWidth);
    view_.clampTop(doc_.lineCount());

    if (forceFullRedraw_) {
        term_.out("\x1b[2J\x1b[H");
        lastFrame_.assign(static_cast<size_t>(rows), std::string());
    }
    if (static_cast<int>(lastFrame_.size()) != rows) lastFrame_.assign(static_cast<size_t>(rows), std::string());

    bool hasSel = hasSelection();
    Pos selA{}, selB{};
    if (hasSel) std::tie(selA, selB) = selectionRange();

    std::vector<std::string> frame(static_cast<size_t>(rows));

    if (wordHeaderActive) {
        // "the saved word sits on top of the header bar while editing"
        std::string hdr = " Words:";
        for (auto& kv : savedWords_) hdr += "  \\c" + kv.first + "=" + kv.second;
        hdr += "  (Ctrl+O to manage)";
        int w = utf8::displayWidth(hdr);
        frame[0] = "\x1b[0m\x1b[7m" + padOrTrim(hdr, w, cols) + "\x1b[0m";
    }

    for (int r = 0; r < view_.textRows; ++r) {
        size_t docLine = view_.topLine + static_cast<size_t>(r);
        std::string row = "\x1b[0m";
        if (docLine < doc_.lineCount()) {
            if (view_.gutterWidth > 0) {
                std::string num = std::to_string(docLine + 1);
                std::string gutter(static_cast<size_t>(view_.gutterWidth - 1) > num.size()
                    ? static_cast<size_t>(view_.gutterWidth - 1) - num.size() : 0, ' ');
                row += "\x1b[2m" + gutter + num + " \x1b[22m";
            }
            const std::string& ln = doc_.line(docLine);
            std::vector<Cell> cells = buildCells(ln);

            std::vector<size_t> hits;
            if (!searchTerm_.empty()) {
                size_t from = 0;
                while (true) {
                    size_t p = ln.find(searchTerm_, from);
                    if (p == std::string::npos) break;
                    hits.push_back(p);
                    from = p + std::max<size_t>(1, searchTerm_.size());
                }
            }
            auto isSearchHit = [&](size_t byteCol) {
                for (size_t h : hits) if (byteCol >= h && byteCol < h + searchTerm_.size()) return true;
                return false;
            };
            auto isSelected = [&](size_t byteCol) {
                if (!hasSel) return false;
                if (docLine < selA.line || docLine > selB.line) return false;
                size_t lo = (docLine == selA.line) ? selA.col : 0;
                size_t hi = (docLine == selB.line) ? selB.col : ln.size() + 1;
                return byteCol >= lo && byteCol < hi;
            };

            // "ext word" macros: \cCODE is shown as the saved word (green) or
            // a not-found notice (red); the underlying text is untouched.
            struct WordSpan { size_t start, end; std::string code; };
            std::vector<WordSpan> wordSpans;
            if (extWordEnabled_) {
                size_t p = 0;
                while (true) {
                    size_t q = ln.find("\\c", p);
                    if (q == std::string::npos) break;
                    size_t s = q + 2, e = s;
                    while (e < ln.size() && (std::isalnum(static_cast<unsigned char>(ln[e])) || ln[e] == '_')) e++;
                    if (e > s) { wordSpans.push_back({q, e, ln.substr(s, e - s)}); p = e; }
                    else p = q + 2;
                }
            }
            auto findWordSpan = [&](size_t byteCol) -> const WordSpan* {
                for (auto& sp : wordSpans) if (byteCol >= sp.start && byteCol < sp.end) return &sp;
                return nullptr;
            };

            int visCol = 0; size_t idx = 0;
            while (idx < cells.size() && visCol + cells[idx].width <= view_.leftCol) {
                visCol += cells[idx].width; idx++;
            }
            int printed = 0;
            bool curRev = false, curSearch = false;
            std::string text;
            while (idx < cells.size() && printed < view_.textCols) {
                const Cell& c = cells[idx];
                const WordSpan* sp = findWordSpan(c.byteCol);
                if (sp && sp->start == c.byteCol) {
                    std::string word; bool found = false;
                    for (auto& kv : savedWords_) if (kv.first == sp->code) { word = kv.second; found = true; break; }
                    std::string rep = found ? word : ("No Word has \"" + sp->code + "\" code!");
                    if (curRev) { text += "\x1b[27m"; curRev = false; }
                    if (curSearch) { text += "\x1b[49;39m"; curSearch = false; }
                    int avail = view_.textCols - printed;
                    if (avail < 0) avail = 0;
                    std::string clipped = rep.substr(0, static_cast<size_t>(std::min<int>(avail, static_cast<int>(rep.size()))));
                    text += std::string(found ? "\x1b[32m" : "\x1b[31m") + clipped + "\x1b[39m";
                    printed += utf8::displayWidth(clipped);
                    while (idx < cells.size() && cells[idx].byteCol < sp->end) idx++;
                    continue;
                }
                if (printed + c.width > view_.textCols) {
                    if (curRev) { text += "\x1b[27m"; curRev = false; }
                    if (curSearch) { text += "\x1b[49;39m"; curSearch = false; }
                    text += std::string(static_cast<size_t>(view_.textCols - printed), ' ');
                    printed = view_.textCols;
                    break;
                }
                bool sel = isSelected(c.byteCol);
                bool sh = !sel && isSearchHit(c.byteCol);
                if (sel != curRev) { text += sel ? "\x1b[7m" : "\x1b[27m"; curRev = sel; }
                if (sh != curSearch) { text += sh ? "\x1b[43;30m" : "\x1b[49;39m"; curSearch = sh; }
                text += c.bytes;
                printed += c.width;
                idx++;
            }
            if (curRev) text += "\x1b[27m";
            if (curSearch) text += "\x1b[49;39m";
            if (printed < view_.textCols) text += std::string(static_cast<size_t>(view_.textCols - printed), ' ');
            row += text;
        } else {
            if (view_.gutterWidth > 0) row += std::string(static_cast<size_t>(view_.gutterWidth), ' ');
            row += "\x1b[2m~\x1b[22m" + std::string(static_cast<size_t>(view_.textCols - 1), ' ');
        }
        frame[static_cast<size_t>(headerRows + r)] = row;
    }

    int statusRow = headerRows + view_.textRows;
    int promptRow = statusRow + 1;

    // status bar
    {
        std::string name = doc_.path().empty() ? "[No Name]" : doc_.path();
        std::string modeStr = "EDIT";
        if (mode_ == Mode::Search) modeStr = "SEARCH";
        else if (mode_ == Mode::Command) modeStr = "COMMAND";
        else if (mode_ == Mode::GotoLine) modeStr = "GOTO";
        else if (mode_ == Mode::Help) modeStr = "HELP";
        else if (mode_ == Mode::Helper) modeStr = "HELPER";
        else if (mode_ == Mode::Word) modeStr = "WORD";
        else if (hasSel) modeStr = "SELECT";
        if (filePerm_ == FilePerm::NotEditable) modeStr += " [-e]";
        else if (filePerm_ == FilePerm::ReadOnly) modeStr += " [-r]";

        std::string left = " " + name + (doc_.modified() ? " [+]" : "") + "  " + modeStr;
        std::string right = "Ln " + std::to_string(cursor_.line + 1) + ", Col " +
                             std::to_string(utf8::codepointCount(doc_.line(cursor_.line).substr(0, cursor_.col)) + 1) +
                             "  " + std::to_string(doc_.lineCount()) + " lines  UTF-8 ";
        if (!statusMsg_.empty()) left += "  " + statusMsg_;

        int leftW = utf8::displayWidth(left);
        int rightW = utf8::displayWidth(right);
        std::string bar;
        if (leftW + rightW + 1 <= cols) {
            bar = left + std::string(static_cast<size_t>(cols - leftW - rightW), ' ') + right;
        } else if (leftW < cols) {
            bar = left + std::string(static_cast<size_t>(cols - leftW), ' ');
        } else {
            bar = left.substr(0, static_cast<size_t>(cols));
        }
        frame[static_cast<size_t>(statusRow)] = "\x1b[0m\x1b[7m" + bar + "\x1b[0m";
    }

    if (promptActive) {
        std::string label = mode_ == Mode::Search ? "Find: " :
                             mode_ == Mode::GotoLine ? "Go to line: " :
                             mode_ == Mode::ConfirmQuit ? "" :
                             mode_ == Mode::Helper ? "Helper (:term  :cpile, Ctrl+E exit) > " :
                             mode_ == Mode::Word ? "Word (:add \"word\" -way \"code\") > " :
                             "Command (Ctrl+C to close) > ";
        std::string content = label + (mode_ == Mode::ConfirmQuit ? statusMsg_ : prompt_);
        int w = utf8::displayWidth(content);
        frame[static_cast<size_t>(promptRow)] = "\x1b[0m" + padOrTrim(content, w, cols);
    }

    if (mode_ == Mode::Help) {
        static const char* helpLines[] = {
            "  termedit -- quick reference (press any key to close)",
            "  Arrows/PgUp/PgDn/Home/End  move   Shift+move  select",
            "  Ctrl+S/W save   Alt+W save & quit   Ctrl+Q quit   Ctrl+Z/Y undo/redo",
            "  Ctrl+X cut   Ctrl+V paste   Ctrl+A/P select all   Ctrl+D delete char",
            "  Ctrl+F find (Enter=next)    Ctrl+G go to line",
            "  Ctrl+L toggle line numbers  Ctrl+C command mode (again to close)",
            "  Ctrl+H helper mode (needs: ext help)   Ctrl+O word mode (needs: ext word)",
            "  Mouse: click=place cursor, drag=select, wheel=scroll",
        };
        int n = static_cast<int>(sizeof(helpLines) / sizeof(helpLines[0]));
        int startRow = std::max(0, (view_.textRows - n) / 2);
        for (int i = 0; i < n && startRow + i < view_.textRows; ++i) {
            std::string s = helpLines[i];
            int w = utf8::displayWidth(s);
            frame[static_cast<size_t>(headerRows + startRow + i)] = "\x1b[0m\x1b[1m" + padOrTrim(s, w, cols) + "\x1b[22m";
        }
    }

    if (mode_ == Mode::Command) {
        static const std::pair<const char*, const char*> kCommands[] = {
            {"save (w) [path]",      "Save the file, optionally to a new path"},
            {"quit (q) [!]",         "Quit; ! forces quit without saving"},
            {"find (f) <text>",      "Find text in the buffer"},
            {"goto (g) <line>",      "Jump to a line number"},
            {"linenumbers [off]",    "Toggle the line-number gutter"},
            {"help",                 "Show the quick keybinding reference"},
            {"perm +e",              "Make the buffer editable with termedit"},
            {"perm -e",              "Make the buffer NOT editable by termedit"},
            {"perm -r",              "Make the buffer readonly (also blocks save)"},
            {"ext help",             "Enable the developer Helper (Ctrl+H): :term, :cpile"},
            {"ext word",             "Enable Word macros (Ctrl+O): \\cCODE inline expansion"},
        };
        int total = static_cast<int>(sizeof(kCommands) / sizeof(kCommands[0]));
        int perPage = std::max(1, view_.textRows - 2);
        int totalPages = std::max(1, (total + perPage - 1) / perPage);
        if (cmdListPage_ >= totalPages) cmdListPage_ = totalPages - 1;
        if (cmdListPage_ < 0) cmdListPage_ = 0;
        std::string hdr = "  Command Mode -- existing commands  (page " + std::to_string(cmdListPage_ + 1) +
                           "/" + std::to_string(totalPages) + ", PgUp/PgDn to browse, Ctrl+C to close)";
        frame[static_cast<size_t>(headerRows + 0)] = "\x1b[0m\x1b[1m" + padOrTrim(hdr, utf8::displayWidth(hdr), cols) + "\x1b[22m";
        int start = cmdListPage_ * perPage;
        for (int i = 0; i < perPage && start + i < total; ++i) {
            std::string line = std::string("  ") + kCommands[start + i].first + "  -- " + kCommands[start + i].second;
            int row = headerRows + 1 + i;
            if (row < headerRows + view_.textRows)
                frame[static_cast<size_t>(row)] = "\x1b[0m" + padOrTrim(line, utf8::displayWidth(line), cols);
        }
    }

    for (int i = 0; i < rows; ++i) {
        if (frame[static_cast<size_t>(i)] != lastFrame_[static_cast<size_t>(i)]) {
            term_.out("\x1b[" + std::to_string(i + 1) + ";1H");
            term_.out(frame[static_cast<size_t>(i)]);
        }
    }
    lastFrame_ = frame;
    forceFullRedraw_ = false;

    bool cursorVisible = (mode_ == Mode::Edit || hasSel || mode_ == Mode::Help ? false : false);
    (void)cursorVisible;
    if (mode_ == Mode::Search || mode_ == Mode::Command || mode_ == Mode::GotoLine ||
        mode_ == Mode::Helper || mode_ == Mode::Word) {
        std::string label = mode_ == Mode::Search ? "Find: " :
                             mode_ == Mode::GotoLine ? "Go to line: " :
                             mode_ == Mode::Helper ? "Helper (:term  :cpile, Ctrl+E exit) > " :
                             mode_ == Mode::Word ? "Word (:add \"word\" -way \"code\") > " :
                             "Command (Ctrl+C to close) > ";
        int col = utf8::displayWidth(label) + utf8::displayWidth(prompt_) + 1;
        term_.out("\x1b[" + std::to_string(promptRow + 1) + ";" + std::to_string(col) + "H\x1b[?25h");
    } else if (mode_ == Mode::ConfirmQuit || mode_ == Mode::Help) {
        term_.out("\x1b[?25l");
    } else {
        int screenRow = static_cast<int>(cursor_.line) - static_cast<int>(view_.topLine);
        if (screenRow >= 0 && screenRow < view_.textRows) {
            int screenCol = view_.gutterWidth + (cursorVisualCol() - view_.leftCol) + 1;
            if (screenCol < 1) screenCol = 1;
            term_.out("\x1b[" + std::to_string(headerRows + screenRow + 1) + ";" + std::to_string(screenCol) + "H\x1b[?25h");
        } else {
            term_.out("\x1b[?25l");
        }
    }

    term_.flush();
}
