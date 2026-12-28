#include "MainWindow.h"

#include "AppContext.h"
#include "Chrome.h"
#include "ExternalLauncher.h"
#include "ImportDialog.h"
#include "LockScreen.h"
#include "QuickBar.h"
#include "SerialBackend.h"
#include "SessionDialogs.h"
#include "Icons.h"
#include "SessionPanel.h"
#include "SideBar.h"
#include "SettingsDialog.h"
#include "TelnetBackend.h"
#include "TerminalPane.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "TmuxClient.h"
#include "Translations.h"

#ifdef WT_HAVE_SSH
#include "ssh/ForwardingDialog.h"
#include "ssh/SftpPanel.h"
#include "ssh/SshBackend.h"
#endif

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QScreen>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QPainter>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

using wt::session::Action;

namespace {

wt::session::SessionProfile profileOf(wt::session::SessionKind kind) {
    wt::session::SessionProfile profile;
    profile.kind = kind;
    return profile;
}

bool isHeadless() {
    const QString platform = QGuiApplication::platformName();
    return platform == QLatin1String("offscreen") || platform == QLatin1String("minimal");
}

// Fills the space beside the tabs like the rest of the window; some styles draw a bar of their own.
class TabArea : public QTabWidget {
public:
    using QTabWidget::QTabWidget;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const Chrome::Colors c = Chrome::colors();
        painter.fillRect(rect(), c.window);
        painter.fillRect(0, tabBar()->geometry().bottom(), width(), 1, c.line);
    }
};

constexpr int kMaxTabTitle = 32;

} // namespace

bool MainWindow::sshSupported() {
#ifdef WT_HAVE_SSH
    return true;
#else
    return false;
#endif
}

MainWindow::MainWindow(Options options, AppContext* context, QWidget* parent)
    : QMainWindow(parent),
      m_options(std::move(options)),
      m_context(context ? context : AppContext::createEphemeral(this)),
      m_tabs(new TabArea(this)) {
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(false); // the tabs have buttons of their own, see addTab()
    m_tabs->setMovable(true);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->tabBar()->setAutoHide(false);
    m_tabs->tabBar()->setDrawBase(false);
    m_tabs->tabBar()->setElideMode(Qt::ElideRight);
    m_newTab = new QToolButton(m_tabs); // gets its icon and menu in createToolBar()
    m_newTab->setObjectName(QStringLiteral("newTabButton"));
    m_tabs->setCornerWidget(m_newTab, Qt::TopRightCorner);
    setCentralWidget(m_tabs);
    statusBar(); // created up front so permanent indicators show at once
    setWindowTitle(QApplication::applicationDisplayName());

    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        if (TerminalTab* tab = currentTab()) {
            m_tabs->tabBar()->setTabTextColor(m_tabs->currentIndex(), QColor());
            if (TerminalPane* pane = tab->activePane()) {
                pane->setFocus();
            }
        }
        updateTitles();
        syncFiles();
        syncPaneActions();
    });
    connect(m_context, &AppContext::settingsChanged, this, &MainWindow::applySettings);
    m_followTimer.setSingleShot(true);
    m_followTimer.setInterval(300);
    connect(&m_followTimer, &QTimer::timeout, this, &MainWindow::followDirectory);
    connect(m_context, &AppContext::sessionsChanged, this, &MainWindow::rebuildSessionsMenu);
    connect(m_context, &AppContext::vaultLocked, this,
            [this] { statusBar()->showMessage(tr("The credential vault was locked"), 5000); });

    createActions();
    createMenus();
    createToolBar();
    applyKeymap();

    createSideBar();
    applyWindowSettings();
    applyChrome();
    m_idleTimer.setSingleShot(true);
    connect(&m_idleTimer, &QTimer::timeout, this, [this] {
        if (canLockScreen()) {
            lockScreen();
        }
    });
    qApp->installEventFilter(this);
    m_tabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabs->tabBar(), &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (const int index = m_tabs->tabBar()->tabAt(pos); tabAt(index)) {
            QMenu menu(this);
            fillTabMenu(&menu, index);
            menu.exec(m_tabs->tabBar()->mapToGlobal(pos));
        }
    });
    connect(m_tabs, &QTabWidget::tabBarDoubleClicked, this, [this](int index) {
        if (index >= 0 && !tabAt(index)) {
            return; // the home tab
        }
        index >= 0 ? renameTab(index) : static_cast<void>(newTab());
    });

    // The first tab exists before start() so callers can connect to its session.
    m_firstPane = createPane();
    addTab(m_firstPane);
    if (TerminalWidget* view = m_firstPane->terminal()) {
        // The terminal gets the wanted size; the bars and the side bar come on top of it.
        QSize size = view->sizeForGrid(m_options.session.rows, m_options.session.columns);
        size += QSize(TerminalPane::kPaddingLeft, TerminalPane::kPaddingTop);
        size.rheight() += m_tabs->tabBar()->sizeHint().height() + statusBar()->sizeHint().height();
        if (m_toolBar && !m_toolBar->isHidden()) {
            size.rheight() += m_toolBar->sizeHint().height();
        }
        if (m_sideDock && !m_sideDock->isHidden()) {
            size.rwidth() += m_sideDock->sizeHint().width() + style()->pixelMetric(QStyle::PM_DockWidgetSeparatorExtent);
        }
        if (const QScreen* on = screen()) {
            size = size.boundedTo(on->availableGeometry().size());
        }
        resize(size);
    }
}

MainWindow::~MainWindow() {
    m_closing = true;
    abandonTmux();
    // Panes (and their sessions) go before an owned context, which they may still reference.
    // The docks go while the window is still a MainWindow: hiding them runs its code.
    qDeleteAll(findChildren<QDockWidget*>(Qt::FindDirectChildrenOnly));
    delete m_tabs;
}

bool MainWindow::start() {
    if (!m_firstPane) {
        return false;
    }
    if (!m_options.profileId.isEmpty()) {
        const auto* profile = m_context->sessions().find(m_options.profileId.toStdString());
        if (!profile) {
            m_errorString = tr("No saved session with id \"%1\"").arg(m_options.profileId);
            return false;
        }
        return startPaneProfile(m_firstPane, *profile);
    }
    return startPaneLocal(m_firstPane, m_options.session);
}

