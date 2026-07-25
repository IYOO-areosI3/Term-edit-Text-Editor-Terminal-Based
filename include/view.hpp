// view.hpp -- viewport/scroll state. Purely screen-space; never touches
// document content directly (the editor feeds it what it needs).
#pragma once
#include <algorithm>

struct View {
    size_t topLine = 0;   // first document line shown in the text area
    int leftCol = 0;      // horizontal scroll, in display columns
    int textRows = 1;     // rows available for text (excludes status/prompt)
    int textCols = 1;     // columns available for text (excludes gutter)
    int gutterWidth = 0;

    void ensureLineVisible(size_t line, size_t totalLines) {
        (void)totalLines;
        if (line < topLine) topLine = line;
        else if (line >= topLine + static_cast<size_t>(textRows))
            topLine = line - static_cast<size_t>(textRows) + 1;
    }

    void ensureColVisible(int col) {
        if (col < leftCol) leftCol = col;
        else if (col >= leftCol + textCols) leftCol = col - textCols + 1;
        if (leftCol < 0) leftCol = 0;
    }

    void clampTop(size_t totalLines) {
        if (totalLines == 0) { topLine = 0; return; }
        size_t maxTop = totalLines > static_cast<size_t>(textRows)
            ? totalLines - static_cast<size_t>(textRows) : 0;
        if (topLine > maxTop) topLine = maxTop;
    }
};
