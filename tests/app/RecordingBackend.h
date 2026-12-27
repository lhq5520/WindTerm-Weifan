#pragma once

#include "SessionBackend.h"
#include "TerminalPane.h"
#include "TerminalSession.h"

#include <memory>

// A session without a program: tests see what was sent and make up the output.
class RecordingBackend : public SessionBackend {
public:
    bool start(int, int, QString*) override {
        m_running = true;
        return true;
    }
    void write(std::string_view bytes) override { written.append(bytes.data(), static_cast<qsizetype>(bytes.size())); }
    void resize(int, int, int, int) override {}
    void terminate() override { m_running = false; }
    bool isRunning() const override { return m_running; }
    QString description() const override { return QStringLiteral("recording"); }
    void output(const QByteArray& bytes) { Q_EMIT dataReceived(bytes); }

    static RecordingBackend* attach(TerminalPane* pane) {
        auto backend = std::make_unique<RecordingBackend>();
        RecordingBackend* raw = backend.get();
        return pane->session()->start(std::move(backend)) ? raw : nullptr;
    }

    QByteArray written;

private:
    bool m_running = false;
};
