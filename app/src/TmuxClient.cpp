#include "TmuxClient.h"

#include "TerminalPane.h"
#include "TerminalSession.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"

#include <algorithm>
#include <limits>
#include <set>
#include <utility>

using wt::terminal::TmuxLayout;
using wt::terminal::TmuxWindow;

namespace {

TmuxBackend* backendOf(const TerminalPane* pane) {
    return pane ? qobject_cast<TmuxBackend*>(pane->session()->backend()) : nullptr;
}

constexpr int kHandle = 3; // splitter handle, see TerminalTab

// How many panes one meets on the ways across the window: with a single pane at the left and two on
// top of each other at the right, one or two from top to bottom.
std::set<int> panesAcross(const TmuxLayout& layout, bool vertical) {
    if (layout.isPane()) {
        return {1};
    }
    std::set<int> counts;
    for (const TmuxLayout& child : layout.children) {
        const std::set<int> more = panesAcross(child, vertical);
        if (layout.vertical != vertical || counts.empty()) {
            counts.insert(more.begin(), more.end());
            continue;
        }
        std::set<int> sums;
        for (const int count : counts) {
            for (const int n : more) {
                sums.insert(count + n);
            }
        }
        counts = std::move(sums);
    }
    return counts;
}

// The pixels a part of the window needs to show all its cells.
QSize pixelsFor(const TmuxLayout& layout, QSize cell, QSize frame) {
    if (layout.isPane()) {
        return QSize(layout.width * cell.width(), layout.height * cell.height()) + frame;
    }
    QSize sum;
    for (const TmuxLayout& child : layout.children) {
        const QSize size = pixelsFor(child, cell, frame);
        if (!sum.isValid()) {
            sum = size;
        } else if (layout.vertical) {
            sum = {std::max(sum.width(), size.width()), sum.height() + kHandle + size.height()};
        } else {
            sum = {sum.width() + kHandle + size.width(), std::max(sum.height(), size.height())};
        }
    }
    return sum;
}

TerminalTab::Arrangement arrangement(const TmuxLayout& layout, const QHash<int, QPointer<TerminalPane>>& panes,
                                     QSize cell, QSize frame) {
    TerminalTab::Arrangement out;
    out.pane = layout.isPane() ? panes.value(layout.pane).data() : nullptr;
    out.vertical = layout.vertical;
    for (const TmuxLayout& child : layout.children) {
        out.children.push_back(arrangement(child, panes, cell, frame));
        const QSize size = pixelsFor(child, cell, frame);
        out.sizes.push_back(layout.vertical ? size.height() : size.width());
    }
    return out;
}

void applySizes(const TmuxLayout& layout, const QHash<int, QPointer<TerminalPane>>& panes) {
    if (layout.isPane()) {
        if (TerminalPane* pane = panes.value(layout.pane)) {
            pane->session()->setFixedSize(layout.height, layout.width);
        }
        return;
    }
    for (const TmuxLayout& child : layout.children) {
        applySizes(child, panes);
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------
// TmuxBackend

TmuxBackend::TmuxBackend(TmuxClient* client, int pane) : m_client(client), m_pane(pane) {}

TmuxBackend::~TmuxBackend() = default;

TmuxClient* TmuxBackend::client() const {
    return m_client;
}

bool TmuxBackend::start(int, int, QString*) {
    m_running = true;
    return true;
}

void TmuxBackend::write(std::string_view bytes) {
    if (TmuxClient* client = m_client; client && m_running) {
        client->m_control.sendKeys(m_pane, bytes);
    }
}

void TmuxBackend::terminate() {
    if (TmuxClient* client = m_client; client && m_running && !client->m_closed) {
        client->m_control.command("kill-pane -t %" + std::to_string(m_pane));
    }
    m_running = false;
}

QString TmuxBackend::description() const {
    return QStringLiteral("tmux %%1").arg(m_pane);
}

void TmuxBackend::deliver(std::string_view data) {
    Q_EMIT dataReceived(QByteArray(data.data(), static_cast<qsizetype>(data.size())));
}

// ---------------------------------------------------------------------------------------------
// TmuxClient

TmuxClient::TmuxClient(TerminalSession* gateway, Host host, QObject* parent)
    : QObject(parent),
      m_control({[this](std::string_view bytes) {
                     const TerminalSession* session = m_gateway; // once: a QPointer is checked at each use
                     if (SessionBackend* backend = session ? session->backend() : nullptr) {
                         backend->write(bytes);
                     }
                 },
                 [this](int pane, std::string_view data) {
                     if (TmuxBackend* backend = backendOf(m_panes.value(pane)); backend && !m_loading.value(pane)) {
                         backend->deliver(data);
                     }
                 },
                 [this] { sync(); }, [this](const std::string& reason) { onExit(QString::fromStdString(reason)); }}),
      m_gateway(gateway),
      m_host(std::move(host)) {
    m_sizeTimer.setSingleShot(true);
    m_sizeTimer.setInterval(100);
    connect(&m_sizeTimer, &QTimer::timeout, this, &TmuxClient::updateSize);
    connect(gateway, &TerminalSession::finished, this, [this] { onExit(tr("the session ended")); });
    connect(gateway, &QObject::destroyed, this, [this] { onExit(tr("the session ended")); });
    gateway->showNotice(tr("[tmux: its windows are shown as tabs. Press Escape here to detach.]"));
    gateway->setDiversion([this](std::string_view data) { return m_control.feed(data); },
                          [this](std::string_view input) {
                              if (input == "\x1b" || input == "q" || input == "\x03") {
                                  detach();
                              }
                          });
    m_control.start();
}

TmuxClient::~TmuxClient() {
    abandon();
}

TmuxClient* TmuxClient::of(const TerminalPane* pane) {
    const TmuxBackend* backend = backendOf(pane);
    return backend && backend->isRunning() ? backend->client() : nullptr;
}

int TmuxClient::paneId(const TerminalPane* pane) {
    const TmuxBackend* backend = backendOf(pane);
    return backend ? backend->pane() : -1;
}

void TmuxClient::split(int pane, Qt::Orientation orientation) {
    m_control.command(std::string("split-window ") + (orientation == Qt::Horizontal ? "-h" : "-v") + " -t %" +
                      std::to_string(pane));
}

void TmuxClient::newWindow() {
    m_control.command("new-window");
}

void TmuxClient::detach() {
    m_control.command("detach-client");
}

void TmuxClient::abandon() {
    m_closed = true;
    m_sizeTimer.stop();
    for (const auto& pane : std::as_const(m_panes)) {
        if (TmuxBackend* backend = backendOf(pane)) {
            backend->release();
        }
    }
    if (m_gateway) {
        m_gateway->setDiversion({}, {});
    }
}

void TmuxClient::sync() {
    if (m_closed || m_syncing) {
        return;
    }
    m_syncing = true;
    const std::vector<TmuxWindow> windows = m_control.windows(); // a copy: this may run nested events
    QHash<int, bool> wanted;
    QHash<int, bool> wantedPanes;
    for (const TmuxWindow& window : windows) {
        wanted[window.id] = true;
        for (const int id : window.layout.panes()) {
            wantedPanes[id] = true;
        }
    }
    // tmux ended these; the backend must not try to end them again.
    for (auto it = m_panes.begin(); it != m_panes.end();) {
        if (!wantedPanes.contains(it.key()) || !it.value()) {
            if (TmuxBackend* backend = backendOf(it.value())) {
                backend->release();
            }
            m_loading.remove(it.key());
            it = m_panes.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_tabs.begin(); it != m_tabs.end();) {
        if (!wanted.contains(it.key()) || !it.value()) {
            if (it.value()) {
                m_host.removeTab(it.value());
            }
            it = m_tabs.erase(it);
        } else {
            ++it;
        }
    }
    for (const TmuxWindow& window : windows) {
        std::vector<int> fresh;
        for (const int id : window.layout.panes()) {
            if (m_panes.value(id)) {
                continue;
            }
            TerminalPane* pane = m_host.createPane();
            m_panes[id] = pane;
            fresh.push_back(id);
            pane->session()->setRepliesEnabled(false); // tmux answers the programs' questions
            pane->session()->start(std::make_unique<TmuxBackend>(this, id));
            connect(pane->terminal(), &TerminalWidget::gridSizeChanged, &m_sizeTimer, qOverload<>(&QTimer::start));
        }
        applySizes(window.layout, m_panes);
        TerminalTab* tab = m_tabs.value(window.id);
        if (!tab) {
            tab = m_host.addTab(m_panes.value(window.layout.panes().front()));
            m_tabs[window.id] = tab;
            connect(tab, &TerminalTab::splitterDragged, this, [this] {
                m_dragged = true;
                m_sizeTimer.start();
            });
        }
        arrange(window);
        tab->setCustomTitle(QString::fromStdString(window.name));
        for (const int id : fresh) {
            load(id);
        }
    }
    m_syncing = false;
    m_sizeTimer.start();
}

void TmuxClient::load(int pane) {
    // What the pane shows already, then where the cursor is and which modes the program set.
    m_loading[pane] = true;
    const std::string target = " -t %" + std::to_string(pane);
    auto state = std::make_shared<std::vector<int>>();
    m_control.command("display-message -p" + target +
                          " \"#{cursor_x} #{cursor_y} #{alternate_on} #{keypad_cursor_flag} #{mouse_standard_flag} "
                          "#{mouse_button_flag} #{mouse_any_flag} #{mouse_sgr_flag} #{cursor_flag}\"",
                      [state](bool ok, const std::string& text) {
                          for (const QString& part : QString::fromStdString(text).simplified().split(QLatin1Char(' '))) {
                              if (ok) {
                                  state->push_back(part.toInt());
                              }
                          }
                      });
    m_control.command("capture-pane -p -e -S -5000" + target, [this, pane, state](bool ok, const std::string& text) {
        m_loading.remove(pane);
        TmuxBackend* backend = backendOf(m_panes.value(pane));
        if (!ok || !backend || state->size() < 9) {
            return;
        }
        const std::vector<int>& s = *state;
        std::string data = s[2] != 0 ? "\x1b[?1049h" : "";
        std::string_view rest = text;
        if (!rest.empty() && rest.back() == '\n') {
            rest.remove_suffix(1);
        }
        for (const char c : rest) {
            data += c == '\n' ? std::string("\r\n") : std::string(1, c);
        }
        data += "\x1b[m\x1b[" + std::to_string(s[1] + 1) + ";" + std::to_string(s[0] + 1) + "H";
        for (const auto& [index, mode] : {std::pair{3, "1"}, {4, "1000"}, {5, "1002"}, {6, "1003"}, {7, "1006"}}) {
            if (s[static_cast<std::size_t>(index)] != 0) {
                data += std::string("\x1b[?") + mode + "h";
            }
        }
        if (s[8] == 0) {
            data += "\x1b[?25l";
        }
        backend->deliver(data);
    });
}

void TmuxClient::arrange(const TmuxWindow& window) {
    TerminalTab* tab = m_tabs.value(window.id);
    const TerminalPane* first = m_panes.value(window.layout.panes().front());
    if (tab && first) {
        tab->arrange(arrangement(window.layout, m_panes, first->terminal()->cellSize(), m_frame));
    }
}

void TmuxClient::updateSize() {
    if (m_closed) {
        return;
    }
    // tmux has one size for this client, so the visible window counts.
    const std::vector<TmuxWindow> windows = m_control.windows();
    const auto window = std::find_if(windows.begin(), windows.end(), [this](const TmuxWindow& w) {
        const TerminalTab* tab = m_tabs.value(w.id);
        return tab && tab->isVisible();
    });
    if (window == windows.end()) {
        return;
    }
    const std::vector<int> ids = window->layout.panes();
    if (std::exchange(m_dragged, false)) {
        for (const int id : ids) {
            if (const TerminalPane* pane = m_panes.value(id)) {
                const QSize grid = pane->terminal()->fittingGrid();
                m_control.command("resize-pane -t %" + std::to_string(id) + " -x " + std::to_string(grid.width()) +
                                  " -y " + std::to_string(grid.height()));
            }
        }
        return; // the new layout follows
    }
    const TerminalPane* first = m_panes.value(ids.front());
    const TerminalTab* tab = m_tabs.value(window->id);
    if (!first || !tab) {
        return;
    }
    // What a pane needs besides its cells (scroll bar, margins).
    m_frame = first->size() - first->terminal()->viewport()->size();
    const QSize cell = first->terminal()->cellSize();
    // Computed from the whole tab, not from the panes: their sizes depend on tmux's answer.
    // tmux separates panes by one cell, which is not as wide as a handle and a frame. So each way across
    // the window has room for another number of cells, and the smallest one counts.
    const auto cells = [&](int pixels, int frame, int cellPixels, bool vertical) {
        int fitting = std::numeric_limits<int>::max();
        for (const int count : panesAcross(window->layout, vertical)) {
            fitting = std::min(fitting, (pixels - count * frame - (count - 1) * kHandle) / cellPixels + count - 1);
        }
        return fitting;
    };
    const QSize total = tab->size();
    const QSize size(cells(total.width(), m_frame.width(), cell.width(), false),
                     cells(total.height(), m_frame.height(), cell.height(), true));
    if (size.width() > 1 && size.height() > 1 && size != m_size) {
        m_size = size;
        m_control.command("refresh-client -C " + std::to_string(size.width()) + "x" + std::to_string(size.height()));
    }
    arrange(*window);
}

void TmuxClient::onExit(const QString& reason) {
    if (m_closed) {
        return;
    }
    // Still inside feed() here: the diversion ends by itself, the tabs go now.
    m_closed = true;
    m_sizeTimer.stop();
    for (const auto& pane : std::as_const(m_panes)) {
        if (TmuxBackend* backend = backendOf(pane)) {
            backend->release();
        }
    }
    const auto tabs = std::exchange(m_tabs, {});
    for (const auto& tab : tabs) {
        if (tab) {
            m_host.removeTab(tab);
        }
    }
    m_panes.clear();
    if (m_gateway) {
        QMetaObject::invokeMethod(
            m_gateway,
            [gateway = m_gateway, reason] {
                gateway->showNotice(reason.isEmpty() ? tr("[tmux ended]") : tr("[tmux ended: %1]").arg(reason));
            },
            Qt::QueuedConnection);
    }
    Q_EMIT finished();
}
