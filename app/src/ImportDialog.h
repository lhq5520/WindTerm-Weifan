#pragma once

#include "wt/session/Import.h"

#include <QDialog>

class AppContext;
class QLabel;
class QTreeWidget;

// Takes over sessions from OpenSSH, PuTTY, MobaXterm, Xshell and SecureCRT. Starts with what it finds
// in the usual places; more files can be added.
class ImportDialog : public QDialog {
    Q_OBJECT

public:
    explicit ImportDialog(AppContext* context, QWidget* parent = nullptr);

    void addFile(const QString& path);
    void addResult(const QString& source, wt::session::ImportResult result);
    // Reads ~/.ssh/config and PuTTY's sessions below `home`.
    void scan(const QString& home);
    // Adds the ticked sessions, and the jump hosts they need, to the session list.
    int importChecked();
    QTreeWidget* list() const { return m_list; }

private:
    AppContext* m_context; // outlives the (modal) dialog
    QTreeWidget* m_list;
    QLabel* m_warnings;
    QStringList m_warningTexts;
    std::vector<wt::session::SessionProfile> m_found; // in the order of the list
};
