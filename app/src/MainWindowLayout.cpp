// What surrounds the terminals: tool bar, side bar with sessions and files, home tab, and the
// arrangement of terminals in a tab.

#include "AppContext.h"
#include "Chrome.h"
#include "Icons.h"
#include "LocalFilesPanel.h"
#include "MainWindow.h"
#include "QuickBar.h"
#include "SessionPanel.h"
#include "SideBar.h"
#include "StartPage.h"
#include "TerminalPane.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "TmuxClient.h"
#ifdef WT_HAVE_SSH
#include "ssh/SftpPanel.h"
#include "ssh/SshBackend.h"
#endif

#include "wt/session/Address.h"

#include <QDir>
#include <QDockWidget>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>

#include <algorithm>

using Icons::Glyph;
using wt::session::Action;

// ---------------------------------------------------------------------------------------------
// Tool bar

void MainWindow::createToolBar() {
    m_toolBar = new QToolBar(tr("Tool Bar"), this);
    m_toolBar->setObjectName(QStringLiteral("ToolBar"));
    m_toolBar->setMovable(false);
    m_toolBar->setIconSize(QSize(30, 30));
    m_toolBar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    addToolBar(Qt::TopToolBarArea, m_toolBar);
    const auto add = [this](Action id, Glyph glyph, QRgb color, const QString& label) {
        QAction* item = action(id);
        item->setIcon(Icons::tile(glyph, QColor::fromRgb(color)));
        item->setIconText(label);
        m_toolBar->addAction(item);
        return qobject_cast<QToolButton*>(m_toolBar->widgetForAction(item));
    };
    // (What is only in the side bar gets an icon as well.)
    const std::pair<Action, std::pair<Glyph, QRgb>> others[] = {
        {Action::SendFile, {Glyph::Upload, 0x35A06A}},        {Action::ReceiveFile, {Glyph::Download, 0x3582DB}},
        {Action::ToggleSessionLog, {Glyph::Log, 0x7A8699}},   {Action::CommandOutline, {Glyph::LocalFiles, 0x8E63CE}},
        {Action::LockScreen, {Glyph::Lock, 0xC9554F}},        {Action::ImportSessions, {Glyph::Import, 0x8E63CE}},
        {Action::RecordMacro, {Glyph::Macro, 0xD0453F}},      {Action::CommandSender, {Glyph::Send, 0x2FA5A0}},
        {Action::LayoutSingle, {Glyph::Single, 0x5C6BC0}},    {Action::LayoutColumns, {Glyph::SplitRight, 0x5C6BC0}},
        {Action::LayoutRows, {Glyph::SplitDown, 0x5C6BC0}},   {Action::LayoutGrid, {Glyph::Layout, 0x5C6BC0}},
        {Action::QuickBar, {Glyph::Macro, 0x7A8699}},         {Action::BroadcastToAll, {Glyph::Broadcast, 0xC9554F}},
    };
    for (const auto& [id, look] : others) {
        const bool inMenu = id == Action::LayoutSingle || id == Action::LayoutColumns || id == Action::LayoutRows ||
                            id == Action::LayoutGrid;
        const QColor color = QColor::fromRgb(look.second);
        action(id)->setIcon(inMenu ? Icons::icon(look.first, color) : Icons::tile(look.first, color));
    }

    QToolButton* session = add(Action::NewSshSession, Glyph::NewSession, 0x3582DB, tr("Session"));
    auto* kinds = new QMenu(session);
    for (const Action id : {Action::NewSshSession, Action::NewTelnetSession, Action::NewTcpSession,
                            Action::NewSerialSession, Action::ImportSessions, Action::SessionManager}) {
        kinds->addAction(action(id));
    }
    session->setMenu(kinds);
    session->setPopupMode(QToolButton::DelayedPopup);
    m_newTab->setIcon(Icons::icon(Glyph::Plus));
    m_newTab->setToolTip(tr("Open a terminal; press longer for other sessions"));
    m_newTab->setMenu(kinds);
    m_newTab->setPopupMode(QToolButton::DelayedPopup);
    connect(m_newTab, &QToolButton::clicked, action(Action::NewTab), &QAction::trigger);
    add(Action::NewTab, Glyph::Terminal, 0x43A057, tr("Terminal"));
    add(Action::Reconnect, Glyph::Reconnect, 0x2FA5A0, tr("Reconnect"));
    m_toolBar->addSeparator();
    add(Action::ToggleFileBrowser, Glyph::RemoteFiles, 0xDB952A, tr("Server Files"));
    add(Action::LocalFiles, Glyph::LocalFiles, 0xC98A3A, tr("Local Files"));
    m_toolBar->addSeparator();
    auto* layout = new QToolButton(m_toolBar);
    layout->setObjectName(QStringLiteral("layoutButton"));
    layout->setIcon(Icons::tile(Glyph::Layout, QColor(0x5C, 0x6B, 0xC0)));
    layout->setText(tr("Layout"));
    layout->setToolTip(tr("Show several terminals at once"));
    layout->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    layout->setPopupMode(QToolButton::InstantPopup);
    auto* layouts = new QMenu(layout);
    for (const Action id : {Action::LayoutSingle, Action::LayoutColumns, Action::LayoutRows, Action::LayoutGrid}) {
        layouts->addAction(action(id));
    }
    layouts->addSeparator();
    layouts->addAction(action(Action::SplitRight));
    layouts->addAction(action(Action::SplitDown));
    layouts->addSeparator();
    for (const Action id : {Action::SessionPanel, Action::ToolBar, Action::QuickBar, Action::FocusMode}) {
        layouts->addAction(action(id));
    }
    layout->setMenu(layouts);
    m_toolBar->addWidget(layout);
    add(Action::BroadcastToTab, Glyph::Broadcast, 0xC9554F, tr("Broadcast"));
    add(Action::RemoteMonitor, Glyph::Monitor, 0x35A06A, tr("Monitor"));
    add(Action::PortForwarding, Glyph::Tunnel, 0x8E63CE, tr("Tunnels"));
    add(Action::NetworkTools, Glyph::Tools, 0x7A8699, tr("Network"));
    add(Action::Find, Glyph::Find, 0x7A8699, tr("Find"));
    auto* space = new QWidget(m_toolBar);
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_toolBar->addWidget(space);
    add(Action::CommandPalette, Glyph::Palette, 0x5C6BC0, tr("Commands"));
    add(Action::Settings, Glyph::Settings, 0x5F6B7A, tr("Settings"));
    for (const auto& info : wt::session::allActions()) {
        action(info.action)->setIconVisibleInMenu(false);
    }
    for (const Action id : {Action::LayoutSingle, Action::LayoutColumns, Action::LayoutRows, Action::LayoutGrid}) {
        action(id)->setIconVisibleInMenu(true);
    }
}

