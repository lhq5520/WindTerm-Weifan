#include <algorithm>
// GUI integration tests for SSH sessions, the credential vault, reconnects and the SFTP browser,
// against an unprivileged OpenSSH server (see tests/support/SshdFixture.h).

#include "MonitorPanel.h"
#include "TextFileEditor.h"
#include "AppContext.h"
#include "MainWindow.h"
#include "SessionDialogs.h"
#include "TerminalPane.h"
#include "TerminalSession.h"
#include "TerminalTab.h"
#include "TerminalWidget.h"
#include "ssh/ForwardingDialog.h"
#include "ssh/SftpPanel.h"
#include "ssh/SshBackend.h"
#include "ssh/SshPrompter.h"

#include "SshdFixture.h"
#include "TestServers.h"

#include "wt/platform/Files.h"

#include <QApplication>
#include <QTimer>
#include <QPushButton>
#include <QPointer>
#include <QPlainTextEdit>
#include <QMessageBox>
#include <QCheckBox>
#include <QFileInfo>
#include <QLineEdit>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QTreeWidget>

using namespace wt::session;

namespace {

// Answers SSH questions without dialogs and records them.
struct ScriptedPrompter : SshPrompter {
    explicit ScriptedPrompter(QWidget* parent) : SshPrompter(parent) {}
    static inline wt::ssh::HostKeyDecision decision = wt::ssh::HostKeyDecision::AcceptAndSave;
    static inline int hostKeyQuestions = 0;
    static inline int secretQuestions = 0;
    static inline QStringList secrets;

    wt::ssh::HostKeyDecision confirmHostKey(const QString&, int, const wt::ssh::HostKey&, wt::ssh::HostKeyCheck) override {
        ++hostKeyQuestions;
        return decision;
    }
    std::optional<QString> askSecret(const QString&, const QString&) override {
        ++secretQuestions;
        if (secrets.isEmpty()) {
            return std::nullopt;
        }
        return secrets.takeFirst();
    }
    static void reset() {
        decision = wt::ssh::HostKeyDecision::AcceptAndSave;
        hostKeyQuestions = 0;
        secretQuestions = 0;
        secrets.clear();
    }
};

bool screenContains(const TerminalSession& session, const QString& text) {
    const std::string screen = session.terminal().screenText();
    return QString::fromStdString(screen).contains(text);
}

// Scrollback + screen, for notices that may have scrolled away.
QString allText(const TerminalSession& session) {
    const auto& t = session.terminal();
    QString text;
    for (std::size_t i = 0; i < t.scrollbackSize(); ++i) {
        text += QString::fromStdString(t.lineToText(t.scrollbackLine(i))) + QLatin1Char('\n');
    }
    return text + QString::fromStdString(t.screenText());
}

SshBackend* sshBackend(TerminalPane* pane) {
    return qobject_cast<SshBackend*>(pane->session()->backend());
}

std::shared_ptr<wt::ssh::SshConnection> connectionOf(TerminalPane* pane) {
    const SshBackend* backend = sshBackend(pane);
    const auto shell = backend ? backend->shell() : nullptr;
    return shell ? shell->connection() : nullptr;
}

bool isConnected(TerminalPane* pane) {
    const SshBackend* backend = sshBackend(pane);
    return backend && backend->state() == SshBackend::State::Connected;
}

} // namespace

class SshAppTests : public QObject {
    Q_OBJECT

    wt::test::SshdFixture m_sshd;
    bool m_available = false;
    QTemporaryDir m_config;

    AppContext* makeContext() {
        auto* context = new AppContext(m_config.path(), this);
        Settings settings = context->settings();
        settings.confirmCloseRunning = false;
        settings.knownHostsFile = m_sshd.knownHosts();
        settings.window.filesOnConnect = true; // (the file is shared by the tests)
        context->setSettings(settings);
        context->setVaultCost(1024, 1);
        context->setMasterPasswordProvider([](bool, QWidget*) { return std::optional<QString>(QStringLiteral("master")); });
        return context;
    }

    SessionProfile profile(const QString& name) const {
        SessionProfile p;
        p.name = name.toStdString();
        p.kind = SessionKind::Ssh;
        p.ssh.host = "127.0.0.1";
        p.ssh.port = m_sshd.port();
        p.ssh.username = wt::test::SshdFixture::user();
        p.ssh.auth = AuthMethod::PublicKey;
        p.ssh.identityFile = m_sshd.userKey();
        p.ssh.remoteCommand = "/bin/sh";
        p.ssh.reconnect.initialDelayMs = 200;
        p.ssh.reconnect.maxDelayMs = 400;
        return p;
    }

