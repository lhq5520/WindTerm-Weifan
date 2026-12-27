#include "wt/terminal/TmuxControl.h"

#include <algorithm>
#include <charconv>

namespace wt::terminal {

namespace {

constexpr int kMaxDepth = 64;
constexpr std::size_t kKeysPerCommand = 256;

bool readInt(std::string_view& text, int& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc()) {
        return false;
    }
    text.remove_prefix(static_cast<std::size_t>(end - text.data()));
    return true;
}

bool readChar(std::string_view& text, char c) {
    if (text.empty() || text.front() != c) {
        return false;
    }
    text.remove_prefix(1);
    return true;
}

bool parseNode(std::string_view& text, TmuxLayout& node, int depth) {
    int x = 0;
    int y = 0;
    if (depth > kMaxDepth || !readInt(text, node.width) || !readChar(text, 'x') || !readInt(text, node.height) ||
        !readChar(text, ',') || !readInt(text, x) || !readChar(text, ',') || !readInt(text, y)) {
        return false;
    }
    if (readChar(text, ',')) {
        return readInt(text, node.pane);
    }
    const bool sideBySide = !text.empty() && text.front() == '{';
    if (!sideBySide && (text.empty() || text.front() != '[')) {
        return false;
    }
    node.vertical = !sideBySide;
    text.remove_prefix(1);
    do {
        if (!parseNode(text, node.children.emplace_back(), depth + 1)) {
            return false;
        }
    } while (readChar(text, ','));
    return readChar(text, sideBySide ? '}' : ']');
}

// Takes the next word off `text`.
std::string_view word(std::string_view& text) {
    const auto end = std::min(text.find(' '), text.size());
    const std::string_view out = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return out;
}

// "%12" / "@3" -> the number, -1 if it is something else.
int idOf(std::string_view text, char kind) {
    int id = -1;
    if (!readChar(text, kind) || !readInt(text, id) || !text.empty()) {
        return -1;
    }
    return id;
}

// Control characters and backslashes arrive as "\ooo".
std::string unescape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        auto digit = [&](std::size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '7'; };
        if (text[i] == '\\' && digit(i + 1) && digit(i + 2) && digit(i + 3)) {
            out += static_cast<char>((text[i + 1] - '0') * 64 + (text[i + 2] - '0') * 8 + (text[i + 3] - '0'));
            i += 3;
        } else {
            out += text[i];
        }
    }
    return out;
}

} // namespace

std::vector<int> TmuxLayout::panes() const {
    if (isPane()) {
        return {pane};
    }
    std::vector<int> out;
    for (const TmuxLayout& child : children) {
        const auto inner = child.panes();
        out.insert(out.end(), inner.begin(), inner.end());
    }
    return out;
}

std::optional<TmuxLayout> TmuxLayout::parse(std::string_view text) {
    const auto comma = text.find(','); // after the checksum
    if (comma == std::string_view::npos) {
        return std::nullopt;
    }
    text.remove_prefix(comma + 1);
    TmuxLayout layout;
    if (!parseNode(text, layout, 0) || !text.empty()) {
        return std::nullopt;
    }
    return layout;
}

TmuxControl::TmuxControl(Callbacks callbacks) : m_callbacks(std::move(callbacks)) {}

void TmuxControl::start() {
    refreshWindows();
}

void TmuxControl::command(const std::string& line, Reply reply) {
    if (m_state != State::Lines) {
        return;
    }
    m_replies.push_back(std::move(reply));
    m_callbacks.send(line + "\n");
}

void TmuxControl::sendKeys(int pane, std::string_view bytes) {
    constexpr char kDigits[] = "0123456789abcdef";
    while (!bytes.empty()) {
        std::string line = "send-keys -t %" + std::to_string(pane) + " -H";
        for (const char c : bytes.substr(0, kKeysPerCommand)) {
            const auto byte = static_cast<unsigned char>(c);
            line += {' ', kDigits[byte >> 4], kDigits[byte & 0xF]};
        }
        command(line);
        bytes.remove_prefix(std::min(kKeysPerCommand, bytes.size()));
    }
}

