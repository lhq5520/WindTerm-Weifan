// MainWindow: command palette, quick bar, command sender, paste dialog, macros, tab menu, lock
// screen, focus mode and window appearance.

#include "AppContext.h"
#include "CommandPalette.h"
#include "CommandSender.h"
#include "Icons.h"
#include "LocalFilesPanel.h"
#include "LockScreen.h"
#include "MainWindow.h"
#include "MonitorPanel.h"
#include "OutlinePanel.h"
#include "NetworkToolsDialog.h"
#include "PasteDialog.h"
#include "QuickBar.h"
#include "SessionPanel.h"
#include "TerminalPane.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "TmuxClient.h"
#include "TransferBar.h"
#include "TransferDialog.h"

#include <memory>
#include <mutex>
#include <thread>

#ifdef WT_HAVE_SSH
#include "ssh/SftpPanel.h"
#include "ssh/SshBackend.h"
#endif
#include "wt/session/Settings.h"

#include <QRegularExpression>
#include <QCursor>
#include <QApplication>
#include <QClipboard>
#include <QColorDialog>
#include <QCoreApplication>
#include <QPointer>
#include <QDesktopServices>
#include <QDialog>
#include <QDockWidget>
#include <QEvent>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QStyleFactory>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

using wt::session::Action;

namespace {

QString quoteForShell(const QString& path) {
#ifdef Q_OS_WIN
    return path.contains(QLatin1Char(' ')) ? QLatin1Char('"') + path + QLatin1Char('"') : path;
#else
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_@%+=:,./-]+$"));
    if (plain.match(path).hasMatch()) {
        return path;
    }
    QString inner = path;
    inner.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + inner + QLatin1Char('\'');
#endif
}

QIcon colorIcon(const QColor& color) {
    if (!color.isValid()) {
        return {};
    }
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(4, 4, 16, 16);
    painter.end();
    return QIcon(pixmap);
}

struct NamedColor {
    const char* name;
    QRgb rgb;
};
constexpr NamedColor kTabColors[] = {
    {QT_TRANSLATE_NOOP("MainWindow", "Red"), 0xE06C75},    {QT_TRANSLATE_NOOP("MainWindow", "Orange"), 0xD19A66},
    {QT_TRANSLATE_NOOP("MainWindow", "Yellow"), 0xE5C07B}, {QT_TRANSLATE_NOOP("MainWindow", "Green"), 0x98C379},
    {QT_TRANSLATE_NOOP("MainWindow", "Blue"), 0x61AFEF},   {QT_TRANSLATE_NOOP("MainWindow", "Purple"), 0xC678DD},
};