int MainWindow::tabCount() const {
    return m_tabs->count();
}

wt::session::WindowState MainWindow::captureState() const {
    wt::session::WindowState state;
    state.geometry = saveGeometry().toBase64().toStdString();
    state.panels = saveState().toBase64().toStdString();
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i); tab && !TmuxClient::of(tab->activePane())) {
            wt::session::TabState tabState;
            tabState.root = tab->captureLayout();
            tabState.title = tab->customTitle().toStdString();
            tabState.color = tab->color().isValid() ? tab->color().name().toStdString() : std::string();
            tabState.activePane = std::max(0, static_cast<int>(tab->panes().indexOf(tab->activePane())));
            if (i == m_tabs->currentIndex()) {
                state.currentTab = static_cast<int>(state.tabs.size());
            }
            state.tabs.push_back(std::move(tabState));
        }
    }
    return state;
}

bool MainWindow::restoreState(const wt::session::WindowState& state) {
    if (!m_firstPane || m_tabs->count() != 1) {
        return false;
    }
    if (!state.geometry.empty()) {
        restoreGeometry(QByteArray::fromBase64(QByteArray::fromStdString(state.geometry)));
    }
    if (!state.panels.empty() &&
        QMainWindow::restoreState(QByteArray::fromBase64(QByteArray::fromStdString(state.panels)))) {
        applyWindowSettings(); // the settings say which of them are shown
    }
    if (state.tabs.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < state.tabs.size(); ++i) {
        TerminalPane* anchor = i == 0 ? m_firstPane : createPane();
        TerminalTab* tab = i == 0 ? tabAt(0) : addTab(anchor);
        restoreNode(tab, state.tabs[i].root, anchor);
        tab->setCustomTitle(QString::fromStdString(state.tabs[i].title));
        tab->setColor(QColor::fromString(QString::fromStdString(state.tabs[i].color)));
        const QList<TerminalPane*> panes = tab->panes();
        const int active = state.tabs[i].activePane;
        if (active >= 0 && active < panes.size()) {
            tab->setActivePane(panes[active]);
        }
    }
    m_tabs->setCurrentIndex(std::clamp(state.currentTab, 0, m_tabs->count() - 1));
    updateTitles();
    return true;
}

void MainWindow::restoreNode(TerminalTab* tab, const wt::session::LayoutNode& node, TerminalPane* anchor) {
    if (!node.split) {
        startPaneFromState(anchor, node.pane);
        return;
    }
    // First the panes of this level (each child's first pane), side by side; then each child.
    const Qt::Orientation orientation = node.vertical ? Qt::Vertical : Qt::Horizontal;
    std::vector<TerminalPane*> firsts{anchor};
    for (std::size_t i = 1; i < node.children.size(); ++i) {
        TerminalPane* pane = createPane();
        tab->split(firsts.back(), orientation, pane);
        firsts.push_back(pane);
    }
    auto* splitter = qobject_cast<QSplitter*>(anchor->parentWidget());
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        restoreNode(tab, node.children[i], firsts[i]);
    }
    if (splitter && static_cast<int>(node.sizes.size()) == splitter->count()) {
        splitter->setSizes(QList<int>(node.sizes.begin(), node.sizes.end()));
    }
}

void MainWindow::startPaneFromState(TerminalPane* pane, const wt::session::PaneState& state) {
    std::optional<wt::session::SessionProfile> profile;
    if (const auto* saved = m_context->sessions().find(state.profileId); saved && !state.profileId.empty()) {
        profile = *saved;
    } else if (!state.profileJson.empty()) {
        if (const auto json = wt::core::Json::parse(state.profileJson)) {
            profile = wt::session::SessionProfile::fromJson(*json);
        }
    }
    const QString cwd = QString::fromStdString(state.workingDirectory);
    const bool cwdExists = !cwd.isEmpty() && QDir(cwd).exists();
    if (profile) {
        if (profile->kind == wt::session::SessionKind::Local && cwdExists) {
            profile->local.workingDirectory = state.workingDirectory;
        }
        if (!startPaneProfile(pane, *profile)) {
            pane->session()->showNotice(m_errorString);
        }
        return;
    }
    if (!state.profileId.empty()) {
        pane->session()->showNotice(tr("[The saved session \"%1\" no longer exists]").arg(QString::fromStdString(state.title)));
    }
    TerminalSession::Options options;
    options.program = QString::fromStdString(state.program);
    for (const auto& argument : state.arguments) {
        options.arguments << QString::fromStdString(argument);
    }
    options.workingDirectory = cwdExists ? cwd : QDir::homePath();
#ifdef Q_OS_MACOS
    options.loginShell = options.program.isEmpty();
#endif
    if (!startPaneLocal(pane, options)) {
        pane->session()->showNotice(m_errorString);
    }
}

TerminalTab* MainWindow::tabAt(int index) const {
    return qobject_cast<TerminalTab*>(m_tabs->widget(index));
}

TerminalTab* MainWindow::currentTab() const {
    return qobject_cast<TerminalTab*>(m_tabs->currentWidget());
}

TerminalPane* MainWindow::activePane() const {
    TerminalTab* tab = currentTab();
    return tab ? tab->activePane() : nullptr;
}

TerminalSession* MainWindow::session() const {
    TerminalPane* pane = activePane();
    return pane ? pane->session() : nullptr;
}

TerminalWidget* MainWindow::terminalWidget() const {
    TerminalPane* pane = activePane();
    return pane ? pane->terminal() : nullptr;
}

// ---------------------------------------------------------------------------------------------
// Tabs and panes

