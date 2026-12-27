#pragma once

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <cstdint>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;
class TerminalWidget;

// The commands run in the active terminal; a click goes to their output.
class OutlinePanel : public QWidget {
    Q_OBJECT

public:
    explicit OutlinePanel(QWidget* parent = nullptr);

    void setView(TerminalWidget* view); // null: nothing to show
    QTreeWidget* list() const { return m_list; }
    QLineEdit* filter() const { return m_filter; }

private:
    void refresh();
    void applyFilter();
    void open(QTreeWidgetItem* item);
    void showMenu(const QPoint& pos);

    QPointer<TerminalWidget> m_view;
    QLineEdit* m_filter;
    QTreeWidget* m_list;
    QTimer m_timer;
    std::uint64_t m_revision = 0;
};
