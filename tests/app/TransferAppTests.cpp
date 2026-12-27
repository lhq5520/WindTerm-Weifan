// File transfers inside a session: the offer, the progress bar and what happens to the terminal.

#include "AppContext.h"
#include "MainWindow.h"
#include "RecordingBackend.h"
#include "TerminalPane.h"
#include "TerminalWidget.h"
#include "TransferBar.h"

#include <QDragEnterEvent>
#include <QFile>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include <type_traits>

namespace {

// Newer versions of Qt take a QPointF and deprecate the QPoint.
using DragPoint = std::conditional_t<std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions, const QMimeData*,
                                                             Qt::MouseButtons, Qt::KeyboardModifiers>,
                                     QPointF, QPoint>;

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
}

QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& data) {
    QFile file(dir.filePath(name));
    if (file.open(QIODevice::WriteOnly)) {
        file.write(data);
    }
    return file.fileName();
}

QString screen(const TerminalPane& pane) {
    return QString::fromStdString(pane.session()->terminal().screenText());
}

} // namespace

class TransferAppTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void offerIsAnsweredAndTheTerminalComesBack() {
        QTemporaryDir source;
        QTemporaryDir target;
        const QString file = writeFile(source, QStringLiteral("data.bin"), QByteArray(50000, '\x18'));
        TerminalPane pane(nullptr);
        pane.transferBar()->setDownloadDirectory(target.path());
        RecordingBackend* backend = RecordingBackend::attach(&pane);
        QSignalSpy finished(pane.session(), &TerminalSession::transferFinished);
        pane.show();

        // The other side is our own sender.
        wt::transfer::Options options;
        options.direction = wt::transfer::Direction::Send;
        options.files = {file.toStdString()};
        QByteArray toUs;
        auto remote = wt::transfer::Transfer::create(
            options, {[&](std::string_view d) { toUs.append(d.data(), static_cast<qsizetype>(d.size())); }, {}});
        backend->output("$ sz data.bin\r\n");
        remote->start();
        backend->output(std::exchange(toUs, {}));
        QVERIFY(pane.transferBar()->isVisibleTo(&pane));
        QVERIFY(!pane.session()->isTransferring());
        QVERIFY(screen(pane).contains(QStringLiteral("sz data.bin")));
        QVERIFY(!screen(pane).contains(QStringLiteral("B00")));

        pane.transferBar()->findChild<QPushButton*>(QStringLiteral("transferFirst"))->click();
        QVERIFY(pane.session()->isTransferring());
        pane.session()->sendInput("typed"); // must not get into the transfer
        for (int i = 0; i < 100 && finished.isEmpty(); ++i) {
            const QByteArray answer = std::exchange(backend->written, {});
            QVERIFY(!answer.contains("typed"));
            remote->receive({answer.constData(), static_cast<std::size_t>(answer.size())});
            const QByteArray data = std::exchange(toUs, {});
            // Output after the end of the transfer arrives together with its last bytes.
            backend->output(remote->finished() ? data + "$ prompt" : data);
        }
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.at(0).at(0).toString(), QString());
        QCOMPARE(readAll(target.filePath(QStringLiteral("data.bin"))), QByteArray(50000, '\x18'));
        backend->written.clear();
        pane.session()->sendInput("ls");
        QCOMPARE(backend->written, QByteArray("ls"));
        backend->output("after");
        QVERIFY(screen(pane).contains(QStringLiteral("after")));
    }

    void ctrlCAndTheOtherSideCancel() {
        TerminalPane pane(nullptr);
        QTemporaryDir target;
        pane.transferBar()->setDownloadDirectory(target.path());
        pane.transferBar()->setAutoReceive(true);
        RecordingBackend* backend = RecordingBackend::attach(&pane);
        QSignalSpy finished(pane.session(), &TerminalSession::transferFinished);
        backend->output("**\x18" "B00000000000000\r\n");
        QVERIFY(pane.session()->isTransferring()); // no question asked
        backend->written.clear();
        pane.session()->sendInput("\x03");
        QVERIFY(!pane.session()->isTransferring());
        QVERIFY(backend->written.startsWith("\x18\x18\x18\x18\x18"));
        QCOMPARE(finished.size(), 1);

        pane.transferBar()->setAutoReceive(false);
        backend->output("**\x18" "B0100000023be50\r\n");
        backend->output("\x18\x18\x18\x18\x18$ ");
        QCOMPARE(finished.size(), 2);
        QVERIFY(screen(pane).contains(QStringLiteral("$")));
        pane.session()->sendInput("x");
        QVERIFY(backend->written.endsWith("x"));
    }

    void droppedFilesAreAnnounced() {
        TerminalPane pane(nullptr);
        RecordingBackend::attach(&pane);
        QSignalSpy dropped(pane.terminal(), &TerminalWidget::filesDropped);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(QStringLiteral("/tmp/a b"))});
        QDragEnterEvent enter(DragPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(pane.terminal()->viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent event(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(pane.terminal()->viewport(), &event);
        QCOMPARE(dropped.size(), 1);
        QCOMPARE(dropped.at(0).at(0).toStringList(), QStringList{QStringLiteral("/tmp/a b")});
    }

#ifdef WT_SZ
    void realProgramsInAShell() {
        QTemporaryDir here;
        QTemporaryDir there;
        QByteArray data;
        for (int i = 0; i < 400000; ++i) {
            data += static_cast<char>(i * 7 + i / 256);
        }
        const QString upload = writeFile(here, QStringLiteral("up.bin"), data);
        TerminalPane pane(nullptr);
        pane.transferBar()->setDownloadDirectory(here.path());
        pane.transferBar()->setAutoReceive(true);
        pane.transferBar()->setPendingFiles({upload});
        TerminalSession::Options options;
        options.program = QStringLiteral("/bin/sh");
        options.workingDirectory = there.path();
        QVERIFY(pane.startLocal(options));
        QSignalSpy finished(pane.session(), &TerminalSession::transferFinished);
        pane.session()->sendBytes(WT_RZ "\r");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);
        QCOMPARE(finished.at(0).at(0).toString(), QString());
        pane.session()->sendBytes("mv up.bin down.bin; " WT_SZ " down.bin\r");
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 20000);
        QCOMPARE(finished.at(1).at(0).toString(), QString());
        QVERIFY(readAll(here.filePath(QStringLiteral("down.bin"))) == data);
        pane.session()->sendBytes("echo back-$((1+1))\r");
        QTRY_VERIFY_WITH_TIMEOUT(screen(pane).contains(QStringLiteral("back-2")), 5000);
    }
#endif
};

QTEST_MAIN(TransferAppTests)
#include "TransferAppTests.moc"
