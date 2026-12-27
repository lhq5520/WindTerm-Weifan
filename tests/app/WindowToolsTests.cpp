// Command palette, quick bar, command sender, macros, tab menu, lock screen and the extras of the
// terminal view.

#include "AppContext.h"
#include "CommandPalette.h"
#include "CommandSender.h"
#include "LocalFilesPanel.h"
#include "LockScreen.h"
#include "MainWindow.h"
#include "PasteDialog.h"
#include "QuickBar.h"
#include "RecordingBackend.h"
#include "SettingsDialog.h"
#include "TerminalPane.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "TextFileEditor.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTest>
#include <QUrl>

using wt::session::Action;

namespace {

void click(TerminalWidget& view, int row, int column) {
    const QSize cell = view.cellSize();
    const QPoint pos(column * cell.width() + cell.width() / 2, row * cell.height() + cell.height() / 2);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, pos);
}

struct UrlCatcher : QObject {
    Q_OBJECT
public:
    QUrl last;
public Q_SLOTS:
    void open(const QUrl& url) { last = url; }
};

} // namespace

class WindowToolsTests : public QObject {
    Q_OBJECT

    struct Fixture {
        std::unique_ptr<AppContext> context{AppContext::createEphemeral()};
        MainWindow window{MainWindow::Options{}, context.get()};
        RecordingBackend* backend = nullptr;
        Fixture() {
            backend = RecordingBackend::attach(window.activePane());
            window.resize(900, 600);
            window.show();
        }
        TerminalWidget& view() { return *window.terminalWidget(); }
        void change(const std::function<void(wt::session::Settings&)>& edit) {
            auto settings = context->settings();
            edit(settings);
            context->setSettings(settings);
        }
    };

private Q_SLOTS:
    void paletteRanksAndRuns() {
        QVERIFY(CommandPalette::score(QStringLiteral("nt"), QStringLiteral("New Tab")) >
                CommandPalette::score(QStringLiteral("nt"), QStringLiteral("Find Next")));
        QVERIFY(!CommandPalette::score(QStringLiteral("xyz"), QStringLiteral("New Tab")));
        Fixture f;
        f.window.action(Action::CommandPalette)->trigger();
        QVERIFY(f.window.palette() && f.window.palette()->isVisible());
        f.window.palette()->setFilter(QStringLiteral("clear scroll"));
        QVERIFY(!f.window.palette()->visibleTitles().isEmpty());
        QVERIFY(f.window.palette()->visibleTitles().front().startsWith(QStringLiteral("Clear Scrollback")));
        f.backend->output("a\r\n" + QByteArray("line\r\n").repeated(200));
        QVERIFY(f.window.session()->terminal().scrollbackSize() > 0);
        f.window.palette()->runCurrent();
        QCOMPARE(f.window.session()->terminal().scrollbackSize(), std::size_t{0});
        QVERIFY(!f.window.palette()->isVisible());
    }

    void tabSearchSwitchesTabs() {
        Fixture f;
        TerminalPane* second = f.window.newTab();
        f.window.tabAt(1)->setCustomTitle(QStringLiteral("database"));
        QVERIFY(second);
        f.window.tabs()->setCurrentIndex(0);
        f.window.action(Action::SearchTabs)->trigger();
        f.window.palette()->setFilter(QStringLiteral("datab"));
        QCOMPARE(f.window.palette()->visibleTitles().size(), 1);
        f.window.palette()->runCurrent();
        QCOMPARE(f.window.tabs()->currentIndex(), 1);
    }

    void quickBarSendsCommands() {
        Fixture f;
        f.change([](auto& s) {
            s.window.quickBar = true;
            s.window.quickCommands = {{"disk", "df -h", true}, {"esc", "\\e:q!", false}};
        });
        QVERIFY(f.window.quickBar() && f.window.quickBar()->isVisible());
        f.window.quickBar()->actions().at(0)->trigger();
        f.window.quickBar()->actions().at(1)->trigger();
        QCOMPARE(f.backend->written, QByteArray("df -h\r\x1b:q!"));
        f.window.action(Action::QuickBar)->trigger();
        QVERIFY(!f.window.quickBar()->isVisible());
        QVERIFY(!f.context->settings().window.quickBar);
    }

