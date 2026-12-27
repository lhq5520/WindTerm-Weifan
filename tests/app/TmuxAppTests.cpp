// tmux control mode in the window: tmux windows are tabs, its panes are splits.

#include "AppContext.h"
#include "MainWindow.h"
#include "RecordingBackend.h"
#include "TerminalPane.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "TmuxClient.h"

#include <QProcess>
#include <QSplitter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

namespace {

QString screen(const TerminalPane* pane) {
    return pane ? QString::fromStdString(pane->session()->terminal().screenText()) : QString();
}

void type(TerminalPane* pane, const QByteArray& text) {
    pane->session()->sendText(QString::fromUtf8(text));
}

} // namespace

class TmuxAppTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void startIsFoundAcrossChunks() {
        TerminalPane pane(nullptr);
        pane.resize(800, 400);
        pane.show();
        RecordingBackend* backend = RecordingBackend::attach(&pane);
        QByteArray diverted;
        connect(pane.session(), &TerminalSession::tmuxStarted, this, [&] {
            pane.session()->setDiversion(
                [&](std::string_view data) -> std::size_t {
                    diverted.append(data.data(), static_cast<qsizetype>(data.size()));
                    const std::size_t end = data.find('!');
                    return end == std::string_view::npos ? data.size() : end + 1;
                },
                [](std::string_view) {});
        });
        for (const char* part : {"before\x1bP10", "00", "phidden", " text!after"}) {
            backend->output(part);
        }
        QCOMPARE(diverted, QByteArray("hidden text!after"));
        QVERIFY2(screen(&pane).startsWith(QStringLiteral("beforeafter")), qPrintable(screen(&pane).left(60)));
        QVERIFY(!pane.session()->isDiverted());
        // Other device control strings are left alone.
        backend->output("\x1bP1$q\x1b\\|");
        QVERIFY(screen(&pane).startsWith(QStringLiteral("beforeafter|")));
    }

    void windowsAndPanesFollowTmux() {
        const QString tmux = QStandardPaths::findExecutable(QStringLiteral("tmux"));
        if (tmux.isEmpty()) {
            QSKIP("tmux is not installed");
        }
        QTemporaryDir dir;
        const QStringList server{QStringLiteral("-S"), dir.filePath(QStringLiteral("s")), QStringLiteral("-f"),
                                 QStringLiteral("/dev/null")};
        const auto run = [&](const QStringList& arguments) {
            QProcess process;
            process.start(tmux, server + arguments);
            process.waitForFinished();
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        };
        const auto stop = qScopeGuard([&] { run({QStringLiteral("kill-server")}); });
        run({QStringLiteral("new-session"), QStringLiteral("-d"), QStringLiteral("-n"), QStringLiteral("work"),
             QStringLiteral("/bin/sh")});
        run({QStringLiteral("set-option"), QStringLiteral("-g"), QStringLiteral("default-command"),
             QStringLiteral("/bin/sh")});
        run({QStringLiteral("send-keys"), QStringLiteral("echo ear''lier"), QStringLiteral("Enter")});
        QTRY_VERIFY(run({QStringLiteral("capture-pane"), QStringLiteral("-p")}).contains(QStringLiteral("earlier")));

        std::unique_ptr<AppContext> context{AppContext::createEphemeral()};
        MainWindow::Options options;
        options.session.program = QStringLiteral("/bin/sh");
        MainWindow window(options, context.get());
        window.resize(1000, 700);
        QVERIFY(window.start());
        window.show();
        TerminalPane* gateway = window.activePane();
        type(gateway, QStringLiteral("'%1' %2 -CC attach\r").arg(tmux, server.join(QLatin1Char(' '))).toUtf8());

        // The window that was there comes with its contents.
        QTRY_COMPARE_WITH_TIMEOUT(window.tabCount(), 2, 10000);
        QCOMPARE(window.tabs()->tabText(1), QStringLiteral("work"));
        TerminalPane* first = window.activePane();
        QVERIFY(first != gateway);
        QTRY_VERIFY(screen(first).contains(QStringLiteral("earlier")));
        QPointer<TmuxClient> client = TmuxClient::of(first);
        QVERIFY(client);
        QVERIFY(gateway->session()->isDiverted());

        // tmux takes over the size of the tab, and typing arrives.
        const auto grid = [](const TerminalPane* pane) {
            return QSize(pane->session()->terminal().columns(), pane->session()->terminal().rows());
        };
        QTRY_COMPARE(grid(first), first->terminal()->fittingGrid());
        type(first, "echo $((6*7))x; stty size\r");
        QTRY_VERIFY(screen(first).contains(QStringLiteral("42x")));
        const QString size = QStringLiteral("%1 %2").arg(grid(first).height()).arg(grid(first).width());
        QTRY_VERIFY2(screen(first).contains(size), qPrintable(screen(first)));

        // Splitting is done by tmux.
        QVERIFY(!window.splitActive(Qt::Horizontal));
        QTRY_COMPARE(window.currentTab()->panes().size(), 2);
        TerminalPane* second = window.activePane();
        QVERIFY(second != first);
        QVERIFY(!window.splitActive(Qt::Vertical));
        QTRY_COMPARE(window.currentTab()->panes().size(), 3);
        TerminalPane* third = window.activePane();
        QCOMPARE(window.currentTab()->panes(), (QList<TerminalPane*>{first, second, third}));
        // Whatever the size of the window is, no cell is cut off and little room is left over.
        for (int extra = 0; extra < 24; extra += 3) {
            window.resize(1000 + extra, 700 + extra);
            QTest::qWait(400); // the sizes settle
            for (const TerminalPane* pane : {first, second, third}) {
                const QSize fits = pane->terminal()->fittingGrid();
                const QSize has = grid(pane);
                QVERIFY2(has.width() <= fits.width() && has.width() >= fits.width() - 3 &&
                             has.height() <= fits.height() && has.height() >= fits.height() - 3,
                         qPrintable(QStringLiteral("%1x%2 in %3x%4, +%5")
                                        .arg(has.width())
                                        .arg(has.height())
                                        .arg(fits.width())
                                        .arg(fits.height())
                                        .arg(extra)));
            }
        }
        type(third, "echo thi''rd\r");
        QTRY_VERIFY(screen(third).contains(QStringLiteral("third")));
        QVERIFY(!screen(second).contains(QStringLiteral("third")));

        // Another client changes the layout.
        const int before = grid(first).width();
        run({QStringLiteral("resize-pane"), QStringLiteral("-t"), QStringLiteral("%0"), QStringLiteral("-x"),
             QString::number(before - 10)});
        QTRY_COMPARE(grid(first).width(), before - 10);
        QTRY_VERIFY(first->terminal()->fittingGrid().width() < before);

        // Closing a pane ends it in tmux; a new window becomes a tab, and renaming renames it.
        window.closeActivePane();
        QTRY_COMPARE(run({QStringLiteral("list-panes")}).count(QLatin1Char('\n')) + 1, 2);
        QCOMPARE(window.currentTab()->panes().size(), 2);
        client->newWindow();
        QTRY_COMPARE(window.tabCount(), 3);
        run({QStringLiteral("rename-window"), QStringLiteral("logs")});
        QTRY_COMPARE(window.tabs()->tabText(2), QStringLiteral("logs"));
        // Saved windows do not contain them: tmux keeps them.
        QCOMPARE(window.captureState().tabs.size(), std::size_t{1});
        type(window.activePane(), "exit\r");
        QTRY_COMPARE(window.tabCount(), 2);

        // Escape in the terminal tmux was started in detaches; everything goes on in tmux.
        type(gateway, "\x1b");
        QTRY_COMPARE(window.tabCount(), 1);
        QTRY_VERIFY(!client);
        QCOMPARE(run({QStringLiteral("list-panes")}).count(QLatin1Char('\n')) + 1, 2);
        type(gateway, "echo ba''ck\r");
        QTRY_VERIFY2(screen(gateway).contains(QStringLiteral("back")), qPrintable(screen(gateway)));

        // Closing the application does not end the programs either.
        type(gateway, QStringLiteral("'%1' %2 -CC attach\r").arg(tmux, server.join(QLatin1Char(' '))).toUtf8());
        QTRY_COMPARE(window.tabCount(), 2);
        window.close();
        QTest::qWait(300);
        QCOMPARE(run({QStringLiteral("list-panes")}).count(QLatin1Char('\n')) + 1, 2);
    }
};

QTEST_MAIN(TmuxAppTests)
#include "TmuxAppTests.moc"
