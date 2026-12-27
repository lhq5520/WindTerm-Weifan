#include "NetworkToolsDialog.h"

#include "wt/net/Socket.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <set>
#include <thread>

namespace {

constexpr int kScanThreads = 48;
constexpr std::chrono::milliseconds kScanTimeout{1500};

const char* serviceName(quint16 port) {
    struct Service {
        quint16 port;
        const char* name;
    };
    static constexpr std::array kServices{
        Service{21, "ftp"},     Service{22, "ssh"},         Service{23, "telnet"},     Service{25, "smtp"},
        Service{53, "dns"},     Service{80, "http"},        Service{110, "pop3"},      Service{139, "netbios"},
        Service{143, "imap"},   Service{389, "ldap"},       Service{443, "https"},     Service{445, "smb"},
        Service{587, "smtp"},   Service{631, "ipp"},        Service{993, "imaps"},     Service{1433, "sql server"},
        Service{1521, "oracle"}, Service{2049, "nfs"},      Service{3000, "http"},     Service{3306, "mysql"},
        Service{3389, "rdp"},   Service{5432, "postgresql"}, Service{5900, "vnc"},     Service{6379, "redis"},
        Service{8000, "http"},  Service{8080, "http"},      Service{8443, "https"},    Service{9200, "elasticsearch"},
        Service{27017, "mongodb"}};
    for (const Service& service : kServices) {
        if (service.port == port) {
            return service.name;
        }
    }
    return "";
}

} // namespace

// Shared with the worker threads, which outlive the dialog by at most one connection attempt.
struct NetworkToolsDialog::Scan {
    std::string host;
    QList<quint16> ports;
    std::atomic<qsizetype> next{0};
    std::atomic<bool> cancel{false};
    qsizetype done = 0; // GUI thread
    int open = 0;
};

