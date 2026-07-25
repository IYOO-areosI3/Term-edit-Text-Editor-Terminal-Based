// utf8.hpp -- minimal, dependency-free UTF-8 helpers.
// We deliberately work at the "codepoint" granularity, not full Unicode
// grapheme clusters (combining marks, emoji ZWJ sequences, etc. are not
// merged). This is a pragmatic simplification noted in the README.
#pragma once
#include <string>
#include <cstdint>
#include <cwchar>
#include <cwctype>

namespace utf8 {

// Number of bytes in the UTF-8 sequence starting with byte `c`.
inline int seqLen(unsigned char c) {
    if ((c & 0x80) == 0x00) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1; // invalid lead byte: treat as single byte to stay in sync
}

inline bool isContinuation(unsigned char c) { return (c & 0xC0) == 0x80; }

// Decode codepoint at byte offset `pos` in `s`. Returns codepoint and
// writes the sequence length to `len`. Invalid sequences decode as
// U+FFFD with length 1 so callers always make forward progress.
inline char32_t decodeAt(const std::string& s, size_t pos, int& len) {
    if (pos >= s.size()) { len = 0; return 0; }
    unsigned char c0 = static_cast<unsigned char>(s[pos]);
    int n = seqLen(c0);
    if (pos + static_cast<size_t>(n) > s.size()) { len = 1; return 0xFFFD; }
    char32_t cp = 0;
    switch (n) {
        case 1: cp = c0; break;
        case 2: cp = c0 & 0x1F; break;
        case 3: cp = c0 & 0x0F; break;
        case 4: cp = c0 & 0x07; break;
    }
    for (int i = 1; i < n; ++i) {
        unsigned char cc = static_cast<unsigned char>(s[pos + i]);
        if (!isContinuation(cc)) { len = 1; return 0xFFFD; }
        cp = (cp << 6) | (cc & 0x3F);
    }
    len = n;
    return cp;
}

// Byte offset of the next codepoint boundary after `pos` (clamped to size).
inline size_t nextBoundary(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    int len;
    decodeAt(s, pos, len);
    if (len <= 0) len = 1;
    return pos + static_cast<size_t>(len);
}

// Byte offset of the codepoint boundary before `pos`.
inline size_t prevBoundary(const std::string& s, size_t pos) {
    if (pos == 0) return 0;
    size_t p = pos - 1;
    while (p > 0 && isContinuation(static_cast<unsigned char>(s[p]))) --p;
    return p;
}

// Display width of a codepoint (1 or 2 columns; 0 for combining/control).
inline int codepointWidth(char32_t cp) {
    if (cp == 0) return 0;
    if (cp < 0x20 || cp == 0x7F) return 1; // control chars rendered as placeholders
    int w = wcwidth(static_cast<wchar_t>(cp));
    if (w < 0) return 1;
    return w;
}

// Visual width (columns) of the whole string, tabs expanded to `tabw`.
inline int displayWidth(const std::string& s, int tabw = 4) {
    int total = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        int len;
        char32_t cp = decodeAt(s, pos, len);
        if (cp == '\t') total += tabw - (total % tabw);
        else total += codepointWidth(cp);
        pos += static_cast<size_t>(len > 0 ? len : 1);
    }
    return total;
}

// Number of codepoints in the string.
inline size_t codepointCount(const std::string& s) {
    size_t n = 0, pos = 0;
    while (pos < s.size()) { pos = nextBoundary(s, pos); ++n; }
    return n;
}

// Encode a single codepoint to UTF-8 and append to `out`.
inline void encode(char32_t cp, std::string& out) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

} // namespace utf8
