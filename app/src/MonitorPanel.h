#pragma once

#include "wt/session/HostStats.h"

#include <QElapsedTimer>
#include <QProcess>
#include <QWidget>

#include <deque>
#include <functional>
#include <memory>

class QLabel;
class QProgressBar;
class QTreeWidget;

// A small line chart of the last values (0..1).
class HistoryChart : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;
    void add(double value);
    void clear();
    QSize sizeHint() const override { return {160, 44}; }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::deque<double> m_values;
};

// CPU, memory, disks, network and the busiest processes of the machine the active session runs on.
class MonitorPanel : public QWidget {
    Q_OBJECT

public:
    explicit MonitorPanel(QWidget* parent = nullptr);
    ~MonitorPanel() override;

    // What to watch: `start` runs the script and delivers its output through the panel's feed();
    // `key` identifies the source, so that switching back and forth does not restart it.
    void watchLocal();
    void showMessage(const QString& key, const QString& text); // nothing to watch
    // Starts over for another source; output for an older generation is ignored.
    quint64 begin(const QString& key, const QString& title);
    void feed(quint64 generation, const QByteArray& data);
    void ended(quint64 generation, const QString& error);
    // Runs when the source is no longer needed.
    void setStopper(std::function<void()> stop) { m_stop = std::move(stop); }
    QString key() const { return m_key; }
    void stop();

    static constexpr int kIntervalSeconds = 3;
    const std::optional<wt::session::HostStats>& stats() const { return m_stats; }

private:
    void show(const wt::session::HostStats& stats);

    wt::session::HostStatsReader m_reader;
    std::optional<wt::session::HostStats> m_stats;
    QElapsedTimer m_clock;
    std::function<void()> m_stop;
    QString m_key;
    quint64 m_generation = 0;
    QLabel* m_title;
    QLabel* m_cpuText;
    HistoryChart* m_cpu;
    QProgressBar* m_memory;
    QProgressBar* m_swap;
    QLabel* m_network;
    QLabel* m_load;
    QTreeWidget* m_disks;
    QTreeWidget* m_processes;
};
