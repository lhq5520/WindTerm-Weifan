#pragma once

#include "wt/session/SessionProfile.h"

#include <QWidget>

class AppContext;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

// The saved sessions in the side bar, by folder; a double click opens one.
class SessionPanel : public QWidget {
    Q_OBJECT

public:
    explicit SessionPanel(AppContext* context, QWidget* parent = nullptr);

    QTreeWidget* tree() const { return m_tree; }
    QLineEdit* filter() const { return m_filter; }
    QSize sizeHint() const override { return {230, 400}; }

    // Shows the sessions of `store` by folder, with their targets in the second column. The items
    // hold the session's id as Qt::UserRole, folders hold none.
    static void fill(QTreeWidget* tree, const wt::session::SessionStore& store);

Q_SIGNALS:
    void openRequested(const wt::session::SessionProfile& profile);
    void localShellRequested();
    void createRequested(const wt::session::SessionProfile& profile); // asks for the rest, then opens it
    void importRequested();
    void failed(const QString& message);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void reload();
    void applyFilter();
    void open(QTreeWidgetItem* item);
    void openFirstMatch();
    void showMenu(const QPoint& pos);
    void edit(const std::string& id);
    void remove(const std::string& id);
    void save();

    AppContext* m_context; // outlives the panel
    QLineEdit* m_filter;
    QTreeWidget* m_tree;
    QLabel* m_hint;
};