    std::unique_ptr<MainWindow> window(AppContext* context) {
        MainWindow::Options options;
        options.session.program = QStringLiteral("/bin/sh");
        options.session.arguments = {QStringLiteral("-c"), QStringLiteral("exec sleep 60")};
        auto w = std::make_unique<MainWindow>(options, context);
        w->resize(1200, 700); // wide enough that messages stay on one line
        w->start();
        w->show();
        return w;
    }

private Q_SLOTS:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        ::unsetenv("SSH_AUTH_SOCK");
        std::string reason;
        m_available = m_sshd.start(&reason);
        if (!m_available) {
            QSKIP(reason.c_str());
        }
        SshPrompter::setFactory([](QWidget* parent) { return std::make_shared<ScriptedPrompter>(parent); });
    }

    void init() { ScriptedPrompter::reset(); }

    void sshProfileRunsAShell() {
        std::filesystem::remove(m_sshd.knownHosts());
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("box")));
        QVERIFY(sshBackend(pane));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        QCOMPARE(ScriptedPrompter::hostKeyQuestions, 1);
        QVERIFY(wt::platform::readFile(m_sshd.knownHosts()).has_value());
        pane->session()->sendBytes("echo hi-$((40+2)); stty size\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("hi-42")), 10000);
        const auto& t = pane->session()->terminal();
        const QString size = QStringLiteral("%1 %2").arg(t.rows()).arg(t.columns());
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), size), 10000);
        QCOMPARE(w->tabs()->tabText(w->tabs()->currentIndex()), QStringLiteral("box"));

        pane->session()->sendBytes("exit 5\r");
        QTRY_VERIFY_WITH_TIMEOUT(pane->session()->hasFinished(), 10000);
        QCOMPARE(pane->session()->exitCode().value_or(0), 5);
        QTRY_VERIFY(allText(*pane->session()).contains(QStringLiteral("exit code 5")));
        QVERIFY(w->isVisible()); // remote panes stay open

        // Manual reconnect re-opens the shell without asking about the (now known) host key.
        w->reconnectActive();
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        QCOMPARE(ScriptedPrompter::hostKeyQuestions, 1);
        pane->session()->sendBytes("echo again-$((1+1))\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("again-2")), 10000);
    }

    void furtherTabsShareTheConnectionAndLoginCommandsRun() {
        auto w = window(makeContext());
        SessionProfile p = profile(QStringLiteral("shared"));
        p.ssh.remoteCommand = "/bin/sh";
        p.loginCommands = "echo logged-$((2+3))";
        TerminalPane* first = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(first), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*first->session(), QStringLiteral("logged-5")), 10000);
        TerminalPane* second = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(second), 15000);
        QVERIFY(connectionOf(first));
        QCOMPARE(connectionOf(second), connectionOf(first));
        // Closing the first tab leaves the second one working.
        w->closeTab(1);
        second->session()->sendBytes("echo alive-$((1+1))\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*second->session(), QStringLiteral("alive-2")), 10000);
        // Different settings get a connection of their own.
        p.ssh.shareConnection = false;
        TerminalPane* third = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(third), 15000);
        QVERIFY(connectionOf(third));
        QVERIFY(connectionOf(third) != connectionOf(second));
    }

    void immediatelyExitingCommandFinishes() {
        // The remote command ends before the GUI adopts the shell: it must not look connected.
        auto w = window(makeContext());
        SessionProfile p = profile(QStringLiteral("quick"));
        p.ssh.remoteCommand = "exit 7";
        TerminalPane* pane = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(pane->session()->hasFinished(), 15000);
        QCOMPARE(pane->session()->exitCode().value_or(0), 7);
        QVERIFY(!isConnected(pane));
    }

    void rejectedHostKeyIsReported() {
        std::filesystem::remove(m_sshd.knownHosts());
        ScriptedPrompter::decision = wt::ssh::HostKeyDecision::Reject;
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("rejected")));
        QTRY_VERIFY_WITH_TIMEOUT(pane->session()->hasFinished(), 15000);
        QVERIFY(allText(*pane->session()).contains(QStringLiteral("not accepted")));
        const SshBackend* backend = sshBackend(pane);
        QVERIFY(backend);
        QCOMPARE(backend->reconnectAttempts(), 0); // no retry loop
    }

    void vaultSuppliesThePassphrase() {
        AppContext* context = makeContext();
        // Store the passphrase through the session dialog, as a user would.
        SessionProfile p = profile(QStringLiteral("encrypted"));
        p.ssh.identityFile = m_sshd.encryptedUserKey();
        SessionEditDialog dialog(context, p);
        dialog.findChild<QLineEdit*>(QStringLiteral("secret"))->setText(QString::fromLatin1(wt::test::SshdFixture::kPassphrase));
        dialog.findChild<QCheckBox*>(QStringLiteral("storeSecret"))->setChecked(true);
        dialog.accept();
        const SessionProfile stored = dialog.profile();
        QVERIFY(!stored.ssh.credentialId.empty());
        QVERIFY(context->vaultExists());
        const std::string file = *wt::platform::readFile(context->vaultPath().toStdString());
        QVERIFY(file.find(wt::test::SshdFixture::kPassphrase) == std::string::npos);

        // A fresh context must unlock the vault (master password) but never asks for the passphrase.
        auto* reopened = new AppContext(m_config.path(), this);
        reopened->setVaultCost(1024, 1);
        int masterQuestions = 0;
        reopened->setMasterPasswordProvider([&masterQuestions](bool creating, QWidget*) {
            ++masterQuestions;
            return creating ? std::nullopt : std::optional<QString>(QStringLiteral("master"));
        });
        auto w = window(reopened);
        TerminalPane* pane = w->openProfile(stored);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        QCOMPARE(masterQuestions, 1);
        QCOMPARE(ScriptedPrompter::secretQuestions, 0);

        // Without the vault the passphrase is asked for (wrong first, then right).
        SessionProfile unsaved = stored;
        unsaved.ssh.credentialId.clear();
        ScriptedPrompter::secrets = {QStringLiteral("wrong"), QString::fromLatin1(wt::test::SshdFixture::kPassphrase)};
        TerminalPane* asked = w->openProfile(unsaved);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(asked), 15000);
        QCOMPARE(ScriptedPrompter::secretQuestions, 2);
    }

    void droppedConnectionReconnects() {
        wt::test::ProxyServer proxy(wt::test::ProxyServer::Kind::Socks5);
        QVERIFY(proxy.start());
        auto w = window(makeContext());
        SessionProfile p = profile(QStringLiteral("flaky"));
        p.ssh.keepAliveSeconds = 1;
        p.ssh.proxy.kind = ProxyKind::Socks5;
        p.ssh.proxy.host = "127.0.0.1";
        p.ssh.proxy.port = proxy.port();
        TerminalPane* pane = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        pane->session()->sendBytes("echo before-drop\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("before-drop")), 10000);
        proxy.dropAll();
        QTRY_VERIFY_WITH_TIMEOUT(allText(*pane->session()).contains(QStringLiteral("Reconnecting in")), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(allText(*pane->session()).contains(QStringLiteral("[Reconnected")), 15000);
        QVERIFY(isConnected(pane));
        QVERIFY(!pane->session()->hasFinished());
        pane->session()->sendBytes("echo after-$((2*21))\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("after-42")), 10000);
        QVERIFY(proxy.connections() >= 2);
    }

    void jumpHostProfileConnects() {
        AppContext* context = makeContext();
        SessionProfile bastion = profile(QStringLiteral("bastion"));
        bastion.id = "bastion";
        context->sessions().upsert(bastion);
        SessionProfile inner = profile(QStringLiteral("inner"));
        inner.ssh.host = "localhost";
        inner.ssh.proxy.kind = ProxyKind::JumpHost;
        inner.ssh.proxy.jumpProfileId = "bastion";
        ScriptedPrompter::decision = wt::ssh::HostKeyDecision::AcceptOnce;
        auto w = window(context);
        TerminalPane* pane = w->openProfile(inner);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        pane->session()->sendBytes("echo through-$((6*7))\r");
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("through-42")), 10000);
    }

    void portForwardsFromTheProfileAndTheDialog() {
        wt::test::EchoServer echo;
        QVERIFY(echo.start());
        // A free local port for the saved forward.
        wt::net::Socket probe;
        std::uint16_t localPort = 0;
        QVERIFY(wt::net::listenLoopback(0, probe, localPort));
        probe.close();
        SessionProfile p = profile(QStringLiteral("tunnels"));
        p.ssh.forwards = {{ForwardKind::Local, "127.0.0.1", localPort, "127.0.0.1", echo.port(), true, "echo"},
                          {ForwardKind::Dynamic, "127.0.0.1", 0, "", 0, false, "disabled"}};
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(p);
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        SshBackend* backend = sshBackend(pane);
        QTRY_VERIFY_WITH_TIMEOUT(backend->forwards().size() == 1 &&
                                     backend->forwards().front().state == wt::ssh::ForwardStatus::State::Active,
                                 10000);
        {
            wt::net::Socket socket;
            QVERIFY(wt::net::connectTcp("127.0.0.1", localPort, std::chrono::seconds(5), socket));
            QVERIFY(socket.sendAll("tunnel-ok"));
            char reply[9];
            QVERIFY(socket.receiveExact(reply, sizeof(reply), std::chrono::seconds(10)));
            QCOMPARE(std::string(reply, sizeof(reply)), std::string("tunnel-ok"));
        }

        // The live dialog lists it and adds a SOCKS proxy that is re-created after reconnects.
        ForwardingDialog dialog(backend, w.get());
        QCOMPARE(dialog.list()->topLevelItemCount(), 1);
        PortForwardSettings socks;
        socks.kind = ForwardKind::Dynamic;
        dialog.addForward(socks);
        QTRY_VERIFY_WITH_TIMEOUT(backend->forwards().size() == 2, 10000);
        dialog.refresh();
        QCOMPARE(dialog.list()->topLevelItemCount(), 2);
        QCOMPARE(backend->currentPlan().shell.forwarding.ports.size(), std::size_t(2));
        dialog.list()->setCurrentItem(dialog.list()->topLevelItem(1));
        dialog.removeSelected();
        QTRY_VERIFY_WITH_TIMEOUT(backend->forwards().size() == 1, 10000);
        QCOMPARE(backend->currentPlan().shell.forwarding.ports.size(), std::size_t(1));

        // The session editor keeps the forwarding settings.
        SessionEditDialog edit(nullptr, p);
        QCOMPARE(edit.profile().ssh.forwards, p.ssh.forwards);
        QCOMPARE(edit.findChild<QTreeWidget*>(QStringLiteral("forwardList"))->topLevelItemCount(), 2);
        edit.findChild<QCheckBox*>(QStringLiteral("forwardAgent"))->setChecked(true);
        QVERIFY(edit.profile().ssh.forwardAgent);
    }

    void sftpBrowserTransfersFiles() {
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("files")));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        // They appear by themselves.
        QTRY_VERIFY(w->fileBrowser() && w->fileBrowser()->isVisible());
        QVERIFY(w->action(Action::ToggleFileBrowser)->isChecked());
        SftpPanel* panel = w->fileBrowser();
        QTRY_VERIFY_WITH_TIMEOUT(panel->isConnected() && !panel->isBusy(), 15000);
        const SshBackend* backend = sshBackend(pane);
        QVERIFY(backend);
        QCOMPARE(panel->target(), backend->description());

        // The server reports canonical paths (macOS: /var is a link to /private/var).
        const QString remoteDir = QFileInfo(QString::fromStdString(m_sshd.dir())).canonicalFilePath();
        panel->navigate(remoteDir);
        QTRY_COMPARE_WITH_TIMEOUT(panel->currentPath(), remoteDir, 10000);
        QVERIFY(panel->entryNames().contains(QStringLiteral("authorized_keys")));

        QTemporaryDir local;
        const QString upload = local.filePath(QStringLiteral("upload.txt"));
        QVERIFY(wt::platform::writeFileAtomic(upload.toStdString(), std::string(200000, 'u')).isOk());
        QSignalSpy finished(panel, &SftpPanel::operationFinished);
        panel->uploadFiles({upload});
        QTRY_VERIFY_WITH_TIMEOUT(panel->entryNames().contains(QStringLiteral("upload.txt")), 10000);
        QVERIFY(!finished.isEmpty() && finished.first().at(0).toBool());

        panel->makeDirectory(QStringLiteral("folder"));
        QTRY_VERIFY_WITH_TIMEOUT(panel->entryNames().contains(QStringLiteral("folder")), 10000);
        panel->renameEntry(QStringLiteral("upload.txt"), QStringLiteral("folder/moved.txt"));
        QTRY_VERIFY_WITH_TIMEOUT(!panel->entryNames().contains(QStringLiteral("upload.txt")), 10000);
        panel->navigate(remoteDir + QStringLiteral("/folder"));
        QTRY_VERIFY_WITH_TIMEOUT(panel->entryNames().contains(QStringLiteral("moved.txt")), 10000);

        const QString downloaded = local.filePath(QStringLiteral("back.txt"));
        panel->download(QStringLiteral("moved.txt"), downloaded);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(downloaded) && !panel->isBusy(), 10000);
        QCOMPARE(QFile(downloaded).size(), qint64(200000));

        panel->goUp();
        QTRY_COMPARE_WITH_TIMEOUT(panel->currentPath(), remoteDir, 10000);
        panel->removeEntries({QStringLiteral("folder")}); // recursive
        QTRY_VERIFY_WITH_TIMEOUT(!panel->entryNames().contains(QStringLiteral("folder")), 10000);
        QVERIFY(!QFile::exists(remoteDir + QStringLiteral("/folder")));

        // Errors are reported, not fatal.
        finished.clear();
        panel->renameEntry(QStringLiteral("does-not-exist"), QStringLiteral("x"));
        QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 10000);
        QVERIFY(!finished.last().at(0).toBool());

        w->action(Action::ToggleFileBrowser)->trigger();
        QVERIFY(!w->action(Action::ToggleFileBrowser)->isChecked());
        QVERIFY(!panel->isVisible());
    }

    void filesFollowTheTerminalAndHideDotFiles() {
        auto w = window(makeContext());
        TerminalPane* local = w->activePane();
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("auto")));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        QTRY_VERIFY(w->fileBrowser());
        SftpPanel* panel = w->fileBrowser();
        QTRY_VERIFY_WITH_TIMEOUT(panel->isConnected() && !panel->isBusy(), 15000);
        const QString dir = QFileInfo(QString::fromStdString(m_sshd.dir())).canonicalFilePath();
        QVERIFY(wt::platform::writeFileAtomic((dir + QStringLiteral("/.dotfile")).toStdString(), "x").isOk());
        QSignalSpy listed(panel, &SftpPanel::listed);
        panel->navigate(dir);
        QTRY_VERIFY_WITH_TIMEOUT(!listed.isEmpty() && panel->entryNames().contains(QStringLiteral(".dotfile")), 10000);
        const QList<QTreeWidgetItem*> found = panel->list()->findItems(QStringLiteral(".dotfile"), Qt::MatchExactly);
        QCOMPARE(found.size(), 1);
        QTreeWidgetItem* dot = found.first();
        QVERIFY(dot->isHidden());
        auto* all = panel->findChild<QToolButton*>(QStringLiteral("hiddenFiles"));
        QVERIFY(all);
        all->click();
        QVERIFY(!dot->isHidden());
        // A local terminal shows this computer's files, the server's come back with its tab.
        w->tabs()->setCurrentIndex(0);
        QCOMPARE(w->activePane(), local);
        QVERIFY(!panel->isVisible());
        QVERIFY(w->action(Action::LocalFiles)->isChecked());
        w->tabs()->setCurrentIndex(1);
        QVERIFY(panel->isVisible() && panel->isConnected());
        // Without its terminal the connection ends.
        w->closeTab(1);
        QTRY_VERIFY(!panel->isConnected());
    }

    void filesDoNotAppearWhenSwitchedOff() {
        AppContext* context = makeContext();
        Settings settings = context->settings();
        settings.window.filesOnConnect = false;
        context->setSettings(settings);
        auto w = window(context);
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("quiet")));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        QTest::qWait(300);
        QVERIFY(!w->fileBrowser() || !w->fileBrowser()->isVisible());
        QVERIFY(!w->action(Action::ToggleFileBrowser)->isChecked());
    }

    void monitorUsesTheSameConnection() {
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("watched")));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        w->action(Action::RemoteMonitor)->trigger();
        MonitorPanel* monitor = w->monitor();
        QVERIFY(monitor);
        const QString remoteKey = monitor->key();
        QVERIFY(remoteKey != QStringLiteral("local"));
        QTRY_VERIFY_WITH_TIMEOUT(monitor->stats().has_value(), 15000);
        QVERIFY(monitor->stats()->memoryTotal > 0);
        // The first tab is local; hiding the panel stops the script.
        w->tabs()->setCurrentIndex(0);
        QTRY_COMPARE_WITH_TIMEOUT(monitor->key(), QStringLiteral("local"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(monitor->stats().has_value(), 15000);
        w->tabs()->setCurrentIndex(1);
        QTRY_COMPARE_WITH_TIMEOUT(monitor->key(), remoteKey, 5000);
        w->action(Action::RemoteMonitor)->trigger();
        QVERIFY(monitor->key().isEmpty());
        pane->session()->sendBytes("echo fine-$((1+1))\r"); // the shell is unaffected
        QTRY_VERIFY_WITH_TIMEOUT(screenContains(*pane->session(), QStringLiteral("fine-2")), 10000);
    }

    void remoteFilesAreEditedAndTheBrowserFollows() {
        auto w = window(makeContext());
        TerminalPane* pane = w->openProfile(profile(QStringLiteral("edit")));
        QTRY_VERIFY_WITH_TIMEOUT(isConnected(pane), 15000);
        const QString remoteDir = QFileInfo(QString::fromStdString(m_sshd.dir())).canonicalFilePath();
        const QString remoteFile = remoteDir + QStringLiteral("/conf.txt");
        QVERIFY(wt::platform::writeFileAtomic(remoteFile.toStdString(), "a=1\r\nb=2\r\n").isOk());
        QTRY_VERIFY(w->fileBrowser());
        SftpPanel* panel = w->fileBrowser();
        QTRY_VERIFY_WITH_TIMEOUT(panel->isConnected() && !panel->isBusy(), 15000);

        // The title says where the shell is.
        pane->session()->terminal().feed("\x1b]2;me@box: " + remoteDir.toStdString() + "\x07");
        Q_EMIT pane->session()->outputReceived();
        QTRY_COMPARE_WITH_TIMEOUT(panel->currentPath(), remoteDir, 10000);

        QSignalSpy opened(panel, &SftpPanel::editorOpened);
        panel->editFile(QStringLiteral("conf.txt"));
        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 10000);
        QPointer<TextFileEditor> editor(opened.first().at(0).value<TextFileEditor*>());
        QCOMPARE(editor->editor()->toPlainText(), QStringLiteral("a=1\nb=2\n"));
        editor->editor()->insertPlainText(QStringLiteral("# new\n"));
        QVERIFY(editor->isModified());
        editor->save();
        QTRY_VERIFY_WITH_TIMEOUT(!editor->isModified(), 10000);
        QCOMPARE(wt::platform::readFile(remoteFile.toStdString()).value_or(""), std::string("# new\r\na=1\r\nb=2\r\n"));

        // Somebody else changes the file: saving asks, and "No" keeps their version.
        QVERIFY(wt::platform::writeFileAtomic(remoteFile.toStdString(), "theirs").isOk());
        QMessageBox::StandardButton answer = QMessageBox::No;
        int questions = 0;
        QTimer clicker;
        connect(&clicker, &QTimer::timeout, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++questions;
                box->button(answer)->click();
            }
        });
        clicker.start(50);
        editor->editor()->insertPlainText(QStringLiteral("x"));
        editor->save();
        QTRY_COMPARE_WITH_TIMEOUT(questions, 1, 10000);
        QCOMPARE(wt::platform::readFile(remoteFile.toStdString()).value_or(""), std::string("theirs"));
        QVERIFY(editor->isModified());
        answer = QMessageBox::Yes;
        editor->save();
        QTRY_VERIFY_WITH_TIMEOUT(!editor->isModified(), 10000);
        QVERIFY(wt::platform::readFile(remoteFile.toStdString()).value_or("").starts_with("# new\r\nxa=1"));
        clicker.stop();
        editor->close();

        // Files that are not text are refused.
        QVERIFY(wt::platform::writeFileAtomic((remoteDir + QStringLiteral("/blob")).toStdString(), std::string("\0\1", 2)).isOk());
        QSignalSpy finished(panel, &SftpPanel::operationFinished);
        panel->editFile(QStringLiteral("blob"));
        QTRY_VERIFY_WITH_TIMEOUT(std::any_of(finished.begin(), finished.end(),
                                             [](const auto& result) { return !result.at(0).toBool(); }),
                                 10000);
        QCOMPARE(opened.size(), 1);
    }
};

QTEST_MAIN(SshAppTests)
#include "SshAppTests.moc"
