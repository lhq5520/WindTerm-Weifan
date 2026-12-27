#include "ExternalLauncher.h"

#include <QCoreApplication>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

using wt::session::ExternalProtocol;

namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("ExternalLauncher", text);
}

// The first of `names` that is installed. GUI applications on macOS do not get the shell's PATH.
QString findProgram(const QStringList& names) {
    for (const QString& name : names) {
        QString path = QStandardPaths::findExecutable(name);
#ifndef Q_OS_WIN
        if (path.isEmpty()) {
            path = QStandardPaths::findExecutable(
                name, {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin"), QStringLiteral("/opt/local/bin")});
        }
#endif
        if (!path.isEmpty()) {
            return path;
        }
    }
    return {};
}

} // namespace

ExternalLauncher::Command ExternalLauncher::commandFor(const wt::session::ExternalSettings& settings) {
    Command command;
    const QString host = QString::fromStdString(settings.host);
    const QString user = QString::fromStdString(settings.username);
    // IPv6 addresses need brackets before a port.
    const QString bracketed = host.contains(QLatin1Char(':')) ? QStringLiteral("[%1]").arg(host) : host;
    auto withPort = [&](int fallback) {
        return QStringLiteral("%1:%2").arg(bracketed).arg(settings.port != 0 ? settings.port : fallback);
    };
    if (settings.protocol == ExternalProtocol::Mosh) {
        command.program = findProgram({QStringLiteral("mosh")});
        if (command.program.isEmpty()) {
            command.missing = tr("The program \"mosh\" is not installed");
            return command;
        }
        if (settings.port != 0) {
            command.arguments << QStringLiteral("--ssh=ssh -p %1").arg(settings.port);
        }
        command.arguments << (user.isEmpty() ? host : user + QLatin1Char('@') + host);
        return command;
    }
    const bool rdp = settings.protocol == ExternalProtocol::Rdp;
#if defined(Q_OS_WIN)
    if (rdp) {
        command.program = QStringLiteral("mstsc.exe");
        command.arguments << QStringLiteral("/v:") + withPort(3389);
        return command;
    }
#elif defined(Q_OS_MACOS)
    // The system hands these addresses to the installed client (Screen Sharing for VNC).
    command.program = QStringLiteral("/usr/bin/open");
    if (rdp) {
        QString url = QStringLiteral("rdp://full%20address=s:") + withPort(3389);
        if (!user.isEmpty()) {
            url += QStringLiteral("&username=s:") + QString::fromLatin1(QUrl::toPercentEncoding(user));
        }
        command.arguments << url;
    } else {
        QString url = QStringLiteral("vnc://");
        if (!user.isEmpty()) {
            url += QString::fromLatin1(QUrl::toPercentEncoding(user)) + QLatin1Char('@');
        }
        command.arguments << url + withPort(5900);
    }
    return command;
#endif
    if (rdp) {
        command.program = findProgram({QStringLiteral("xfreerdp3"), QStringLiteral("xfreerdp"), QStringLiteral("wlfreerdp")});
        command.arguments << QStringLiteral("/v:") + withPort(3389);
        if (!user.isEmpty()) {
            command.arguments << QStringLiteral("/u:") + user;
        }
        if (command.program.isEmpty()) {
            command.missing = tr("No remote desktop client was found (install FreeRDP)");
        }
    } else {
        command.program = findProgram({QStringLiteral("vncviewer"), QStringLiteral("tvnviewer"), QStringLiteral("gvncviewer")});
        // Two colons: a port rather than a display number.
        command.arguments << QStringLiteral("%1::%2").arg(bracketed).arg(settings.port != 0 ? settings.port : 5900);
        if (command.program.isEmpty()) {
            command.missing = tr("No VNC viewer was found (install TigerVNC)");
        }
    }
    return command;
}

bool ExternalLauncher::launch(const wt::session::ExternalSettings& settings, QString* error) {
    const Command command = commandFor(settings);
    QString problem = command.missing;
    if (problem.isEmpty()) {
#ifdef Q_OS_MACOS
        // `open` fails at once when no application handles the address.
        QProcess process;
        process.start(command.program, command.arguments);
        if (!process.waitForFinished(10000) || process.exitCode() != 0) {
            problem = settings.protocol == ExternalProtocol::Rdp
                          ? tr("No application opens rdp:// addresses (install Windows App from the App Store)")
                          : tr("The VNC viewer did not start");
        }
#else
        if (!QProcess::startDetached(command.program, command.arguments)) {
            problem = tr("%1 did not start").arg(command.program);
        }
#endif
    }
    if (error) {
        *error = problem;
    }
    return problem.isEmpty();
}
