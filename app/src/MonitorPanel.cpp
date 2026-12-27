#include "MonitorPanel.h"

#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr std::size_t kHistory = 100;

QString sizeText(double bytes) {
    return QLocale().formattedDataSize(static_cast<qint64>(bytes), 1);
}

QTreeWidget* table(const QStringList& headers, QWidget* parent) {
    auto* tree = new QTreeWidget(parent);
    tree->setHeaderLabels(headers);
    tree->setRootIsDecorated(false);
    tree->setSelectionMode(QAbstractItemView::NoSelection);
    tree->setFocusPolicy(Qt::NoFocus);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    return tree;
}

void setUsage(QProgressBar* bar, std::uint64_t used, std::uint64_t total) {
    bar->setValue(total > 0 ? static_cast<int>(used * 100 / total) : 0);
    bar->setFormat(QStringLiteral("%1 / %2").arg(sizeText(static_cast<double>(used)), sizeText(static_cast<double>(total))));
}

} // namespace

void HistoryChart::add(double value) {
    m_values.push_back(std::clamp(value, 0.0, 1.0));
    if (m_values.size() > kHistory) {
        m_values.pop_front();
    }
    update();
}

void HistoryChart::clear() {
    m_values.clear();
    update();
}

void HistoryChart::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor frame = palette().color(QPalette::Mid);
    painter.setPen(frame);
    painter.drawRect(area);
    if (m_values.size() < 2) {
        return;
    }
    const double step = area.width() / static_cast<double>(kHistory - 1);
    double x = area.right() - step * static_cast<double>(m_values.size() - 1);
    QPainterPath line;
    const double start = x;
    for (const double value : m_values) {
        const QPointF point(x, area.bottom() - value * area.height());
        x == start ? line.moveTo(point) : line.lineTo(point);
        x += step;
    }
    QPainterPath fill = line;
    fill.lineTo(area.bottomRight());
    fill.lineTo(start, area.bottom());
    QColor color = palette().color(QPalette::Highlight);
    painter.setPen(QPen(color, 1.5));
    painter.drawPath(line);
    color.setAlphaF(0.2F);
    painter.fillPath(fill, color);
}

MonitorPanel::MonitorPanel(QWidget* parent)
    : QWidget(parent),
      m_title(new QLabel(this)),
      m_cpuText(new QLabel(this)),
      m_cpu(new HistoryChart(this)),
      m_memory(new QProgressBar(this)),
      m_swap(new QProgressBar(this)),
      m_network(new QLabel(this)),
      m_load(new QLabel(this)),
      m_disks(table({tr("Disk"), tr("Used"), tr("Size")}, this)),
      m_processes(table({tr("Process"), tr("CPU %"), tr("Memory %"), tr("PID")}, this)) {
    m_title->setTextFormat(Qt::PlainText);
    m_title->setWordWrap(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_title);
    auto* form = new QFormLayout;
    form->addRow(tr("CPU:"), m_cpuText);
    form->addRow(m_cpu);
    form->addRow(tr("Memory:"), m_memory);
    form->addRow(tr("Swap:"), m_swap);
    form->addRow(tr("Network:"), m_network);
    form->addRow(tr("Load:"), m_load);
    layout->addLayout(form);
    layout->addWidget(m_disks, 1);
    layout->addWidget(m_processes, 2);
}

MonitorPanel::~MonitorPanel() {
    stop();
}

void MonitorPanel::stop() {
    ++m_generation;
    m_key.clear();
    if (const auto stopper = std::exchange(m_stop, {})) {
        stopper();
    }
}

quint64 MonitorPanel::begin(const QString& key, const QString& title) {
    stop();
    m_key = key;
    m_reader = {};
    m_stats.reset();
    m_clock.start();
    m_title->setText(title);
    m_cpuText->clear();
    m_cpu->clear();
    for (QProgressBar* bar : {m_memory, m_swap}) {
        bar->setValue(0);
        bar->setFormat(QString());
    }
    m_network->clear();
    m_load->clear();
    m_disks->clear();
    m_processes->clear();
    return m_generation;
}