void TmuxControl::refreshWindows() {
    command("list-windows -F \"#{window_id} #{window_layout} #{window_name}\"", [this](bool ok, const std::string& text) {
        if (!ok) {
            return;
        }
        std::vector<TmuxWindow> windows;
        std::string_view rest = text;
        while (!rest.empty()) {
            const auto end = std::min(rest.find('\n'), rest.size());
            std::string_view line = rest.substr(0, end);
            rest.remove_prefix(std::min(end + 1, rest.size()));
            TmuxWindow window;
            window.id = idOf(word(line), '@');
            const auto layout = TmuxLayout::parse(word(line));
            window.name = std::string(line);
            if (window.id >= 0 && layout) {
                window.layout = *layout;
                windows.push_back(std::move(window));
            }
        }
        m_windows = std::move(windows);
        m_callbacks.windowsChanged();
    });
}

TmuxWindow* TmuxControl::find(int id) {
    const auto it = std::find_if(m_windows.begin(), m_windows.end(), [id](const TmuxWindow& w) { return w.id == id; });
    return it == m_windows.end() ? nullptr : &*it;
}

std::size_t TmuxControl::feed(std::string_view data) {
    std::size_t i = 0;
    while (i < data.size() && m_state != State::Done) {
        if (m_state == State::Ending || (m_line.empty() && data[i] == '\x1b') || m_line == "\x1b") {
            // The end of the control string (ESC \). It also comes without %exit when tmux dies.
            const char c = data[i++];
            if (c == '\\' && m_line == "\x1b") {
                const bool announced = m_state == State::Ending;
                m_state = State::Done;
                if (!announced) {
                    m_callbacks.exited("lost");
                }
            } else {
                m_line = c == '\x1b' ? "\x1b" : "";
            }
            continue;
        }
        const auto end = data.find('\n', i);
        m_line.append(data.substr(i, end == std::string_view::npos ? end : end - i));
        if (end == std::string_view::npos) {
            return data.size();
        }
        i = end + 1;
        if (!m_line.empty() && m_line.back() == '\r') { // added by the terminal line
            m_line.pop_back();
        }
        const std::string line = std::move(m_line);
        m_line.clear();
        onLine(line);
    }
    return i;
}

void TmuxControl::onLine(std::string_view line) {
    std::string_view rest = line;
    const std::string_view kind = word(rest);
    if (m_inBlock) {
        if ((kind == "%end" || kind == "%error")) {
            std::string_view fields = rest;
            word(fields); // the time
            if (word(fields) == m_blockNumber) {
                m_inBlock = false;
                const std::string block = std::move(m_block);
                m_block.clear();
                if (m_blockIsOurs && !m_replies.empty()) {
                    const Reply reply = std::move(m_replies.front());
                    m_replies.pop_front();
                    if (reply) {
                        reply(kind == "%end", block);
                    }
                }
                return;
            }
        }
        m_block += line; // replies may contain lines that look like notifications
        m_block += '\n';
        return;
    }
    if (kind == "%output") {
        const int pane = idOf(word(rest), '%');
        if (pane >= 0) {
            m_callbacks.output(pane, unescape(rest));
        }
    } else if (kind == "%begin") {
        word(rest);
        m_blockNumber = std::string(word(rest));
        // The flags tell replies to our commands from those to the command line that started tmux.
        m_blockIsOurs = word(rest) == "1";
        m_inBlock = true;
    } else if (kind == "%layout-change") {
        const int id = idOf(word(rest), '@');
        const auto layout = TmuxLayout::parse(word(rest));
        if (TmuxWindow* window = find(id); window && layout) {
            window->layout = *layout;
            m_callbacks.windowsChanged();
        }
    } else if (kind == "%window-renamed") {
        if (TmuxWindow* window = find(idOf(word(rest), '@'))) {
            window->name = std::string(rest);
            m_callbacks.windowsChanged();
        }
    } else if (kind == "%window-close" || kind == "%unlinked-window-close") {
        const int id = idOf(word(rest), '@');
        if (std::erase_if(m_windows, [id](const TmuxWindow& w) { return w.id == id; }) > 0) {
            m_callbacks.windowsChanged();
        }
    } else if (kind == "%window-add" || kind == "%session-changed") {
        refreshWindows();
    } else if (kind == "%exit") {
        m_state = State::Ending;
        m_callbacks.exited(std::string(rest));
    }
}

} // namespace wt::terminal
