#include "document.hpp"
#include "utf8.hpp"
#include <fstream>
#include <sstream>

Document::Document() { lines_.push_back(""); }

Pos Document::clampPos(Pos p) const {
    if (lines_.empty()) return {0, 0};
    if (p.line >= lines_.size()) p.line = lines_.size() - 1;
    if (p.col > lines_[p.line].size()) p.col = lines_[p.line].size();
    return p;
}

bool Document::loadFromFile(const std::string& path, std::string& errOut) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { errOut = "cannot open file"; return false; }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string data = ss.str();

    lines_.clear();
    std::string cur;
    for (size_t i = 0; i < data.size(); ++i) {
        char c = data[i];
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            lines_.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty() && cur.back() == '\r') cur.pop_back();
    lines_.push_back(cur);
    if (lines_.empty()) lines_.push_back("");

    path_ = path;
    modified_ = false;
    undoStack_.clear();
    redoStack_.clear();
    coalescing_ = false;
    return true;
}

bool Document::saveToFile(const std::string& path, std::string& errOut) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { errOut = "cannot write file"; return false; }
    for (size_t i = 0; i < lines_.size(); ++i) {
        f << lines_[i];
        if (i + 1 < lines_.size()) f << '\n';
    }
    if (!f) { errOut = "write error"; return false; }
    path_ = path;
    modified_ = false;
    return true;
}

bool Document::saveToFileRaw(const std::string& path) const {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (size_t i = 0; i < lines_.size(); ++i) {
        f << lines_[i];
        if (i + 1 < lines_.size()) f << '\n';
    }
    return static_cast<bool>(f);
}

std::string Document::getRange(Pos a, Pos b) const {
    if (b < a) std::swap(a, b);
    a = clampPos(a); b = clampPos(b);
    if (a.line == b.line) return lines_[a.line].substr(a.col, b.col - a.col);
    std::string out = lines_[a.line].substr(a.col);
    for (size_t l = a.line + 1; l < b.line; ++l) {
        out += '\n';
        out += lines_[l];
    }
    out += '\n';
    out += lines_[b.line].substr(0, b.col);
    return out;
}

