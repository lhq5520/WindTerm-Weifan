#include "TerminalPane.h"

#include "AppContext.h"
#include "ExternalLauncher.h"
#include "PtyBackend.h"
#include "SearchBar.h"
#include "TerminalWidget.h"
#include "TransferBar.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QStandardPaths>
#include <QVBoxLayout>

TerminalPane::TerminalPane(AppContext* context, QWidget* parent)
    : QWidget(parent),
      m_context(context),
      m_session(new TerminalSession(this)),
      m_terminal(new TerminalWidget(this)),
      m_searchBar(nullptr),
      m_transferBar(new TransferBar(m_session, this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_terminal->setSession(m_session);
    m_searchBar = new SearchBar(m_terminal, this);
    m_searchBar->hide();
    layout->addWidget(m_searchBar);
    layout->addWidget(m_transferBar);
    auto* padding = new QVBoxLayout;
    padding->setContentsMargins(kPaddingLeft, kPaddingTop, 0, 0);
    padding->addWidget(m_terminal);
    layout->addLayout(padding, 1);
    setFocusProxy(m_terminal);

    connect(m_searchBar, &SearchBar::closed, m_terminal, [this] { m_terminal->setFocus(); });
    connect(m_terminal, &TerminalWidget::focusReceived, this, [this] { Q_EMIT activated(this); });
    connect(m_terminal, &TerminalWidget::bellRang, this, [this] { Q_EMIT bellRang(this); });
    connect(m_terminal, &TerminalWidget::searchRequested, this, &TerminalPane::showSearch);
    connect(m_terminal, &TerminalWidget::searchStepRequested, this,
            [this](bool forward) { forward ? findNext() : findPrevious(); });
    wireSession();
    applySettings();
}

void TerminalPane::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor::fromRgb(m_terminal->appearance().theme.palette.background));
}

TerminalPane::~TerminalPane() {
    m_session->terminate();
}

void TerminalPane::wireSession() {
    connect(m_session, &TerminalSession::titleChanged, this, &TerminalPane::titleChanged);
    connect(m_session, &TerminalSession::finished, this, [this](int code) { Q_EMIT sessionFinished(this, code); });
    connect(m_session->triggers(), &TriggerRunner::notifyRequested, this,
            [this](const QString& title, const QString& message) { Q_EMIT triggerNotification(this, title, message); });
    connect(m_session->triggers(), &TriggerRunner::beepRequested, this, [] { QApplication::beep(); });
    connect(m_terminal, &TerminalWidget::commandSubmitted, this, [this](const QString& command) {
        if (m_context && m_context->settings().completion.enabled) {
            m_context->recordCommand(historyContext(), command);
        }
    });
}

QString TerminalPane::downloadDirectory() const {
    const QString chosen = m_context ? QString::fromStdString(m_context->settings().transfer.downloadDirectory) : QString();
    return chosen.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : chosen;
}

QString TerminalPane::historyContext() const {
    return m_profile ? QString::fromStdString(m_profile->id) : QStringLiteral("local");
}

QString TerminalPane::hostName() const {
    if (!m_profile) {
        return QStringLiteral("local");
    }
    switch (m_profile->kind) {
    case wt::session::SessionKind::Ssh: return QString::fromStdString(m_profile->ssh.host);
    case wt::session::SessionKind::Telnet: return QString::fromStdString(m_profile->telnet.host);
    case wt::session::SessionKind::Serial:
        return QFileInfo(QString::fromStdString(m_profile->serial.line.device)).fileName();
    case wt::session::SessionKind::External: return QString::fromStdString(m_profile->external.host);
    case wt::session::SessionKind::Local: break;
    }
    return QStringLiteral("local");
}

bool TerminalPane::startLogging(QString* error) {
    if (!m_context) {
        if (error) {
            *error = tr("No settings to take the log directory from");
        }
        return false;
    }
    const auto& logging = m_context->settings().logging;
    return m_session->startLog(m_context->logPathFor(title(), hostName()), logging.format, logging.timestamps, error);
}

void TerminalPane::stopLogging() {
    m_session->stopLog();
}

bool TerminalPane::isRemote() const {
    return m_profile && m_profile->isRemote();
}

wt::session::PaneState TerminalPane::paneState() const {
    wt::session::PaneState state;
    state.title = title().toStdString();
    if (m_profile) {
        if (m_context && m_context->sessions().find(m_profile->id)) {
            state.profileId = m_profile->id;
        } else {
            state.profileJson = m_profile->toJson().dump(); // references secrets by id only
        }
        if (m_profile->kind != wt::session::SessionKind::Local) {
            return state;
        }
    } else {
        state.program = m_localOptions.program.toStdString();
        for (const QString& argument : m_localOptions.arguments) {
            state.arguments.push_back(argument.toStdString());
        }
    }
    const QString cwd = reportedDirectory();
    state.workingDirectory = (cwd.isEmpty() ? m_localOptions.workingDirectory : cwd).toStdString();
    return state;
}

