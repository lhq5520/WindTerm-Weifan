#pragma once

#include "SessionBackend.h"
#include "Triggers.h"

#include "wt/session/SessionLog.h"
#include "wt/terminal/Terminal.h"
#include "wt/transfer/Transfer.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>
#include <string_view>

// Connects a backend (local PTY or remote shell) to a terminal model on the Qt event loop.
// All methods must be called from the thread that owns the session.
class TerminalSession : public QObject {
    Q_OBJECT

public:
    // Local process options (see PtyBackend).
    struct Options {
        QString program; // empty: default shell
        QStringList arguments;
        QString workingDirectory;
        bool loginShell = false;
        QList<QPair<QString, QString>> environment;
        int rows = 24;
        int columns = 80;
    };

    explicit TerminalSession(QObject* parent = nullptr);
    ~TerminalSession() override;

    // Starts a local process.
    bool start(const Options& options);
    // Starts an arbitrary backend (takes ownership) with the terminal's current size.
    bool start(std::unique_ptr<SessionBackend> backend, int rows = 0, int columns = 0);
    QString errorString() const { return m_errorString; }

    wt::terminal::Terminal& terminal() { return m_terminal; }
    const wt::terminal::Terminal& terminal() const { return m_terminal; }
    SessionBackend* backend() const { return m_backend; }

    void sendBytes(std::string_view bytes);
    void sendText(const QString& text);
    // Input typed or pasted by the user (as opposed to terminal replies): also announced through
    // inputSent() for input broadcasting.
    void sendInput(std::string_view bytes);

    // Typed each time the backend connects, once the other side has shown something.
    void setLoginInput(const QByteArray& bytes) { m_loginInput = bytes; }

    // File transfer inside the session (X/Y/ZMODEM). Meanwhile the output belongs to the transfer
    // and typed input is ignored, except for Ctrl+C, which cancels.
    bool startTransfer(wt::transfer::Options options);
    // Stops a running transfer or declines one the other side offered.
    void cancelTransfer();
    const wt::transfer::Transfer* transfer() const { return m_transfer.get(); }
    bool isTransferring() const { return m_transfer != nullptr; }

    // Another protocol takes over the connection (tmux): `output` gets everything received and
    // returns how much of it was its own, which is less than all once it has ended. `input` gets
    // what the user types meanwhile.
    void setDiversion(std::function<std::size_t(std::string_view)> output, std::function<void(std::string_view)> input);
    bool isDiverted() const { return m_divertOutput != nullptr; }
    // Off: the terminal does not answer queries (somebody else does).
    void setRepliesEnabled(bool enabled) { m_repliesEnabled = enabled; }
    // The size is decided elsewhere; resize() is ignored from now on.
    void setFixedSize(int rows, int columns);

    // Session log (see wt::session::SessionLogger).
    bool startLog(const QString& path, wt::session::LogFormat format, bool timestamps, QString* error = nullptr);
    void stopLog();
    bool isLogging() const { return m_log.isOpen(); }
    QString logPath() const { return QString::fromStdString(m_log.path()); }

    // Notify / beep / send triggers (highlights are the view's business).
    void setTriggers(std::vector<CompiledTrigger> triggers) { m_triggers.setRules(std::move(triggers)); }
    TriggerRunner* triggers() { return &m_triggers; }
    // Resizes the terminal model and the backend (SIGWINCH / window-change request). Cell pixel
    // sizes are reported through the PTY window size and XTWINOPS; 0 means unknown.
    void resize(int rows, int columns, int cellPixelWidth = 0, int cellPixelHeight = 0);
    void terminate();
    // Re-establishes a dropped remote connection (no-op for local sessions).
    void reconnect();

    bool isRunning() const { return m_backend && m_backend->isRunning() && !m_finished; }
    bool hasFinished() const { return m_finished; }
    std::optional<int> exitCode() const { return m_exitCode; }

    // Writes informational text into the terminal (e.g. "[connection lost]"), on its own line.
    void showNotice(const QString& text);

Q_SIGNALS:
    void outputReceived();
    void titleChanged(const QString& title);
    void bell();
    void finished(int exitCode);
    // OSC 52 request (only emitted when clipboard writes are allowed).
    void clipboardWriteRequested(char target, const QString& text);
    void inputSent(const QByteArray& bytes);
    void loggingChanged(bool logging);
    // The other side started `sz` (it sends) or `rz` (it waits for files).
    void transferOffered(bool remoteSends);
    // `tmux -CC` was started. Install a diversion to take over; the rest of the output follows.
    void tmuxStarted();
    void transferProgress();
    void transferFinished(const QString& error, const QStringList& files);

private:
    void onData(const QByteArray& bytes);
    void onFinished(int exitCode);
    void showOutput(std::string_view data);
    void checkTransfer();

    wt::terminal::Terminal m_terminal;
    wt::session::SessionLogger m_log;
    TriggerRunner m_triggers;
    SessionBackend* m_backend = nullptr; // owned (child object)
    QString m_errorString;
    std::optional<int> m_exitCode;
    bool m_finished = false;
    int m_cellPixelWidth = 0;
    int m_cellPixelHeight = 0;
    QByteArray m_loginInput;
    QTimer m_loginTimer; // running: the login input is due
    bool m_loginPending = false;
    std::unique_ptr<wt::transfer::Transfer> m_transfer;
    wt::transfer::ZModemDetector m_transferDetector;
    bool m_transferOffered = false;
    std::function<std::size_t(std::string_view)> m_divertOutput;
    std::function<void(std::string_view)> m_divertInput;
    std::size_t m_tmuxMatched = 0; // of the sequence that starts control mode
    bool m_repliesEnabled = true;
    bool m_fixedSize = false;
    QTimer m_transferTimer;
};