    void commandSenderTargetsPanes() {
        Fixture f;
        wt::session::SessionProfile profile;
        profile.id = "second";
        profile.name = "second";
        profile.kind = wt::session::SessionKind::Local;
        profile.local.program = "/nonexistent"; // leaves a pane without a backend
        RecordingBackend* second = RecordingBackend::attach(f.window.openProfile(profile));
        QVERIFY(second);
        f.window.setCommandSenderVisible(true);
        CommandSender* sender = f.window.commandSender();
        sender->editor()->setPlainText(QStringLiteral("one\ntwo"));
        sender->setInterval(1);
        sender->send();
        QTRY_COMPARE(second->written, QByteArray("one\rtwo\r"));
        QVERIFY(f.backend->written.isEmpty());
        QTRY_VERIFY(!sender->isSending());
        sender->setTarget(CommandSender::Target::AllTabs);
        sender->setRepeat(2);
        sender->editor()->setPlainText(QStringLiteral("x"));
        sender->send();
        QTRY_COMPARE(f.backend->written, QByteArray("x\rx\r"));
    }

    void localFilesPanelFollowsAndInserts() {
        Fixture f;
        QTemporaryDir dir;
        const QString folder = QFileInfo(dir.path()).canonicalFilePath();
        QDir(folder).mkdir(QStringLiteral("sub dir"));
        f.window.action(Action::LocalFiles)->trigger();
        LocalFilesPanel* files = f.window.localFiles();
        QVERIFY(files && files->isVisible());
        f.backend->output("\x1b]7;file://" + folder.toUtf8() + "\x07");
        QTRY_COMPARE(files->currentPath(), folder);
        // Browsing elsewhere is not undone by more output from the same directory.
        files->navigate(folder + QStringLiteral("/sub dir"));
        f.backend->output("more");
        QTest::qWait(400);
        QCOMPARE(files->currentPath(), folder + QStringLiteral("/sub dir"));
        Q_EMIT files->insertRequested({folder + QStringLiteral("/sub dir")});
        QVERIFY(f.backend->written.contains("/sub dir"));
#ifndef Q_OS_WIN
        QVERIFY(f.backend->written.startsWith('\'')); // quoted
#endif
        f.window.action(Action::LocalFiles)->trigger();
        QVERIFY(!files->isVisible());
    }

    void textEditorKeepsTheFormatOfTheFile() {
        QVERIFY(TextFileEditor::canEdit("a\nb"));
        QVERIFY(!TextFileEditor::canEdit(QByteArray("a\0b", 3)));
        QVERIFY(!TextFileEditor::canEdit("\xff\xfe"));
        QVERIFY(!TextFileEditor::canEdit("a\r\nb\n")); // mixed line endings
        for (const QByteArray& text : {QByteArray("a\nb\n"), QByteArray("\xEF\xBB\xBF" "a\r\nb"), QByteArray()}) {
            TextFileEditor editor(QStringLiteral("x"), text);
            QCOMPARE(editor.contents(), text);
            QVERIFY(!editor.isModified());
        }
    }

    void macroIsRecordedAndReplayed() {
        Fixture f;
        f.window.action(Action::RecordMacro)->trigger();
        QTest::keyClicks(&f.view(), QStringLiteral("ls"));
        QTest::keyClick(&f.view(), Qt::Key_Return);
        QTest::keyClick(&f.view(), Qt::Key_Up);
        f.window.action(Action::RecordMacro)->trigger();
        auto* dialog = f.window.findChild<QInputDialog*>(QStringLiteral("macroNameDialog"));
        QVERIFY(dialog);
        dialog->setTextValue(QStringLiteral("list"));
        dialog->accept();
        const auto& commands = f.context->settings().window.quickCommands;
        QCOMPARE(commands.size(), std::size_t{1});
        QCOMPARE(commands[0].name, std::string("list"));
        const QByteArray typed = std::exchange(f.backend->written, {});
        f.window.quickBar()->actions().at(0)->trigger();
        QCOMPARE(f.backend->written, typed);
        QCOMPARE(typed, QByteArray("ls\r\x1b[A"));
    }

    void multilinePasteIsShownFirst() {
        Fixture f;
        QApplication::clipboard()->setText(QStringLiteral("echo 1  \necho 2\n"));
        f.window.action(Action::Paste)->trigger();
        auto* dialog = f.window.findChild<PasteDialog*>();
        QVERIFY(dialog);
        QVERIFY(f.backend->written.isEmpty());
        dialog->trimLines()->setChecked(true);
        dialog->accept();
        QVERIFY(f.backend->written.contains("echo 1\recho 2"));
        // Single lines and bracketed paste go straight through.
        QTRY_VERIFY(!f.window.findChild<PasteDialog*>());
        f.backend->written.clear();
        QApplication::clipboard()->setText(QStringLiteral("whoami"));
        f.window.action(Action::Paste)->trigger();
        QCOMPARE(f.backend->written, QByteArray("whoami"));
        f.backend->output("\x1b[?2004h");
        QApplication::clipboard()->setText(QStringLiteral("a\nb"));
        f.window.action(Action::Paste)->trigger();
        QVERIFY(f.backend->written.contains("\x1b[200~a"));
    }

