#include "WtTest.h"

#include "wt/terminal/Scrollback.h"
#include "wt/terminal/Terminal.h"

#include <deque>
#include <random>
#include <string>

using namespace wt::terminal;

namespace {

bool sameLine(const Line& a, const Line& b) {
    return a.cells == b.cells && a.wrapped == b.wrapped && a.size == b.size && a.time == b.time;
}

Line randomLine(std::mt19937& random, int columns) {
    Line line;
    line.cells.resize(static_cast<std::size_t>(columns));
    line.wrapped = random() % 5 == 0;
    line.size = random() % 20 == 0 ? static_cast<LineSize>(random() % 4) : LineSize::Normal;
    line.time = random() % 3 == 0 ? 0 : 1700000000000 + static_cast<std::int64_t>(random() % 100000);
    const int used = static_cast<int>(random() % static_cast<unsigned>(columns + 1));
    const bool ascii = random() % 2 == 0;
    CellAttributes attributes;
    for (int i = 0; i < used; ++i) {
        if (random() % 10 == 0) {
            attributes = {};
            attributes.foreground = Color::indexed(static_cast<std::uint8_t>(random()));
            attributes.background = random() % 2 ? Color::rgb(1, 2, static_cast<std::uint8_t>(random())) : Color{};
            attributes.flags = static_cast<std::uint16_t>(random() % 2 ? Bold | Inverse : 0);
            attributes.hyperlink = static_cast<std::uint16_t>(random() % 3);
        }
        Cell& cell = line.cells[static_cast<std::size_t>(i)];
        cell.attributes = attributes;
        const unsigned kind = ascii ? 0 : random() % 4;
        if (kind == 1) {
            cell.ch = 0xE9;
        } else if (kind == 2 && i + 1 < used) {
            cell = Cell{0x4E2D, attributes, 2};
            line.cells[static_cast<std::size_t>(++i)] = Cell{0, attributes, 0};
        } else if (kind == 3) {
            cell.ch = kClusterBase + random() % 5000;
        } else {
            cell.ch = U' ' + random() % 95;
        }
    }
    return line;
}

} // namespace

WT_TEST(scrollback_packs_lines_without_loss) {
    std::mt19937 random(7);
    Scrollback history;
    history.setColumns(40);
    std::deque<Line> expected;
    for (int step = 0; step < 6000; ++step) {
        const unsigned action = random() % 20;
        if (action == 0 && !expected.empty()) {
            WT_REQUIRE(sameLine(history.popBack(), expected.back()));
            expected.pop_back();
        } else if (action < 4 && !expected.empty()) {
            history.popFront();
            expected.pop_front();
        } else {
            Line line = randomLine(random, 40);
            expected.push_back(line);
            history.push(std::move(line));
        }
        WT_REQUIRE(history.size() == expected.size());
        if (!expected.empty()) {
            const std::size_t i = random() % expected.size();
            WT_REQUIRE(sameLine(history[i], expected[i]));
        }
    }
    while (!expected.empty()) { // through all blocks, from the end
        WT_REQUIRE(sameLine(history.popBack(), expected.back()));
        expected.pop_back();
    }
    WT_CHECK(history.empty());
}

WT_TEST(scrollback_is_compact) {
    Terminal t(24, 80, 1000000);
    std::string text;
    for (int i = 0; i < 200000; ++i) {
        text += std::to_string(i) + "\r\n";
    }
    t.feed(text);
    WT_CHECK_EQ(t.scrollbackSize(), std::size_t(200000 - 23));
    WT_CHECK_EQ(t.lineToText(t.scrollbackLine(123456)), std::string("123456"));
    WT_CHECK(t.scrollbackLine(5).time > 0);
    WT_CHECK(t.scrollbackBytes() < 200000 * 16);
}

WT_TEST(scrollback_reflow_keeps_long_histories) {
    // The same output laid out at 50 columns directly and after resizing must be equal.
    std::mt19937 random(3);
    std::string text;
    for (int i = 0; i < 3000; ++i) {
        const bool longLine = random() % 40 == 0 || (i > 1000 && i < 1100);
        text += std::to_string(i) + ":" + std::string(longLine ? 60 + random() % 100 : random() % 30, 'x') + "\r\n";
    }
    Terminal direct(20, 50, 100000);
    direct.feed(text);
    Terminal resized(20, 80, 100000);
    resized.feed(text);
    for (int columns : {30, 120, 50}) {
        resized.resize(20, columns);
    }
    WT_REQUIRE(direct.scrollbackSize() == resized.scrollbackSize());
    for (std::size_t i = 0; i < direct.scrollbackSize(); ++i) {
        WT_REQUIRE(direct.scrollbackLine(i).cells == resized.scrollbackLine(i).cells);
        WT_REQUIRE(direct.scrollbackLine(i).wrapped == resized.scrollbackLine(i).wrapped);
    }
    WT_CHECK_EQ(direct.screenText(), resized.screenText());
    WT_CHECK_EQ(direct.cursor().row, resized.cursor().row);
}
