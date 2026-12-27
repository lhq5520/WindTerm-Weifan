#include "TransferDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

using wt::transfer::Direction;
using wt::transfer::Protocol;

TransferDialog::TransferDialog(bool send, const QString& directory, QWidget* parent)
    : QDialog(parent), m_send(send), m_protocol(new QComboBox(this)), m_path(new QLineEdit(this)) {
    setWindowTitle(send ? tr("Send Files") : tr("Receive Files"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    m_protocol->setObjectName(QStringLiteral("protocol"));
    m_protocol->addItem(QStringLiteral("ZMODEM (rz / sz)"), static_cast<int>(Protocol::ZModem));
    m_protocol->addItem(QStringLiteral("YMODEM (rb / sb)"), static_cast<int>(Protocol::YModem));
    m_protocol->addItem(QStringLiteral("XMODEM (rx / sx)"), static_cast<int>(Protocol::XModem));
    m_protocol->addItem(QStringLiteral("XMODEM-1K"), static_cast<int>(Protocol::XModem1K));
    form->addRow(tr("Protocol:"), m_protocol);
    auto* row = new QHBoxLayout;
    auto* browse = new QPushButton(tr("Browse..."), this);
    row->addWidget(m_path, 1);
    row->addWidget(browse);
    form->addRow(send ? tr("Files:") : tr("Save in:"), row);
    if (send) {
        m_path->setReadOnly(true);
        m_startRemote = new QCheckBox(tr("Type the command rz in the session first"), this);
        m_startRemote->setChecked(true);
        form->addRow(m_startRemote);
    } else {
        m_path->setText(directory);
        m_name = new QLineEdit(QStringLiteral("received.bin"), this);
        form->addRow(tr("File name:"), m_name);
        auto* hint = new QLabel(tr("Start the sending program on the other side first."), this);
        hint->setWordWrap(true);
        form->addRow(hint);
    }
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &TransferDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &TransferDialog::reject);
    layout->addWidget(buttons);
    connect(m_protocol, &QComboBox::currentIndexChanged, this, &TransferDialog::updateFields);
    connect(browse, &QPushButton::clicked, this, [this] {
        if (m_send) {
            const QStringList files = QFileDialog::getOpenFileNames(this, windowTitle(), QDir::homePath());
            if (!files.isEmpty()) {
                setFiles(files);
            }
        } else if (const QString folder = QFileDialog::getExistingDirectory(this, windowTitle(), m_path->text());
                   !folder.isEmpty()) {
            m_path->setText(folder);
        }
    });
    updateFields();
    resize(460, sizeHint().height());
}

void TransferDialog::updateFields() {
    const auto protocol = static_cast<Protocol>(m_protocol->currentData().toInt());
    if (m_startRemote) {
        m_startRemote->setEnabled(protocol == Protocol::ZModem);
    }
    if (m_name) {
        m_name->setEnabled(protocol == Protocol::XModem || protocol == Protocol::XModem1K);
    }
}

void TransferDialog::setFiles(const QStringList& files) {
    m_files = files;
    QStringList names;
    for (const QString& file : files) {
        names << QFileInfo(file).fileName();
    }
    m_path->setText(names.join(QStringLiteral(", ")));
}

wt::transfer::Options TransferDialog::options() const {
    wt::transfer::Options options;
    options.protocol = static_cast<Protocol>(m_protocol->currentData().toInt());
    options.direction = m_send ? Direction::Send : Direction::Receive;
    for (const QString& file : m_files) {
        options.files.push_back(file.toStdString());
    }
    if (!m_send) {
        options.directory = m_path->text().toStdString();
        options.receiveName = m_name->text().trimmed().toStdString();
    }
    return options;
}

bool TransferDialog::startRemote() const {
    return m_startRemote && m_startRemote->isEnabled() && m_startRemote->isChecked();
}

void TransferDialog::accept() {
    if (m_send ? m_files.isEmpty() : m_path->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), m_send ? tr("Choose the files to send") : tr("Choose a folder"));
        return;
    }
    QDialog::accept();
}