void MainWindow::updateToolTips() {
    for (QAction* item : m_toolBar->actions()) {
        if (!item->text().isEmpty()) {
            QString text = item->text();
            text.remove(QStringLiteral("..."));
            const QString keys = item->shortcut().toString(QKeySequence::NativeText);
            item->setToolTip(keys.isEmpty() ? text : QStringLiteral("%1 (%2)").arg(text, keys));
        }
    }
}

QMenu* MainWindow::createPopupMenu() {
    // The own actions rather than Qt's: they are saved with the settings.
    auto* menu = new QMenu(this);
    for (const Action id : {Action::SessionPanel, Action::ToolBar, Action::QuickBar, Action::CommandSender,
                            Action::LocalFiles, Action::ToggleFileBrowser, Action::RemoteMonitor,
                            Action::CommandOutline}) {
        menu->addAction(action(id));
    }
    return menu;
}

void MainWindow::applyChrome() {
    if (!m_sideBar) {
        return; // still being constructed
    }
    for (QWidget* part : {static_cast<QWidget*>(m_toolBar), static_cast<QWidget*>(m_tabs->tabBar()), static_cast<QWidget*>(m_newTab),
                          static_cast<QWidget*>(m_sideBar), static_cast<QWidget*>(statusBar()),
                          static_cast<QWidget*>(m_home)}) {
        Chrome::apply(part);
    }
}