QString TerminalPane::reportedDirectory() const {
    QString directory = QString::fromStdString(m_session->terminal().workingDirectory());
#ifdef Q_OS_WIN
    // file:///C:/path. A remote path stays as it is: SFTP servers on Windows want the slash.
    if (!isRemote() && directory.size() >= 3 && directory.at(0) == QLatin1Char('/') && directory.at(1).isLetter() &&
        directory.at(2) == QLatin1Char(':')) {
        directory.remove(0, 1);
    }
#endif
    return directory;
}

bool TerminalPane::startLocal(const TerminalSession::Options& options) {
    m_localOptions = options;
    m_fallbackTitle = options.program.isEmpty() ? QFileInfo(QString::fromStdString(wt::platform::defaultShell())).fileName()
                                                : QFileInfo(options.program).fileName();
    if (!m_session->start(options)) {
        return false;
    }
    if (m_terminal->isVisible()) {
        m_terminal->syncGridSize(); // a hidden view resizes the session when it is shown
    }
    return true;
}

bool TerminalPane::startProfile(const wt::session::SessionProfile& profile) {
    m_profile = profile;
    QByteArray login = QByteArray::fromStdString(profile.loginCommands);
    login.replace("\r\n", "\n");
    login.replace('\n', '\r');
    if (!login.isEmpty() && !login.endsWith('\r')) {
        login += '\r';
    }
    m_session->setLoginInput(login);
    applySettings(); // the profile may override the theme
    if (profile.kind == wt::session::SessionKind::Local) {
        TerminalSession::Options options;
        options.program = QString::fromStdString(profile.local.program);
        for (const auto& arg : profile.local.arguments) {
            options.arguments << QString::fromStdString(arg);
        }
        options.workingDirectory = profile.local.workingDirectory.empty()
                                       ? QDir::homePath()
                                       : QString::fromStdString(profile.local.workingDirectory);
        options.loginShell = profile.local.loginShell;
        for (const auto& [name, value] : profile.local.environment) {
            options.environment.append({QString::fromStdString(name), QString::fromStdString(value)});
        }
        const bool ok = startLocal(options);
        m_fallbackTitle = QString::fromStdString(profile.name);
        return ok;
    }
    if (profile.kind == wt::session::SessionKind::External &&
        profile.external.protocol == wt::session::ExternalProtocol::Mosh) {
        const auto command = ExternalLauncher::commandFor(profile.external);
        TerminalSession::Options options;
        options.program = command.program;
        options.arguments = command.arguments;
        options.workingDirectory = QDir::homePath();
        const bool ok = command.missing.isEmpty() && startLocal(options);
        m_launchError = command.missing;
        m_fallbackTitle = QString::fromStdString(profile.name);
        return ok;
    }
    m_fallbackTitle = QString::fromStdString(profile.name);
    return false; // SSH backends are created by the window (see MainWindow::openProfile)
}

QString TerminalPane::title() const {
    const QString title = QString::fromStdString(m_session->terminal().title());
    if (!title.isEmpty()) {
        return title;
    }
    return m_fallbackTitle.isEmpty() ? tr("Terminal") : m_fallbackTitle;
}

void TerminalPane::showSearch() {
    m_searchBar->activate();
}

void TerminalPane::findNext() {
    if (m_searchBar->isHidden() || m_searchBar->query().isEmpty()) {
        showSearch();
        return;
    }
    m_searchBar->findNext();
}

void TerminalPane::findPrevious() {
    if (m_searchBar->isHidden() || m_searchBar->query().isEmpty()) {
        showSearch();
        return;
    }
    m_searchBar->findPrevious();
}

void TerminalPane::applySettings() {
    if (!m_context) {
        return;
    }
    const auto& settings = m_context->settings();
    const QString themeOverride = m_profile ? QString::fromStdString(m_profile->theme) : QString();
    m_terminal->setAppearance(TerminalAppearance::fromSettings(settings, themeOverride));
    update(); // the padding
    m_terminal->setBehaviour(TerminalBehaviour::fromSettings(settings.window));
    m_session->terminal().setScrollbackLimit(static_cast<std::size_t>(settings.terminal.scrollbackLines));
    m_transferBar->setDownloadDirectory(downloadDirectory());
    m_transferBar->setAutoReceive(settings.transfer.autoReceive);
    m_session->setTriggers(m_context->triggers());
    m_terminal->setHighlightRules(m_context->triggers());
    if (settings.completion.enabled) {
        AppContext* context = m_context;
        m_terminal->setCompletionProvider(
            [this, context](const QString& prefix) { return context->completeCommand(historyContext(), prefix); },
            settings.completion.minimumPrefix);
    } else {
        m_terminal->setCompletionProvider({});
    }
}