void applyUiTheme(wt::session::UiTheme theme) {
    static wt::session::UiTheme current = wt::session::UiTheme::System;
    if (theme == current) {
        return;
    }
    current = theme;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QGuiApplication::styleHints()->setColorScheme(theme == wt::session::UiTheme::Dark    ? Qt::ColorScheme::Dark
                                                  : theme == wt::session::UiTheme::Light ? Qt::ColorScheme::Light
                                                                                         : Qt::ColorScheme::Unknown);
#else
    static const QString systemStyle = QApplication::style()->name();
    if (theme == wt::session::UiTheme::System) {
        QApplication::setStyle(systemStyle);
        QApplication::setPalette(QPalette());
        return;
    }
    // Fusion is the style that follows the palette everywhere.
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    const bool dark = theme == wt::session::UiTheme::Dark;
    QPalette palette(dark ? QColor(0x2B, 0x2D, 0x30) : QColor(0xEF, 0xEF, 0xEF));
    if (dark) {
        palette.setColor(QPalette::Base, QColor(0x1E, 0x1F, 0x22));
        palette.setColor(QPalette::Highlight, QColor(0x2F, 0x65, 0xCA));
    }
    QApplication::setPalette(palette);
#endif
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Settings that belong to the window

void MainWindow::updateSettings(const std::function<void(wt::session::Settings&)>& change) {
    wt::session::Settings settings = m_context->settings();
    change(settings);
    if (!m_context->setSettings(settings)) {
        reportError(tr("Could not save settings: %1").arg(m_context->lastError()));
    }
}

void MainWindow::applyWindowSettings() {
    const wt::session::WindowSettings& window = m_context->settings().window;
    applyUiTheme(window.theme);
    if (const qreal opacity = window.opacity / 100.0; qAbs(windowOpacity() - opacity) > 0.004) {
        setWindowOpacity(opacity);
    }
    m_toolBar->setVisible(window.toolBar && !m_focusMode);
    if (window.sessionPanel && !m_sessionPanel) {
        createSessionPanel();
    }
    if (m_sessionDock) {
        m_sessionDock->setVisible(window.sessionPanel && !m_focusMode);
    }
    if (window.quickBar && !m_quickBar) {
        m_quickBar = new QuickBar(this);
        addToolBar(Qt::BottomToolBarArea, m_quickBar);
        connect(m_quickBar, &QuickBar::commandTriggered, this, [this](const QByteArray& bytes) {
            sendToTarget(bytes, CommandSender::Target::ActivePane);
        });
        connect(m_quickBar, &QuickBar::editRequested, this, &MainWindow::editQuickCommands);
    }
    if (m_quickBar) {
        m_quickBar->setCommands(window.quickCommands);
        m_quickBar->setVisible(window.quickBar && !m_focusMode);
    }
    const std::pair<Action, bool> toggles[] = {{Action::SessionPanel, window.sessionPanel},
                                               {Action::ToolBar, window.toolBar},
                                               {Action::QuickBar, window.quickBar},
                                               {Action::ToggleTimestamps, window.timestamps},
                                               {Action::FreeType, window.freeType}};
    for (const auto& [id, on] : toggles) {
        const QSignalBlocker blocker(action(id));
        action(id)->setChecked(on);
    }
    if (window.lockMinutes > 0) {
        m_idleTimer.start(std::max(1, window.lockMinutes) * 60 * 1000);
    } else {
        m_idleTimer.stop();
    }
}

// ---------------------------------------------------------------------------------------------
// Tool bar and session side bar

void MainWindow::createToolBar() {
    using Icons::Glyph;
    m_toolBar = new QToolBar(tr("Tool Bar"), this);
    m_toolBar->setObjectName(QStringLiteral("ToolBar"));
    m_toolBar->setMovable(false);
    m_toolBar->setIconSize(QSize(20, 20));
    m_toolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    addToolBar(Qt::TopToolBarArea, m_toolBar);
    const auto add = [this](Action id, Glyph glyph) {
        QAction* item = action(id);
        item->setIcon(Icons::icon(glyph));
        item->setIconVisibleInMenu(false);
        m_toolBar->addAction(item);
    };
    add(Action::SessionPanel, Glyph::Sidebar);
    m_toolBar->addSeparator();
    add(Action::NewTab, Glyph::NewTab);
    add(Action::NewSshSession, Glyph::NewSession);
    if (auto* button = qobject_cast<QToolButton*>(m_toolBar->widgetForAction(action(Action::NewSshSession)))) {
        auto* kinds = new QMenu(button);
        for (const Action id : {Action::NewSshSession, Action::NewTelnetSession, Action::NewTcpSession,
                                Action::NewSerialSession, Action::ImportSessions, Action::SessionManager}) {
            kinds->addAction(action(id));
        }
        button->setMenu(kinds);
        button->setPopupMode(QToolButton::MenuButtonPopup);
    }
    add(Action::Reconnect, Glyph::Reconnect);
    m_toolBar->addSeparator();
    add(Action::SplitRight, Glyph::SplitRight);
    add(Action::SplitDown, Glyph::SplitDown);
    add(Action::Find, Glyph::Find);
    m_toolBar->addSeparator();
    add(Action::LocalFiles, Glyph::LocalFiles);
    add(Action::ToggleFileBrowser, Glyph::RemoteFiles);
    add(Action::RemoteMonitor, Glyph::Monitor);
    add(Action::CommandSender, Glyph::Send);
    auto* space = new QWidget(m_toolBar);
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_toolBar->addWidget(space);
    add(Action::CommandPalette, Glyph::Palette);
    add(Action::Settings, Glyph::Settings);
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

void MainWindow::createSessionPanel() {
    m_sessionDock = new QDockWidget(tr("Sessions"), this);
    m_sessionDock->setObjectName(QStringLiteral("SessionDock"));
    m_sessionPanel = new SessionPanel(m_context, m_sessionDock);
    m_sessionDock->setWidget(m_sessionPanel);
    addDockWidget(Qt::LeftDockWidgetArea, m_sessionDock);
    connect(m_sessionDock, &QDockWidget::visibilityChanged, this, [this] {
        // Closed with its own button: remember it like the menu entry does.
        if (m_sessionDock->isHidden() && !m_closing && !m_focusMode && m_context->settings().window.sessionPanel) {
            updateSettings([](wt::session::Settings& s) { s.window.sessionPanel = false; });
        }
    });
    connect(m_sessionPanel, &SessionPanel::openRequested, this, &MainWindow::openProfile);
    connect(m_sessionPanel, &SessionPanel::localShellRequested, this, &MainWindow::newTab);
    connect(m_sessionPanel, &SessionPanel::createRequested, this, &MainWindow::newSession);
    connect(m_sessionPanel, &SessionPanel::importRequested, this, &MainWindow::importSessions);
    connect(m_sessionPanel, &SessionPanel::failed, this, &MainWindow::reportError);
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

// ---------------------------------------------------------------------------------------------
// Command palette

void MainWindow::showPalette(QList<CommandPalette::Entry> entries, const QString& placeholder) {
    if (!m_palette) {
        m_palette = new CommandPalette(this);
        connect(m_palette, &CommandPalette::closed, this, [this] {
            if (TerminalPane* pane = activePane()) {
                pane->setFocus();
            }
        });
    }
    m_palette->open(std::move(entries), placeholder);
}

void MainWindow::showCommandPalette() {
    QList<CommandPalette::Entry> entries;
    for (const auto& info : wt::session::allActions()) {
        QAction* item = action(info.action);
        if (info.action == Action::CommandPalette || !item->isEnabled() || !item->isVisible()) {
            continue;
        }
        QString title = item->text();
        title.remove(QStringLiteral("..."));
        entries.append({title, item->shortcut().toString(QKeySequence::NativeText), [item] { item->trigger(); }});
    }
    for (const auto& profile : m_context->sessions().profiles()) {
        const std::string id = profile.id;
        const QString group = QString::fromStdString(profile.group);
        entries.append({tr("Open: %1").arg(QString::fromStdString(profile.name)),
                        group.isEmpty() ? tr("Session") : group, [this, id] {
                            if (const auto* saved = m_context->sessions().find(id)) {
                                openProfile(*saved);
                            }
                        }});
    }
    for (const auto& command : m_context->settings().window.quickCommands) {
        const QByteArray bytes = QuickBar::bytesFor(command);
        entries.append({tr("Send: %1").arg(QString::fromStdString(command.name.empty() ? command.text : command.name)),
                        tr("Quick command"),
                        [this, bytes] { sendToTarget(bytes, CommandSender::Target::ActivePane); }});
    }
    if (m_themeMenu) {
        for (QAction* theme : m_themeMenu->actions()) {
            if (!theme->isSeparator()) {
                entries.append({tr("Theme: %1").arg(theme->text()), QString(), [theme] { theme->trigger(); }});
            }
        }
    }
    showPalette(std::move(entries), tr("Type a command, session or theme"));
}

void MainWindow::showTabSearch() {
    QList<CommandPalette::Entry> entries;
    for (int i = 0; i < m_tabs->count(); ++i) {
        TerminalTab* tab = tabAt(i);
        const QList<TerminalPane*> panes = tab->panes();
        for (TerminalPane* pane : panes) {
            const QString title = panes.size() == 1 ? tab->title() : tab->title() + QStringLiteral(" ▸ ") + pane->title();
            QPointer<TerminalTab> guardedTab(tab);
            QPointer<TerminalPane> guardedPane(pane);
            entries.append({title, tr("Tab %1").arg(i + 1), [this, guardedTab, guardedPane] {
                                if (guardedTab && guardedPane) {
                                    m_tabs->setCurrentWidget(guardedTab);
                                    guardedTab->setActivePane(guardedPane);
                                }
                            }});
        }
    }
    showPalette(std::move(entries), tr("Go to tab"));
}

// ---------------------------------------------------------------------------------------------
// Sending text

void MainWindow::sendToTarget(const QByteArray& bytes, CommandSender::Target target) {
    QList<TerminalPane*> panes;
    switch (target) {
    case CommandSender::Target::ActivePane:
        if (TerminalPane* pane = activePane()) {
            // As if it was typed: it is broadcast and recorded like keystrokes.
            pane->session()->sendInput({bytes.constData(), static_cast<std::size_t>(bytes.size())});
            pane->setFocus();
        }
        return;
    case CommandSender::Target::Tab:
        if (TerminalTab* tab = currentTab()) {
            panes = tab->panes();
        }
        break;
    case CommandSender::Target::AllTabs: panes = allPanes(); break;
    }
    for (TerminalPane* pane : panes) {
        if (pane->session()->isRunning()) {
            pane->session()->sendBytes({bytes.constData(), static_cast<std::size_t>(bytes.size())});
        }
    }
}

void MainWindow::setCommandSenderVisible(bool visible) {
    if (visible && !m_senderDock) {
        m_senderDock = new QDockWidget(tr("Command Sender"), this);
        m_senderDock->setObjectName(QStringLiteral("CommandSenderDock"));
        m_sender = new CommandSender(m_senderDock);
        m_senderDock->setWidget(m_sender);
        addDockWidget(Qt::BottomDockWidgetArea, m_senderDock);
        connect(m_sender, &CommandSender::lineReady, this, [this](const QByteArray& bytes, CommandSender::Target target) {
            if (target == CommandSender::Target::ActivePane) { // the editor keeps the focus
                if (TerminalPane* pane = activePane()) {
                    pane->session()->sendInput({bytes.constData(), static_cast<std::size_t>(bytes.size())});
                }
            } else {
                sendToTarget(bytes, target);
            }
        });
        trackDock(m_senderDock, Action::CommandSender);
    }
    showDock(m_senderDock, Action::CommandSender, visible);
    if (visible) {
        m_sender->editor()->setFocus();
    }
}

void MainWindow::trackDock(QDockWidget* dock, Action id) {
    connect(dock, &QDockWidget::visibilityChanged, this, [this, id, dock] {
        // (Also emitted when the dock is behind another tab or the window is minimised.)
        if (dock->isHidden() && !m_closing && !m_focusMode) {
            const QSignalBlocker blocker(action(id));
            action(id)->setChecked(false);
        }
    });
}

void MainWindow::showDock(QDockWidget* dock, Action id, bool visible) {
    if (dock) {
        dock->setVisible(visible);
        if (visible) {
            dock->raise();
        }
    }
    const QSignalBlocker blocker(action(id));
    action(id)->setChecked(visible);
}

void MainWindow::editQuickCommands() {
    QuickCommandsDialog dialog(m_context->settings().window.quickCommands, this);
    if (dialog.exec() == QDialog::Accepted) {
        updateSettings([&](wt::session::Settings& s) { s.window.quickCommands = dialog.commands(); });
    }
}

// ---------------------------------------------------------------------------------------------
// Macros

void MainWindow::setMacroRecording(bool enabled) {
    if (enabled) {
        m_macro = QByteArray();
        m_macroPane = activePane();
        if (!m_macroPane) {
            enabled = false;
        }
    }
    {
        const QSignalBlocker blocker(action(Action::RecordMacro));
        action(Action::RecordMacro)->setChecked(enabled);
    }
    if (enabled) {
        statusBar()->showMessage(tr("Recording what you type. Choose Record Macro again to stop."), 8000);
        return;
    }
    const QByteArray recorded = std::exchange(m_macro, std::nullopt).value_or(QByteArray());
    m_macroPane.clear();
    if (recorded.isEmpty()) {
        statusBar()->showMessage(tr("Nothing was recorded"), 5000);
        return;
    }
    auto* dialog = new QInputDialog(this);
    dialog->setObjectName(QStringLiteral("macroNameDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Save Macro"));
    dialog->setLabelText(tr("Name of the macro (it is added to the quick commands):"));
    dialog->setTextValue(tr("Macro %1").arg(m_context->settings().window.quickCommands.size() + 1));
    connect(dialog, &QInputDialog::textValueSelected, this, [this, recorded](const QString& name) {
        updateSettings([&](wt::session::Settings& s) {
            s.window.quickCommands.push_back(
                {name.trimmed().toStdString(), wt::session::escapeTriggerText(recorded.toStdString()), false});
            s.window.quickBar = true;
        });
    });
    dialog->open();
}

// ---------------------------------------------------------------------------------------------
// Pasting and searching

void MainWindow::pasteInto(TerminalPane* pane, const QString& text, bool preview) {
    if (!pane || text.isEmpty()) {
        return;
    }
    const bool multiline = text.trimmed().contains(QLatin1Char('\n')) || text.trimmed().contains(QLatin1Char('\r'));
    // With bracketed paste the shell shows the text and waits for Enter by itself.
    const bool risky = multiline && !pane->session()->terminal().modes().bracketedPaste;
    if (!preview && !(risky && m_context->settings().window.confirmMultilinePaste)) {
        pane->terminal()->paste(text);
        return;
    }
    auto* dialog = new PasteDialog(text, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QPointer<TerminalPane> guarded(pane);
    connect(dialog, &QDialog::accepted, this, [this, dialog, guarded] {
        if (guarded) {
            guarded->terminal()->paste(dialog->text());
            guarded->setFocus();
        }
        if (dialog->dontAskAgain()) {
            updateSettings([](wt::session::Settings& s) { s.window.confirmMultilinePaste = false; });
        }
    });
    dialog->open();
}

void MainWindow::searchOnline() {
    TerminalWidget* view = terminalWidget();
    const QString text = view ? view->selectedText().simplified().left(1000) : QString();
    if (text.isEmpty()) {
        statusBar()->showMessage(tr("Select some text to search for first"), 5000);
        return;
    }
    QString address = QString::fromStdString(m_context->settings().window.searchUrl);
    address.replace(QStringLiteral("%s"), QString::fromLatin1(QUrl::toPercentEncoding(text)));
    QDesktopServices::openUrl(QUrl(address, QUrl::StrictMode));
}

// ---------------------------------------------------------------------------------------------
// Tabs

void MainWindow::duplicateTab(int index) {
    TerminalTab* source = tabAt(index);
    if (!source) {
        return;
    }
    const wt::session::LayoutNode layout = source->captureLayout();
    TerminalPane* anchor = createPane();
    TerminalTab* tab = addTab(anchor);
    m_tabs->tabBar()->moveTab(m_tabs->indexOf(tab), index + 1);
    tab->setCustomTitle(source->customTitle());
    tab->setColor(source->color());
    restoreNode(tab, layout, anchor);
    updateTitles();
}

void MainWindow::renameTab(int index) {
    TerminalTab* tab = tabAt(index);
    if (!tab) {
        return;
    }
    auto* dialog = new QInputDialog(this);
    dialog->setObjectName(QStringLiteral("renameTabDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Rename Tab"));
    dialog->setLabelText(tr("Title (empty: follow the program):"));
    dialog->setTextValue(tab->title());
    QPointer<TerminalTab> guarded(tab);
    connect(dialog, &QInputDialog::textValueSelected, this, [guarded](const QString& title) {
        if (guarded) {
            guarded->setCustomTitle(title);
        }
    });
    dialog->open();
}

void MainWindow::closeTabs(const QList<int>& indexes) {
    QList<TerminalTab*> tabs;
    int running = 0;
    for (int index : indexes) {
        if (TerminalTab* tab = tabAt(index)) {
            tabs << tab;
            for (TerminalPane* pane : tab->panes()) {
                running += pane->session()->isRunning() ? 1 : 0;
            }
        }
    }
    if (running > 0 && !confirmClosing(tr("%n session(s) are still running. Close the tabs anyway?", nullptr, running))) {
        return;
    }
    for (TerminalTab* tab : tabs) {
        closeTab(m_tabs->indexOf(tab));
    }
}

void MainWindow::closeOtherTabs(int index) {
    QList<int> others;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (i != index) {
            others << i;
        }
    }
    closeTabs(others);
}

void MainWindow::closeTabsToRight(int index) {
    QList<int> right;
    for (int i = index + 1; i < m_tabs->count(); ++i) {
        right << i;
    }
    closeTabs(right);
}

void MainWindow::fillTabMenu(QMenu* menu, int index) {
    QPointer<TerminalTab> tab(tabAt(index));
    menu->addAction(action(Action::RenameTab)->text(), this, [this, tab] { renameTab(m_tabs->indexOf(tab)); });
    QMenu* colors = menu->addMenu(tr("Colour"));
    auto setColor = [tab](const QColor& color) {
        if (tab) {
            tab->setColor(color);
        }
    };
    colors->addAction(tr("None"), this, [setColor] { setColor({}); });
    for (const NamedColor& color : kTabColors) {
        const QColor value = QColor::fromRgb(color.rgb);
        colors->addAction(colorIcon(value), tr(color.name), this, [setColor, value] { setColor(value); });
    }
    colors->addAction(tr("Other..."), this, [this, setColor, tab] {
        const TerminalTab* current = tab;
        const QColor chosen = QColorDialog::getColor(current ? current->color() : QColor(), this);
        if (chosen.isValid()) {
            setColor(chosen);
        }
    });
    menu->addAction(action(Action::DuplicateTab)->text(), this, [this, tab] { duplicateTab(m_tabs->indexOf(tab)); });
    menu->addSeparator();
    menu->addAction(action(Action::CloseTab)->text(), this, [this, tab] { closeTab(m_tabs->indexOf(tab)); });
    QAction* others = menu->addAction(action(Action::CloseOtherTabs)->text(), this,
                                      [this, tab] { closeOtherTabs(m_tabs->indexOf(tab)); });
    others->setEnabled(m_tabs->count() > 1);
    QAction* right = menu->addAction(action(Action::CloseTabsToRight)->text(), this,
                                     [this, tab] { closeTabsToRight(m_tabs->indexOf(tab)); });
    right->setEnabled(index + 1 < m_tabs->count());
}

void MainWindow::updateTabIcon(int index) {
    TerminalTab* tab = tabAt(index);
    const QRgb shown = m_tabs->tabBar()->tabData(index).toUInt();
    const QRgb wanted = tab && tab->color().isValid() ? tab->color().rgb() : 0;
    if (shown != wanted) {
        m_tabs->setTabIcon(index, colorIcon(tab->color()));
        m_tabs->tabBar()->setTabData(index, wanted);
    }
}

// ---------------------------------------------------------------------------------------------
// Focus mode, full screen, lock screen

void MainWindow::setFocusMode(bool enabled) {
    if (enabled == m_focusMode) {
        return;
    }
    m_focusMode = enabled;
    if (enabled) {
        m_hiddenForFocus.clear();
        QList<QWidget*> chrome{statusBar(), m_toolBar, m_quickBar, m_senderDock};
        if (!menuBar()->isNativeMenuBar()) {
            chrome << menuBar();
        }
        for (QDockWidget* dock : findChildren<QDockWidget*>()) {
            if (!chrome.contains(dock)) {
                chrome << dock;
            }
        }
        for (QWidget* widget : std::as_const(chrome)) {
            if (widget && !widget->isHidden()) {
                m_hiddenForFocus << widget;
                widget->hide();
            }
        }
        m_tabs->tabBar()->hide();
    } else {
        for (const QPointer<QWidget>& widget : std::as_const(m_hiddenForFocus)) {
            if (widget) {
                widget->show();
            }
        }
        m_hiddenForFocus.clear();
        m_tabs->tabBar()->show();
        applyWindowSettings();
    }
    const QSignalBlocker blocker(action(Action::FocusMode));
    action(Action::FocusMode)->setChecked(enabled);
    if (TerminalPane* pane = activePane()) {
        pane->setFocus();
    }
}

void MainWindow::setFullScreen(bool enabled) {
    setWindowState(enabled ? windowState() | Qt::WindowFullScreen : windowState() & ~Qt::WindowFullScreen);
    const QSignalBlocker blocker(action(Action::FullScreen));
    action(Action::FullScreen)->setChecked(enabled);
}

LockScreen* MainWindow::lockScreenWidget() const {
    return m_lockScreen;
}

bool MainWindow::canLockScreen() const {
    return !m_context->settings().window.lockPassword.empty() || m_context->vaultExists();
}

bool MainWindow::lockScreen() {
    if (m_lockScreen) {
        return true;
    }
    if (!canLockScreen()) {
        const auto password = LockScreen::askNewPassword(this);
        if (!password) {
            return false;
        }
        updateSettings([&](wt::session::Settings& s) {
            s.window.lockPassword = LockScreen::hashPassword(*password).toStdString();
        });
    }
    // Dialogs would stay usable in front of the lock screen.
    for (int i = 0; i < 16; ++i) {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) {
            break;
        }
        dialog->reject();
    }
    if (m_palette) {
        m_palette->hide();
    }
    const QString hash = QString::fromStdString(m_context->settings().window.lockPassword);
    AppContext* context = m_context;
    m_context->lockVault();
    m_lockScreen = new LockScreen(
        [hash, context](const QString& password) {
            return hash.isEmpty() ? context->checkMasterPassword(password) : LockScreen::checkPassword(password, hash);
        },
        this);
    // The menu bar of macOS is outside the window.
    m_disabledByLock.clear();
    for (QAction* item : findChildren<QAction*>()) {
        if (item->isEnabled() && !item->isSeparator() && item->menuRole() != QAction::QuitRole) {
            item->setEnabled(false);
            m_disabledByLock << item;
        }
    }
    connect(m_lockScreen, &LockScreen::unlocked, this, [this] {
        m_lockScreen.clear();
        for (const QPointer<QAction>& item : std::as_const(m_disabledByLock)) {
            if (item) {
                item->setEnabled(true);
            }
        }
        m_disabledByLock.clear();
        syncPaneActions();
        if (TerminalPane* pane = activePane()) {
            pane->setFocus();
        }
        applyWindowSettings(); // restarts the idle timer
    });
    return true;
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
    case QEvent::MouseMove:
    case QEvent::InputMethod:
        if (m_idleTimer.isActive()) {
            // Restarting a timer on every mouse move would be wasteful.
            if (m_idleTimer.interval() - m_idleTimer.remainingTime() > 1000) {
                m_idleTimer.start();
            }
        }
        break;
    default: break;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        if (QAction* fullScreen = action(Action::FullScreen)) {
            const QSignalBlocker blocker(fullScreen);
            fullScreen->setChecked(isFullScreen());
        }
    }
}

void MainWindow::contextMenuEntries(TerminalPane* pane, QMenu* menu) {
    menu->addSeparator();
    if (pane->terminal()->session() && pane->session()->terminal().hasSelection()) {
        menu->addAction(action(Action::SearchOnline));
    }
    menu->addAction(action(Action::PasteDialog));
    menu->addSeparator();
    menu->addAction(action(Action::SplitRight));
    menu->addAction(action(Action::SplitDown));
    menu->addAction(action(Action::ClosePane));
    menu->addSeparator();
    if (QPointer<TmuxClient> tmux(TmuxClient::of(pane)); tmux) {
        menu->addAction(tr("New tmux Window"), tmux.data(), &TmuxClient::newWindow);
        menu->addAction(tr("Detach from tmux"), tmux.data(), &TmuxClient::detach);
        menu->addSeparator();
    }
    menu->addAction(action(Action::Find));
    menu->addAction(action(Action::LocalMode));
    TerminalWidget* view = pane->terminal();
    const std::int64_t row = view->currentRow();
    if (const auto command = view->commandAt(row); command && pane->session()->terminal().commandOutput(*command)) {
        menu->addSeparator();
        menu->addAction(action(Action::ToggleFold));
        menu->addAction(tr("Select Output"), view, [view, row] { view->selectOutput(row); });
        menu->addAction(tr("Copy Output"), view, [view, row] {
            view->selectOutput(row);
            view->copySelection();
        });
    }
}

void MainWindow::setLocalMode(bool enabled) {
    if (TerminalWidget* view = terminalWidget()) {
        view->setLocalMode(enabled);
        view->setFocus();
    }
    syncLocalMode();
}

void MainWindow::syncLocalMode() {
    const TerminalWidget* view = terminalWidget();
    const bool on = view && view->isLocalMode();
    {
        const QSignalBlocker blocker(action(Action::LocalMode));
        action(Action::LocalMode)->setChecked(on);
    }
    if (on && !m_modeLabel) {
        m_modeLabel = new QLabel(this);
        m_modeLabel->setObjectName(QStringLiteral("modeIndicator"));
        m_modeLabel->setStyleSheet(QStringLiteral("QLabel { color: #e5c07b; font-weight: bold; }"));
        m_modeLabel->setText(tr("Local mode: hjkl move, v select, y copy, / find, q leave"));
        statusBar()->addPermanentWidget(m_modeLabel);
    }
    if (m_modeLabel) {
        m_modeLabel->setVisible(on);
    }
}

// ---------------------------------------------------------------------------------------------
// File transfers inside the session

void MainWindow::sendFiles(TerminalPane* pane, const QStringList& files) {
    if (!pane || !pane->session()->isRunning()) {
        return;
    }
    TransferDialog dialog(true, {}, this);
    dialog.setFiles(files);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const auto options = dialog.options();
    if (dialog.startRemote()) {
        QStringList chosen;
        for (const std::string& file : options.files) {
            chosen << QString::fromStdString(file);
        }
        pane->transferBar()->setPendingFiles(chosen);
        pane->session()->sendBytes("rz\r");
    } else {
        pane->session()->startTransfer(options);
    }
}

void MainWindow::receiveFiles(TerminalPane* pane) {
    if (!pane || !pane->session()->isRunning()) {
        return;
    }
    TransferDialog dialog(false, pane->downloadDirectory(), this);
    if (dialog.exec() == QDialog::Accepted) {
        pane->session()->startTransfer(dialog.options());
    }
}

QString MainWindow::terminalDirectory(const TerminalPane* pane) {
    if (const QString reported = pane->reportedDirectory(); !reported.isEmpty()) {
        return reported;
    }
    // Many servers put "user@host: directory" into the title instead.
    static const QRegularExpression title(QStringLiteral("^[^@\\s]+@[^:\\s]+:\\s*([~/].*)$"));
    const auto match = title.match(QString::fromStdString(pane->session()->terminal().title()));
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

void MainWindow::followDirectory() {
    TerminalPane* pane = activePane();
    if (!pane) {
        return;
    }
    const QString directory = terminalDirectory(pane);
    // Compare with the pane, too: another tab may be in a directory of the same name.
    const QString key = QString::number(reinterpret_cast<quintptr>(pane)) + directory;
    const bool byUser = sender() != &m_followTimer;
    if (directory.isEmpty() || (key == m_followed && !byUser)) {
        return;
    }
    if (!pane->isRemote()) {
        if (m_localFiles && m_localDock->isVisible() && m_localFiles->currentPath() != directory &&
            QFileInfo(directory).isDir()) {
            m_localFiles->navigate(directory);
        }
        m_followed = key;
        return;
    }
#ifdef WT_HAVE_SSH
    if (m_fileBrowser && m_fileDock->isVisible() && !m_fileBrowser->isBusy()) {
        m_fileBrowser->followTo(directory);
        m_followed = key;
    }
#endif
}

void MainWindow::setLocalFilesVisible(bool visible) {
    if (visible && !m_localDock) {
        m_localDock = new QDockWidget(tr("Local Files"), this);
        m_localDock->setObjectName(QStringLiteral("LocalFilesDock"));
        m_localFiles = new LocalFilesPanel(m_localDock);
        m_localDock->setWidget(m_localFiles);
        addDockWidget(Qt::LeftDockWidgetArea, m_localDock);
        trackDock(m_localDock, Action::LocalFiles);
        connect(m_localFiles, &LocalFilesPanel::errorOccurred, this,
                [this](const QString& message) { statusBar()->showMessage(message, 8000); });
        connect(m_localFiles, &LocalFilesPanel::insertRequested, this, [this](const QStringList& files) {
            if (TerminalPane* pane = activePane()) {
                insertPaths(pane, files);
            }
        });
        connect(m_localFiles, &LocalFilesPanel::terminalRequested, this, [this](const QString& directory) {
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
        connect(m_localFiles, &LocalFilesPanel::menuAboutToShow, this,
                [this] { m_localFiles->setUploadEnabled(m_fileBrowser && m_fileBrowser->isConnected()); });
        connect(m_localFiles, &LocalFilesPanel::uploadRequested, this, [this](const QStringList& files) {
            if (m_fileBrowser && m_fileBrowser->isConnected()) {
                m_fileBrowser->uploadFiles(files);
            }
        });
#endif
    }
    showDock(m_localDock, Action::LocalFiles, visible);
    if (visible) {
        m_followed.clear();
        followDirectory();
    }
}

void MainWindow::insertPaths(TerminalPane* pane, const QStringList& files) {
    QStringList quoted;
    for (const QString& file : files) {
        quoted << quoteForShell(file);
    }
    pane->terminal()->paste(quoted.join(QLatin1Char(' ')) + QLatin1Char(' '));
    pane->terminal()->setFocus();
}

void MainWindow::onFilesDropped(TerminalPane* pane, const QStringList& files) {
    if (!pane->isRemote()) {
        insertPaths(pane, files); // the program sees the same files
        return;
    }
    QMenu menu(this);
    connect(menu.addAction(tr("Send with ZMODEM (rz)...")), &QAction::triggered, this, [this, pane, files] { sendFiles(pane, files); });
    connect(menu.addAction(tr("Insert the Paths")), &QAction::triggered, this,
            [this, pane, files] { insertPaths(pane, files); });
    menu.exec(QCursor::pos());
}

// ---------------------------------------------------------------------------------------------
// Server monitor and network tools

void MainWindow::setMonitorVisible(bool visible) {
    if (visible && !m_monitorDock) {
        m_monitorDock = new QDockWidget(tr("Server Monitor"), this);
        m_monitorDock->setObjectName(QStringLiteral("MonitorDock"));
        m_monitor = new MonitorPanel(m_monitorDock);
        m_monitorDock->setWidget(m_monitor);
        addDockWidget(Qt::RightDockWidgetArea, m_monitorDock);
        trackDock(m_monitorDock, Action::RemoteMonitor);
        connect(m_monitorDock, &QDockWidget::visibilityChanged, this, &MainWindow::syncMonitor);
    }
    showDock(m_monitorDock, Action::RemoteMonitor, visible);
    syncMonitor();
}

void MainWindow::syncMonitor() {
    if (!m_monitor || m_closing) {
        return;
    }
    TerminalPane* pane = activePane();
    if (m_monitorDock->isHidden() || !pane) {
        m_monitor->stop(); // nothing runs on the server while nobody looks
        return;
    }
    if (!pane->isRemote()) {
        if (m_monitor->key() != QLatin1String("local")) {
            m_monitor->watchLocal();
        }
        return;
    }
#ifdef WT_HAVE_SSH
    const auto* backend = qobject_cast<SshBackend*>(pane->session()->backend());
    const auto shell = backend ? backend->shell() : nullptr;
    if (shell) {
        // Tabs on the same connection show the same machine.
        const QString key = QString::number(reinterpret_cast<quintptr>(shell->connection().get()));
        if (m_monitor->key() == key) {
            return;
        }
        const quint64 generation = m_monitor->begin(key, backend->description());
        // The server answers in its own time, so the command is started on a thread. `slot` holds
        // it afterwards; whoever comes last closes it.
        struct Slot {
            std::mutex mutex;
            std::unique_ptr<wt::ssh::SshShell> command;
            bool stopped = false;
        };
        auto slot = std::make_shared<Slot>();
        QPointer<MonitorPanel> panel(m_monitor);
        auto deliver = [panel](auto function) {
            QMetaObject::invokeMethod(QCoreApplication::instance(), [panel, function] {
                if (panel) {
                    function(panel.data());
                }
            });
        };
        wt::ssh::ShellOptions options;
        options.pty = false;
        options.command = wt::session::hostStatsScript(MonitorPanel::kIntervalSeconds);
        wt::ssh::SshShell::Callbacks callbacks;
        callbacks.onData = [deliver, generation](std::string_view chunk) {
            const QByteArray bytes(chunk.data(), static_cast<qsizetype>(chunk.size()));
            deliver([generation, bytes](MonitorPanel* target) { target->feed(generation, bytes); });
        };
        callbacks.onClosed = [deliver, generation](int, const std::string& error) {
            const QString text = QString::fromStdString(error);
            deliver([generation, text](MonitorPanel* target) { target->ended(generation, text); });
        };
        std::thread([slot, deliver, generation, options, callbacks, weak = std::weak_ptr<wt::ssh::SshShell>(shell)] {
            const auto alive = weak.lock();
            std::string error;
            auto command = alive ? wt::ssh::SshShell::share(*alive, options, callbacks, &error) : nullptr;
            if (!command) {
                const QString text = QString::fromStdString(error);
                deliver([generation, text](MonitorPanel* target) { target->ended(generation, text); });
                return;
            }
            const std::lock_guard lock(slot->mutex);
            if (!slot->stopped) {
                slot->command = std::move(command);
            }
        }).detach();
        m_monitor->setStopper([slot] {
            std::unique_ptr<wt::ssh::SshShell> command;
            {
                const std::lock_guard lock(slot->mutex);
                slot->stopped = true;
                command = std::move(slot->command);
            }
        });
        return;
    }
#endif
    m_monitor->showMessage(QStringLiteral("none"), tr("The monitor shows SSH sessions and this computer."));
}

void MainWindow::showNetworkTools() {
    TerminalPane* pane = activePane();
    const auto* profile = pane && pane->isRemote() ? pane->profile() : nullptr;
    const bool serial = profile && profile->kind == wt::session::SessionKind::Serial;
    auto* dialog = new NetworkToolsDialog(profile && !serial ? pane->hostName() : QString(), this);
    dialog->show();
}

// ---------------------------------------------------------------------------------------------
// Command outline

void MainWindow::setOutlineVisible(bool visible) {
    if (visible && !m_outlineDock) {
        m_outlineDock = new QDockWidget(tr("Command Outline"), this);
        m_outlineDock->setObjectName(QStringLiteral("OutlineDock"));
        m_outline = new OutlinePanel(m_outlineDock);
        m_outlineDock->setWidget(m_outline);
        addDockWidget(Qt::RightDockWidgetArea, m_outlineDock);
        trackDock(m_outlineDock, Action::CommandOutline);
    }
    showDock(m_outlineDock, Action::CommandOutline, visible);
    syncOutline();
}

void MainWindow::syncOutline() {
    if (m_outline && !m_closing) {
        m_outline->setView(m_outlineDock->isHidden() ? nullptr : terminalWidget());
    }
}

// ---------------------------------------------------------------------------------------------
// tmux

void MainWindow::startTmux(TerminalPane* gateway) {
    TmuxClient::Host host;
    host.createPane = [this] { return createPane(); };
    host.addTab = [this](TerminalPane* pane) { return addTab(pane); };
    host.removeTab = [this](TerminalTab* tab) {
        if (const int index = m_tabs->indexOf(tab); index >= 0) {
            closeTab(index);
        }
    };
    auto* client = new TmuxClient(gateway->session(), std::move(host), this);
    m_tmux.append(client);
    connect(client, &TmuxClient::finished, this, [this, client] {
        m_tmux.removeAll(client);
        client->deleteLater();
    });
}

void MainWindow::abandonTmux() {
    for (TmuxClient* client : std::as_const(m_tmux)) {
        client->abandon();
    }
}
