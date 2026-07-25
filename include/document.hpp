// document.hpp -- the logical text buffer. Knows nothing about the screen.
// Lines are stored as UTF-8 std::string (no trailing newline). Positions
// address a line index + a BYTE offset within that line (always kept on a
// UTF-8 codepoint boundary by callers).
#pragma once
#include <string>
#include <vector>
#include <deque>
#include <optional>

struct Pos {
    size_t line = 0;
    size_t col = 0; // byte offset within the line
    bool operator==(const Pos& o) const { return line == o.line && col == o.col; }
    bool operator!=(const Pos& o) const { return !(*this == o); }
    bool operator<(const Pos& o) const {
        return line != o.line ? line < o.line : col < o.col;
    }
};

inline Pos minPos(Pos a, Pos b) { return a < b ? a : b; }
inline Pos maxPos(Pos a, Pos b) { return a < b ? b : a; }

class Document {
public:
    Document();

    bool loadFromFile(const std::string& path, std::string& errOut);
    bool saveToFile(const std::string& path, std::string& errOut);
    // Writes a recovery copy without touching modified/undo state.
    bool saveToFileRaw(const std::string& path) const;

    size_t lineCount() const { return lines_.size(); }
    const std::string& line(size_t i) const { return lines_.at(i); }
    Pos clampPos(Pos p) const;
    Pos endPos() const { return { lines_.size() - 1, lines_.back().size() }; }

    // Extract text between two positions (a <= b), '\n'-joined across lines.
    std::string getRange(Pos a, Pos b) const;

    // Core mutating primitives. Both push undo history and mark modified.
    Pos insertText(Pos at, const std::string& text);
    void eraseRange(Pos a, Pos b);

    // Convenience wrappers used by the editor for coalesced typing undo.
    Pos insertChar(Pos at, char32_t cp, bool coalesce);
    Pos backspace(Pos at); // returns new cursor pos
    Pos del(Pos at);       // returns cursor pos (unchanged)

    bool undo(Pos& cursorOut);
    bool redo(Pos& cursorOut);

    bool modified() const { return modified_; }
    void clearModified() { modified_ = false; }

    const std::string& path() const { return path_; }
    void setPath(const std::string& p) { path_ = p; }

private:
    struct Change {
        Pos start;
        std::string removed;
        std::string inserted;
        Pos cursorBefore;
        Pos cursorAfter;
    };

    std::vector<std::string> lines_;
    std::string path_;
    bool modified_ = false;

    std::vector<Change> undoStack_;
    std::vector<Change> redoStack_;
    bool coalescing_ = false;
    Pos lastInsertEnd_{};

    void rawInsert(Pos at, const std::string& text); // no undo bookkeeping
    void rawErase(Pos a, Pos b);
    void pushChange(Change c);
};
