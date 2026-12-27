#include "TerminalSession.h"

#include "PtyBackend.h"

#include "wt/terminal/TmuxControl.h"

#include <QImage>

#include <algorithm>
#include <cstring>

namespace {

// Login input waits for a pause in the output, or this long when nothing arrives at all.
constexpr int kLoginPauseMs = 250;
constexpr int kLoginSilenceMs = 3000;

// PNG images of the kitty graphics protocol, decoded with Qt (the terminal model has no image
// libraries). The model checked the size in the header already.
std::optional<wt::terminal::Bitmap> decodePng(std::string_view data) {
    QImage image;
    if (!image.loadFromData(reinterpret_cast<const uchar*>(data.data()), static_cast<int>(data.size()), "PNG")) {
        return std::nullopt;
    }
    image = image.convertToFormat(QImage::Format_ARGB32);
    wt::terminal::Bitmap bitmap;
    bitmap.width = image.width();
    bitmap.height = image.height();
    bitmap.pixels.resize(static_cast<std::size_t>(bitmap.width) * static_cast<std::size_t>(bitmap.height));
    for (int y = 0; y < bitmap.height; ++y) {
        std::memcpy(bitmap.pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(bitmap.width),
                    image.constScanLine(y), static_cast<std::size_t>(bitmap.width) * 4);
    }
    return bitmap;
}

} // namespace

TerminalSession::TerminalSession(QObject* parent) : QObject(parent), m_terminal(24, 80) {
    m_terminal.setResponseHandler([this](std::string_view bytes) {
        if (m_repliesEnabled) {
            sendBytes(bytes);
        }
    });
    m_terminal.setPngDecoder(&decodePng);
    m_terminal.setTitleHandler(
        [this](const std::string& title) { Q_EMIT titleChanged(QString::fromStdString(title)); });
    m_terminal.setBellHandler([this] { Q_EMIT bell(); });
    m_terminal.setClipboardHandler([this](char target, const std::string& text) {
        Q_EMIT clipboardWriteRequested(target, QString::fromStdString(text));
    });
    m_loginTimer.setSingleShot(true);
    connect(&m_loginTimer, &QTimer::timeout, this, [this] {
        if (m_loginPending) {
            m_loginPending = false;
            sendBytes({m_loginInput.constData(), static_cast<std::size_t>(m_loginInput.size())});
        }
    });
    m_transferTimer.setSingleShot(true);
    connect(&m_transferTimer, &QTimer::timeout, this, [this] {
        if (m_transfer) {
            m_transfer->timeout();
            checkTransfer();
        }
    });
    connect(&m_triggers, &TriggerRunner::sendRequested, this,
            [this](const QByteArray& bytes) { sendBytes(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size()))); });
}

TerminalSession::~TerminalSession() {
    terminate();
    delete m_backend; // before QObject deletes children, so no signal reaches a half-destroyed session
    m_backend = nullptr;
}

bool TerminalSession::start(const Options& options) {
    PtyBackend::Options ptyOptions;
    ptyOptions.program = options.program;
    ptyOptions.arguments = options.arguments;
    ptyOptions.workingDirectory = options.workingDirectory;
    ptyOptions.loginShell = options.loginShell;
    ptyOptions.environment = options.environment;
    return start(std::make_unique<PtyBackend>(ptyOptions), options.rows, options.columns);
}

bool TerminalSession::start(std::unique_ptr<SessionBackend> backend, int rows, int columns) {
    if (m_backend) {
        m_errorString = tr("Session already started");
        return false;
    }
    if (rows > 0 && columns > 0) {
        m_terminal.resize(rows, columns);
    }
    backend->setParent(this);
    SessionBackend* raw = backend.release();
    connect(raw, &SessionBackend::dataReceived, this, &TerminalSession::onData);
    connect(raw, &SessionBackend::finished, this, &TerminalSession::onFinished);
    connect(raw, &SessionBackend::connected, this, [this] {
        m_loginPending = !m_loginInput.isEmpty();
        if (m_loginPending) {
            m_loginTimer.start(kLoginSilenceMs);
        }
    });
    connect(raw, &SessionBackend::notice, this, &TerminalSession::showNotice);
    m_backend = raw;
    m_finished = false;
    m_exitCode.reset();
    QString error;
    if (!raw->start(m_terminal.rows(), m_terminal.columns(), &error)) {
        m_errorString = error;
        m_backend = nullptr;
        delete raw;
        return false;
    }
    return true;
}