    void searchOnlineOpensTheUrl() {
        Fixture f;
        UrlCatcher catcher;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &catcher, "open");
        f.backend->output("segfault at 0x&=");
        f.view().selectAll();
        f.window.searchOnline();
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        QCOMPARE(catcher.last.toEncoded(), QByteArray("https://www.google.com/search?q=segfault%20at%200x%26%3D"));
    }

    void tabsCanBeRenamedColouredAndClosed() {
        Fixture f;
        f.window.newTab();
        f.window.newTab();
        QCOMPARE(f.window.tabCount(), 3);
        f.window.renameTab(1);
        auto* dialog = f.window.findChild<QInputDialog*>(QStringLiteral("renameTabDialog"));
        QVERIFY(dialog);
        dialog->setTextValue(QStringLiteral("web & db"));
        dialog->accept();
        QCOMPARE(f.window.tabs()->tabText(1), QStringLiteral("web && db"));
        QMenu menu;
        f.window.fillTabMenu(&menu, 1);
        QMenu* colors = nullptr;
        for (QAction* item : menu.actions()) {
            colors = item->menu() ? item->menu() : colors;
        }
        QVERIFY(colors);
        colors->actions().at(1)->trigger();
        QVERIFY(f.window.tabAt(1)->color().isValid());
        QVERIFY(!f.window.tabs()->tabIcon(1).isNull());
        // Both survive a restart.
        const auto state = f.window.captureState();
        QCOMPARE(state.tabs[1].title, std::string("web & db"));
        QCOMPARE(state.tabs[1].color, f.window.tabAt(1)->color().name().toStdString());
        f.window.duplicateTab(1);
        QCOMPARE(f.window.tabCount(), 4);
        QCOMPARE(f.window.tabAt(2)->customTitle(), QStringLiteral("web & db"));
        f.window.closeTabsToRight(1);
        QCOMPARE(f.window.tabCount(), 2);
        f.window.closeOtherTabs(1);
        QCOMPARE(f.window.tabCount(), 1);
        QCOMPARE(f.window.tabAt(0)->customTitle(), QStringLiteral("web & db"));
    }

    void focusModeHidesTheChrome() {
        Fixture f;
        f.window.newTab();
        f.window.setCommandSenderVisible(true);
        QVERIFY(f.window.statusBar()->isVisible());
        f.window.action(Action::FocusMode)->trigger();
        QVERIFY(!f.window.statusBar()->isVisible());
        QVERIFY(!f.window.commandSender()->isVisible());
        QVERIFY(!f.window.tabs()->tabBar()->isVisible());
        f.window.action(Action::FocusMode)->trigger();
        QVERIFY(f.window.statusBar()->isVisible());
        QVERIFY(f.window.commandSender()->isVisible());
        QVERIFY(f.window.tabs()->tabBar()->isVisible());
    }

    void lockScreenKeepsInputOut() {
        const QString hash = LockScreen::hashPassword(QStringLiteral("open sesame"));
        QVERIFY(LockScreen::checkPassword(QStringLiteral("open sesame"), hash));
        QVERIFY(!LockScreen::checkPassword(QStringLiteral("open"), hash));
        QVERIFY(!LockScreen::checkPassword(QString(), QString()));
        Fixture f;
        f.change([&](auto& s) { s.window.lockPassword = hash.toStdString(); });
        QVERIFY(f.window.lockScreen());
        LockScreen* lock = f.window.lockScreenWidget();
        QVERIFY(lock && lock->isVisible());
        QTest::keyClicks(&f.view(), QStringLiteral("rm"));
        QTest::keyClick(&f.view(), Qt::Key_Return);
        click(f.view(), 0, 0);
        QVERIFY(f.backend->written.isEmpty());
        QVERIFY(!f.window.action(Action::NewTab)->isEnabled());
        QVERIFY(!lock->tryUnlock(QStringLiteral("wrong")));
        QVERIFY(lock->tryUnlock(QStringLiteral("open sesame")));
        QVERIFY(f.window.action(Action::NewTab)->isEnabled());
        QTest::keyClicks(&f.view(), QStringLiteral("ok"));
        QCOMPARE(f.backend->written, QByteArray("ok"));
    }

    void localModeSelectsWithoutSending() {
        Fixture f;
        f.backend->output("alpha beta\r\ngamma delta\r\n$ ");
        f.window.action(Action::LocalMode)->trigger();
        QVERIFY(f.view().isLocalMode());
        QTest::keyClicks(&f.view(), QStringLiteral("ggwvey"));
        QVERIFY(!f.view().isLocalMode());
        QVERIFY(!f.window.action(Action::LocalMode)->isChecked());
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("beta"));
        QVERIFY(f.backend->written.isEmpty());
        QVERIFY(!f.view().grab().isNull());
    }

    void timestampsHaveAColumnOfTheirOwn() {
        Fixture f;
        f.backend->output("hello\r\n");
        const int columns = f.window.session()->terminal().columns();
        QVERIFY(f.window.session()->terminal().line(0).time > 0);
        f.window.action(Action::ToggleTimestamps)->trigger();
        QCOMPARE(f.window.session()->terminal().columns(), columns - 13);
        QCOMPARE(f.view().timestampText(0).size(), qsizetype{12});
        QVERIFY(f.view().timestampText(5).isEmpty());
        QVERIFY(!f.view().grab().isNull());
        click(f.view(), 0, 0); // positions are still relative to the text
        f.window.action(Action::ToggleTimestamps)->trigger();
        QCOMPARE(f.window.session()->terminal().columns(), columns);
    }

    void bracketsAreMatched() {
        Fixture f;
        f.backend->output("f(a[1],\r\n  {b(2)})");
        QTRY_VERIFY(f.view().bracketPair().has_value());
        QCOMPARE(f.view().bracketPair()->first.column, 8);
        QCOMPARE(f.view().bracketPair()->second.column, 1);
        QCOMPARE(f.view().bracketPair()->second.row, f.view().bracketPair()->first.row - 1);
        f.change([](auto& s) { s.window.matchBrackets = false; });
        QVERIFY(!f.view().bracketPair().has_value());
    }

    void syntaxColoursPlainOutput() {
        Fixture f;
        f.backend->output("ERROR from 10.0.0.1\r\n\x1b[32mERROR\x1b[m\r\n");
        QTest::qWait(30);
        auto colours = [&](int row) {
            const QImage image = f.view().viewport()->grab().toImage();
            const qreal ratio = image.devicePixelRatio();
            const QSize cell = f.view().cellSize();
            QSet<QRgb> seen;
            for (int y = 0; y < cell.height() * ratio; ++y) {
                for (int x = 0; x < 5 * cell.width() * ratio; ++x) {
                    seen.insert(image.pixel(x, static_cast<int>(row * cell.height() * ratio) + y));
                }
            }
            return seen;
        };
        const auto plain = colours(0);
        const auto coloured = colours(1);
        f.change([](auto& s) { s.window.highlightSyntax = true; });
        QVERIFY(colours(0) != plain);
        QCOMPARE(colours(1), coloured); // the program's own colours win
    }

    void freeTypeEditsTheCommandLine() {
        Fixture f;
        f.change([](auto& s) { s.window.freeType = true; });
        f.backend->output("$ ");
        QTest::keyClicks(&f.view(), QStringLiteral("echo hello"));
        f.backend->output("echo hello");
        f.backend->written.clear();
        click(f.view(), 0, 7); // on the first "h"
        QCOMPARE(f.backend->written, QByteArray("\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D"));
        f.backend->output("\b\b\b\b\b");
        f.backend->written.clear();
        click(f.view(), 0, 0); // the prompt cannot be edited: the start of the command
        QCOMPARE(f.backend->written, QByteArray("\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D"));
        f.backend->output("\b\b\b\b\b");
        f.backend->written.clear();
        auto& term = f.window.session()->terminal();
        term.startSelection({term.screenStart(), 7}, wt::terminal::SelectionMode::Word);
        QTest::keyClicks(&f.view(), QStringLiteral("x"));
        QCOMPARE(f.backend->written, QByteArray("\x1b[C").repeated(10) + QByteArray(5, '\x7f') + "x");
    }

    void rightClickPastes() {
        Fixture f;
        f.change([](auto& s) { s.window.rightClick = wt::session::RightClick::Paste; });
        QApplication::clipboard()->setText(QStringLiteral("pasted"));
        QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(5, 5), f.view().viewport()->mapToGlobal(QPoint(5, 5)));
        QApplication::sendEvent(f.view().viewport(), &event);
        QCOMPARE(f.backend->written, QByteArray("pasted"));
    }

    void settingsDialogKeepsWindowSettings() {
        wt::session::Settings settings;
        settings.window.theme = wt::session::UiTheme::Dark;
        settings.window.opacity = 85;
        settings.window.quickCommands = {{"a", "b", false}};
        settings.window.lockMinutes = 7;
        settings.window.timestamps = true;
        settings.window.rightClick = wt::session::RightClick::Paste;
        settings.window.searchUrl = "https://example.com/?q=%s";
        SettingsDialog dialog(settings);
        QVERIFY(dialog.settings().window == settings.window);
        QVERIFY(wt::session::Settings::fromJson(settings.toJson()).window == settings.window);
    }
};

QTEST_MAIN(WindowToolsTests)
#include "WindowToolsTests.moc"
