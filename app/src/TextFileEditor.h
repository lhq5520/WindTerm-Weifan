#pragma once

#include <QByteArray>
#include <QString>
#include <QWidget>

#include <optional>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

// A plain text editor window for one file. It does not know where the file lives: the owner loads
// the contents and stores what saveRequested() delivers.
class TextFileEditor : public QWidget {
    Q_OBJECT

public:
    static constexpr qint64 kMaxSize = 8 * 1024 * 1024;

    // Whether `contents` is UTF-8 text that survives editing unchanged.
    static bool canEdit(const QByteArray& contents);

    TextFileEditor(const QString& name, const QByteArray& contents, QWidget* parent = nullptr);

    QPlainTextEdit* editor() const { return m_editor; }
    // With the line endings (and the byte order mark) of the original.
    QByteArray contents() const;
    bool isModified() const;
    void save();
    // The answer to saveRequested(): empty if it worked.
    void saveFinished(const QString& error);

Q_SIGNALS:
    void saveRequested(const QByteArray& contents);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void find(bool forward);
    void updateState(const QString& message = {});

    QString m_name;
    QPlainTextEdit* m_editor;
    QLineEdit* m_find;
    QLabel* m_status;
    QPushButton* m_save;
    bool m_crlf = false;
    bool m_byteOrderMark = false;
    bool m_saving = false;
    bool m_closeWhenSaved = false;
    int m_savedRevision = 0;
};