void TerminalSession::onData(const QByteArray& bytes) {
    const std::string_view data(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    if (m_loginPending) { // wait until the greeting and the prompt are complete
        m_loginTimer.start(kLoginPauseMs);
    }
    if (m_divertOutput) {
        const auto divert = m_divertOutput; // it may remove itself
        const std::size_t used = divert(data);
        if (used < data.size()) {
            setDiversion({}, {});
            onData(bytes.mid(static_cast<qsizetype>(used)));
        }
        return;
    }
    if (m_transfer) {
        const std::size_t used = m_transfer->receive(data);
        const bool ended = m_transfer->finished();
        checkTransfer();
        if (ended && used < data.size()) {
            showOutput(data.substr(used));
        }
        return;
    }
    for (std::size_t i = 0; i < data.size(); ++i) {
        constexpr std::string_view kTmux = wt::terminal::TmuxControl::kStart;
        if (m_tmuxMatched == 0) {
            i = data.find(kTmux.front(), i);
            if (i == std::string_view::npos) {
                break;
            }
        }
        m_tmuxMatched = data[i] == kTmux[m_tmuxMatched] ? m_tmuxMatched + 1 : data[i] == kTmux.front() ? 1 : 0;
        if (m_tmuxMatched == kTmux.size()) {
            m_tmuxMatched = 0;
            const std::size_t end = i + 1;
            if (end >= kTmux.size()) {
                showOutput(data.substr(0, end - kTmux.size()));
            } else {
                m_terminal.feed("\x1b\\"); // the terminal saw the first part of it
            }
            Q_EMIT tmuxStarted();
            if (!m_divertOutput) {
                showOutput(end >= kTmux.size() ? data.substr(end - kTmux.size()) : data.substr(end));
            } else if (end < data.size()) {
                onData(bytes.mid(static_cast<qsizetype>(end)));
            }
            return;
        }
    }
    std::size_t offset = 0;
    const auto found = m_transferDetector.feed(data, offset);
    if (found == wt::transfer::ZModemDetector::Result::None) {
        if (m_transferOffered && data.find("\x18\x18\x18\x18\x18") != std::string_view::npos) {
            m_transferOffered = false; // the other side lost patience
            Q_EMIT transferFinished(tr("the other side gave up"), {});
        }
        showOutput(data);
        return;
    }
    showOutput(data.substr(0, offset)); // what follows is the first frame, sent again when we answer
    if (!m_transferOffered) {
        m_transferOffered = true;
        Q_EMIT transferOffered(found == wt::transfer::ZModemDetector::Result::RemoteSends);
    }
}

void TerminalSession::showOutput(std::string_view data) {
    m_terminal.feed(data);
    m_log.write(data);
    m_triggers.feed(data);
    Q_EMIT outputReceived();
}

void TerminalSession::setDiversion(std::function<std::size_t(std::string_view)> output,
                                   std::function<void(std::string_view)> input) {
    m_divertOutput = std::move(output);
    m_divertInput = std::move(input);
}

void TerminalSession::setFixedSize(int rows, int columns) {
    m_fixedSize = false;
    resize(rows, columns, m_cellPixelWidth, m_cellPixelHeight);
    m_fixedSize = true;
}

bool TerminalSession::startTransfer(wt::transfer::Options options) {
    if (!isRunning() || m_transfer) {
        return false;
    }
    m_transferOffered = false;
    m_transferDetector.reset();
    // Telnet and serial lines may act on control characters.
    options.escapeControls = options.escapeControls || !m_backend->isTransparent();
    m_transfer = wt::transfer::Transfer::create(
        options, {[this](std::string_view bytes) {
                      if (m_backend && !m_finished) {
                          m_backend->writeBinary(bytes);
                      }
                  },
                  [this] { Q_EMIT transferProgress(); }});
    Q_EMIT transferProgress();
    m_transfer->start();
    checkTransfer();
    return true;
}

void TerminalSession::checkTransfer() {
    if (!m_transfer->finished()) {
        m_transferTimer.start(m_transfer->timeoutMs());
        return;
    }
    m_transferTimer.stop();
    const auto done = std::move(m_transfer); // input and output go to the terminal again
    QStringList files;
    for (const std::string& file : done->completedFiles()) {
        files << QString::fromStdString(file);
    }
    Q_EMIT transferFinished(QString::fromStdString(done->error()), files);
}

void TerminalSession::cancelTransfer() {
    if (m_transfer) {
        m_transfer->cancel();
        checkTransfer();
    } else if (m_transferOffered) {
        m_transferOffered = false;
        if (m_backend && !m_finished) {
            m_backend->writeBinary(std::string(8, '\x18') + std::string(8, '\b'));
        }
    }
}

void TerminalSession::sendInput(std::string_view bytes) {
    if (!m_backend || m_finished || bytes.empty()) {
        return;
    }
    sendBytes(bytes);
    Q_EMIT inputSent(QByteArray(bytes.data(), static_cast<qsizetype>(bytes.size())));
}

bool TerminalSession::startLog(const QString& path, wt::session::LogFormat format, bool timestamps, QString* error) {
    if (const auto status = m_log.open(path.toStdString(), format, timestamps); !status) {
        if (error) {
            *error = QString::fromStdString(status.message());
        }
        Q_EMIT loggingChanged(false);
        return false;
    }
    Q_EMIT loggingChanged(true);
    return true;
}

void TerminalSession::stopLog() {
    if (m_log.isOpen()) {
        m_log.close();
        Q_EMIT loggingChanged(false);
    }
}

void TerminalSession::onFinished(int exitCode) {
    if (m_finished) {
        return;
    }
    m_finished = true;
    m_exitCode = exitCode;
    m_transferOffered = false;
    if (m_transfer) {
        cancelTransfer();
    }
    Q_EMIT outputReceived();
    Q_EMIT finished(exitCode);
}

void TerminalSession::sendBytes(std::string_view bytes) {
    if (!m_backend || m_finished || bytes.empty()) {
        return;
    }
    if (m_divertInput) {
        const auto divert = m_divertInput;
        divert(bytes);
        return;
    }
    if (m_transfer) {
        if (bytes == "\x03") {
            cancelTransfer();
        }
        return;
    }
    m_backend->write(bytes);
}

void TerminalSession::sendText(const QString& text) {
    sendBytes(text.toStdString());
}

void TerminalSession::showNotice(const QString& text) {
    // On a line of its own, dimmed, without disturbing the application's attributes for long.
    std::string bytes = m_terminal.cursor().column > 0 ? "\r\n" : "";
    bytes += "\x1b[0;2m" + text.toStdString() + "\x1b[0m\r\n";
    m_terminal.feed(bytes);
    m_log.note(text.toStdString());
    Q_EMIT outputReceived();
}

void TerminalSession::resize(int rows, int columns, int cellPixelWidth, int cellPixelHeight) {
    if (m_fixedSize) {
        return;
    }
    rows = std::clamp(rows, 1, 0xFFFF);
    columns = std::clamp(columns, 1, 0xFFFF);
    if (rows == m_terminal.rows() && columns == m_terminal.columns() && cellPixelWidth == m_cellPixelWidth &&
        cellPixelHeight == m_cellPixelHeight) {
        return;
    }
    m_cellPixelWidth = cellPixelWidth;
    m_cellPixelHeight = cellPixelHeight;
    m_terminal.setCellPixelSize(cellPixelWidth, cellPixelHeight);
    m_terminal.resize(rows, columns);
    if (m_backend && !m_finished) {
        m_backend->resize(rows, columns, columns * cellPixelWidth, rows * cellPixelHeight);
    }
    Q_EMIT outputReceived();
}

void TerminalSession::terminate() {
    if (!m_backend) {
        return;
    }
    m_backend->terminate();
    m_finished = true;
}

void TerminalSession::reconnect() {
    if (m_backend && m_backend->canReconnect()) {
        m_finished = false;
        m_exitCode.reset();
        m_backend->reconnect();
    }
}
