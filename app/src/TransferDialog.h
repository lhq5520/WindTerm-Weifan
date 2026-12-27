#pragma once

#include "wt/transfer/Transfer.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;

// Protocol and files for a transfer started by hand.
class TransferDialog : public QDialog {
    Q_OBJECT

public:
    TransferDialog(bool send, const QString& directory, QWidget* parent = nullptr);

    wt::transfer::Options options() const;
    // ZMODEM uploads: type `rz` in the session first.
    bool startRemote() const;
    void setFiles(const QStringList& files);

    void accept() override;

private:
    void updateFields();

    bool m_send;
    QStringList m_files;
    QComboBox* m_protocol;
    QLineEdit* m_path;
    QLineEdit* m_name = nullptr;
    QCheckBox* m_startRemote = nullptr;
};
