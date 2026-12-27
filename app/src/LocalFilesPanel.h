#pragma once

#include <QWidget>

class QFileSystemModel;
class QLineEdit;
class QTreeView;

// Files of this computer in a dock: a companion of the SFTP browser and of local shells.
class LocalFilesPanel : public QWidget {
    Q_OBJECT

public:
    explicit LocalFilesPanel(QWidget* parent = nullptr);

    QString currentPath() const { return m_path; }
    void navigate(const QString& path);
    QStringList selectedFiles() const;
    QTreeView* view() const { return m_view; }
    // Opens text files in the built-in editor, everything else with the system's program.
    void openFile(const QString& path);
    // Whether "Upload" makes sense at the moment.
    void setUploadEnabled(bool enabled) { m_uploadEnabled = enabled; }

Q_SIGNALS:
    void insertRequested(const QStringList& files);
    void terminalRequested(const QString& directory);
    void uploadRequested(const QStringList& files);
    void errorOccurred(const QString& message);
    void menuAboutToShow();

private:
    void showMenu(const QPoint& pos);
    void rename(const QString& path);
    void moveToTrash(const QStringList& files);

    QFileSystemModel* m_model;
    QTreeView* m_view;
    QLineEdit* m_pathEdit;
    QString m_path;
    bool m_uploadEnabled = false;
};