TerminalPane* MainWindow::createPane() {
    auto* pane = new TerminalPane(m_context);
    pane->terminal()->setBuiltinShortcutsEnabled(false); // the window's actions handle them
    connect(pane, &TerminalPane::sessionFinished, this, &MainWindow::onPaneFinished);
    connect(pane, &TerminalPane::bellRang, this, &MainWindow::onBell);
    connect(pane, &TerminalPane::titleChanged, this, &MainWindow::updateTitles);
    connect(pane, &TerminalPane::triggerNotification, this, &MainWindow::onTriggerNotification);
    connect(pane, &TerminalPane::activated, this, &MainWindow::syncPaneActions);
    connect(pane, &TerminalPane::activated, this, &MainWindow::updateStatus);
    connect(pane->terminal(), &TerminalWidget::gridSizeChanged, this, &MainWindow::updateStatus);
    connect(pane->session(), &TerminalSession::loggingChanged, this, &MainWindow::syncPaneActions);
    QPointer<TerminalPane> guarded(pane);
    connect(pane->session(), &TerminalSession::inputSent, this, [this, guarded](const QByteArray& bytes) {
        if (guarded) {
            if (m_macro && guarded == m_macroPane) {
                m_macro->append(bytes);
            }
            broadcastFrom(guarded, bytes);
        }
    });
    connect(pane->terminal(), &TerminalWidget::contextMenuAboutToShow, this,
            [this, pane](QMenu* menu) { contextMenuEntries(pane, menu); });
    connect(pane->session(), &TerminalSession::outputReceived, this, [this, pane] {
        if ((m_fileBrowser || m_localFiles) && pane == activePane()) {
            m_followTimer.start(); // once the output pauses
        }
    });
    connect(pane->session(), &TerminalSession::tmuxStarted, this, [this, pane] { startTmux(pane); });
    connect(pane->terminal(), &TerminalWidget::filesDropped, this,
            [this, pane](const QStringList& files) { onFilesDropped(pane, files); });
    connect(pane->terminal(), &TerminalWidget::localModeChanged, this, &MainWindow::syncLocalMode);
    pane->terminal()->setPasteHandler([this, pane](const QString& text) { pasteInto(pane, text, false); });
    return pane;
}

TerminalTab* MainWindow::addTab(TerminalPane* pane) {
    auto* tab = new TerminalTab(pane);
    connect(tab, &TerminalTab::titleChanged, this, &MainWindow::updateTitles);
    connect(tab, &TerminalTab::activePaneChanged, this, &MainWindow::updateTitles);
    connect(tab, &TerminalTab::empty, this, [this, tab] {
        const int index = m_tabs->indexOf(tab);
        if (index >= 0) {
            m_tabs->removeTab(index);
        }
        tab->deleteLater();
        if (m_tabs->count() == 0 && !m_closing) {
            close();
        }
    });
    const int index = m_tabs->addTab(tab, pane->title());
    auto* closer = new QToolButton(m_tabs->tabBar());
    closer->setObjectName(QStringLiteral("closeTab"));
    closer->setIcon(Icons::icon(Icons::Glyph::Close));
    closer->setIconSize(QSize(14, 14));
    closer->setAutoRaise(true);
    closer->setFocusPolicy(Qt::NoFocus);
    closer->setToolTip(tr("Close the tab"));
    connect(closer, &QToolButton::clicked, tab, [this, tab] { closeTab(m_tabs->indexOf(tab)); });
    m_tabs->tabBar()->setTabButton(index, QTabBar::RightSide, closer);
    m_tabs->setCurrentIndex(index);
    pane->setFocus();
    updateTitles();
    return tab;
}

bool MainWindow::startPaneLocal(TerminalPane* pane, const TerminalSession::Options& options) {
    if (!pane->startLocal(options)) {
        m_errorString = pane->errorString();
        return false;
    }
    updateTitles();
    onPaneStarted(pane);
    return true;
}

void MainWindow::onPaneStarted(TerminalPane* pane) {
    if (m_context->settings().logging.autoStart && !pane->isLogging()) {
        QString error;
        if (!pane->startLogging(&error)) {
            reportError(tr("Session log: %1").arg(error));
        }
    }
    syncPaneActions();
}

QList<TerminalPane*> MainWindow::allPanes() const {
    QList<TerminalPane*> panes;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i)) {
            panes += tab->panes();
        }
    }
    return panes;
}

void MainWindow::setSessionLogging(bool enabled) {
    TerminalPane* pane = activePane();
    if (!pane) {
        return;
    }
    if (!enabled) {
        const QString path = pane->session()->logPath();
        pane->stopLogging();
        statusBar()->showMessage(tr("Session log saved to %1").arg(QDir::toNativeSeparators(path)), 8000);
    } else if (!pane->isLogging()) {
        QString error;
        if (pane->startLogging(&error)) {
            statusBar()->showMessage(
                tr("Logging to %1").arg(QDir::toNativeSeparators(pane->session()->logPath())), 8000);
        } else {
            reportError(tr("Session log: %1").arg(error));
        }
    }
    syncPaneActions();
}

void MainWindow::syncPaneActions() {
    TerminalPane* pane = activePane();
    QAction* log = action(Action::ToggleSessionLog);
    const QSignalBlocker blocker(log);
    log->setChecked(pane && pane->isLogging());
    log->setEnabled(pane != nullptr && !m_lockScreen);
    syncLocalMode();
    syncMonitor();
    syncOutline();
}

void MainWindow::setBroadcast(Broadcast mode) {
    m_broadcast = mode;
    {
        const QSignalBlocker tab(action(Action::BroadcastToTab));
        const QSignalBlocker all(action(Action::BroadcastToAll));
        action(Action::BroadcastToTab)->setChecked(mode == Broadcast::Tab);
        action(Action::BroadcastToAll)->setChecked(mode == Broadcast::All);
    }
    if (!m_broadcastLabel) {
        m_broadcastLabel = new QLabel(this);
        m_broadcastLabel->setObjectName(QStringLiteral("broadcastIndicator"));
        m_broadcastLabel->setStyleSheet(QStringLiteral("QLabel { color: #e5c07b; font-weight: bold; }"));
        statusBar()->addPermanentWidget(m_broadcastLabel);
    }
    m_broadcastLabel->setText(mode == Broadcast::Tab   ? tr("Broadcasting to the tab")
                              : mode == Broadcast::All ? tr("Broadcasting to all tabs")
                                                       : QString());
    m_broadcastLabel->setVisible(mode != Broadcast::Off);
}

