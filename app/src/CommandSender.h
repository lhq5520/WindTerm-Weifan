#pragma once

#include <QStringList>
#include <QTimer>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

// Editor for one or more command lines that are sent to the active pane, its tab or all tabs,
// optionally one line at a time and repeatedly.
class CommandSender : public QWidget {
    Q_OBJECT

public:
    enum class Target { ActivePane, Tab, AllTabs };

    explicit CommandSender(QWidget* parent = nullptr);

    QPlainTextEdit* editor() const { return m_editor; }
    Target target() const;
    void setTarget(Target target);
    void setInterval(int milliseconds);
    void setRepeat(int times);
    bool isSending() const { return m_timer.isActive(); }

    // Sends the selected lines, or everything.
    void send();
    void stop();

Q_SIGNALS:
    // One line including the Enter key at its end.
    void lineReady(const QByteArray& bytes, CommandSender::Target target);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void sendNext();

    QPlainTextEdit* m_editor;
    QComboBox* m_target;
    QSpinBox* m_interval;
    QSpinBox* m_repeat;
    QPushButton* m_send;
    QLabel* m_status;
    QTimer m_timer;
    QStringList m_lines;
    qsizetype m_next = 0;
    qsizetype m_total = 0;
};
