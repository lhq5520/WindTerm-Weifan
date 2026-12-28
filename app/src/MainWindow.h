#pragma once

#include "CommandPalette.h"
#include "CommandSender.h"
#include "TerminalSession.h"

#include "wt/session/Keymap.h"
#include "wt/session/SessionProfile.h"
#include "wt/session/Workspace.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

class LocalFilesPanel;
class TmuxClient;
class MonitorPanel;
class OutlinePanel;
class AppContext;
class QDockWidget;
class LockScreen;
class QLabel;
class QMenu;
class QuickBar;
class QToolBar;
class SessionPanel;
class SideBar;
class StartPage;
struct SshPlan;
class SshBackend;
class SftpPanel;
class QTabWidget;
class QToolButton;
class TerminalPane;
class TerminalTab;
class TerminalWidget;

// Top-level window: tabs of (split) terminal panes, menus and configurable shortcuts.
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    struct Options {
        TerminalSession::Options session; // the first tab's local shell
        bool holdOnExit = false;          // keep panes open after their program exits
        QString profileId;                // open this saved session instead of a local shell
    };

    // `context` may be null: the window then uses defaults and saves nothing.
    explicit MainWindow(Options options, AppContext* context = nullptr, QWidget* parent = nullptr);
    ~MainWindow() override;

    // Starts the first tab; on failure errorString() explains why.
    bool start();
    QString errorString() const { return m_errorString; }
    // Session restore: the window's geometry, tabs and split layouts with what each pane shows.
    wt::session::WindowState captureState() const;
    // Instead of start(): reopens the tabs of a saved window. False if there was nothing to open.
    bool restoreState(const wt::session::WindowState& state);
    // Opens the saved sessions marked to open with the application (unless they are open already).
    void openStartSessions();

    AppContext* context() const { return m_context; }
    QTabWidget* tabs() const { return m_tabs; }
    int tabCount() const;
    TerminalTab* currentTab() const;
    TerminalTab* tabAt(int index) const;
    TerminalPane* activePane() const;
    // Active pane's session / view (the first tab's before start()).
    TerminalSession* session() const;
    TerminalWidget* terminalWidget() const;
    QAction* action(wt::session::Action action) const { return m_actions.value(static_cast<int>(action)); }
    // The SFTP file browser (created on first use; null in builds without SSH).
    MonitorPanel* monitor() const { return m_monitor; }
    OutlinePanel* outline() const { return m_outline; }
    LocalFilesPanel* localFiles() const { return m_localFiles; }
    SftpPanel* fileBrowser() const { return m_fileBrowser; }
    static bool sshSupported();

public Q_SLOTS:
    TerminalPane* newTab();
    // Opens a saved session in a new tab (or splits the active pane when `split` is set).
    TerminalPane* openProfile(const wt::session::SessionProfile& profile);
    TerminalPane* splitActive(Qt::Orientation orientation);
    void closeActivePane();
    void closeTab(int index);
    void showSettings();
    void showSessionManager();
    void newSshSession();
    // Asks for a new session of `kind` (SSH, Telnet, serial, local) and opens it.
    void newSession(const wt::session::SessionProfile& profile);
    void importSessions();
    void sendFiles(TerminalPane* pane, const QStringList& files);
    void receiveFiles(TerminalPane* pane);
    void startTmux(TerminalPane* gateway);
    void abandonTmux();
    void setMonitorVisible(bool visible);
    void syncMonitor(); // watches the machine of the active session
    void setOutlineVisible(bool visible);
    void syncOutline();
    void showNetworkTools();
    void setLocalFilesVisible(bool visible);
    void insertPaths(TerminalPane* pane, const QStringList& files);
    static QString terminalDirectory(const TerminalPane* pane);
    // Lets the file panels show the directory of the active terminal.
    void followDirectory();
    void onFilesDropped(TerminalPane* pane, const QStringList& files);
    void reconnectActive();
    // Telnet BREAK / serial break condition on the active pane.
    void sendBreak();
    // Lists/edits the port forwards of the active SSH session.
    void showPortForwarding();
    // Starts/stops logging the active pane to a file.
    void setSessionLogging(bool enabled);
    // Shows/hides the SFTP browser for the active SSH pane.
    void setFileBrowserVisible(bool visible);
    void showCommandPalette();
    void showTabSearch();
    void setCommandSenderVisible(bool visible);
    void editQuickCommands();
    // Records what is typed in the active pane; stopping asks for a name and adds a quick command.
    void setMacroRecording(bool enabled);
    void searchOnline();
    void duplicateTab(int index);
    void renameTab(int index);
    void closeOtherTabs(int index);
    void closeTabsToRight(int index);
    // Hides everything but the terminal.
    void setFocusMode(bool enabled);
    void setFullScreen(bool enabled);
    void setLocalMode(bool enabled);
    // Covers the window until the password is typed. False if there is none and the user did not
    // choose one.
    bool lockScreen();