void MainWindow::broadcastFrom(TerminalPane* source, const QByteArray& bytes) {
    if (m_broadcast == Broadcast::Off) {
        return;
    }
    QList<TerminalPane*> targets;
    if (m_broadcast == Broadcast::All) {
        targets = allPanes();
    } else {
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (TerminalTab* tab = tabAt(i); tab && tab->panes().contains(source)) {
                targets = tab->panes();
                break;
            }
        }
    }
    const std::string_view input(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    for (TerminalPane* target : targets) {
        if (target != source && target->session()->isRunning()) {
            target->session()->sendBytes(input); // not sendInput(): no echo back into the broadcast
        }
    }
}

void MainWindow::onTriggerNotification(TerminalPane* pane, const QString& title, const QString& message) {
    statusBar()->showMessage(title.isEmpty() ? message : QStringLiteral("%1: %2").arg(title, message), 10000);
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i); tab && tab->panes().contains(pane) && i != m_tabs->currentIndex()) {
            m_tabs->tabBar()->setTabTextColor(i, QColor(0x61, 0xAF, 0xEF)); // trigger marker
        }
    }
    if (!isActiveWindow()) {
        QApplication::alert(this);
    }
}

bool MainWindow::startPaneProfile(TerminalPane* pane, const wt::session::SessionProfile& profile) {
    if (const auto problems = m_context->sessions().validate(profile); !problems.empty()) {
        m_errorString = tr("Session \"%1\" is incomplete: %2")
                            .arg(QString::fromStdString(profile.name), QString::fromStdString(problems.front()));
        return false;
    }
    const bool external = profile.kind == wt::session::SessionKind::External;
    if (external && profile.external.protocol != wt::session::ExternalProtocol::Mosh) {
        pane->startProfile(profile); // for the title only
        if (!ExternalLauncher::launch(profile.external, &m_errorString)) {
            return false;
        }
        pane->session()->showNotice(tr("[Opened %1]").arg(QString::fromStdString(profile.target())));
        return true;
    }
    if (profile.kind == wt::session::SessionKind::Local || external) {
        if (!pane->startProfile(profile)) {
            m_errorString = pane->errorString();
            return false;
        }
        updateTitles();
        onPaneStarted(pane);
        return true;
    }
    pane->startProfile(profile); // records the profile (title, theme)
    if (profile.kind == wt::session::SessionKind::Telnet || profile.kind == wt::session::SessionKind::Serial) {
        std::unique_ptr<SessionBackend> backend;
        if (profile.kind == wt::session::SessionKind::Telnet) {
            std::string proxyPassword;
            if (!profile.telnet.proxy.credentialId.empty()) {
                proxyPassword = m_context->credential(profile.telnet.proxy.credentialId, this).value_or("");
            }
            backend = std::make_unique<TelnetBackend>(TelnetBackend::fromProfile(profile, proxyPassword));
        } else {
            backend = std::make_unique<SerialBackend>(SerialBackend::fromProfile(profile));
        }
        if (!pane->session()->start(std::move(backend))) {
            m_errorString = pane->session()->errorString();
            return false;
        }
        updateTitles();
        onPaneStarted(pane);
        return true;
    }
#ifdef WT_HAVE_SSH
    SshPlan plan;
    QString error;
    if (!SshPlan::fromProfile(profile, m_context, this, plan, &error)) {
        m_errorString = error;
        return false;
    }
    auto backend = std::make_unique<SshBackend>(std::move(plan), profile.ssh.reconnect, this);
    QPointer<TerminalPane> guarded(pane);
    connect(backend.get(), &SshBackend::stateChanged, this, [this, guarded](SshBackend::State state) {
        if (state == SshBackend::State::Connected && guarded) {
            onSshConnected(guarded);
        }
        updateStatus();
        syncMonitor();
    });
    if (profile.ssh.shareConnection && !profile.ssh.forwardX11) {
        for (TerminalPane* other : allPanes()) {
            const auto* open = qobject_cast<SshBackend*>(other->session()->backend());
            if (open && other != pane && open->state() == SshBackend::State::Connected && other->profile() &&
                other->profile()->id == profile.id && other->profile()->ssh == profile.ssh) {
                backend->shareConnection(*open);
                break;
            }
        }
    }
    if (!pane->session()->start(std::move(backend))) {
        m_errorString = pane->session()->errorString();
        return false;
    }
    updateTitles();
    onPaneStarted(pane);
    return true;
#else
    m_errorString = tr("This build has no SSH support (libssh2 was not found)");
    return false;
#endif
}

TerminalPane* MainWindow::newTab() {
    TerminalPane* pane = createPane();
    addTab(pane);
    TerminalSession::Options options;
    options.workingDirectory = QDir::homePath();
#ifdef Q_OS_MACOS
    options.loginShell = true;
#endif
    if (!startPaneLocal(pane, options)) {
        reportError(m_errorString);
    }
    return pane;
}

TerminalPane* MainWindow::openProfile(const wt::session::SessionProfile& profile) {
    if (profile.kind == wt::session::SessionKind::External &&
        profile.external.protocol != wt::session::ExternalProtocol::Mosh) {
        // A window of its own: nothing to show in a tab.
        m_context->noteOpened(profile.id);
        const auto problems = m_context->sessions().validate(profile);
        QString error = problems.empty() ? QString() : QString::fromStdString(problems.front());
        if (!problems.empty() || !ExternalLauncher::launch(profile.external, &error)) {
            reportError(error);
        }
        return nullptr;
    }
    m_context->noteOpened(profile.id);
    TerminalPane* pane = createPane();
    addTab(pane);
    if (!startPaneProfile(pane, profile)) {
        reportError(m_errorString);
        pane->session()->showNotice(m_errorString);
    }
    return pane;
}

