#pragma once

#include "SessionBackend.h"
#include "TerminalSession.h"

#include "wt/terminal/TmuxControl.h"

#include <QHash>
#include <QPointer>
#include <QSize>
#include <QTimer>

#include <functional>
#include <memory>

class TerminalPane;
class TerminalTab;
class TmuxClient;

// One tmux pane as a session: tmux runs the program, this only carries input and output.
class TmuxBackend : public SessionBackend {
    Q_OBJECT

public:
    TmuxBackend(TmuxClient* client, int pane);
    ~TmuxBackend() override;

    bool start(int rows, int columns, QString* error) override;
    void write(std::string_view bytes) override;
    void resize(int, int, int, int) override {} // the layout decides
    void terminate() override;                  // the user closed the pane: tmux ends it, too
    bool isRunning() const override { return m_running; }
    QString description() const override;

    TmuxClient* client() const;
    int pane() const { return m_pane; }
    void deliver(std::string_view data);
    // tmux ended the pane or was detached; nothing is sent any more.
    void release() { m_running = false; }

private:
    QPointer<TmuxClient> m_client;
    int m_pane;
    bool m_running = false;
};

// Shows the windows of a tmux session (`tmux -CC` in some terminal) as tabs and its panes as
// splits.
class TmuxClient : public QObject {
    Q_OBJECT

public:
    struct Host {
        std::function<TerminalPane*()> createPane;
        std::function<TerminalTab*(TerminalPane*)> addTab;
        std::function<void(TerminalTab*)> removeTab;
    };

    // `gateway` is the session tmux was started in; its output goes to tmux until it exits.
    TmuxClient(TerminalSession* gateway, Host host, QObject* parent = nullptr);
    ~TmuxClient() override;

    void split(int pane, Qt::Orientation orientation);
    void newWindow();
    void detach();
    // Forgets the tabs without touching tmux (the application quits).
    void abandon();
    TerminalSession* gateway() const { return m_gateway; }
    int windowCount() const { return static_cast<int>(m_tabs.size()); }
    TerminalTab* tab(int window) const { return m_tabs.value(window); }

    static TmuxClient* of(const TerminalPane* pane);
    static int paneId(const TerminalPane* pane);

Q_SIGNALS:
    void finished();

private:
    friend class TmuxBackend;
    void sync(); // makes the tabs match tmux's windows
    void load(int pane);
    void arrange(const wt::terminal::TmuxWindow& window);
    void updateSize();
    void onExit(const QString& reason);

    wt::terminal::TmuxControl m_control;
    QPointer<TerminalSession> m_gateway;
    Host m_host;
    QHash<int, QPointer<TerminalTab>> m_tabs;   // by window
    QHash<int, QPointer<TerminalPane>> m_panes; // by pane
    QHash<int, bool> m_loading;                 // panes whose contents are on their way
    QTimer m_sizeTimer;
    QSize m_size; // in cells, as tmux knows it
    QSize m_frame{0, 0};
    bool m_dragged = false;
    bool m_closed = false;
    bool m_syncing = false;
};