void Document::rawInsert(Pos at, const std::string& text) {
    if (text.empty()) return;
    std::vector<std::string> parts;
    std::string cur;
    for (char c : text) {
        if (c == '\n') { parts.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    parts.push_back(cur);

    if (parts.size() == 1) {
        lines_[at.line].insert(at.col, parts[0]);
        return;
    }
    std::string tail = lines_[at.line].substr(at.col);
    lines_[at.line] = lines_[at.line].substr(0, at.col) + parts.front();
    std::vector<std::string> mid(parts.begin() + 1, parts.end() - 1);
    std::string lastPart = parts.back() + tail;
    lines_.insert(lines_.begin() + static_cast<long>(at.line) + 1, mid.begin(), mid.end());
    lines_.insert(lines_.begin() + static_cast<long>(at.line) + 1 + static_cast<long>(mid.size()), lastPart);
}

void Document::rawErase(Pos a, Pos b) {
    if (b < a) std::swap(a, b);
    if (a == b) return;
    if (a.line == b.line) {
        lines_[a.line].erase(a.col, b.col - a.col);
        return;
    }
    std::string merged = lines_[a.line].substr(0, a.col) + lines_[b.line].substr(b.col);
    lines_.erase(lines_.begin() + static_cast<long>(a.line) + 1, lines_.begin() + static_cast<long>(b.line) + 1);
    lines_[a.line] = merged;
}

void Document::pushChange(Change c) {
    undoStack_.push_back(std::move(c));
    redoStack_.clear();
    modified_ = true;
    coalescing_ = false;
}

Pos Document::insertText(Pos at, const std::string& text) {
    at = clampPos(at);
    Pos cursorBefore = at;
    rawInsert(at, text);
    Pos end = at;
    for (char c : text) {
        if (c == '\n') { end.line++; end.col = 0; }
        else end.col++;
    }
    // Recompute end.col properly on the final line (byte count of last part).
    {
        size_t lastNl = text.find_last_of('\n');
        if (lastNl == std::string::npos) end.col = at.col + text.size();
        else end.col = text.size() - lastNl - 1;
    }
    pushChange(Change{at, "", text, cursorBefore, end});
    return end;
}

void Document::eraseRange(Pos a, Pos b) {
    if (b < a) std::swap(a, b);
    a = clampPos(a); b = clampPos(b);
    if (a == b) return;
    std::string removed = getRange(a, b);
    Pos cursorBefore = b;
    rawErase(a, b);
    pushChange(Change{a, removed, "", cursorBefore, a});
}

Pos Document::insertChar(Pos at, char32_t cp, bool coalesce) {
    at = clampPos(at);
    std::string enc;
    utf8::encode(cp, enc);

    if (coalesce && coalescing_ && !undoStack_.empty() && lastInsertEnd_ == at) {
        Change& top = undoStack_.back();
        top.inserted += enc;
        rawInsert(at, enc);
        lastInsertEnd_ = { at.line, at.col + enc.size() };
        top.cursorAfter = lastInsertEnd_;
        redoStack_.clear();
        modified_ = true;
        return lastInsertEnd_;
    }

    Pos end = insertText(at, enc);
    coalescing_ = coalesce;
    lastInsertEnd_ = end;
    return end;
}

Pos Document::backspace(Pos at) {
    at = clampPos(at);
    Pos start;
    if (at.col > 0) {
        start = { at.line, utf8::prevBoundary(lines_[at.line], at.col) };
    } else if (at.line > 0) {
        start = { at.line - 1, lines_[at.line - 1].size() };
    } else {
        return at; // nothing to delete
    }
    eraseRange(start, at);
    coalescing_ = false;
    return start;
}

Pos Document::del(Pos at) {
    at = clampPos(at);
    Pos end;
    if (at.col < lines_[at.line].size()) {
        end = { at.line, utf8::nextBoundary(lines_[at.line], at.col) };
    } else if (at.line + 1 < lines_.size()) {
        end = { at.line + 1, 0 };
    } else {
        return at;
    }
    eraseRange(at, end);
    coalescing_ = false;
    return at;
}

bool Document::undo(Pos& cursorOut) {
    if (undoStack_.empty()) return false;
    Change c = undoStack_.back();
    undoStack_.pop_back();
    Pos insEnd = c.start;
    {
        size_t lastNl = c.inserted.find_last_of('\n');
        if (!c.inserted.empty()) {
            if (lastNl == std::string::npos) insEnd = { c.start.line, c.start.col + c.inserted.size() };
            else {
                size_t nlCount = 0;
                for (char ch : c.inserted) if (ch == '\n') nlCount++;
                insEnd = { c.start.line + nlCount, c.inserted.size() - lastNl - 1 };
            }
        }
    }
    if (!c.inserted.empty()) rawErase(c.start, insEnd);
    if (!c.removed.empty()) rawInsert(c.start, c.removed);
    cursorOut = c.cursorBefore;
    redoStack_.push_back(c);
    modified_ = !undoStack_.empty();
    coalescing_ = false;
    return true;
}

bool Document::redo(Pos& cursorOut) {
    if (redoStack_.empty()) return false;
    Change c = redoStack_.back();
    redoStack_.pop_back();
    if (!c.removed.empty()) {
        Pos remEnd = c.start;
        size_t lastNl = c.removed.find_last_of('\n');
        size_t nlCount = 0;
        for (char ch : c.removed) if (ch == '\n') nlCount++;
        if (lastNl == std::string::npos) remEnd = { c.start.line, c.start.col + c.removed.size() };
        else remEnd = { c.start.line + nlCount, c.removed.size() - lastNl - 1 };
        rawErase(c.start, remEnd);
    }
    if (!c.inserted.empty()) rawInsert(c.start, c.inserted);
    cursorOut = c.cursorAfter;
    undoStack_.push_back(c);
    modified_ = true;
    coalescing_ = false;
    return true;
}
