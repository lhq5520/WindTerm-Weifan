#pragma once

#include "SshBackend.h"

#include "wt/ssh/Sftp.h"

#include <QWidget>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

class QLabel;
class QLineEdit;
class QProgressBar;
class QToolButton;
class QTemporaryDir;
class QTreeWidget;
class TextFileEditor;

// Remote file browser over SFTP. It opens its own SSH connection (with the secrets the terminal
// session already used) and runs all file operations on a worker thread, one at a time.
class SftpPanel : public QWidget {
    Q_OBJECT

public:
    explicit SftpPanel(QWidget* parent = nullptr);
    ~SftpPanel() override;

    // Connects to the target of `plan` and lists the home directory.
    void connectTo(const SshPlan& plan, QWidget* dialogParent);
    void disconnectFromServer();
    bool isConnected() const { return m_connected; }
    bool isBusy() const { return m_busy; }
    QString target() const { return m_target; }
    QString currentPath() const { return m_path; }
    QTreeWidget* list() const { return m_list; }
    QStringList entryNames() const;

    void navigate(const QString& path);
    void refresh();
    void goUp();
    void uploadFiles(const QStringList& localFiles); // into the current directory
    // Downloads a file, or a whole directory when `directory` is set.
    void download(const QString& remoteName, const QString& localPath, bool directory = false);
    void downloadSelected(const QString& localDirectory);
    void makeDirectory(const QString& name);
    // Removes files and (recursively) directories in the current directory, without asking.
    void removeEntries(const QStringList& names);
    void renameEntry(const QString& from, const QString& to);
    void cancelTransfer();
    // Opens a file of the current directory in the built-in editor, or with the external one;
    // saving uploads it again, unless it changed on the server meanwhile (then the user is asked).
    void editFile(const QString& name);
    // A program (with arguments) to edit files with; empty: the built-in editor.
    void setExternalEditor(const QString& command) { m_externalEditor = command; }
    // Shows the directory the terminal is in. `~` stands for the home directory.
    void followTo(const QString& path);
    bool followsTerminal() const;
    void setFollowsTerminal(bool enabled);

Q_SIGNALS:
    void connectedTo(const QString& home);
    void listed(const QString& path);
    // A queued operation completed; `ok` false with an error message on failure.
    void operationFinished(bool ok, const QString& message);
    void editorOpened(TextFileEditor* editor);
    void followChanged(bool enabled);
    void busyChanged(bool busy);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Worker;
    using Job = std::function<void()>;
    void enqueue(const QString& description, std::function<wt::core::Status()> job,
                 std::function<void()> onSuccess = {}, std::function<void(const QString&)> onFailure = {});
    void showEntries(const QString& path, const std::vector<wt::ssh::SftpEntry>& entries);
    void filterHidden();
    void setBusy(bool busy, const QString& text = {});
    void onProgress(quint64 done, quint64 total);
    struct EditedFile { // on the server, as it was when it was read or written last
        std::string remote;
        std::string local;
        std::uint64_t size = 0;
        std::int64_t modified = 0;
        quint64 generation = 0; // the connection it came from
    };
    void openEdited(const std::shared_ptr<EditedFile>& file);
    void uploadEdited(const std::shared_ptr<EditedFile>& file, bool force, std::function<void(const QString&)> done);
    QStringList selectedNames() const;
    void confirmAndRemove();
    void promptRename();
    void promptMakeDirectory();
    void chooseUploads();
    void chooseDownloadTarget();

    std::shared_ptr<Worker> m_worker; // also owned by its thread until that finishes
    quint64 m_generation = 0;        // identifies the current worker in queued results
    QLineEdit* m_pathEdit;
    QTreeWidget* m_list;
    QProgressBar* m_progress;
    QLabel* m_status;
    QToolButton* m_cancel;
    QString m_path;
    QString m_target;
    QString m_home;
    QString m_externalEditor;
    QToolButton* m_follow = nullptr;
    QToolButton* m_hidden = nullptr;
    std::unique_ptr<QTemporaryDir> m_editDirectory; // copies of the files being edited
    int m_editCount = 0;
    bool m_connected = false;
    bool m_busy = false;
    int m_pending = 0;
};
