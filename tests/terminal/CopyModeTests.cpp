#include "WtTest.h"

#include "wt/terminal/CopyMode.h"
#include "wt/terminal/Terminal.h"

using namespace wt::terminal;
using Result = CopyMode::Result;

namespace {

void type(CopyMode& mode, std::string_view keys) {
    for (const char c : keys) {
        mode.character(static_cast<char32_t>(c));
    }
}

} // namespace

WT_TEST(copy_mode_moves_by_words_and_lines) {
    Terminal term(6, 40);
    term.feed("alpha beta-gamma  delta\r\n\r\n  second line\r\nlast");
    CopyMode mode(term);
    type(mode, "gg");
    WT_CHECK(mode.cursor() == (GridPoint{0, 0}));
    type(mode, "w");
    WT_CHECK(mode.cursor() == (GridPoint{0, 6}));
    type(mode, "w");
    WT_CHECK(mode.cursor() == (GridPoint{0, 10})); // the dash
    type(mode, "0W");
    WT_CHECK(mode.cursor() == (GridPoint{0, 6}));
    type(mode, "E");
    WT_CHECK(mode.cursor() == (GridPoint{0, 15}));
    type(mode, "$");
    WT_CHECK(mode.cursor() == (GridPoint{0, 22}));
    type(mode, "b");
    WT_CHECK(mode.cursor() == (GridPoint{0, 18}));
    type(mode, "2j^");
    WT_CHECK(mode.cursor() == (GridPoint{2, 2}));
    type(mode, "G");
    WT_CHECK(mode.cursor() == (GridPoint{3, 0}));
    type(mode, "{");
    WT_CHECK(mode.cursor() == (GridPoint{1, 0}));
    type(mode, "ggfg");
    WT_CHECK(mode.cursor() == (GridPoint{0, 11}));
    WT_CHECK(mode.character(U'z') == Result::Ignored);
}

WT_TEST(copy_mode_selects_and_copies) {
    Terminal term(5, 40);
    term.feed("one two three\r\nfour five");
    CopyMode mode(term);
    type(mode, "ggwve");
    WT_CHECK(term.selectedText() == "two");
    WT_CHECK(mode.character(U'y') == Result::Copy);
    WT_CHECK(mode.key(CopyMode::Key::Escape) == Result::Handled); // drops the selection first
    WT_CHECK(!term.hasSelection());
    WT_CHECK(mode.key(CopyMode::Key::Escape) == Result::Exit);
    type(mode, "ggV");
    WT_CHECK(term.selectedText() == "one two three");
    type(mode, "V0y");
    WT_CHECK(mode.character(U'y') == Result::Copy);
    WT_CHECK(term.selectedText() == "one two three");
}

WT_TEST(copy_mode_keeps_column_and_history) {
    Terminal term(4, 20);
    for (int i = 0; i < 30; ++i) {
        term.feed("line " + std::to_string(i) + (i % 2 ? " long tail" : "") + "\r\n");
    }
    CopyMode mode(term);
    type(mode, "gg");
    WT_CHECK(mode.cursor().row == term.historyStart());
    type(mode, "j$");
    const int end = mode.cursor().column;
    type(mode, "jj");
    WT_CHECK(mode.cursor().column == end + 0);
    mode.character(U'd', true);
    WT_CHECK(mode.cursor().row == term.historyStart() + 5);
    type(mode, "10G");
    WT_CHECK(mode.cursor().row == term.historyStart() + 9);
    // The history may be cut while the mode is on.
    term.setScrollbackLimit(2);
    mode.clampCursor();
    WT_CHECK(mode.cursor().row >= term.historyStart());
}

WT_TEST(copy_mode_steps_over_wide_characters) {
    Terminal term(3, 20);
    term.feed("\xE4\xBD\xA0\xE5\xA5\xBD ab");
    CopyMode mode(term);
    type(mode, "0l");
    WT_CHECK(mode.cursor().column == 2);
    type(mode, "h");
    WT_CHECK(mode.cursor().column == 0);
    type(mode, "w");
    WT_CHECK(mode.cursor().column == 5);
}