TerminalPane* MainWindow::splitActive(Qt::Orientation orientation) {
    TerminalTab* tab = currentTab();
    TerminalPane* current = activePane();
    if (!tab || !current) {
        return nullptr;
    }
    if (TmuxClient* tmux = TmuxClient::of(current)) {
        tmux->split(TmuxClient::paneId(current), orientation); // the pane appears when tmux says so
        return nullptr;
    }
    TerminalPane* pane = createPane();
    tab->split(current, orientation, pane);
    bool ok = false;
    const auto* profile = current->profile();
    if (profile && (profile->kind == wt::session::SessionKind::Ssh || profile->kind == wt::session::SessionKind::Telnet)) {
        ok = startPaneProfile(pane, *profile); // a second connection to the same host
    } else {
        TerminalSession::Options options;
        // Start where the current shell is (OSC 7), like most terminals do.
        const QString cwd = current->reportedDirectory();
        options.workingDirectory = cwd.isEmpty() ? QDir::homePath() : cwd;
        ok = startPaneLocal(pane, options);
    }
    if (!ok) {
        reportError(m_errorString);
        pane->session()->showNotice(m_errorString);
    }
    return pane;
}

void MainWindow::closeActivePane() {
    TerminalTab* tab = currentTab();
    TerminalPane* pane = activePane();
    if (tab && pane) {
        tab->closePane(pane);
    }
}

void MainWindow::closeTab(int index) {
    TerminalTab* tab = tabAt(index);
    if (!tab) {
        return;
    }
    m_tabs->removeTab(index);
    tab->deleteLater();
    if (m_tabs->count() == 0 && !m_closing) {
        close();
    }
}

void MainWindow::onPaneFinished(TerminalPane* pane, int exitCode) {
    if (pane->isRemote()) {
        pane->session()->showNotice(tr("[Session closed (exit code %1). Use Session ▸ Reconnect to connect again.]")
                                        .arg(exitCode));
        statusBar()->showMessage(tr("%1: session closed").arg(pane->title()), 5000);
        return;
    }
    if (m_options.holdOnExit) {
        statusBar()->showMessage(tr("Process exited with code %1").arg(exitCode));
        pane->terminal()->viewport()->update();
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i); tab && tab->panes().contains(pane)) {
            tab->closePane(pane);
            return;
        }
    }
}

void MainWindow::onBell(TerminalPane* pane) {
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i); tab && tab->panes().contains(pane) && i != m_tabs->currentIndex()) {
            m_tabs->tabBar()->setTabTextColor(i, QColor(0xE0, 0x6C, 0x75)); // attention marker
        }
    }
    if (!isActiveWindow()) {
        QApplication::alert(this);
    }
}

void MainWindow::reconnectActive() {
    if (TerminalPane* pane = activePane(); pane && pane->isRemote()) {
        if (pane->session()->backend() && pane->session()->backend()->canReconnect()) {
            pane->session()->reconnect();
        } else if (pane->profile()) {
            // The backend could not be created the first time: try again from the profile.
            const wt::session::SessionProfile profile = *pane->profile();
            TerminalTab* tab = currentTab();
            TerminalPane* replacement = createPane();
            tab->split(pane, Qt::Horizontal, replacement);
            tab->closePane(pane);
            if (!startPaneProfile(replacement, profile)) {
                replacement->session()->showNotice(m_errorString);
            }
        }
    }
}

void MainWindow::updateTitles() {
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i)) {
            QString title = tab->title();
            m_tabs->setTabToolTip(i, title);
            if (title.size() > kMaxTabTitle) {
                title = title.left(kMaxTabTitle - 1) + QChar(0x2026);
            }
            if (tab->paneCount() > 1) {
                title += QStringLiteral(" [%1]").arg(tab->paneCount());
            }
            m_tabs->setTabText(i, title.replace(QLatin1Char('&'), QStringLiteral("&&")));
            updateTabIcon(i);
        }
    }
    const TerminalTab* tab = currentTab();
    const QString title = tab ? tab->title() : QString();
    setWindowTitle(title.isEmpty() ? QApplication::applicationDisplayName()
                                   : title + QStringLiteral(" — ") + QApplication::applicationDisplayName());
    updateStatus();
}

void MainWindow::reportError(const QString& message) {
    if (message.isEmpty()) {
        return;
    }
    statusBar()->showMessage(message, 10000);
}

bool MainWindow::confirmClosing(const QString& question) {
    return !m_context->settings().confirmCloseRunning || isHeadless() ||
           QMessageBox::question(this, QApplication::applicationDisplayName(), question) == QMessageBox::Yes;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    int running = 0;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i)) {
            for (TerminalPane* pane : tab->panes()) {
                running += pane->session()->isRunning() ? 1 : 0;
            }
        }
    }
    if (running > 0 &&
        !confirmClosing(tr("%n session(s) are still running. Close the window anyway?", nullptr, running))) {
        event->ignore();
        return;
    }
    if (m_context->settings().restoreWorkspace) {
        wt::session::WorkspaceState workspace;
        workspace.windows.push_back(captureState());
        m_context->saveWorkspace(workspace);
    } else {
        m_context->clearWorkspace();
    }
    m_closing = true;
    abandonTmux(); // the sessions in tmux go on
    event->accept();
}

// ---------------------------------------------------------------------------------------------
// Actions, menus and settings

void MainWindow::createActions() {
    for (const auto& info : wt::session::allActions()) {
        auto* qaction = new QAction(Translations::actionTitle(info.title.data()), this);
        qaction->setShortcutContext(Qt::WindowShortcut);
        const Action id = info.action;
        connect(qaction, &QAction::triggered, this, [this, id] { triggerAction(id); });
        addAction(qaction); // shortcuts work even when the menu bar is hidden
        m_actions.insert(static_cast<int>(id), qaction);
    }
    QAction* files = action(Action::ToggleFileBrowser);
    files->setCheckable(true);
    files->setEnabled(sshSupported());
    for (const Action checkable :
         {Action::ToggleSessionLog, Action::BroadcastToTab, Action::BroadcastToAll, Action::CommandSender,
          Action::QuickBar, Action::RecordMacro, Action::FocusMode, Action::FullScreen, Action::ToggleTimestamps,
          Action::LocalMode, Action::FreeType, Action::LocalFiles, Action::RemoteMonitor,
          Action::CommandOutline, Action::SessionPanel, Action::ToolBar}) {
        action(checkable)->setCheckable(true);
    }
}

