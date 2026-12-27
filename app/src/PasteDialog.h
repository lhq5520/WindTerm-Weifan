#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QPlainTextEdit;

// Shows text before it is pasted: it can be edited, and problems with line ends, trailing blanks
// and control characters are fixed on request.
class PasteDialog : public QDialog {
    Q_OBJECT

public:
    explicit PasteDialog(const QString& text, QWidget* parent = nullptr);

    QString text() const; // with the chosen changes applied
    QPlainTextEdit* editor() const { return m_editor; }
    QCheckBox* joinLines() const { return m_join; }
    QCheckBox* trimLines() const { return m_trim; }
    // The caller should not ask again.
    bool dontAskAgain() const;

private:
    void updateSummary();

    QPlainTextEdit* m_editor;
    QCheckBox* m_trim;
    QCheckBox* m_join;
    QCheckBox* m_dontAsk;
    QLabel* m_summary;
};
