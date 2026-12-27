#pragma once

#include "TerminalSession.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

class QLabel;
class QProgressBar;
class QPushButton;

// Shown above a terminal while files are transferred inside the session: asks what to do when the
// other side starts `sz` or `rz`, then shows the progress.
class TransferBar : public QWidget {
    Q_OBJECT

public:
    explicit TransferBar(TerminalSession* session, QWidget* parent = nullptr);

    void setDownloadDirectory(const QString& directory) { m_directory = directory; }
    // Receive without asking.
    void setAutoReceive(bool enabled) { m_autoReceive = enabled; }
    // Files for the next request of the other side (after typing `rz`), instead of asking for them.
    void setPendingFiles(const QStringList& files) { m_pendingFiles = files; }
    void receiveTo(const QString& directory);
    void sendFiles(const QStringList& files);
    QString text() const;

private:
    void onOffered(bool remoteSends);
    void onProgress();
    void onFinished(const QString& error, const QStringList& files);
    void showButtons(bool first, bool second, const QString& closeText);

    TerminalSession* m_session; // sibling, outlives the bar
    QLabel* m_label;
    QProgressBar* m_progress;
    QPushButton* m_first;
    QPushButton* m_second;
    QPushButton* m_close;
    QString m_directory;
    bool m_autoReceive = false;
    bool m_remoteSends = false;
    bool m_done = false;
    QStringList m_pendingFiles;
    QStringList m_completed;
    QElapsedTimer m_clock;
    qint64 m_lastUpdate = 0;
    QTimer m_hide;
};
