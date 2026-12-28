#pragma once

#include "wt/session/Workspace.h"

#include <QColor>
#include <QList>
#include <QPointer>
#include <QWidget>

#include <vector>

class QSplitter;
class TerminalPane;

// A tab holding one or more panes arranged in nested splitters.
class TerminalTab : public QWidget {
    Q_OBJECT

public:
    explicit TerminalTab(TerminalPane* first, QWidget* parent = nullptr);

    // Panes in visual order (depth-first, left-to-right / top-to-bottom).
    QList<TerminalPane*> panes() const;
    int paneCount() const { return static_cast<int>(panes().size()); }
    TerminalPane* activePane() const;
    void setActivePane(TerminalPane* pane);

    // Places `newPane` next to `target` (right of it for Qt::Horizontal, below for Qt::Vertical),
    // splitting the space evenly, and focuses it.
    void split(TerminalPane* target, Qt::Orientation orientation, TerminalPane* newPane);
    // Removes and deletes a pane; collapses splitters left with a single child. Emits empty()
    // when the last pane goes.
    void closePane(TerminalPane* pane);
    // Like closePane(), but the pane lives on without a parent, for another tab.
    void takePane(TerminalPane* pane);
    // Rebuilds the splits. Panes that are not part of it are deleted, new ones are taken over.
    struct Arrangement {
        TerminalPane* pane = nullptr; // for a leaf
        bool vertical = false;
        std::vector<Arrangement> children;
        std::vector<int> sizes; // in pixels; left over space is shared
    };
    void arrange(const Arrangement& arrangement);
    // Moves the focus to the next/previous pane (wrapping around).
    void focusNextPane(bool forward);

    QString title() const;
    // A title given by the user (empty: the active pane's) and a colour to tell tabs apart.
    void setCustomTitle(const QString& title);
    QString customTitle() const { return m_customTitle; }
    void setColor(const QColor& color);
    QColor color() const { return m_color; }
    // The split layout with what every pane shows (session restore).
    wt::session::LayoutNode captureLayout() const;

Q_SIGNALS:
    void empty();
    void splitterDragged(); // by the user, in an arrange()d tab
    void activePaneChanged(TerminalPane* pane);
    void titleChanged();

private:
    void adopt(TerminalPane* pane);
    QWidget* build(const Arrangement& arrangement);
    void collectPanes(QWidget* widget, QList<TerminalPane*>& out) const;

    QWidget* m_root = nullptr; // a TerminalPane or a QSplitter
    QPointer<TerminalPane> m_active;
    QString m_customTitle;
    QColor m_color;
};
