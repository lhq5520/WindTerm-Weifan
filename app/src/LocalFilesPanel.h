#pragma once

#include <QWidget>

class QFileSystemModel;
class QLineEdit;
class QToolButton;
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
    bool showsHidden() const;
    void setShowsHidden(bool shown);
    // Whether "Upload" makes sense at the moment.
    void setUploadEnabled(bool enabled) { m_uploadEnabled = enabled; }

Q_SIGNALS:
    void insertRequested(const QStringList& files);
    void terminalRequested(const QString& directory);
    void uploadRequested(const QStringList& files);
    void errorOccurred(const QString& message);
    void menuAboutToShow();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void makeFolder();
    void showMenu(const QPoint& pos);
    void rename(const QString& path);
    void moveToTrash(const QStringList& files);

    QFileSystemModel* m_model;
    QTreeView* m_view;
    QLineEdit* m_pathEdit;
    QToolButton* m_hidden = nullptr;
    QString m_path;
    bool m_uploadEnabled = false;
};