void MonitorPanel::showMessage(const QString& key, const QString& text) {
    begin(key, text);
}

void MonitorPanel::watchLocal() {
#ifdef Q_OS_WIN
    showMessage(QStringLiteral("local"), tr("The monitor shows SSH sessions."));
#else
    const quint64 generation = begin(QStringLiteral("local"), tr("This computer"));
    auto* process = new QProcess(this);
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::readyReadStandardOutput, this,
            [this, process, generation] { feed(generation, process->readAllStandardOutput()); });
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    process->start(QStringLiteral("/bin/sh"),
                   {QStringLiteral("-c"), QString::fromStdString(wt::session::hostStatsScript(kIntervalSeconds))});
    setStopper([guarded = QPointer<QProcess>(process)] {
        if (guarded) {
            guarded->disconnect();
            guarded->kill();
            guarded->waitForFinished(500);
            delete guarded.data();
        }
    });
#endif
}

void MonitorPanel::feed(quint64 generation, const QByteArray& bytes) {
    if (generation != m_generation) {
        return;
    }
    if (auto stats = m_reader.feed({bytes.constData(), static_cast<std::size_t>(bytes.size())},
                                   static_cast<double>(m_clock.elapsed()) / 1000.0)) {
        m_stats = std::move(stats);
        show(*m_stats);
    }
}

void MonitorPanel::ended(quint64 generation, const QString& error) {
    if (generation == m_generation) {
        m_title->setText(error.isEmpty() ? tr("The monitor stopped.") : tr("The monitor stopped: %1").arg(error));
        m_key.clear(); // try again when the tab is chosen again
    }
}

void MonitorPanel::show(const wt::session::HostStats& stats) {
    const QLocale locale;
    if (stats.cpu >= 0) {
        m_cpu->add(stats.cpu / 100.0);
        m_cpuText->setText(tr("%1 % of %n core(s)", nullptr, stats.cores).arg(locale.toString(stats.cpu, 'f', 0)));
    }
    setUsage(m_memory, stats.memoryUsed, stats.memoryTotal);
    setUsage(m_swap, stats.swapUsed, stats.swapTotal);
    if (stats.received >= 0) {
        m_network->setText(tr("↓ %1/s  ↑ %2/s").arg(sizeText(stats.received), sizeText(stats.sent)));
    }
    const auto days = stats.uptime / 86400;
    const QString uptime = tr("%n day(s)", nullptr, static_cast<int>(days)) +
                           QStringLiteral(" %1:%2").arg(stats.uptime / 3600 % 24).arg(stats.uptime / 60 % 60, 2, 10, QLatin1Char('0'));
    m_load->setText(tr("%1  %2  %3, up %4")
                        .arg(locale.toString(stats.load[0], 'f', 2), locale.toString(stats.load[1], 'f', 2),
                             locale.toString(stats.load[2], 'f', 2), uptime));
    m_title->setToolTip(QString::fromStdString(stats.system));
    m_disks->clear();
    for (const auto& disk : stats.disks) {
        const int percent = static_cast<int>(disk.used * 100 / disk.total);
        auto* item = new QTreeWidgetItem(m_disks, {QString::fromStdString(disk.mount), QStringLiteral("%1 %").arg(percent),
                                                   sizeText(static_cast<double>(disk.total))});
        if (percent >= 90) {
            item->setForeground(1, QColor(0xD0, 0x3B, 0x3B));
        }
    }
    m_processes->clear();
    for (const auto& process : stats.processes) {
        new QTreeWidgetItem(m_processes, {QString::fromStdString(process.name), locale.toString(process.cpu, 'f', 1),
                                          locale.toString(process.memory, 'f', 1), QString::number(process.pid)});
    }
}
