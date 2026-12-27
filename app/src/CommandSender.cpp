#include "CommandSender.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTextCursor>
#include <QVBoxLayout>

#include <algorithm>

CommandSender::CommandSender(QWidget* parent)
    : QWidget(parent),
      m_editor(new QPlainTextEdit(this)),
      m_target(new QComboBox(this)),
      m_interval(new QSpinBox(this)),
      m_repeat(new QSpinBox(this)),
      m_send(new QPushButton(tr("Send"), this)),
      m_status(new QLabel(this)) {
    m_editor->setObjectName(QStringLiteral("commandSenderText"));
    m_editor->setPlaceholderText(tr("Commands, one per line. Ctrl+Enter sends the selected lines or everything."));
    m_editor->installEventFilter(this);
    m_target->addItem(tr("Active pane"), static_cast<int>(Target::ActivePane));
    m_target->addItem(tr("All panes of the tab"), static_cast<int>(Target::Tab));
    m_target->addItem(tr("All tabs"), static_cast<int>(Target::AllTabs));
    m_interval->setRange(0, 3600000);
    m_interval->setSingleStep(100);
    m_interval->setSuffix(tr(" ms"));
    m_interval->setSpecialValueText(tr("no delay"));
    m_repeat->setRange(1, 100000);
    m_repeat->setSuffix(tr(" times"));
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("To:"), this));
    row->addWidget(m_target);
    row->addWidget(new QLabel(tr("Between lines:"), this));
    row->addWidget(m_interval);
    row->addWidget(m_repeat);
    row->addWidget(m_status, 1);
    row->addWidget(m_send);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(m_editor, 1);
    layout->addLayout(row);
    connect(m_send, &QPushButton::clicked, this, [this] { isSending() ? stop() : send(); });
    connect(&m_timer, &QTimer::timeout, this, &CommandSender::sendNext);
}

CommandSender::Target CommandSender::target() const {
    return static_cast<Target>(m_target->currentData().toInt());
}

void CommandSender::setTarget(Target target) {
    m_target->setCurrentIndex(m_target->findData(static_cast<int>(target)));
}

void CommandSender::setInterval(int milliseconds) {
    m_interval->setValue(milliseconds);
}

void CommandSender::setRepeat(int times) {
    m_repeat->setValue(times);
}

void CommandSender::send() {
    stop();
    QString text = m_editor->toPlainText();
    QTextCursor cursor = m_editor->textCursor();
    if (cursor.hasSelection()) { // whole lines
        const int end = cursor.selectionEnd();
        cursor.setPosition(cursor.selectionStart());
        cursor.movePosition(QTextCursor::StartOfBlock);
        cursor.setPosition(end, QTextCursor::KeepAnchor);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        text = cursor.selectedText();
        text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    }
    while (text.endsWith(QLatin1Char('\n'))) {
        text.chop(1);
    }
    if (text.isEmpty()) {
        return;
    }
    m_lines = text.split(QLatin1Char('\n'));
    m_next = 0;
    m_total = m_lines.size() * m_repeat->value();
    m_send->setText(tr("Stop"));
    // (A repeated command without delay still lets the window process events in between.)
    m_timer.start(m_interval->value());
    sendNext();
}

void CommandSender::stop() {
    m_timer.stop();
    m_send->setText(tr("Send"));
    m_status->clear();
}

void CommandSender::sendNext() {
    if (m_next >= m_total) {
        stop();
        return;
    }
    const QByteArray line = m_lines[m_next % m_lines.size()].toUtf8() + '\r';
    ++m_next;
    m_status->setText(tr("%1 of %2").arg(m_next).arg(m_total));
    if (m_next >= m_total) {
        stop();
    }
    Q_EMIT lineReady(line, target());
}

bool CommandSender::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_editor && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && (key->modifiers() & Qt::ControlModifier)) {
            send();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