void MainWindow::updateStatus() {
    if (!m_statusLabel) {
        m_statusLabel = new QLabel(this);
        m_statusLabel->setObjectName(QStringLiteral("sessionStatus"));
        statusBar()->addPermanentWidget(m_statusLabel);
    }
    const TerminalPane* pane = activePane();
    if (!pane) {
        m_statusLabel->clear();
        return;
    }
    const auto* profile = pane->profile();
    const auto* backend = pane->session()->backend();
    const QString what = profile ? QString::fromStdString(profile->target()) : tr("Local shell");
    const auto& terminal = pane->session()->terminal();
    m_statusLabel->setText(QStringLiteral("%1   ·   %2 × %3")
                               .arg(what.isEmpty() && backend ? backend->description() : what)
                               .arg(terminal.columns())
                               .arg(terminal.rows()));
}

// ---------------------------------------------------------------------------------------------
// Side bar

SessionPanel* MainWindow::sessionPanel() const {
    return m_sideBar ? m_sideBar->sessions() : nullptr;
}

void MainWindow::createSideBar() {
    m_sideDock = new QDockWidget(tr("Side Bar"), this);
    m_sideDock->setObjectName(QStringLiteral("SideDock"));
    m_sideDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    m_sideDock->setTitleBarWidget(new QWidget(m_sideDock)); // none
    m_sideBar = new SideBar(m_context, m_sideDock);
    m_sideDock->setWidget(m_sideBar);
    addDockWidget(Qt::LeftDockWidgetArea, m_sideDock);

    SessionPanel* sessions = m_sideBar->sessions();
    connect(sessions, &SessionPanel::openRequested, this, &MainWindow::openProfile);
    connect(sessions, &SessionPanel::localShellRequested, this, &MainWindow::newTab);
    connect(sessions, &SessionPanel::createRequested, this, &MainWindow::newSession);
    connect(sessions, &SessionPanel::importRequested, this, &MainWindow::importSessions);
    connect(sessions, &SessionPanel::failed, this, &MainWindow::reportError);
    connect(m_sideBar, &SideBar::connectRequested, this, [this](const QString& address) {
        if (quickConnect(address)) {
            m_sideBar->quickConnect()->clear();
        }
    });
    connect(m_sideBar, &SideBar::macroTriggered, this, [this](int index) {
        const auto& commands = m_context->settings().window.quickCommands;
        if (index >= 0 && static_cast<std::size_t>(index) < commands.size()) {
            sendToTarget(QuickBar::bytesFor(commands[static_cast<std::size_t>(index)]),
                         CommandSender::Target::ActivePane);
        }
    });
    connect(m_sideBar, &SideBar::remoteFilesRequested, this, &MainWindow::showFiles);
    connect(m_sideBar, &SideBar::pageChanged, this, &MainWindow::syncFiles);
    connect(m_sideBar, &SideBar::localFilesCreated, this, [this](LocalFilesPanel* files) {
        m_localFiles = files;
        connect(files, &LocalFilesPanel::errorOccurred, this,
                [this](const QString& message) { statusBar()->showMessage(message, 8000); });
        connect(files, &LocalFilesPanel::insertRequested, this, [this](const QStringList& paths) {
            if (TerminalPane* pane = activePane()) {
                insertPaths(pane, paths);
            }
        });
        connect(files, &LocalFilesPanel::terminalRequested, this, [this](const QString& directory) {
            TerminalPane* pane = createPane();
            addTab(pane);
            TerminalSession::Options options;
            options.workingDirectory = directory;
#ifdef Q_OS_MACOS
            options.loginShell = true;
#endif
            if (!startPaneLocal(pane, options)) {
                reportError(m_errorString);
            }
        });
#ifdef WT_HAVE_SSH
        connect(files, &LocalFilesPanel::menuAboutToShow, this,
                [this] { m_localFiles->setUploadEnabled(m_fileBrowser && m_fileBrowser->isConnected()); });
        connect(files, &LocalFilesPanel::uploadRequested, this, [this](const QStringList& paths) {
            if (m_fileBrowser && m_fileBrowser->isConnected()) {
                m_fileBrowser->uploadFiles(paths);
            }
        });
#endif
    });

    m_sideBar->addToolHeading(tr("Server"));
    for (const Action id : {Action::RemoteMonitor, Action::PortForwarding, Action::NetworkTools}) {
        m_sideBar->addTool(action(id));
    }
    m_sideBar->addToolHeading(tr("Files"));
    for (const Action id : {Action::SendFile, Action::ReceiveFile}) {
        m_sideBar->addTool(action(id));
    }
    m_sideBar->addToolHeading(tr("Terminal"));
    for (const Action id : {Action::BroadcastToTab, Action::BroadcastToAll, Action::CommandSender,
                            Action::CommandOutline, Action::ToggleSessionLog, Action::LockScreen}) {
        m_sideBar->addTool(action(id));
    }
    m_sideBar->addMacroAction(action(Action::RecordMacro));
    m_sideBar->addMacroAction(action(Action::QuickBar));
    auto* edit = new QAction(Icons::icon(Glyph::Settings, QColor(0x7A, 0x86, 0x99)), tr("Edit Quick Commands..."), this);
    connect(edit, &QAction::triggered, this, &MainWindow::editQuickCommands);
    m_sideBar->addMacroAction(edit);
}

