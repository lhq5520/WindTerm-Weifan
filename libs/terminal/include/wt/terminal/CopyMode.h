#pragma once

#include "wt/terminal/Selection.h"

#include <cstdint>
#include <optional>

namespace wt::terminal {

class Terminal;

// Moves a cursor of its own over the screen and the history with vi keys and selects text, without
// sending anything to the program ("local mode"). The view draws the cursor and scrolls to it.
class CopyMode {
public:
    enum class Visual : std::uint8_t { None, Character, Line, Block };
    enum class Result : std::uint8_t {
        Ignored,    // not a key of this mode
        Handled,
        Copy,       // copy the selection, then leave the mode
        Exit,
        Search,     // open the find bar
        SearchNext,
        SearchPrevious,
    };
    enum class Key : std::uint8_t { Left, Right, Up, Down, Home, End, PageUp, PageDown, Escape };

    explicit CopyMode(Terminal& terminal); // starts at the terminal's cursor
    ~CopyMode();
    CopyMode(const CopyMode&) = delete;
    CopyMode& operator=(const CopyMode&) = delete;

    Result character(char32_t ch, bool control = false);
    Result key(Key key);

    // `top` is the first row the view shows: H, M and L move within it.
    void setViewTop(std::int64_t top) { m_viewTop = top; }
    GridPoint cursor() const { return m_cursor; }
    void setCursor(GridPoint point); // clamped to the text
    Visual visual() const { return m_visual; }
    // Output may have dropped history lines or left the alternate screen.
    void clampCursor();

private:
    std::int64_t firstRow() const;
    std::int64_t lastRow() const;
    int lastColumn(std::int64_t row) const; // of the text, 0 for an empty line
    char32_t at(GridPoint point) const;
    void moveRows(std::int64_t count);
    void moveColumns(int count);
    void nextWord(bool big);
    void previousWord(bool big);
    void wordEnd(bool big);
    void paragraph(int direction);
    bool blankRow(std::int64_t row) const;
    bool step(int direction); // to the next/previous cell, across lines
    void setVisual(Visual visual);
    void updateSelection();

    Terminal& m_terminal;
    GridPoint m_cursor;
    GridPoint m_anchor;
    Visual m_visual = Visual::None;
    std::int64_t m_viewTop = 0;
    int m_wantedColumn = 0; // kept while moving over shorter lines
    int m_count = 0;
    char32_t m_pending = 0; // the first key of gg / yy / f, F, t, T
    char32_t m_findKind = 0;
    char32_t m_findChar = 0;

    void findInLine(char32_t kind, char32_t ch, int count);
};

} // namespace wt::terminal
