#pragma once

#include "wt/session/Settings.h"

#include <QWidget>

class AppContext;
class LocalFilesPanel;
class QAction;
class QButtonGroup;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;
class SessionPanel;

// The side bar: a rail with buttons for the pages at the left, the chosen page next to it.
class SideBar : public QWidget {
    Q_OBJECT

public:
    enum class Page { Sessions, Files, Tools, Macros };

    explicit SideBar(AppContext* context, QWidget* parent = nullptr);

    Page page() const;
    void setPage(Page page);
    QSize sizeHint() const override { return {310, 500}; }

    SessionPanel* sessions() const { return m_sessions; }
    QLineEdit* quickConnect() const { return m_address; }

    // The files page shows this computer, or the panel of a server.
    LocalFilesPanel* localFiles() const { return m_local; } // null until they are shown first
    LocalFilesPanel* ensureLocalFiles();
    void showLocalFiles();
    void showRemoteFiles(QWidget* panel); // null: explains that there is no server
    bool showsRemoteFiles() const;

    void addToolHeading(const QString& text);
    void addTool(QAction* action);
    void setMacros(const std::vector<wt::session::QuickCommand>& commands);
    void addMacroAction(QAction* action);
    QTreeWidget* macros() const { return m_macros; }

Q_SIGNALS:
    void pageChanged(SideBar::Page page);
    void connectRequested(const QString& address);
    // The user chose what the files page shows.
    void remoteFilesRequested(bool remote);
    void localFilesCreated(LocalFilesPanel* panel);
    void macroTriggered(int index);

private:
    QToolButton* addPage(Page page, const QIcon& icon, const QString& text, QWidget* content);
    QWidget* createFiles();
    QWidget* createTools();
    QWidget* createMacros();
    void showSource(bool remote);

    QButtonGroup* m_buttons;
    QStackedWidget* m_pages;
    QLineEdit* m_address;
    SessionPanel* m_sessions;
    QStackedWidget* m_files = nullptr;
    LocalFilesPanel* m_local = nullptr;
    QLabel* m_noServer = nullptr;
    QToolButton* m_localButton = nullptr;
    QToolButton* m_remoteButton = nullptr;
    QVBoxLayout* m_tools = nullptr;
    QTreeWidget* m_macros = nullptr;
    QLabel* m_noMacros = nullptr;
    QVBoxLayout* m_macroActions = nullptr;
    QVBoxLayout* m_rail = nullptr;
};
