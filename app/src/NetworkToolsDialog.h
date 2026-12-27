#pragma once

#include <QDialog>
#include <QProcess>

#include <atomic>
#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;

// Ping, route, name lookup, port check and Wake-on-LAN.
class NetworkToolsDialog : public QDialog {
    Q_OBJECT

public:
    explicit NetworkToolsDialog(const QString& host, QWidget* parent = nullptr);
    ~NetworkToolsDialog() override;

    // "22, 80, 8000-8010" -> ports in ascending order; empty if something is wrong.
    static QList<quint16> parsePorts(const QString& text);
    // "00:11:22:33:44:55" (also with '-' or without separators) -> the magic packet, else empty.
    static QByteArray wakeOnLanPacket(const QString& address);

    void scan(const QString& host, const QList<quint16>& ports);
    bool isScanning() const { return m_scan != nullptr; }
    QTreeWidget* openPorts() const { return m_ports; }

private:
    struct Scan;
    QWidget* createCommandPage();
    QWidget* createScanPage();
    QWidget* createWakePage();
    void runCommand();
    void stopCommand();
    void stopScan();
    void onPort(const std::shared_ptr<Scan>& scan, quint16 port, bool open);

    QLineEdit* m_host;
    QComboBox* m_tool = nullptr;
    QPlainTextEdit* m_output = nullptr;
    QPushButton* m_run = nullptr;
    QProcess* m_process = nullptr;
    QLineEdit* m_portText = nullptr;
    QTreeWidget* m_ports = nullptr;
    QLabel* m_scanStatus = nullptr;
    QPushButton* m_scanButton = nullptr;
    std::shared_ptr<Scan> m_scan;
};
