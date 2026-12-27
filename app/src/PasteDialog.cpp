#include "PasteDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

PasteDialog::PasteDialog(const QString& text, QWidget* parent)
    : QDialog(parent),
      m_editor(new QPlainTextEdit(this)),
      m_trim(new QCheckBox(tr("Remove blanks at the ends of lines and empty lines at the end"), this)),
      m_join(new QCheckBox(tr("Join the lines into one"), this)),
      m_dontAsk(new QCheckBox(tr("Do not ask again for text with several lines"), this)),
      m_summary(new QLabel(this)) {
    setWindowTitle(tr("Paste"));
    QString cleaned = text;
    cleaned.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
    m_editor->setPlainText(cleaned);
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Paste"));
    buttons->button(QDialogButtonBox::Ok)->setFocus();
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_editor, &QPlainTextEdit::textChanged, this, &PasteDialog::updateSummary);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_summary);
    layout->addWidget(m_editor, 1);
    layout->addWidget(m_trim);
    layout->addWidget(m_join);
    layout->addWidget(m_dontAsk);
    layout->addWidget(buttons);
    resize(560, 380);
    updateSummary();
}

void PasteDialog::updateSummary() {
    m_summary->setText(tr("%n line(s) will be sent to the terminal:", nullptr, m_editor->blockCount()));
}

QString PasteDialog::text() const {
    QString text = m_editor->toPlainText();
    if (m_trim->isChecked()) {
        static const QRegularExpression lineEnds(QStringLiteral("[ \\t]+$"), QRegularExpression::MultilineOption);
        text.remove(lineEnds);
        while (text.endsWith(QLatin1Char('\n'))) {
            text.chop(1);
        }
    }
    if (m_join->isChecked()) {
        static const QRegularExpression breaks(QStringLiteral("[ \\t]*\\n[ \\t]*"));
        text.replace(breaks, QStringLiteral(" "));
    }
    return text;
}

bool PasteDialog::dontAskAgain() const {
    return m_dontAsk->isChecked();
}
