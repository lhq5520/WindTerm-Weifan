#pragma once

#include <QFrame>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

class QLineEdit;
class QListWidget;
class QListWidgetItem;

// A searchable list of things to do (commands, sessions, tabs, ...) shown on top of the window.
class CommandPalette : public QFrame {
    Q_OBJECT

public:
    struct Entry {
        QString title;
        QString detail; // shown behind the title: category, shortcut
        std::function<void()> run;
    };

    explicit CommandPalette(QWidget* parent);

    // Opens at the top of the parent window. Enter runs the chosen entry, Escape closes.
    void open(QList<Entry> entries, const QString& placeholder);

    void setFilter(const QString& text);
    QStringList visibleTitles() const;
    void runCurrent();

    // How well `text` matches what was typed: every character has to occur in order. Higher is
    // better (starts of words, runs of characters); nullopt if it does not match.
    static std::optional<int> score(const QString& typed, const QString& text);

Q_SIGNALS:
    void closed();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    void dismiss();

    QLineEdit* m_input;
    QListWidget* m_list;
    QList<Entry> m_entries;
};
