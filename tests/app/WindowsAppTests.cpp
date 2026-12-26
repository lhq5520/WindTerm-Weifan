// GUI tests on Windows: local sessions on ConPTY with cmd.exe. (The other GUI tests are driven by
// /bin/sh scripts and run on Linux and macOS.)

#include "AppContext.h"
#include "MainWindow.h"
#include "TerminalPane.h"
#include "TerminalSession.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace wt::session;

namespace {

TerminalSession::Options cmdOptions(const QStringList& arguments) {
    TerminalSession::Options options;
    options.program = QStringLiteral("cmd.exe");
    options.arguments = arguments;
    return options;
}

bool screenContains(const TerminalSession& session, const char* text) {
    return session.terminal().screenText().find(text) != std::string::npos;
}

} // namespace

class WindowsAppTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void sessionShowsOutputAndExitCode() {
        TerminalSession session;
        QSignalSpy finished(&session, &TerminalSession::finished);
        QVERIFY2(session.start(cmdOptions({QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("echo hello-gui&& exit /b 4")})),
                 qPrintable(session.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(finished.at(0).at(0).toInt(), 4);
        QVERIFY(screenContains(session, "hello-gui"));
    }

    void inputReachesTheShell() {
        TerminalSession session;
        TerminalWidget widget;
        QVERIFY(session.start(cmdOptions({QStringLiteral("/d"), QStringLiteral("/q")})));
        widget.setSession(&session);
        widget.resize(widget.sizeForGrid(24, 80));
        widget.show();
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(session, ">"), 15000);
        QTest::keyClicks(&widget, QStringLiteral("set /a 6*7+1000"));
        QTest::keyClick(&widget, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(session, "1042"), 15000);
        session.terminate();
        QVERIFY(!session.isRunning());
    }

    void windowSplitsAndCloses() {
        QTemporaryDir dir;
        auto* context = new AppContext(dir.path(), this);
        Settings settings = context->settings();
        settings.confirmCloseRunning = false;
        context->setSettings(settings);
        MainWindow::Options options;
        options.session = cmdOptions({QStringLiteral("/d")});
        MainWindow window(options, context);
        QVERIFY(window.start());
        window.show();
        TerminalPane* pane = window.splitActive(Qt::Horizontal);
        QVERIFY(pane);
        QTRY_VERIFY_WITH_TIMEOUT(pane->session()->isRunning(), 15000);
        window.close();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 5000);
    }
};

QTEST_MAIN(WindowsAppTests)
#include "WindowsAppTests.moc"