NetworkToolsDialog::NetworkToolsDialog(const QString& host, QWidget* parent)
    : QDialog(parent), m_host(new QLineEdit(host, this)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Network Tools"));
    m_host->setObjectName(QStringLiteral("networkHost"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    form->addRow(tr("Host:"), m_host);
    layout->addLayout(form);
    auto* pages = new QTabWidget(this);
    pages->addTab(createCommandPage(), tr("Ping && Route"));
    pages->addTab(createScanPage(), tr("Ports"));
    pages->addTab(createWakePage(), tr("Wake-on-LAN"));
    layout->addWidget(pages, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    layout->addWidget(buttons);
    resize(620, 460);
}

NetworkToolsDialog::~NetworkToolsDialog() {
    stopScan();
    stopCommand();
}

QWidget* NetworkToolsDialog::createCommandPage() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    m_tool = new QComboBox(page);
    m_tool->addItem(tr("Ping"), QStringLiteral("ping"));
    m_tool->addItem(tr("Trace the route"), QStringLiteral("trace"));
    m_tool->addItem(tr("Look up the name"), QStringLiteral("lookup"));
    m_run = new QPushButton(tr("Start"), page);
    connect(m_run, &QPushButton::clicked, this, [this] { m_process ? stopCommand() : runCommand(); });
    m_output = new QPlainTextEdit(page);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(5000);
    m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    auto* row = new QHBoxLayout;
    row->addWidget(m_tool, 1);
    row->addWidget(m_run);
    layout->addLayout(row);
    layout->addWidget(m_output, 1);
    return page;
}

void NetworkToolsDialog::runCommand() {
    const QString host = m_host->text().trimmed();
    if (host.isEmpty() || host.startsWith(QLatin1Char('-'))) { // must not become an option
        m_output->setPlainText(tr("Enter a host name or address."));
        return;
    }
    const QString tool = m_tool->currentData().toString();
    QString program;
    QStringList arguments;
#ifdef Q_OS_WIN
    program = tool == QLatin1String("ping") ? QStringLiteral("ping") : tool == QLatin1String("trace") ? QStringLiteral("tracert") : QStringLiteral("nslookup");
    if (tool == QLatin1String("ping")) {
        arguments << QStringLiteral("-t");
    }
#else
    program = tool == QLatin1String("ping") ? QStringLiteral("ping") : tool == QLatin1String("trace") ? QStringLiteral("traceroute") : QStringLiteral("nslookup");
#endif
    arguments << host;
    QString path = QStandardPaths::findExecutable(program);
    if (path.isEmpty()) { // not in the PATH of applications started from the desktop
        path = QStandardPaths::findExecutable(program, {QStringLiteral("/sbin"), QStringLiteral("/usr/sbin"), QStringLiteral("/usr/bin")});
    }
    if (path.isEmpty()) {
        m_output->setPlainText(tr("The program %1 is not installed.").arg(program));
        return;
    }
    m_output->clear();
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::readyRead, this, [this] {
        m_output->moveCursor(QTextCursor::End);
        m_output->insertPlainText(QString::fromLocal8Bit(m_process->readAll()));
        m_output->moveCursor(QTextCursor::End);
    });
    connect(m_process, &QProcess::finished, this, [this] {
        m_process->deleteLater();
        m_process = nullptr;
        m_run->setText(tr("Start"));
    });
    m_run->setText(tr("Stop"));
    m_process->start(path, arguments);
}

void NetworkToolsDialog::stopCommand() {
    if (m_process) {
        QProcess* process = std::exchange(m_process, nullptr);
        process->disconnect();
        process->kill();
        process->waitForFinished(500);
        process->deleteLater();
        m_run->setText(tr("Start"));
    }
}

QList<quint16> NetworkToolsDialog::parsePorts(const QString& text) {
    std::set<quint16> ports;
    static const QRegularExpression separators(QStringLiteral("[,;\\s]+"));
    for (const QString& part : text.split(separators, Qt::SkipEmptyParts)) {
        const QStringList range = part.split(QLatin1Char('-'));
        bool ok = range.size() <= 2;
        bool ok2 = true;
        const uint first = ok ? range.first().toUInt(&ok) : 0;
        const uint last = range.size() == 2 ? range.last().toUInt(&ok2) : first;
        if (!ok || !ok2 || first == 0 || last > 65535 || first > last) {
            return {};
        }
        for (uint port = first; port <= last; ++port) {
            ports.insert(static_cast<quint16>(port));
        }
    }
    return QList<quint16>(ports.begin(), ports.end());
}

QWidget* NetworkToolsDialog::createScanPage() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    m_portText = new QLineEdit(QStringLiteral("21-25, 53, 80, 110, 143, 443, 445, 3000, 3306, 3389, 5432, 5900, 6379, 8000, 8080, 8443"), page);
    m_scanButton = new QPushButton(tr("Check"), page);
    m_scanStatus = new QLabel(tr("Finds out which TCP ports accept connections."), page);
    m_ports = new QTreeWidget(page);
    m_ports->setHeaderLabels({tr("Open port"), tr("Usual service")});
    m_ports->setRootIsDecorated(false);
    auto* row = new QHBoxLayout;
    row->addWidget(m_portText, 1);
    row->addWidget(m_scanButton);
    layout->addLayout(row);
    layout->addWidget(m_ports, 1);
    layout->addWidget(m_scanStatus);
    connect(m_scanButton, &QPushButton::clicked, this, [this] {
        if (m_scan) {
            stopScan();
            m_scanStatus->setText(tr("Stopped"));
            return;
        }
        const auto ports = parsePorts(m_portText->text());
        if (ports.isEmpty() || m_host->text().trimmed().isEmpty()) {
            m_scanStatus->setText(tr("Enter a host and ports like 22, 80, 8000-8010."));
            return;
        }
        scan(m_host->text().trimmed(), ports);
    });
    return page;
}