void MainWindow::setSideBarShown(bool shown) {
    if (m_context->settings().window.sessionPanel != shown) {
        updateSettings([shown](wt::session::Settings& s) { s.window.sessionPanel = shown; });
    }
}

// ---------------------------------------------------------------------------------------------
// The files page

bool MainWindow::filesShown() const {
    return m_sideDock && !m_sideDock->isHidden() && m_sideBar->page() == SideBar::Page::Files;
}

void MainWindow::syncFileActions() {
    const bool shown = filesShown();
    const bool remote = m_sideBar->showsRemoteFiles();
    const std::pair<Action, bool> states[] = {{Action::LocalFiles, shown && !remote},
                                              {Action::ToggleFileBrowser, shown && remote}};
    for (const auto& [id, on] : states) {
        const QSignalBlocker blocker(action(id));
        action(id)->setChecked(on);
    }
    // (The buttons listen to a signal that was blocked.)
    m_toolBar->update();
    for (const Action id : {Action::LocalFiles, Action::ToggleFileBrowser}) {
        if (auto* button = qobject_cast<QToolButton*>(m_toolBar->widgetForAction(action(id)))) {
            button->setChecked(action(id)->isChecked());
        }
    }
}

void MainWindow::setLocalFilesVisible(bool visible) {
    if (!visible) {
        if (filesShown()) {
            m_sideBar->setPage(SideBar::Page::Sessions);
        }
        syncFileActions();
        return;
    }
    setSideBarShown(true);
    m_filesPane = activePane();
    m_sideBar->showLocalFiles();
    m_sideBar->setPage(SideBar::Page::Files);
    showFiles(false);
}

void MainWindow::setFileBrowserVisible(bool visible) {
    if (!visible || !sshSupported()) {
        setLocalFilesVisible(false);
        return;
    }
    setSideBarShown(true);
    m_filesPane = activePane();
    m_sideBar->showRemoteFiles(nullptr);
    m_sideBar->setPage(SideBar::Page::Files);
    showFiles(true);
}