public:
    CommandPalette* palette() const { return m_palette; }
    CommandSender* commandSender() const { return m_sender; }
    QuickBar* quickBar() const { return m_quickBar; }
    QToolBar* toolBar() const { return m_toolBar; }
    SideBar* sideBar() const { return m_sideBar; }
    QDockWidget* sideDock() const { return m_sideDock; }
    SessionPanel* sessionPanel() const;
    StartPage* home() const { return m_home; }
    // Adds the home tab (if the settings want one) as the first; the program does this at start.
    void showHome(bool choose);
    // Opens what was typed ("user@host", see wt::session::profileFromAddress()). False if it is no address.
    bool quickConnect(const QString& address);
    // Arranges terminals in the current tab: those of other tabs come first, then new local shells.
    // `rows` = `columns` = 1 gives every other terminal a tab of its own.
    void setLayout(int rows, int columns);
    QMenu* createPopupMenu() override;
    LockScreen* lockScreenWidget() const;
    bool canLockScreen() const;
    void fillTabMenu(QMenu* menu, int index);
    // Typing in one pane goes to the others too: all panes of its tab, or of the window.
    enum class Broadcast { Off, Tab, All };
    void setBroadcast(Broadcast mode);
    Broadcast broadcast() const { return m_broadcast; }

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    TerminalPane* createPane();
    TerminalTab* addTab(TerminalPane* pane);
    bool startPaneLocal(TerminalPane* pane, const TerminalSession::Options& options);
    bool startPaneProfile(TerminalPane* pane, const wt::session::SessionProfile& profile);
    void createActions();
    void createMenus();
    void applyKeymap();
    void applySettings();
    void triggerAction(wt::session::Action action);
    void updateTitles();
    void onPaneFinished(TerminalPane* pane, int exitCode);
    void onBell(TerminalPane* pane);
    void rebuildSessionsMenu();
    void rebuildThemeMenu();
    void reportError(const QString& message);
    void syncFiles(); // the files page shows what belongs to the active terminal
    void syncPaneActions();
    void broadcastFrom(TerminalPane* source, const QByteArray& bytes);
    void onPaneStarted(TerminalPane* pane);
    void onTriggerNotification(TerminalPane* pane, const QString& title, const QString& message);
    QList<TerminalPane*> allPanes() const;
    void restoreNode(TerminalTab* tab, const wt::session::LayoutNode& node, TerminalPane* anchor);
    void updateSettings(const std::function<void(wt::session::Settings&)>& change);
    void applyWindowSettings();
    void createToolBar();
    void createSideBar();
    void applyChrome();
    bool filesShown() const;
    void setSideBarShown(bool shown);
    void showFiles(bool remote);
    void syncFileActions();
    void onSshConnected(TerminalPane* pane);
    void disconnectUnusedBrowsers();
    void updateStatus();
    void updateToolTips();
    void showPalette(QList<CommandPalette::Entry> entries, const QString& placeholder);
    void sendToTarget(const QByteArray& bytes, CommandSender::Target target);
    // Keeps a checkable action in step with a dock the user can close.
    void trackDock(QDockWidget* dock, wt::session::Action id);
    void showDock(QDockWidget* dock, wt::session::Action id, bool visible);
    void pasteInto(TerminalPane* pane, const QString& text, bool preview);
    void closeTabs(const QList<int>& indexes);
    bool confirmClosing(const QString& question);
    void updateTabIcon(int index);
    void contextMenuEntries(TerminalPane* pane, QMenu* menu);
    void syncLocalMode();
    void startPaneFromState(TerminalPane* pane, const wt::session::PaneState& state);

    Options m_options;
    AppContext* m_context; // outlives the window (or is owned by it, see the constructor)
    QTabWidget* m_tabs;
    QToolButton* m_newTab = nullptr;
    TerminalPane* m_firstPane = nullptr;
    QHash<int, QAction*> m_actions;
    QMenu* m_sessionsMenu = nullptr;
    QMenu* m_themeMenu = nullptr;
    QString m_errorString;
    SftpPanel* m_fileBrowser = nullptr; // the one of the active session
    QHash<QString, SftpPanel*> m_browsers; // by target
    QPointer<TerminalPane> m_filesPane; // the terminal the files page was synced with
    QLabel* m_broadcastLabel = nullptr;
    Broadcast m_broadcast = Broadcast::Off;
    bool m_closing = false;

    CommandPalette* m_palette = nullptr;
    QDockWidget* m_senderDock = nullptr;
    LocalFilesPanel* m_localFiles = nullptr;
    QDockWidget* m_monitorDock = nullptr;
    MonitorPanel* m_monitor = nullptr;
    QDockWidget* m_outlineDock = nullptr;
    OutlinePanel* m_outline = nullptr;
    QList<TmuxClient*> m_tmux; // children
    QTimer m_followTimer;
    QString m_followed; // the directory shown last, so that browsing elsewhere is not undone
    CommandSender* m_sender = nullptr;
    QuickBar* m_quickBar = nullptr;
    QToolBar* m_toolBar = nullptr;
    QDockWidget* m_sideDock = nullptr;
    SideBar* m_sideBar = nullptr;
    StartPage* m_home = nullptr;
    QLabel* m_statusLabel = nullptr;
    QPointer<LockScreen> m_lockScreen;
    QList<QPointer<QAction>> m_disabledByLock;
    QTimer m_idleTimer;
    std::optional<QByteArray> m_macro; // being recorded
    QPointer<TerminalPane> m_macroPane;
    bool m_focusMode = false;
    QList<QPointer<QWidget>> m_hiddenForFocus;
    QLabel* m_modeLabel = nullptr;
};
