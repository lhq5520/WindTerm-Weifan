// The parser for tmux's control mode.

#include "WtTest.h"

#include "wt/terminal/TmuxControl.h"

using namespace wt::terminal;

namespace {

struct Recorder {
    std::string sent;
    std::string output;
    int changes = 0;
    std::string exit = "-";
    TmuxControl control{{[this](std::string_view s) { sent += s; },
                         [this](int pane, std::string_view s) { output += std::to_string(pane) + ":" + std::string(s) + ";"; },
                         [this] { ++changes; }, [this](const std::string& reason) { exit = reason; }}};
};

} // namespace

WT_TEST(tmux_layouts) {
    const auto single = TmuxLayout::parse("b25d,80x24,0,0,3");
    WT_REQUIRE(single.has_value());
    WT_CHECK(single->isPane());
    WT_CHECK_EQ(single->pane, 3);
    const auto nested = TmuxLayout::parse("1234,161x40,0,0{80x40,0,0,1,80x40,81,0[80x20,81,0,2,80x19,81,21,5]}");
    WT_REQUIRE(nested.has_value());
    WT_CHECK(!nested->vertical);
    WT_REQUIRE(nested->children.size() == 2);
    WT_CHECK(nested->children[1].vertical);
    WT_CHECK_EQ(nested->children[1].children[1].height, 19);
    WT_CHECK(nested->panes() == (std::vector<int>{1, 2, 5}));
    for (const char* bad : {"", "x", "1,80x24", "1,80x24,0,0", "1,80x24,0,0{", "1,80x24,0,0{1x1,0,0,1]", "1,80x24,0,0,1junk"}) {
        WT_CHECK(!TmuxLayout::parse(bad).has_value());
    }
    WT_CHECK(!TmuxLayout::parse("1," + std::string(100000, '{')).has_value());
}

WT_TEST(tmux_conversation) {
    Recorder r;
    r.control.start();
    WT_CHECK(r.sent.starts_with("list-windows"));
    // The reply to the command line that started tmux is not ours.
    r.control.feed("%begin 1 10 0\r\n%end 1 10 0\r\n%begin 1 11 1\r\n@0 b25d,80x24,0,0,0 my shell\r\n%end 1 1");
    WT_CHECK_EQ(r.changes, 0);
    r.control.feed("1 1\r\n");
    WT_CHECK_EQ(r.changes, 1);
    WT_REQUIRE(r.control.windows().size() == 1);
    WT_CHECK_EQ(r.control.windows()[0].name, "my shell");
    r.control.feed("%output %0 a\\033[1mb\\134\\015\\012 c\r\n");
    WT_CHECK_EQ(r.output, "0:a\x1b[1mb\\\r\n c;");
    r.control.feed("%layout-change @0 1234,80x24,0,0[80x12,0,0,0,80x11,0,13,4] x *\r\n");
    WT_CHECK(r.control.windows()[0].layout.vertical);
    r.control.feed("%window-renamed @0 other name\r\n");
    WT_CHECK_EQ(r.control.windows()[0].name, "other name");

    // Replies may contain anything, and errors are told apart.
    std::string answer;
    r.control.command("first", [&](bool ok, const std::string& text) { answer += (ok ? "+" : "-") + text; });
    r.control.command("second", [&](bool ok, const std::string& text) { answer += (ok ? "+" : "-") + text; });
    r.control.feed("%begin 2 12 1\n%output %0 no\n%end 9 99 1\n%end 2 12 1\n%begin 2 13 1\nbad\n%error 2 13 1\n");
    WT_CHECK_EQ(answer, "+%output %0 no\n%end 9 99 1\n-bad\n");

    r.sent.clear();
    r.control.sendKeys(4, "a\r");
    WT_CHECK_EQ(r.sent, "send-keys -t %4 -H 61 0d\n");

    r.control.feed("%window-close @0\n");
    WT_CHECK(r.control.windows().empty());
    const std::string end = "%exit detached\n\x1b\\$ prompt";
    WT_CHECK_EQ(r.control.feed(end), end.size() - 8);
    WT_CHECK(r.control.hasExited());
    WT_CHECK_EQ(r.exit, "detached");
}

WT_TEST(tmux_dies_without_a_word) {
    Recorder r;
    WT_CHECK_EQ(r.control.feed("%output %1 x\n\x1b"), std::size_t(14));
    WT_CHECK_EQ(r.control.feed("\\rest"), std::size_t(1));
    WT_CHECK_EQ(r.exit, "lost");
}