void MainWindow::showFiles(bool remote) {
    if (m_closing || !m_sideBar) {
        return;
    }
    if (!remote) {
        m_sideBar->showLocalFiles();
        syncFileActions();
        if (filesShown()) {
            m_followed.clear();
            followDirectory();
        }
        return;
    }
#ifdef WT_HAVE_SSH
    TerminalPane* pane = activePane();
    auto* backend = pane ? qobject_cast<SshBackend*>(pane->session()->backend()) : nullptr;
    if (!backend || backend->state() != SshBackend::State::Connected) {
        m_sideBar->showRemoteFiles(nullptr);
        syncFileActions();
        return;
    }
    const SshPlan plan = backend->currentPlan();
    SftpPanel*& browser = m_browsers[plan.description];
    if (!browser) {
        browser = new SftpPanel(m_sideBar);
        connect(browser, &SftpPanel::connectedTo, this, &MainWindow::followDirectory);
        connect(browser, &SftpPanel::followChanged, this, &MainWindow::followDirectory);
        connect(browser, &SftpPanel::operationFinished, this, [this](bool ok, const QString& message) {
            if (!ok && !message.isEmpty()) {
                statusBar()->showMessage(tr("File browser: %1").arg(message), 8000);
            }
        });
    }
    m_fileBrowser = browser;
    m_fileBrowser->setExternalEditor(QString::fromStdString(m_context->settings().transfer.editor));
    m_sideBar->showRemoteFiles(m_fileBrowser);
    syncFileActions();
    if (!filesShown()) {
        return; // nothing is connected while nobody looks
    }
    if (m_fileBrowser->isConnected()) {
        m_followed.clear();
        followDirectory();
    } else if (!m_fileBrowser->isBusy()) {
        m_fileBrowser->connectTo(plan, this);
    }
#endif
}

void MainWindow::syncFiles() {
    if (m_closing || !m_sideBar) {
        return;
    }
    disconnectUnusedBrowsers();
    TerminalPane* pane = activePane();
    // What the user chose for this terminal stays; another one shows the files of its machine.
    const bool remote = pane == m_filesPane && pane ? m_sideBar->showsRemoteFiles() : pane && pane->isRemote();
    m_filesPane = pane;
#ifdef WT_HAVE_SSH
    showFiles(remote && (m_sideBar->showsRemoteFiles() || qobject_cast<SshBackend*>(pane->session()->backend())));
#else
    showFiles(false);
    Q_UNUSED(remote);
#endif
}

void MainWindow::onSshConnected(TerminalPane* pane) {
    if (pane != activePane()) {
        return;
    }
    // Only the first time: later the user may have chosen something else.
    if (!pane->property("filesShown").toBool()) {
        pane->setProperty("filesShown", true);
        if (m_context->settings().window.filesOnConnect && !m_sideDock->isHidden()) {
            m_filesPane = pane;
            m_sideBar->showRemoteFiles(nullptr);
            m_sideBar->setPage(SideBar::Page::Files);
        }
    }
    syncFiles();
}

void MainWindow::disconnectUnusedBrowsers() {
#ifdef WT_HAVE_SSH
    QStringList used;
    for (const TerminalPane* pane : allPanes()) {
        if (const auto* backend = qobject_cast<SshBackend*>(pane->session()->backend())) {
            used << backend->currentPlan().description;
        }
    }
    for (auto it = m_browsers.cbegin(); it != m_browsers.cend(); ++it) {
        // (A transfer goes on until it is done.)
        if (it.value()->isConnected() && !it.value()->isBusy() && !used.contains(it.key())) {
            it.value()->disconnectFromServer();
        }
    }
#endif
}

// ---------------------------------------------------------------------------------------------
// Home tab and quick connect

void MainWindow::showHome(bool choose) {
    if (!m_home) {
        if (!choose && !m_context->settings().window.homeTab) {
            return;
        }
        if (!m_context->settings().window.homeTab && sender() != action(Action::HomeTab)) {
            return;
        }
        m_home = new StartPage(m_context, this);
        connect(m_home, &StartPage::connectRequested, this, [this](const QString& address) {
            if (quickConnect(address)) {
                m_home->address()->clear();
            }
        });
        connect(m_home, &StartPage::localShellRequested, this, &MainWindow::newTab);
        connect(m_home, &StartPage::newSessionRequested, this, &MainWindow::newSshSession);
        connect(m_home, &StartPage::importRequested, this, &MainWindow::importSessions);
        connect(m_home, &StartPage::filesRequested, this, [this] { setLocalFilesVisible(true); });
        connect(m_home, &StartPage::openRequested, this, &MainWindow::openProfile);
        QWidget* before = m_tabs->currentWidget();
        m_tabs->insertTab(0, m_home, Icons::icon(Glyph::Home, QColor(0x3D, 0x8F, 0xE0)), tr("Home"));
        m_tabs->setCurrentWidget(before);
        applyChrome();
    }
    if (choose) {
        m_tabs->setCurrentWidget(m_home);
        m_home->address()->setFocus();
    }
}