void NetworkToolsDialog::scan(const QString& host, const QList<quint16>& ports) {
    stopScan();
    m_ports->clear();
    auto scan = std::make_shared<Scan>();
    scan->host = host.toStdString();
    scan->ports = ports;
    m_scan = scan;
    m_scanButton->setText(tr("Stop"));
    m_scanStatus->setText(tr("Checking..."));
    QPointer<NetworkToolsDialog> self(this);
    const int threads = static_cast<int>(std::min<qsizetype>(kScanThreads, ports.size()));
    for (int i = 0; i < threads; ++i) {
        std::thread([scan, self] {
            for (;;) {
                const qsizetype index = scan->next++;
                if (index >= scan->ports.size() || scan->cancel) {
                    return;
                }
                const quint16 port = scan->ports.at(index);
                wt::net::Socket socket;
                const bool open = wt::net::connectTcp(scan->host, port, kScanTimeout, socket, &scan->cancel).isOk();
                if (scan->cancel) {
                    return;
                }
                QMetaObject::invokeMethod(QCoreApplication::instance(), [self, scan, port, open] {
                    if (self) {
                        self->onPort(scan, port, open);
                    }
                });
            }
        }).detach();
    }
}

void NetworkToolsDialog::onPort(const std::shared_ptr<Scan>& scan, quint16 port, bool open) {
    if (scan != m_scan) {
        return;
    }
    ++scan->done;
    if (open) {
        ++scan->open;
        // Keep the list in order; answers arrive in any.
        int row = 0;
        while (row < m_ports->topLevelItemCount() && m_ports->topLevelItem(row)->text(0).toInt() < port) {
            ++row;
        }
        m_ports->insertTopLevelItem(row, new QTreeWidgetItem({QString::number(port), QString::fromLatin1(serviceName(port))}));
    }
    if (scan->done < scan->ports.size()) {
        m_scanStatus->setText(tr("%1 of %2 checked, %3 open").arg(scan->done).arg(scan->ports.size()).arg(scan->open));
        return;
    }
    m_scanStatus->setText(tr("Done: %1 of %2 ports are open").arg(scan->open).arg(scan->ports.size()));
    m_scan.reset();
    m_scanButton->setText(tr("Check"));
}

void NetworkToolsDialog::stopScan() {
    if (m_scan) {
        m_scan->cancel = true;
        m_scan.reset();
        m_scanButton->setText(tr("Check"));
    }
}

QByteArray NetworkToolsDialog::wakeOnLanPacket(const QString& address) {
    QString digits = address.trimmed();
    digits.remove(QLatin1Char(':')).remove(QLatin1Char('-')).remove(QLatin1Char('.'));
    static const QRegularExpression valid(QStringLiteral("^[0-9A-Fa-f]{12}$"));
    if (!valid.match(digits).hasMatch()) {
        return {};
    }
    return QByteArray(6, '\xFF') + QByteArray::fromHex(digits.toLatin1()).repeated(16);
}

QWidget* NetworkToolsDialog::createWakePage() {
    auto* page = new QWidget(this);
    auto* form = new QFormLayout(page);
    auto* address = new QLineEdit(page);
    address->setPlaceholderText(QStringLiteral("00:11:22:33:44:55"));
    auto* broadcast = new QLineEdit(QStringLiteral("255.255.255.255"), page);
    auto* send = new QPushButton(tr("Wake Up"), page);
    auto* status = new QLabel(tr("Switches on a computer in the local network, if it is set up for it."), page);
    status->setWordWrap(true);
    form->addRow(tr("Hardware address:"), address);
    form->addRow(tr("Broadcast address:"), broadcast);
    form->addRow(send);
    form->addRow(status);
    connect(send, &QPushButton::clicked, this, [address, broadcast, status] {
        const QByteArray packet = wakeOnLanPacket(address->text());
        if (packet.isEmpty()) {
            status->setText(tr("A hardware address has six pairs of hexadecimal digits."));
            return;
        }
        const auto result = wt::net::sendBroadcast(broadcast->text().trimmed().toStdString(), 9,
                                                   {packet.constData(), static_cast<std::size_t>(packet.size())});
        status->setText(result.isOk() ? tr("The packet was sent.") : QString::fromStdString(result.message()));
    });
    return page;
}
