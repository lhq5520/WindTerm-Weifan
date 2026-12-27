#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wt::terminal {

// How the panes of a tmux window are arranged. Sizes are in cells; there is a line one cell wide
// between neighbours.
struct TmuxLayout {
    int width = 0;
    int height = 0;
    int pane = -1; // for a leaf
    bool vertical = false; // children one below the other
    std::vector<TmuxLayout> children;

    bool isPane() const { return children.empty(); }
    std::vector<int> panes() const;
    // "b25d,80x24,0,0{40x24,0,0,1,39x24,41,0[...]}"
    static std::optional<TmuxLayout> parse(std::string_view text);
};

struct TmuxWindow {
    int id = -1;
    std::string name;
    TmuxLayout layout;
};

// tmux's control mode (`tmux -CC`): commands go out as lines, notifications and replies come back.
class TmuxControl {
public:
    struct Callbacks {
        std::function<void(std::string_view)> send;
        // What the program in a pane printed.
        std::function<void(int pane, std::string_view data)> output;
        // A window appeared, went away or changed its layout or name; see windows().
        std::function<void()> windowsChanged;
        std::function<void(const std::string& reason)> exited;
    };
    using Reply = std::function<void(bool ok, const std::string& text)>;

    // What starts control mode in a terminal's output.
    static constexpr std::string_view kStart = "\x1bP1000p";

    explicit TmuxControl(Callbacks callbacks);

    void start();
    // Returns how many bytes belonged to tmux: fewer than given once it has ended.
    std::size_t feed(std::string_view data);
    bool hasExited() const { return m_state == State::Done; }

    void command(const std::string& line, Reply reply = {});
    void sendKeys(int pane, std::string_view bytes);
    const std::vector<TmuxWindow>& windows() const { return m_windows; }

private:
    enum class State { Lines, Ending, Done };
    void onLine(std::string_view line);
    void refreshWindows();
    TmuxWindow* find(int id);

    Callbacks m_callbacks;
    State m_state = State::Lines;
    std::string m_line;
    std::deque<Reply> m_replies; // for the commands sent, in order
    bool m_inBlock = false;
    bool m_blockIsOurs = false;
    std::string m_blockNumber;
    std::string m_block;
    std::vector<TmuxWindow> m_windows;
};

} // namespace wt::terminal
