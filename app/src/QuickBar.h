#pragma once

#include "wt/session/Settings.h"

#include <QDialog>
#include <QToolBar>

#include <vector>

class QCheckBox;
class QLineEdit;
class QPlainTextEdit;
class QTreeWidget;

// Buttons for the quick commands of the settings.
class QuickBar : public QToolBar {
    Q_OBJECT

public:
    explicit QuickBar(QWidget* parent = nullptr);

    void setCommands(const std::vector<wt::session::QuickCommand>& commands);

    // The bytes a command sends.
    static QByteArray bytesFor(const wt::session::QuickCommand& command);

Q_SIGNALS:
    void commandTriggered(const QByteArray& bytes);
    void editRequested();
};

// Adds, changes, sorts and removes quick commands.
class QuickCommandsDialog : public QDialog {
    Q_OBJECT

public:
    explicit QuickCommandsDialog(std::vector<wt::session::QuickCommand> commands, QWidget* parent = nullptr);
    const std::vector<wt::session::QuickCommand>& commands() const { return m_commands; }

private:
    void reload(int current);
    void loadCurrent();
    void storeCurrent();
    int currentIndex() const;

    std::vector<wt::session::QuickCommand> m_commands;
    QTreeWidget* m_list;
    QLineEdit* m_name;
    QPlainTextEdit* m_text;
    QCheckBox* m_enter;
    bool m_loading = false;
};