bool MainWindow::quickConnect(const QString& address) {
    if (address.trimmed().isEmpty()) {
        return false;
    }
    // The name of a saved session does as well.
    for (const auto& saved : m_context->sessions().profiles()) {
        if (QString::fromStdString(saved.name).compare(address.trimmed(), Qt::CaseInsensitive) == 0) {
            const wt::session::SessionProfile copy = saved;
            openProfile(copy);
            return true;
        }
    }
    auto profile = wt::session::profileFromAddress(address.toStdString());
    if (!profile) {
        reportError(tr("\"%1\" is not an address like user@host or telnet://host").arg(address));
        return false;
    }
    profile->id = wt::session::SessionStore::generateId();
    openProfile(*profile);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Arrangement of terminals

void MainWindow::setLayout(int rows, int columns) {
    TerminalTab* tab = currentTab();
    if (!tab || rows < 1 || columns < 1) {
        return;
    }
    if (TmuxClient::of(tab->activePane())) {
        statusBar()->showMessage(tr("tmux arranges the panes of this tab"), 5000);
        return;
    }
    const int wanted = rows * columns;
    TerminalPane* active = tab->activePane();
    // Too many: the last ones get tabs of their own.
    for (QList<TerminalPane*> panes = tab->panes(); panes.size() > wanted; panes = tab->panes()) {
        TerminalPane* extra = panes.last() == active ? panes.at(panes.size() - 2) : panes.last();
        tab->takePane(extra);
        addTab(extra);
        extra->show();
    }
    m_tabs->setCurrentWidget(tab);
    QList<TerminalPane*> panes = tab->panes();
    // Too few: terminals that have a tab for themselves come here, those at the right first.
    const int current = m_tabs->indexOf(tab);
    QList<TerminalTab*> others;
    for (int i = 1; i < m_tabs->count(); ++i) {
        TerminalTab* other = tabAt((current + i) % m_tabs->count());
        if (other && other->paneCount() == 1 && !TmuxClient::of(other->activePane()) &&
            !other->activePane()->session()->isDiverted()) {
            others << other;
        }
    }
    QList<TerminalPane*> fresh;
    while (panes.size() < wanted) {
        TerminalPane* pane = nullptr;
        if (!others.isEmpty()) {
            TerminalTab* other = others.takeFirst();
            pane = other->activePane();
            other->takePane(pane); // closes the empty tab
        } else {
            pane = createPane();
            fresh << pane;
        }
        panes << pane;
    }
    if (wanted > 1) {
        TerminalTab::Arrangement grid;
        grid.vertical = true;
        auto next = [&panes, index = 0]() mutable { return panes.at(index++); };
        for (int row = 0; row < rows; ++row) {
            TerminalTab::Arrangement line;
            for (int column = 0; column < columns; ++column) {
                TerminalTab::Arrangement cell;
                cell.pane = next();
                line.children.push_back(cell);
                line.sizes.push_back(std::max(1, tab->width() / columns));
            }
            grid.children.push_back(columns == 1 ? line.children.front() : line);
            grid.sizes.push_back(std::max(1, tab->height() / rows));
        }
        tab->arrange(rows == 1 ? grid.children.front() : grid);
        for (TerminalPane* pane : std::as_const(panes)) {
            pane->show();
        }
    }
    for (TerminalPane* pane : std::as_const(fresh)) {
        TerminalSession::Options options;
        options.workingDirectory = QDir::homePath();
#ifdef Q_OS_MACOS
        options.loginShell = true;
#endif
        if (!startPaneLocal(pane, options)) {
            pane->session()->showNotice(m_errorString);
        }
    }
    m_tabs->setCurrentWidget(tab);
    tab->setActivePane(active);
    updateTitles();
}