void MainWindow::triggerAction(Action id) {
    TerminalPane* pane = activePane();
    TerminalWidget* view = pane ? pane->terminal() : nullptr;
    // Text fields (find bar, dialogs) keep their own clipboard behaviour.
    auto* edit = qobject_cast<QLineEdit*>(QApplication::focusWidget());
    switch (id) {
    case Action::NewTab: newTab(); break;
    case Action::CloseTab: closeTab(m_tabs->currentIndex()); break;
    case Action::NextTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count());
        }
        break;
    case Action::PreviousTab:
        if (m_tabs->count() > 1) {
            m_tabs->setCurrentIndex((m_tabs->currentIndex() + m_tabs->count() - 1) % m_tabs->count());
        }
        break;
    case Action::SplitRight: splitActive(Qt::Horizontal); break;
    case Action::SplitDown: splitActive(Qt::Vertical); break;
    case Action::ClosePane: closeActivePane(); break;
    case Action::FocusNextPane:
    case Action::FocusPreviousPane:
        if (TerminalTab* tab = currentTab()) {
            tab->focusNextPane(id == Action::FocusNextPane);
        }
        break;
    case Action::Find:
        if (pane) {
            pane->showSearch();
        }
        break;
    case Action::FindNext:
        if (pane) {
            pane->findNext();
        }
        break;
    case Action::FindPrevious:
        if (pane) {
            pane->findPrevious();
        }
        break;
    case Action::Copy:
        if (edit) {
            edit->copy();
        } else if (view) {
            view->copySelection();
        }
        break;
    case Action::Paste:
        if (edit) {
            edit->paste();
        } else if (view) {
            view->pasteFromClipboard();
        }
        break;
    case Action::SelectAll:
        if (edit) {
            edit->selectAll();
        } else if (view) {
            view->selectAll();
        }
        break;
    case Action::ClearScrollback:
        if (view) {
            view->clearScrollback();
        }
        break;
    case Action::ZoomIn:
        if (view) {
            view->zoomIn();
        }
        break;
    case Action::ZoomOut:
        if (view) {
            view->zoomOut();
        }
        break;
    case Action::ZoomReset:
        if (view) {
            view->resetZoom();
        }
        break;
    case Action::NewSshSession: newSshSession(); break;
    case Action::NewTelnetSession: newSession(profileOf(wt::session::SessionKind::Telnet)); break;
    case Action::NewSerialSession: newSession(profileOf(wt::session::SessionKind::Serial)); break;
    case Action::NewTcpSession: {
        auto profile = profileOf(wt::session::SessionKind::Telnet);
        profile.telnet.raw = true;
        newSession(profile);
        break;
    }
    case Action::ImportSessions: importSessions(); break;
    case Action::SendBreak: sendBreak(); break;
    case Action::PortForwarding: showPortForwarding(); break;
    case Action::ToggleSessionLog: setSessionLogging(action(id)->isChecked()); break;
    case Action::BroadcastToTab:
        setBroadcast(action(id)->isChecked() ? Broadcast::Tab : Broadcast::Off);
        break;
    case Action::BroadcastToAll:
        setBroadcast(action(id)->isChecked() ? Broadcast::All : Broadcast::Off);
        break;
    case Action::SessionManager: showSessionManager(); break;
    case Action::Settings: showSettings(); break;
    case Action::ToggleFileBrowser: setFileBrowserVisible(action(id)->isChecked()); break;
    case Action::Reconnect: reconnectActive(); break;
    case Action::CommandPalette: showCommandPalette(); break;
    case Action::SearchTabs: showTabSearch(); break;
    case Action::CommandSender: setCommandSenderVisible(action(id)->isChecked()); break;
    case Action::QuickBar:
        updateSettings([&](wt::session::Settings& s) { s.window.quickBar = action(id)->isChecked(); });
        break;
    case Action::SessionPanel:
        updateSettings([&](wt::session::Settings& s) { s.window.sessionPanel = action(id)->isChecked(); });
        break;
    case Action::HomeTab: showHome(true); break;
    case Action::LayoutSingle: setLayout(1, 1); break;
    case Action::LayoutColumns: setLayout(1, 2); break;
    case Action::LayoutRows: setLayout(2, 1); break;
    case Action::LayoutGrid: setLayout(2, 2); break;
    case Action::ToolBar:
        updateSettings([&](wt::session::Settings& s) { s.window.toolBar = action(id)->isChecked(); });
        break;
    case Action::PasteDialog: pasteInto(pane, QApplication::clipboard()->text(), true); break;
    case Action::SearchOnline: searchOnline(); break;
    case Action::RecordMacro: setMacroRecording(action(id)->isChecked()); break;
    case Action::DuplicateTab: duplicateTab(m_tabs->currentIndex()); break;
    case Action::RenameTab: renameTab(m_tabs->currentIndex()); break;
    case Action::CloseOtherTabs: closeOtherTabs(m_tabs->currentIndex()); break;
    case Action::CloseTabsToRight: closeTabsToRight(m_tabs->currentIndex()); break;
    case Action::FocusMode: setFocusMode(action(id)->isChecked()); break;
    case Action::FullScreen: setFullScreen(action(id)->isChecked()); break;
    case Action::LockScreen: lockScreen(); break;
    case Action::ToggleTimestamps:
        updateSettings([&](wt::session::Settings& s) { s.window.timestamps = action(id)->isChecked(); });
        break;
    case Action::LocalMode: setLocalMode(action(id)->isChecked()); break;
    case Action::FreeType:
        updateSettings([&](wt::session::Settings& s) { s.window.freeType = action(id)->isChecked(); });
        break;
    case Action::SendFile: sendFiles(pane, {}); break;
    case Action::ReceiveFile: receiveFiles(pane); break;
    case Action::LocalFiles: setLocalFilesVisible(action(id)->isChecked()); break;
    case Action::RemoteMonitor: setMonitorVisible(action(id)->isChecked()); break;
    case Action::NetworkTools: showNetworkTools(); break;
    case Action::CommandOutline: setOutlineVisible(action(id)->isChecked()); break;
    case Action::PreviousCommand:
    case Action::NextCommand:
        if (view) {
            view->stepCommand(id == Action::NextCommand ? 1 : -1);
        }
        break;
    case Action::ToggleFold:
        if (view && !view->toggleFold(view->currentRow())) {
            statusBar()->showMessage(tr("There is no command output to fold here"), 3000);
        }
        break;
    case Action::FoldAll:
    case Action::UnfoldAll:
        if (view) {
            view->setAllFolded(id == Action::FoldAll);
        }
        break;
    case Action::Count_: break;
    }
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(action(Action::NewTab));
    file->addAction(action(Action::NewSshSession));
    file->addAction(action(Action::NewTelnetSession));
    file->addAction(action(Action::NewTcpSession));
    file->addAction(action(Action::NewSerialSession));
    file->addSeparator();
    file->addAction(action(Action::SessionManager));
    file->addAction(action(Action::ImportSessions));
    file->addSeparator();
    file->addAction(action(Action::ClosePane));
    file->addAction(action(Action::CloseTab));
    file->addSeparator();
    QAction* settings = action(Action::Settings);
    settings->setMenuRole(QAction::PreferencesRole);
    file->addAction(settings);
    QAction* quit = file->addAction(tr("&Quit"), QKeySequence::Quit, qApp, &QApplication::closeAllWindows);
    quit->setMenuRole(QAction::QuitRole);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(action(Action::Copy));
    edit->addAction(action(Action::Paste));
    edit->addAction(action(Action::PasteDialog));
    edit->addAction(action(Action::SelectAll));
    edit->addSeparator();
    edit->addAction(action(Action::Find));
    edit->addAction(action(Action::FindNext));
    edit->addAction(action(Action::FindPrevious));
    edit->addAction(action(Action::SearchOnline));
    edit->addSeparator();
    edit->addAction(action(Action::LocalMode));
    edit->addAction(action(Action::FreeType));
    edit->addSeparator();
    edit->addAction(action(Action::ClearScrollback));

    QMenu* view = menuBar()->addMenu(tr("&View"));
    view->addAction(action(Action::CommandPalette));
    view->addAction(action(Action::SearchTabs));
    view->addSeparator();
    QMenu* layouts = view->addMenu(tr("&Layout"));
    for (const Action id : {Action::LayoutSingle, Action::LayoutColumns, Action::LayoutRows, Action::LayoutGrid}) {
        layouts->addAction(action(id));
    }
    view->addAction(action(Action::SplitRight));
    view->addAction(action(Action::SplitDown));
    view->addAction(action(Action::FocusNextPane));
    view->addAction(action(Action::FocusPreviousPane));
    view->addSeparator();
    view->addAction(action(Action::HomeTab));
    view->addAction(action(Action::NextTab));
    view->addAction(action(Action::PreviousTab));
    view->addAction(action(Action::RenameTab));
    view->addAction(action(Action::DuplicateTab));
    view->addAction(action(Action::CloseOtherTabs));
    view->addAction(action(Action::CloseTabsToRight));
    view->addSeparator();
    view->addAction(action(Action::SessionPanel));
    view->addAction(action(Action::ToolBar));
    view->addAction(action(Action::QuickBar));
    view->addAction(action(Action::CommandSender));
    view->addAction(action(Action::ToggleTimestamps));
    view->addSeparator();
    view->addAction(action(Action::CommandOutline));
    view->addAction(action(Action::PreviousCommand));
    view->addAction(action(Action::NextCommand));
    view->addAction(action(Action::ToggleFold));
    view->addAction(action(Action::FoldAll));
    view->addAction(action(Action::UnfoldAll));
    view->addSeparator();
    view->addAction(action(Action::FocusMode));
    view->addAction(action(Action::FullScreen));
    view->addAction(action(Action::LockScreen));
    view->addSeparator();
    view->addAction(action(Action::ZoomIn));
    view->addAction(action(Action::ZoomOut));
    view->addAction(action(Action::ZoomReset));
    view->addSeparator();
    m_themeMenu = view->addMenu(tr("&Theme"));
    rebuildThemeMenu();

    QMenu* session = menuBar()->addMenu(tr("&Session"));
    session->addAction(action(Action::Reconnect));
    session->addAction(action(Action::SendBreak));
    session->addAction(action(Action::PortForwarding));
    session->addAction(action(Action::ToggleFileBrowser));
    session->addAction(action(Action::LocalFiles));
    session->addAction(action(Action::RemoteMonitor));
    session->addAction(action(Action::NetworkTools));
    session->addSeparator();
    session->addAction(action(Action::SendFile));
    session->addAction(action(Action::ReceiveFile));
    session->addSeparator();
    session->addAction(action(Action::ToggleSessionLog));
    session->addAction(tr("Open Logs Folder"), this, [this] {
        const QString directory = m_context->logDirectory();
        QDir().mkpath(directory);
        QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
    });
    session->addAction(action(Action::BroadcastToTab));
    session->addAction(action(Action::BroadcastToAll));
    session->addAction(action(Action::RecordMacro));
    session->addAction(tr("Quick Commands..."), this, &MainWindow::editQuickCommands);
    session->addSeparator();
    m_sessionsMenu = session->addMenu(tr("&Open Saved Session"));
    rebuildSessionsMenu();

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QAction* about = help->addAction(tr("&About %1").arg(QApplication::applicationDisplayName()), this, [this] {
        QMessageBox::about(this, QApplication::applicationDisplayName(),
                           tr("<b>%1</b> %2<br>A cross-platform terminal and SSH client.")
                               .arg(QApplication::applicationDisplayName(), QApplication::applicationVersion()));
    });
    about->setMenuRole(QAction::AboutRole);
}

