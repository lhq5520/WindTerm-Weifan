#include "TextFileEditor.h"

#include <QAction>
#include <QCloseEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStringDecoder>
#include <QTextBlock>
#include <QVBoxLayout>

bool TextFileEditor::canEdit(const QByteArray& contents) {
    if (contents.size() > kMaxSize || contents.contains('\0')) {
        return false;
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(contents);
    Q_UNUSED(text);
    if (decoder.hasError()) {
        return false;
    }
    // Mixed line endings would be lost.
    const auto lines = contents.count('\n');
    const auto windowsLines = contents.count("\r\n");
    return (windowsLines == 0 || windowsLines == lines) && contents.count('\r') == windowsLines;
}

TextFileEditor::TextFileEditor(const QString& name, const QByteArray& contents, QWidget* parent)
    : QWidget(parent, Qt::Window),
      m_name(name),
      m_editor(new QPlainTextEdit(this)),
      m_find(new QLineEdit(this)),
      m_status(new QLabel(this)),
      m_save(new QPushButton(tr("Save"), this)) {
    setAttribute(Qt::WA_DeleteOnClose);
    m_crlf = contents.contains("\r\n");
    m_byteOrderMark = contents.startsWith("\xEF\xBB\xBF");
    QString text = QString::fromUtf8(m_byteOrderMark ? contents.mid(3) : contents);
    text.remove(QLatin1Char('\r'));
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setTabStopDistance(m_editor->fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    m_editor->setPlainText(text);
    m_find->setPlaceholderText(tr("Find"));
    m_find->setClearButtonEnabled(true);
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_find, 1);
    bar->addWidget(m_status, 1);
    bar->addWidget(m_save);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_editor, 1);
    layout->addLayout(bar);
    connect(m_save, &QPushButton::clicked, this, &TextFileEditor::save);
    connect(m_editor->document(), &QTextDocument::modificationChanged, this, [this] { updateState(); });
    connect(m_editor, &QPlainTextEdit::cursorPositionChanged, this, [this] { updateState(); });
    connect(m_find, &QLineEdit::returnPressed, this, [this] { find(true); });
    auto shortcut = [this](const QKeySequence& keys, auto slot) {
        auto* action = new QAction(this);
        action->setShortcut(keys);
        addAction(action);
        connect(action, &QAction::triggered, this, slot);
    };
    shortcut(QKeySequence::Save, [this] { save(); });
    shortcut(QKeySequence::Close, [this] { close(); });
    shortcut(QKeySequence::FindNext, [this] { find(true); });
    shortcut(QKeySequence::FindPrevious, [this] { find(false); });
    shortcut(QKeySequence::Find, [this] {
        m_find->setFocus();
        m_find->selectAll();
    });
    updateState();
    m_editor->setFocus();
    resize(820, 600);
}

QByteArray TextFileEditor::contents() const {
    QString text = m_editor->toPlainText();
    if (m_crlf) {
        text.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    }
    return (m_byteOrderMark ? QByteArray("\xEF\xBB\xBF") : QByteArray()) + text.toUtf8();
}

bool TextFileEditor::isModified() const {
    return m_editor->document()->isModified();
}

void TextFileEditor::updateState(const QString& message) {
    setWindowTitle(QStringLiteral("%1[*]").arg(m_name));
    setWindowModified(isModified());
    m_save->setEnabled(isModified() && !m_saving);
    const QTextCursor cursor = m_editor->textCursor();
    m_status->setText(!message.isEmpty() ? message
                      : m_saving         ? tr("Saving...")
                                         : tr("Line %1, column %2").arg(cursor.blockNumber() + 1).arg(cursor.positionInBlock() + 1));
}

void TextFileEditor::save() {
    if (m_saving || !isModified()) {
        return;
    }
    m_saving = true;
    m_savedRevision = m_editor->document()->revision();
    updateState();
    Q_EMIT saveRequested(contents());
}

void TextFileEditor::saveFinished(const QString& error) {
    m_saving = false;
    const bool closing = std::exchange(m_closeWhenSaved, false);
    if (!error.isEmpty()) {
        updateState(tr("Not saved: %1").arg(error));
        return;
    }
    // Text typed meanwhile is still unsaved.
    if (m_editor->document()->revision() == m_savedRevision) {
        m_editor->document()->setModified(false);
    }
    updateState(tr("Saved"));
    if (closing && !isModified()) {
        close();
    }
}

void TextFileEditor::find(bool forward) {
    const QString text = m_find->text();
    if (text.isEmpty()) {
        return;
    }
    const auto flags = forward ? QTextDocument::FindFlags() : QTextDocument::FindBackward;
    if (!m_editor->find(text, flags)) { // start over from the other end
        QTextCursor cursor = m_editor->textCursor();
        const QTextCursor before = cursor;
        cursor.movePosition(forward ? QTextCursor::Start : QTextCursor::End);
        m_editor->setTextCursor(cursor);
        if (!m_editor->find(text, flags)) {
            m_editor->setTextCursor(before);
            updateState(tr("Not found"));
        }
    }
}

void TextFileEditor::closeEvent(QCloseEvent* event) {
    if (!isModified() && !m_saving) {
        event->accept();
        return;
    }
    if (m_saving) {
        m_closeWhenSaved = true;
        event->ignore();
        return;
    }
    const auto answer = QMessageBox::question(this, m_name, tr("Save the changes to \"%1\"?").arg(m_name),
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer == QMessageBox::Save) {
        m_closeWhenSaved = true;
        save();
        event->ignore();
    } else if (answer == QMessageBox::Discard) {
        event->accept();
    } else {
        event->ignore();
    }
}
