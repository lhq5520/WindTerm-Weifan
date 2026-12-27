#include "TransferBar.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QUrl>

#include <algorithm>

namespace {

// What libs/transfer reports (it has no translations of its own).
QString translatedError(const QString& error) {
    static const char* const kErrors[] = {
        QT_TRANSLATE_NOOP("TransferError", "cancelled"),
        QT_TRANSLATE_NOOP("TransferError", "cancelled by the other side"),
        QT_TRANSLATE_NOOP("TransferError", "no file to send"),
        QT_TRANSLATE_NOOP("TransferError", "the file could not be read"),
        QT_TRANSLATE_NOOP("TransferError", "the file could not be written"),
        QT_TRANSLATE_NOOP("TransferError", "the other side does not answer"),
        QT_TRANSLATE_NOOP("TransferError", "the other side ended the transfer"),
        QT_TRANSLATE_NOOP("TransferError", "the other side gave up"),
    };
    for (const char* known : kErrors) {
        if (error == QLatin1String(known)) {
            return QCoreApplication::translate("TransferError", known);
        }
    }
    return error;
}

} // namespace

TransferBar::TransferBar(TerminalSession* session, QWidget* parent)
    : QWidget(parent),
      m_session(session),
      m_label(new QLabel(this)),
      m_progress(new QProgressBar(this)),
      m_first(new QPushButton(this)),
      m_second(new QPushButton(this)),
      m_close(new QPushButton(this)) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 3, 6, 3);
    layout->addWidget(m_label, 1);
    layout->addWidget(m_progress, 1);
    layout->addWidget(m_first);
    layout->addWidget(m_second);
    layout->addWidget(m_close);
    m_label->setTextFormat(Qt::PlainText); // file names come from the other side
    m_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_label->setObjectName(QStringLiteral("transferText"));
    m_first->setObjectName(QStringLiteral("transferFirst"));
    m_second->setObjectName(QStringLiteral("transferSecond"));
    m_close->setObjectName(QStringLiteral("transferClose"));
    m_hide.setSingleShot(true);
    m_hide.setInterval(10000);
    connect(&m_hide, &QTimer::timeout, this, &QWidget::hide);
    connect(m_session, &TerminalSession::transferOffered, this, &TransferBar::onOffered);
    connect(m_session, &TerminalSession::transferProgress, this, &TransferBar::onProgress);
    connect(m_session, &TerminalSession::transferFinished, this, &TransferBar::onFinished);
    connect(m_first, &QPushButton::clicked, this, [this] {
        if (m_done) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_completed.value(0)).absolutePath()));
        } else if (m_remoteSends) {
            receiveTo(m_directory);
        } else {
            const QStringList files = QFileDialog::getOpenFileNames(this, tr("Files to Send"), QDir::homePath());
            if (!files.isEmpty()) {
                sendFiles(files);
            }
        }
    });
    connect(m_second, &QPushButton::clicked, this, [this] {
        const QString directory = QFileDialog::getExistingDirectory(this, tr("Save Files In"), m_directory);
        if (!directory.isEmpty()) {
            receiveTo(directory);
        }
    });
    connect(m_close, &QPushButton::clicked, this, [this] {
        if (!m_done) {
            m_session->cancelTransfer();
        }
        hide();
    });
    hide();
}

QString TransferBar::text() const {
    return m_label->text();
}

void TransferBar::showButtons(bool first, bool second, const QString& closeText) {
    m_first->setVisible(first);
    m_second->setVisible(second);
    m_close->setText(closeText);
}

void TransferBar::onOffered(bool remoteSends) {
    m_hide.stop();
    m_done = false;
    m_remoteSends = remoteSends;
    if (remoteSends && m_autoReceive) {
        receiveTo(m_directory);
        return;
    }
    if (!remoteSends && !m_pendingFiles.isEmpty()) {
        const QStringList files = std::exchange(m_pendingFiles, {});
        sendFiles(files);
        return;
    }
    m_progress->hide();
    m_label->setText(remoteSends ? tr("The other side wants to send files.") : tr("The other side waits for files."));
    m_first->setText(remoteSends ? tr("Save to %1").arg(QFileInfo(m_directory).fileName()) : tr("Choose Files..."));
    m_first->setToolTip(remoteSends ? m_directory : QString());
    m_second->setText(tr("Save In..."));
    showButtons(true, remoteSends, tr("Cancel"));
    show();
}

void TransferBar::receiveTo(const QString& directory) {
    wt::transfer::Options options;
    options.direction = wt::transfer::Direction::Receive;
    options.directory = directory.toStdString();
    m_session->startTransfer(std::move(options));
}

void TransferBar::sendFiles(const QStringList& files) {
    wt::transfer::Options options;
    options.direction = wt::transfer::Direction::Send;
    for (const QString& file : files) {
        options.files.push_back(file.toStdString());
    }
    m_session->startTransfer(std::move(options));
}

void TransferBar::onProgress() {
    const auto* transfer = m_session->transfer();
    if (!transfer) {
        return;
    }
    if (m_done || !m_clock.isValid() || isHidden() || m_close->text() != tr("Cancel") || m_first->isVisibleTo(this)) {
        m_done = false;
        m_hide.stop();
        m_clock.start();
        m_lastUpdate = -1000;
        showButtons(false, false, tr("Cancel"));
        m_progress->show();
        show();
    }
    const auto& p = transfer->progress();
    const bool complete = p.size > 0 && p.done >= p.size;
    if (!complete && m_clock.elapsed() - m_lastUpdate < 100) {
        return; // many small steps: painting must not slow the transfer down
    }
    m_lastUpdate = m_clock.elapsed();
    const QLocale locale;
    QString text = QString::fromStdString(p.file).isEmpty() ? tr("Waiting for the other side...") : QString::fromStdString(p.file);
    if (p.files > 1) {
        text += QStringLiteral(" (%1/%2)").arg(std::min(p.filesDone + 1, p.files)).arg(p.files);
    }
    if (p.done > 0) {
        text += QStringLiteral("  ") + locale.formattedDataSize(static_cast<qint64>(p.done));
    }
    if (p.size > 0) {
        text += QStringLiteral(" / ") + locale.formattedDataSize(static_cast<qint64>(p.size));
    }
    m_label->setText(text);
    m_progress->setRange(0, p.size > 0 ? 1000 : 0);
    m_progress->setValue(p.size > 0 ? static_cast<int>(p.done * 1000 / p.size) : 0);
}

void TransferBar::onFinished(const QString& error, const QStringList& files) {
    m_done = true;
    m_completed = files;
    m_pendingFiles.clear();
    m_clock.invalidate();
    m_progress->hide();
    const QString what = tr("%n file(s) transferred", nullptr, static_cast<int>(files.size()));
    m_label->setText(error.isEmpty() ? what : tr("Transfer ended: %1 (%2)").arg(translatedError(error), what));
    m_first->setText(tr("Show in Folder"));
    showButtons(!files.isEmpty(), false, tr("Close"));
    show();
    m_hide.start();
}