void MainWindow::applyKeymap() {
    const wt::session::Keymap& keymap = m_context->settings().keymap;
    for (const auto& info : wt::session::allActions()) {
        QList<QKeySequence> shortcuts;
        for (const std::string& sequence : keymap.sequences(info.action)) {
            const QKeySequence key = QKeySequence::fromString(QString::fromStdString(sequence), QKeySequence::PortableText);
            if (!key.isEmpty()) {
                shortcuts << key;
            }
        }
        action(info.action)->setShortcuts(shortcuts);
    }
    updateToolTips();
}

void MainWindow::applySettings() {
    applyKeymap();
    applyWindowSettings();
    rebuildThemeMenu();
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TerminalTab* tab = tabAt(i)) {
            for (TerminalPane* pane : tab->panes()) {
                pane->applySettings();
            }
        }
    }
}

void MainWindow::rebuildThemeMenu() {
    if (!m_themeMenu) {
        return;
    }
    m_themeMenu->clear();
    auto* group = new QActionGroup(m_themeMenu);
    const auto& settings = m_context->settings();
    auto addTheme = [&](const wt::session::Theme& theme) {
        QAction* item = m_themeMenu->addAction(QString::fromStdString(theme.name));
        item->setCheckable(true);
        item->setChecked(theme.name == settings.terminal.theme);
        group->addAction(item);
        const std::string name = theme.name;
        connect(item, &QAction::triggered, this, [this, name] {
            wt::session::Settings updated = m_context->settings();
            updated.terminal.theme = name;
            m_context->setSettings(updated);
        });
    };
    for (const auto& theme : wt::session::builtinThemes()) {
        addTheme(theme);
    }
    if (!settings.customThemes.empty()) {
        m_themeMenu->addSeparator();
        for (const auto& theme : settings.customThemes) {
            addTheme(theme);
        }
    }
}

