#include "wt/terminal/CopyMode.h"

#include "wt/terminal/Terminal.h"

#include <algorithm>

namespace wt::terminal {

namespace {

enum class CharClass { Blank, Word, Other };

CharClass classOf(char32_t ch, bool big) {
    if (ch == 0 || ch == U' ' || ch == U'\t' || ch == 0xA0 || ch == 0x3000) {
        return CharClass::Blank;
    }
    if (big || ch == U'_' || (ch >= U'0' && ch <= U'9') || (ch >= U'a' && ch <= U'z') || (ch >= U'A' && ch <= U'Z') ||
        ch >= 0x80) {
        return CharClass::Word;
    }
    return CharClass::Other;
}

} // namespace

CopyMode::CopyMode(Terminal& terminal) : m_terminal(terminal) {
    m_cursor = {terminal.screenStart() + terminal.cursor().row, terminal.cursor().column};
    m_viewTop = terminal.screenStart();
    clampCursor();
    m_wantedColumn = m_cursor.column;
}

CopyMode::~CopyMode() = default;

std::int64_t CopyMode::firstRow() const {
    return m_terminal.isAlternateScreen() ? m_terminal.screenStart() : m_terminal.historyStart();
}

std::int64_t CopyMode::lastRow() const {
    return m_terminal.screenStart() + m_terminal.rows() - 1;
}

int CopyMode::lastColumn(std::int64_t row) const {
    const Line* line = m_terminal.absoluteLine(row);
    if (!line) {
        return 0;
    }
    int column = std::min(static_cast<int>(line->cells.size()), m_terminal.columns()) - 1;
    while (column > 0 && line->cells[static_cast<std::size_t>(column)].width != 0 &&
           classOf(line->cells[static_cast<std::size_t>(column)].ch, false) == CharClass::Blank) {
        --column;
    }
    if (column > 0 && line->cells[static_cast<std::size_t>(column)].width == 0) {
        --column; // the second half of a wide character
    }
    return std::max(0, column);
}

char32_t CopyMode::at(GridPoint point) const {
    const Line* line = m_terminal.absoluteLine(point.row);
    if (!line || point.column < 0 || point.column >= static_cast<int>(line->cells.size())) {
        return 0;
    }
    const Cell& cell = line->cells[static_cast<std::size_t>(point.column)];
    return cell.width == 0 ? 0 : m_terminal.cellText(cell).front();
}

void CopyMode::clampCursor() {
    m_cursor.row = std::clamp(m_cursor.row, firstRow(), lastRow());
    m_cursor.column = std::clamp(m_cursor.column, 0, lastColumn(m_cursor.row));
    const Line* line = m_terminal.absoluteLine(m_cursor.row);
    if (line && m_cursor.column > 0 && line->cells[static_cast<std::size_t>(m_cursor.column)].width == 0) {
        --m_cursor.column;
    }
}

void CopyMode::setCursor(GridPoint point) {
    m_cursor = point;
    clampCursor();
    m_wantedColumn = m_cursor.column;
    updateSelection();
}

void CopyMode::moveRows(std::int64_t count) {
    m_cursor.row = std::clamp(m_cursor.row + count, firstRow(), lastRow());
    m_cursor.column = m_wantedColumn;
    clampCursor();
}

void CopyMode::moveColumns(int count) {
    for (; count > 0 && m_cursor.column < lastColumn(m_cursor.row); --count) {
        ++m_cursor.column;
        const Line* line = m_terminal.absoluteLine(m_cursor.row);
        if (line && line->cells[static_cast<std::size_t>(m_cursor.column)].width == 0) {
            ++m_cursor.column;
        }
    }
    for (; count < 0 && m_cursor.column > 0; ++count) {
        --m_cursor.column;
        clampCursor();
    }
    clampCursor();
    m_wantedColumn = m_cursor.column;
}

bool CopyMode::step(int direction) {
    const GridPoint before = m_cursor;
    moveColumns(direction);
    if (!(m_cursor == before)) {
        return true;
    }
    if (direction > 0 ? m_cursor.row >= lastRow() : m_cursor.row <= firstRow()) {
        return false;
    }
    m_cursor.row += direction;
    m_cursor.column = direction > 0 ? 0 : lastColumn(m_cursor.row);
    clampCursor();
    return true;
}

void CopyMode::nextWord(bool big) {
    const std::int64_t row = m_cursor.row;
    const CharClass start = classOf(at(m_cursor), big);
    while (start != CharClass::Blank && classOf(at(m_cursor), big) == start && m_cursor.row == row) {
        if (!step(1)) {
            return;
        }
    }
    while (classOf(at(m_cursor), big) == CharClass::Blank) {
        if (!step(1)) {
            return;
        }
    }
}

void CopyMode::previousWord(bool big) {
    if (!step(-1)) {
        return;
    }
    while (classOf(at(m_cursor), big) == CharClass::Blank) {
        if (!step(-1)) {
            return;
        }
    }
    const CharClass kind = classOf(at(m_cursor), big);
    while (m_cursor.column > 0 && classOf(at({m_cursor.row, m_cursor.column - 1}), big) == kind) {
        --m_cursor.column;
    }
    clampCursor();
}

void CopyMode::wordEnd(bool big) {
    if (!step(1)) {
        return;
    }
    while (classOf(at(m_cursor), big) == CharClass::Blank) {
        if (!step(1)) {
            return;
        }
    }
    const CharClass kind = classOf(at(m_cursor), big);
    while (m_cursor.column < lastColumn(m_cursor.row) &&
           classOf(at({m_cursor.row, m_cursor.column + 1}), big) == kind) {
        ++m_cursor.column;
    }
}

bool CopyMode::blankRow(std::int64_t row) const {
    return lastColumn(row) == 0 && classOf(at({row, 0}), false) == CharClass::Blank;
}

void CopyMode::paragraph(int direction) {
    std::int64_t row = m_cursor.row;
    const std::int64_t end = direction > 0 ? lastRow() : firstRow();
    while (row != end && blankRow(row)) {
        row += direction;
    }
    while (row != end && !blankRow(row)) {
        row += direction;
    }
    m_cursor = {row, 0};
    m_wantedColumn = 0;
}

void CopyMode::findInLine(char32_t kind, char32_t ch, int count) {
    const int direction = kind == U'f' || kind == U't' ? 1 : -1;
    const bool before = kind == U't' || kind == U'T';
    const int last = lastColumn(m_cursor.row);
    int column = m_cursor.column + (before ? direction : 0);
    for (; count > 0; --count) {
        do {
            column += direction;
        } while (column >= 0 && column <= last && at({m_cursor.row, column}) != ch);
        if (column < 0 || column > last) {
            return;
        }
    }
    m_cursor.column = column - (before ? direction : 0);
    clampCursor();
    m_wantedColumn = m_cursor.column;
}

void CopyMode::setVisual(Visual visual) {
    if (m_visual == visual) {
        visual = Visual::None;
    }
    if (m_visual == Visual::None) {
        m_anchor = m_cursor;
    }
    m_visual = visual;
    if (visual == Visual::None) {
        m_terminal.clearSelection();
    }
}

void CopyMode::updateSelection() {
    if (m_visual == Visual::None) {
        return;
    }
    const SelectionMode mode = m_visual == Visual::Line    ? SelectionMode::Line
                               : m_visual == Visual::Block ? SelectionMode::Block
                                                           : SelectionMode::Character;
    m_terminal.startSelection(m_anchor, mode);
    m_terminal.extendSelection(m_cursor);
}

CopyMode::Result CopyMode::key(Key key) {
    m_pending = 0;
    switch (key) {
    case Key::Left: return character(U'h');
    case Key::Right: return character(U'l');
    case Key::Up: return character(U'k');
    case Key::Down: return character(U'j');
    case Key::Home: return character(U'^');
    case Key::End: return character(U'$');
    case Key::PageUp: return character(U'b', true);
    case Key::PageDown: return character(U'f', true);
    case Key::Escape:
        m_count = 0;
        if (m_visual != Visual::None) {
            setVisual(m_visual); // the first Escape only drops the selection
            return Result::Handled;
        }
        return Result::Exit;
    }
    return Result::Ignored;
}

CopyMode::Result CopyMode::character(char32_t ch, bool control) {
    if (m_pending != 0 && !control) {
        const char32_t first = m_pending;
        const int count = std::max(1, m_count);
        m_pending = 0;
        m_count = 0;
        if (first == U'g' && ch == U'g') {
            m_cursor = {std::min(lastRow(), firstRow() + count - 1), 0};
            m_wantedColumn = 0;
        } else if (first == U'y' && ch == U'y') {
            m_terminal.startSelection(m_cursor, SelectionMode::Line);
            for (int i = 1; i < count && m_cursor.row < lastRow(); ++i) {
                ++m_cursor.row;
            }
            m_terminal.extendSelection(m_cursor);
            return Result::Copy;
        } else if (first != U'g' && first != U'y') {
            m_findKind = first;
            m_findChar = ch;
            findInLine(first, ch, count);
        }
        clampCursor();
        updateSelection();
        return Result::Handled;
    }
    m_pending = 0;
    if (!control && ((ch >= U'1' && ch <= U'9') || (ch == U'0' && m_count > 0))) {
        m_count = std::min(m_count * 10 + static_cast<int>(ch - U'0'), 1000000);
        return Result::Handled;
    }
    const bool counted = m_count > 0;
    const int count = std::max(1, m_count);
    const int page = std::max(1, m_terminal.rows() - 2);
    if (control) {
        m_count = 0;
        switch (ch) {
        case U'd': case U'D': moveRows(count * std::max(1, m_terminal.rows() / 2)); break;
        case U'u': case U'U': moveRows(-count * std::max(1, m_terminal.rows() / 2)); break;
        case U'f': case U'F': moveRows(count * page); break;
        case U'b': case U'B': moveRows(-count * page); break;
        case U'e': case U'E': moveRows(count); break;
        case U'y': case U'Y': moveRows(-count); break;
        case U'v': case U'V': setVisual(Visual::Block); break;
        case U'c': case U'C': case U'[': return key(Key::Escape);
        default: return Result::Ignored;
        }
        updateSelection();
        return Result::Handled;
    }
    auto repeat = [count](auto&& action) {
        for (int i = 0; i < count; ++i) {
            action();
        }
    };
    m_count = 0;
    switch (ch) {
    case U'h': case 0x08: moveColumns(-count); break;
    case U'l': case U' ': moveColumns(count); break;
    case U'j': moveRows(count); break;
    case U'k': moveRows(-count); break;
    case U'+': case U'\r': moveRows(count); m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'-': moveRows(-count); m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'0': m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'^':
        m_cursor.column = 0;
        while (m_cursor.column < lastColumn(m_cursor.row) && classOf(at(m_cursor), true) == CharClass::Blank) {
            ++m_cursor.column;
        }
        m_wantedColumn = m_cursor.column;
        break;
    case U'$': m_wantedColumn = m_terminal.columns(); m_cursor.column = lastColumn(m_cursor.row); break;
    case U'w': repeat([this] { nextWord(false); }); m_wantedColumn = m_cursor.column; break;
    case U'W': repeat([this] { nextWord(true); }); m_wantedColumn = m_cursor.column; break;
    case U'b': repeat([this] { previousWord(false); }); m_wantedColumn = m_cursor.column; break;
    case U'B': repeat([this] { previousWord(true); }); m_wantedColumn = m_cursor.column; break;
    case U'e': repeat([this] { wordEnd(false); }); m_wantedColumn = m_cursor.column; break;
    case U'E': repeat([this] { wordEnd(true); }); m_wantedColumn = m_cursor.column; break;
    case U'{': repeat([this] { paragraph(-1); }); break;
    case U'}': repeat([this] { paragraph(1); }); break;
    case U'G':
        m_cursor = {counted ? std::min(lastRow(), firstRow() + count - 1) : lastRow(), 0};
        while (!counted && m_cursor.row > firstRow() && blankRow(m_cursor.row)) {
            --m_cursor.row; // the last line with text
        }
        m_wantedColumn = 0;
        break;
    case U'H': m_cursor.row = m_viewTop + count - 1; m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'M': m_cursor.row = m_viewTop + m_terminal.rows() / 2; m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'L': m_cursor.row = m_viewTop + m_terminal.rows() - count; m_cursor.column = 0; m_wantedColumn = 0; break;
    case U'g': case U'f': case U'F': case U't': case U'T':
        m_pending = ch;
        m_count = counted ? count : 0;
        return Result::Handled;
    case U';': case U',':
        if (m_findKind != 0) {
            const char32_t opposite = m_findKind == U'f'   ? U'F'
                                      : m_findKind == U'F' ? U'f'
                                      : m_findKind == U't' ? U'T'
                                                           : U't';
            findInLine(ch == U';' ? m_findKind : opposite, m_findChar, count);
        }
        break;
    case U'v': setVisual(Visual::Character); break;
    case U'V': setVisual(Visual::Line); break;
    case U'o':
        if (m_visual != Visual::None) {
            std::swap(m_anchor, m_cursor);
            m_wantedColumn = m_cursor.column;
        }
        break;
    case U'y':
        if (m_visual != Visual::None) {
            return Result::Copy;
        }
        m_pending = U'y';
        m_count = counted ? count : 0;
        return Result::Handled;
    case U'Y':
        m_terminal.startSelection(m_cursor, SelectionMode::Line);
        m_terminal.extendSelection(m_cursor);
        return Result::Copy;
    case U'/': case U'?': return Result::Search;
    case U'n': return Result::SearchNext;
    case U'N': return Result::SearchPrevious;
    case U'q': case U'i': case U'a': return Result::Exit;
    default: return Result::Ignored;
    }
    clampCursor();
    updateSelection();
    return Result::Handled;
}

} // namespace wt::terminal