void MainWindow::rebuildSessionsMenu() {
    if (!m_sessionsMenu) {
        return;
    }
    m_sessionsMenu->clear();
    const auto& profiles = m_context->sessions().profiles();
    if (profiles.empty()) {
        m_sessionsMenu->addAction(tr("(no saved sessions)"))->setEnabled(false);
        return;
    }
    QHash<QString, QMenu*> groups;
    for (const auto& profile : profiles) {
        QMenu* menu = m_sessionsMenu;
        if (!profile.group.empty()) {
            const QString group = QString::fromStdString(profile.group);
            if (!groups.contains(group)) {
                groups.insert(group, m_sessionsMenu->addMenu(group));
            }
            menu = groups.value(group);
        }
        const std::string id = profile.id;
        menu->addAction(QString::fromStdString(profile.name), this, [this, id] {
            if (const auto* p = m_context->sessions().find(id)) {
                openProfile(*p);
            }
        });
    }
}

void MainWindow::showSettings() {
    SettingsDialog dialog(m_context->settings(), this);
    if (dialog.exec() == QDialog::Accepted) {
        if (!m_context->setSettings(dialog.settings())) {
            reportError(tr("Could not save settings: %1").arg(m_context->lastError()));
        }
        if (m_context->settings().window.lockMinutes > 0 && !canLockScreen()) {
            // Nothing could unlock the window: ask for a password now rather than not locking later.
            const auto password = LockScreen::askNewPassword(this);
            updateSettings([&](wt::session::Settings& s) {
                if (password) {
                    s.window.lockPassword = LockScreen::hashPassword(*password).toStdString();
                } else {
                    s.window.lockMinutes = 0;
                }
            });
        }
    }
}

void MainWindow::showSessionManager() {
    SessionManagerDialog dialog(m_context, this);
    connect(&dialog, &SessionManagerDialog::openRequested, this,
            [this](const wt::session::SessionProfile& profile) { openProfile(profile); });
    dialog.exec();
}

void MainWindow::newSshSession() {
    newSession(profileOf(wt::session::SessionKind::Ssh));
}

void MainWindow::sendBreak() {
    TerminalPane* pane = activePane();
    SessionBackend* backend = pane ? pane->session()->backend() : nullptr;
    if (auto* telnet = qobject_cast<TelnetBackend*>(backend)) {
        telnet->sendCommand(wt::net::TelnetCommand::Break);
    } else if (auto* serial = qobject_cast<SerialBackend*>(backend)) {
        serial->sendBreak();
    } else {
        statusBar()->showMessage(tr("Send Break works in Telnet and serial sessions"), 5000);
        return;
    }
    statusBar()->showMessage(tr("Break sent"), 2000);
}

void MainWindow::showPortForwarding() {
#ifdef WT_HAVE_SSH
    TerminalPane* pane = activePane();
    auto* backend = pane ? qobject_cast<SshBackend*>(pane->session()->backend()) : nullptr;
    if (!backend) {
        statusBar()->showMessage(tr("Port forwarding works in SSH sessions"), 5000);
        return;
    }
    ForwardingDialog dialog(backend, this);
    dialog.exec();
#else
    statusBar()->showMessage(tr("This build has no SSH support (libssh2 was not found)"), 5000);
#endif
}

void MainWindow::importSessions() {
    ImportDialog dialog(m_context, this);
    dialog.scan(QDir::homePath());
    dialog.exec();
}

void MainWindow::openStartSessions() {
    const auto profiles = m_context->sessions().profiles(); // a copy: opening may change the list
    for (const auto& profile : profiles) {
        const auto panes = allPanes();
        const bool open = std::any_of(panes.begin(), panes.end(), [&](const TerminalPane* pane) {
            return pane->profile() && pane->profile()->id == profile.id;
        });
        if (profile.openOnStart && !open) {
            openProfile(profile);
        }
    }
}

void MainWindow::newSession(const wt::session::SessionProfile& profile) {
    SessionEditDialog dialog(m_context, profile, this);
    dialog.setWindowTitle(SessionEditDialog::titleForNew(profile));
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    wt::session::SessionProfile edited = dialog.profile();
    if (dialog.saveRequested()) {
        edited.id = m_context->sessions().upsert(edited);
        if (!m_context->saveSessions()) {
            reportError(tr("Could not save sessions: %1").arg(m_context->lastError()));
        }
    } else if (edited.id.empty()) {
        edited.id = wt::session::SessionStore::generateId();
    }
    openProfile(edited);
}
