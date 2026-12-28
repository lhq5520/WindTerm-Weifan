#include "SftpPanel.h"

#include "GuiInteraction.h"
#include "Icons.h"
#include "TextFileEditor.h"

#include "wt/platform/Files.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QProgressBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using Icons::Glyph;
using wt::ssh::SftpEntry;

namespace {

QString permissionString(std::uint32_t mode, bool directory, bool symlink) {
    QString text = symlink ? QStringLiteral("l") : directory ? QStringLiteral("d") : QStringLiteral("-");
    const char* letters = "rwxrwxrwx";
    for (int bit = 8; bit >= 0; --bit) {
        text += (mode & (1u << bit)) ? QLatin1Char(letters[8 - bit]) : QLatin1Char('-');
    }
    return text;
}

} // namespace

// Owns the SFTP session; runs queued jobs on its thread. The thread keeps the worker alive until
// the current job returns, so shutting down never blocks the GUI (or joins the worker itself).
struct SftpPanel::Worker : std::enable_shared_from_this<SftpPanel::Worker> {
    std::thread thread;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> jobs;
    bool stop = false;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> transferCancelled{false};
    wt::ssh::Aborter aborter;
    std::unique_ptr<wt::ssh::SftpSession> sftp;
    std::shared_ptr<wt::ssh::SshConnection> connection;

    void start() {
        thread = std::thread([self = shared_from_this()] { self->run(); });
    }
    // Stops after the current job (aborting a pending connect); the thread then drops its
    // reference and the worker is destroyed by whoever releases it last.
    void shutdown() {
        {
            std::lock_guard lock(mutex);
            stop = true;
            jobs.clear();
        }
        cancelled = true;
        transferCancelled = true;
        aborter.abort();
        wake.notify_all();
        if (thread.joinable()) {
            thread.detach();
        }
    }
    void post(Job job) {
        {
            std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        wake.notify_one();
    }
    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stop || !jobs.empty(); });
                if (stop) {
                    sftp.reset(); // close the session on this thread
                    connection.reset();
                    return;
                }
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
    }
};

SftpPanel::SftpPanel(QWidget* parent)
    : QWidget(parent),
      m_pathEdit(new QLineEdit(this)),
      m_list(new QTreeWidget(this)),
      m_progress(new QProgressBar(this)),
      m_status(new QLabel(this)),
      m_cancel(Icons::button(Glyph::Close, tr("Cancel the transfer"), this)) {
    setAcceptDrops(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(1);
    const auto button = [&](Glyph glyph, const QString& tip) {
        QToolButton* tool = Icons::button(glyph, tip, this);
        bar->addWidget(tool);
        return tool;
    };
    QToolButton* up = button(Glyph::Up, tr("Parent directory"));
    QToolButton* home = button(Glyph::Home, tr("Home directory"));
    QToolButton* refresh = button(Glyph::Reconnect, tr("Refresh"));
    QToolButton* mkdir = button(Glyph::NewFolder, tr("New folder"));
    QToolButton* upload = button(Glyph::Upload, tr("Upload files"));
    QToolButton* download = button(Glyph::Download, tr("Download the selection"));
    QToolButton* remove = button(Glyph::Trash, tr("Delete the selection"));
    bar->addStretch(1);
    m_hidden = button(Glyph::Hidden, tr("Show hidden files"));
    m_hidden->setObjectName(QStringLiteral("hiddenFiles"));
    m_hidden->setCheckable(true);
    connect(m_hidden, &QToolButton::toggled, this, &SftpPanel::filterHidden);
    m_follow = button(Glyph::Follow, tr("Show the directory the terminal is in"));
    m_follow->setObjectName(QStringLiteral("followTerminal"));
    m_follow->setCheckable(true);
    m_follow->setChecked(true);
    connect(m_follow, &QToolButton::toggled, this, &SftpPanel::followChanged);
    layout->addLayout(bar);
    m_pathEdit->setObjectName(QStringLiteral("remotePath"));
    layout->addWidget(m_pathEdit);
    m_list->setColumnCount(4);
    m_list->setHeaderLabels({tr("Name"), tr("Size"), tr("Modified"), tr("Permissions")});
    m_list->setRootIsDecorated(false);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_list, 1);
    auto* statusRow = new QHBoxLayout;
    m_progress->setVisible(false);
    m_cancel->setVisible(false);
    statusRow->addWidget(m_status, 1);
    statusRow->addWidget(m_progress, 1);
    statusRow->addWidget(m_cancel);
    layout->addLayout(statusRow);

    connect(up, &QToolButton::clicked, this, &SftpPanel::goUp);
    connect(refresh, &QToolButton::clicked, this, &SftpPanel::refresh);
    connect(home, &QToolButton::clicked, this, [this] { navigate(QStringLiteral(".")); });
    connect(mkdir, &QToolButton::clicked, this, &SftpPanel::promptMakeDirectory);
    connect(upload, &QToolButton::clicked, this, &SftpPanel::chooseUploads);
    connect(download, &QToolButton::clicked, this, &SftpPanel::chooseDownloadTarget);
    connect(remove, &QToolButton::clicked, this, &SftpPanel::confirmAndRemove);
    connect(m_cancel, &QToolButton::clicked, this, &SftpPanel::cancelTransfer);
    connect(m_pathEdit, &QLineEdit::returnPressed, this, [this] { navigate(m_pathEdit->text()); });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, Qt::UserRole).toBool()) {
            navigate(QString::fromStdString(wt::ssh::joinRemotePath(m_path.toStdString(), item->text(0).toStdString())));
        } else {
            editFile(item->text(0));
        }
    });
    connect(m_list, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(this);
        menu.addAction(tr("Download..."), this, &SftpPanel::chooseDownloadTarget);
        const QList<QTreeWidgetItem*> chosen = m_list->selectedItems();
        if (chosen.size() == 1 && !chosen.first()->data(0, Qt::UserRole).toBool()) {
            menu.addAction(tr("Edit"), this, [this, name = chosen.first()->text(0)] { editFile(name); });
        }
        menu.addAction(tr("Rename..."), this, &SftpPanel::promptRename);
        menu.addAction(tr("Delete"), this, &SftpPanel::confirmAndRemove);
        menu.addSeparator();
        menu.addAction(tr("New Folder..."), this, &SftpPanel::promptMakeDirectory);
        menu.addAction(tr("Upload..."), this, &SftpPanel::chooseUploads);
        menu.addAction(tr("Refresh"), this, &SftpPanel::refresh);
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    m_status->setText(tr("Not connected"));
}

SftpPanel::~SftpPanel() {
    if (m_worker) {
        m_worker->shutdown();
    }
}

void SftpPanel::setBusy(bool busy, const QString& text) {
    if (!text.isEmpty()) {
        m_status->setText(text);
    }
    if (m_busy != busy) {
        m_busy = busy;
        Q_EMIT busyChanged(busy);
    }
    if (!busy) {
        m_progress->setVisible(false);
        m_cancel->setVisible(false);
    }
}

void SftpPanel::onProgress(quint64 done, quint64 total) {
    m_progress->setVisible(true);
    m_cancel->setVisible(true);
    m_progress->setRange(0, 1000);
    m_progress->setValue(total > 0 ? static_cast<int>(done * 1000 / total) : 0);
    m_progress->setFormat(QStringLiteral("%1 / %2").arg(QLocale().formattedDataSize(static_cast<qint64>(done)),
                                                         QLocale().formattedDataSize(static_cast<qint64>(total))));
}

void SftpPanel::connectTo(const SshPlan& plan, QWidget* dialogParent) {
    if (m_worker) {
        m_worker->shutdown(); // closes any previous connection
    }
    m_worker = std::make_shared<Worker>();
    m_worker->start();
    const quint64 generation = ++m_generation;
    m_connected = false;
    m_pending = 0;
    m_list->clear();
    m_target = plan.description;
    setBusy(true, tr("Connecting to %1...").arg(plan.description));
    QPointer<SftpPanel> self(this);
    Worker* worker = m_worker.get();
    std::shared_ptr<SshPrompter> prompter = SshPrompter::create(dialogParent);
    ++m_pending;
    worker->post([self, worker, generation, prompter, plan = SshPlan(plan)]() mutable {
        GuiInteraction ui(prompter, &worker->cancelled);
        std::string error;
        worker->connection = connectPlan(plan, ui, &error, &worker->aborter);
        worker->aborter.detach();
        std::string home;
        if (worker->connection) {
            worker->connection->setBlocking(true);
            worker->sftp = worker->connection->openSftp(&error);
            if (worker->sftp) {
                if (auto status = worker->sftp->realPath(".", home); !status) {
                    error = status.message();
                    worker->sftp.reset();
                }
            }
        }
        std::vector<SftpEntry> entries;
        if (worker->sftp) {
            if (auto status = worker->sftp->list(home, entries); !status) {
                error = status.message();
            }
        }
        const bool ok = worker->sftp != nullptr;
        const QString message = QString::fromStdString(error);
        const QString path = QString::fromStdString(home);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, generation, ok, message, path, entries] {
            SftpPanel* panel = self.data();
            if (!panel || panel->m_generation != generation) {
                return;
            }
            --panel->m_pending;
            panel->m_connected = ok;
            panel->setBusy(panel->m_pending > 0, ok ? QString() : message);
            if (ok) {
                panel->m_home = path;
                panel->showEntries(path, entries);
                Q_EMIT panel->connectedTo(path);
            }
            Q_EMIT panel->operationFinished(ok, message);
        });
    });
}

void SftpPanel::disconnectFromServer() {
    if (m_worker) {
        m_worker->shutdown();
    }
    m_worker.reset();
    ++m_generation;
    m_connected = false;
    m_pending = 0;
    m_list->clear();
    m_target.clear();
    setBusy(false, tr("Not connected"));
}

void SftpPanel::enqueue(const QString& description, std::function<wt::core::Status()> job,
                        std::function<void()> onSuccess, std::function<void(const QString&)> onFailure) {
    if (!m_worker || !m_connected) {
        Q_EMIT operationFinished(false, tr("Not connected"));
        if (onFailure) {
            onFailure(tr("Not connected"));
        }
        return;
    }
    ++m_pending;
    setBusy(true, description);
    QPointer<SftpPanel> self(this);
    Worker* worker = m_worker.get();
    const quint64 generation = m_generation;
    worker->post([self, worker, generation, job = std::move(job), onSuccess = std::move(onSuccess),
                  onFailure = std::move(onFailure)] {
        const wt::core::Status status = worker->sftp ? job() : wt::core::Status::error("not connected");
        const bool ok = status.isOk();
        const QString message = QString::fromStdString(status.message());
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, generation, ok, message, onSuccess, onFailure] {
            SftpPanel* panel = self.data();
            if (!panel || panel->m_generation != generation) {
                return;
            }
            --panel->m_pending;
            panel->setBusy(panel->m_pending > 0, ok ? tr("Done") : message);
            if (ok && onSuccess) {
                onSuccess();
            } else if (!ok && onFailure) {
                onFailure(message);
            }
            Q_EMIT panel->operationFinished(ok, message);
        });
    });
}

void SftpPanel::navigate(const QString& requested) {
    if (!m_worker || !m_connected) {
        return;
    }
    Worker* worker = m_worker.get();
    auto entries = std::make_shared<std::vector<SftpEntry>>();
    auto resolved = std::make_shared<std::string>();
    const std::string path = requested.toStdString();
    enqueue(
        tr("Listing %1...").arg(requested),
        [worker, entries, resolved, path] {
            if (auto status = worker->sftp->realPath(path, *resolved); !status) {
                return status;
            }
            return worker->sftp->list(*resolved, *entries);
        },
        [this, entries, resolved] { showEntries(QString::fromStdString(*resolved), *entries); });
}

void SftpPanel::refresh() {
    navigate(m_path.isEmpty() ? QStringLiteral(".") : m_path);
}

void SftpPanel::goUp() {
    navigate(QString::fromStdString(wt::ssh::remoteParent(m_path.toStdString())));
}

void SftpPanel::showEntries(const QString& path, const std::vector<SftpEntry>& entries) {
    m_path = path;
    m_pathEdit->setText(path);
    m_list->clear();
    const QIcon folderIcon = Icons::folder();
    const QIcon fileIcon = Icons::icon(Glyph::Log);
    for (const SftpEntry& entry : entries) {
        auto* item = new QTreeWidgetItem(m_list);
        item->setText(0, QString::fromStdString(entry.name));
        item->setData(0, Qt::UserRole, entry.isDirectory);
        item->setIcon(0, entry.isDirectory ? folderIcon : fileIcon);
        item->setText(1, entry.isDirectory ? QString() : QLocale().formattedDataSize(static_cast<qint64>(entry.size)));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setData(1, Qt::UserRole, static_cast<qulonglong>(entry.size));
        item->setText(2, QDateTime::fromSecsSinceEpoch(entry.modified).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        item->setText(3, permissionString(entry.permissions, entry.isDirectory, entry.isSymlink));
    }
    filterHidden();
    Q_EMIT listed(path);
}

void SftpPanel::filterHidden() {
    int shown = 0;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_list->topLevelItem(i);
        const bool hide = !m_hidden->isChecked() && item->text(0).startsWith(QLatin1Char('.'));
        if (hide) {
            item->setSelected(false); // nothing happens to files nobody sees
        }
        item->setHidden(hide);
        shown += hide ? 0 : 1;
    }
    if (m_connected) {
        m_status->setText(tr("%n item(s)", nullptr, shown));
    }
}

void SftpPanel::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    m_list->setColumnHidden(2, width() < 340); // names matter more in a narrow panel
    m_list->setColumnHidden(3, width() < 440);
}

QStringList SftpPanel::entryNames() const {
    QStringList names;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        names << m_list->topLevelItem(i)->text(0);
    }
    return names;
}

QStringList SftpPanel::selectedNames() const {
    QStringList names;
    for (QTreeWidgetItem* item : m_list->selectedItems()) {
        names << item->text(0);
    }
    return names;
}

void SftpPanel::cancelTransfer() {
    if (m_worker) {
        m_worker->transferCancelled = true;
    }
}

void SftpPanel::uploadFiles(const QStringList& localFiles) {
    if (!m_worker || !m_connected) {
        Q_EMIT operationFinished(false, tr("Not connected"));
        return;
    }
    for (const QString& local : localFiles) {
        const QFileInfo info(local);
        if (!info.isFile() && !info.isDir()) {
            Q_EMIT operationFinished(false, tr("%1 is not a file").arg(local));
            continue;
        }
        Worker* worker = m_worker.get();
        QPointer<SftpPanel> self(this);
        const std::string remote = wt::ssh::joinRemotePath(m_path.toStdString(), info.fileName().toStdString());
        const std::string localPath = local.toStdString();
        const bool directory = info.isDir();
        worker->transferCancelled = false;
        enqueue(
            tr("Uploading %1...").arg(info.fileName()),
            [worker, self, remote, localPath, directory] {
                const auto progress = [self, worker](std::uint64_t done, std::uint64_t total) {
                    QMetaObject::invokeMethod(QCoreApplication::instance(), [self, done, total] {
                        if (SftpPanel* panel = self.data()) {
                            panel->onProgress(done, total);
                        }
                    });
                    return !worker->transferCancelled.load();
                };
                return directory ? worker->sftp->uploadTree(localPath, remote, progress)
                                 : worker->sftp->upload(localPath, remote, progress);
            },
            [this] { refresh(); });
    }
}

void SftpPanel::download(const QString& remoteName, const QString& localPath, bool directory) {
    if (!m_worker || !m_connected) {
        Q_EMIT operationFinished(false, tr("Not connected"));
        return;
    }
    Worker* worker = m_worker.get();
    QPointer<SftpPanel> self(this);
    const std::string remote = wt::ssh::joinRemotePath(m_path.toStdString(), remoteName.toStdString());
    const std::string local = localPath.toStdString();
    worker->transferCancelled = false;
    enqueue(tr("Downloading %1...").arg(remoteName), [worker, self, remote, local, directory] {
        const auto progress = [self, worker](std::uint64_t done, std::uint64_t total) {
            QMetaObject::invokeMethod(QCoreApplication::instance(), [self, done, total] {
                if (SftpPanel* panel = self.data()) {
                    panel->onProgress(done, total);
                }
            });
            return !worker->transferCancelled.load();
        };
        return directory ? worker->sftp->downloadTree(remote, local, progress)
                         : worker->sftp->download(remote, local, progress);
    });
}

void SftpPanel::downloadSelected(const QString& localDirectory) {
    for (QTreeWidgetItem* item : m_list->selectedItems()) {
        if (item->text(0) == QLatin1String("..")) {
            continue;
        }
        download(item->text(0), QDir(localDirectory).filePath(item->text(0)), item->data(0, Qt::UserRole).toBool());
    }
}

void SftpPanel::makeDirectory(const QString& name) {
    Worker* worker = m_worker.get();
    const std::string path = wt::ssh::joinRemotePath(m_path.toStdString(), name.toStdString());
    enqueue(tr("Creating %1...").arg(name), [worker, path] { return worker->sftp->makeDirectory(path); },
            [this] { refresh(); });
}

void SftpPanel::removeEntries(const QStringList& names) {
    Worker* worker = m_worker.get();
    std::vector<std::string> paths;
    for (const QString& name : names) {
        paths.push_back(wt::ssh::joinRemotePath(m_path.toStdString(), name.toStdString()));
    }
    enqueue(
        tr("Deleting..."),
        [worker, paths] {
            // Depth-first removal of directories.
            std::function<wt::core::Status(const std::string&)> removePath = [&](const std::string& path) {
                SftpEntry info;
                if (auto status = worker->sftp->stat(path, info); !status) {
                    return status;
                }
                if (!info.isDirectory || info.isSymlink) {
                    return worker->sftp->removeFile(path);
                }
                std::vector<SftpEntry> children;
                if (auto status = worker->sftp->list(path, children); !status) {
                    return status;
                }
                for (const SftpEntry& child : children) {
                    const std::string childPath = wt::ssh::joinRemotePath(path, child.name);
                    auto status = child.isDirectory && !child.isSymlink ? removePath(childPath)
                                                                        : worker->sftp->removeFile(childPath);
                    if (!status) {
                        return status;
                    }
                }
                return worker->sftp->removeDirectory(path);
            };
            for (const std::string& path : paths) {
                if (auto status = removePath(path); !status) {
                    return status;
                }
            }
            return wt::core::Status::ok();
        },
        [this] { refresh(); });
}

void SftpPanel::renameEntry(const QString& from, const QString& to) {
    Worker* worker = m_worker.get();
    const std::string source = wt::ssh::joinRemotePath(m_path.toStdString(), from.toStdString());
    const std::string target = to.startsWith(QLatin1Char('/'))
                                   ? to.toStdString()
                                   : wt::ssh::joinRemotePath(m_path.toStdString(), to.toStdString());
    enqueue(tr("Renaming %1...").arg(from), [worker, source, target] { return worker->sftp->rename(source, target); },
            [this] { refresh(); });
}

void SftpPanel::confirmAndRemove() {
    const QStringList names = selectedNames();
    if (names.isEmpty()) {
        return;
    }
    const auto answer = QMessageBox::question(this, tr("Delete"),
                                              tr("Delete %n item(s) on the server? This cannot be undone.", nullptr,
                                                 static_cast<int>(names.size())));
    if (answer == QMessageBox::Yes) {
        removeEntries(names);
    }
}

void SftpPanel::promptRename() {
    const QStringList names = selectedNames();
    if (names.size() != 1) {
        return;
    }
    bool ok = false;
    const QString to = QInputDialog::getText(this, tr("Rename"), tr("New name:"), QLineEdit::Normal, names.first(), &ok);
    if (ok && !to.isEmpty() && to != names.first()) {
        renameEntry(names.first(), to);
    }
}

void SftpPanel::promptMakeDirectory() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New Folder"), tr("Name:"), QLineEdit::Normal, {}, &ok);
    if (ok && !name.isEmpty()) {
        makeDirectory(name);
    }
}

void SftpPanel::chooseUploads() {
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Upload Files"), QDir::homePath());
    if (!files.isEmpty()) {
        uploadFiles(files);
    }
}

void SftpPanel::chooseDownloadTarget() {
    if (selectedNames().isEmpty()) {
        return;
    }
    const QString directory = QFileDialog::getExistingDirectory(this, tr("Download To"), QDir::homePath());
    if (!directory.isEmpty()) {
        downloadSelected(directory);
    }
}

void SftpPanel::dragEnterEvent(QDragEnterEvent* event) {
    if (m_connected && event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void SftpPanel::dropEvent(QDropEvent* event) {
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            files << url.toLocalFile();
        }
    }
    uploadFiles(files);
    event->acceptProposedAction();
}

// ---------------------------------------------------------------------------------------------
// Editing

void SftpPanel::editFile(const QString& name) {
    if (!m_worker || !m_connected) {
        return;
    }
    if (!m_editDirectory) {
        m_editDirectory = std::make_unique<QTemporaryDir>(); // private to the user
    }
    // Every file in a directory of its own, so that editors show its real name.
    const QString folder = m_editDirectory->filePath(QString::number(++m_editCount));
    QDir().mkpath(folder);
    QString localName = name;
    localName.replace(QLatin1Char('\\'), QLatin1Char('_')).replace(QLatin1Char(':'), QLatin1Char('_'));
    auto file = std::make_shared<EditedFile>();
    file->remote = wt::ssh::joinRemotePath(m_path.toStdString(), name.toStdString());
    file->local = QDir(folder).filePath(localName).toStdString();
    file->generation = m_generation;
    Worker* worker = m_worker.get();
    enqueue(
        tr("Opening %1...").arg(name),
        [worker, file] {
            SftpEntry info;
            if (auto status = worker->sftp->stat(file->remote, info); !status) {
                return status;
            }
            if (info.size > static_cast<std::uint64_t>(TextFileEditor::kMaxSize)) {
                return wt::core::Status::error("the file is too large to edit; download it instead");
            }
            file->size = info.size;
            file->modified = info.modified;
            return worker->sftp->download(file->remote, file->local);
        },
        [this, file] { openEdited(file); });
}

void SftpPanel::openEdited(const std::shared_ptr<EditedFile>& file) {
    const QString local = QString::fromStdString(file->local);
    const QString name = QFileInfo(local).fileName();
    QFile::setPermissions(local, QFile::ReadOwner | QFile::WriteOwner);
    if (m_externalEditor.isEmpty()) {
        QFile source(local);
        const QByteArray contents = source.open(QIODevice::ReadOnly) ? source.readAll() : QByteArray();
        if (!TextFileEditor::canEdit(contents)) {
            const QString message = tr("%1 is not a text file").arg(name);
            m_status->setText(message);
            Q_EMIT operationFinished(false, message);
            return;
        }
        auto* editor = new TextFileEditor(name, contents, this);
        connect(editor, &TextFileEditor::saveRequested, this, [this, file, editor](const QByteArray& bytes) {
            const auto status = wt::platform::writeFileAtomic(
                file->local, {bytes.constData(), static_cast<std::size_t>(bytes.size())}, true);
            if (!status) {
                editor->saveFinished(QString::fromStdString(status.message()));
                return;
            }
            QPointer<TextFileEditor> guarded(editor);
            uploadEdited(file, false, [guarded](const QString& error) {
                if (guarded) {
                    guarded->saveFinished(error);
                }
            });
        });
        editor->show();
        Q_EMIT editorOpened(editor);
        return;
    }
    QStringList arguments = QProcess::splitCommand(m_externalEditor);
    const QString program = arguments.isEmpty() ? QString() : arguments.takeFirst();
    arguments << local;
    if (!QProcess::startDetached(program, arguments)) {
        Q_EMIT operationFinished(false, tr("%1 did not start").arg(program));
        return;
    }
    // Editors save in different ways (in place, or by replacing the file), so look at the result.
    auto* watch = new QTimer(this);
    watch->setInterval(1000);
    auto last = std::make_shared<std::pair<QDateTime, qint64>>(QFileInfo(local).lastModified(), QFileInfo(local).size());
    auto uploading = std::make_shared<bool>(false);
    connect(watch, &QTimer::timeout, this, [this, watch, file, local, last, uploading] {
        if (file->generation != m_generation) {
            watch->deleteLater();
            return;
        }
        const QFileInfo info(local);
        const auto now = std::make_pair(info.lastModified(), info.size());
        if (*uploading || !info.exists() || now == *last) {
            return;
        }
        *last = now;
        *uploading = true;
        uploadEdited(file, false, [this, uploading, name = info.fileName()](const QString& error) {
            *uploading = false;
            m_status->setText(error.isEmpty() ? tr("%1 was saved on the server").arg(name)
                                              : tr("%1 was not saved: %2").arg(name, error));
        });
    });
    watch->start();
}

void SftpPanel::uploadEdited(const std::shared_ptr<EditedFile>& file, bool force,
                             std::function<void(const QString&)> done) {
    if (file->generation != m_generation) { // never write to another server
        done(tr("the connection this file came from is closed"));
        return;
    }
    Worker* worker = m_worker.get();
    auto conflict = std::make_shared<bool>(false);
    enqueue(
        tr("Saving %1...").arg(QFileInfo(QString::fromStdString(file->local)).fileName()),
        [worker, file, force, conflict] {
            SftpEntry info;
            if (!force && worker->sftp->stat(file->remote, info).isOk() &&
                (info.size != file->size || info.modified != file->modified)) {
                *conflict = true;
                return wt::core::Status::error("the file was changed on the server");
            }
            if (auto status = worker->sftp->upload(file->local, file->remote); !status) {
                return status;
            }
            if (worker->sftp->stat(file->remote, info).isOk()) {
                file->size = info.size;
                file->modified = info.modified;
            }
            return wt::core::Status::ok();
        },
        [done] { done({}); },
        [this, file, conflict, done](const QString& error) {
            if (!*conflict) {
                done(error);
                return;
            }
            const auto answer = QMessageBox::question(
                this, tr("Save"),
                tr("%1 was changed on the server since you opened it. Overwrite it with your version?")
                    .arg(QString::fromStdString(file->remote)));
            if (answer == QMessageBox::Yes) {
                uploadEdited(file, true, done);
            } else {
                done(error);
            }
        });
}

bool SftpPanel::followsTerminal() const {
    return m_follow->isChecked();
}

void SftpPanel::setFollowsTerminal(bool enabled) {
    m_follow->setChecked(enabled);
}

void SftpPanel::followTo(const QString& path) {
    if (!m_connected || m_busy || !followsTerminal() || path.isEmpty()) {
        return;
    }
    QString wanted = path;
    if (wanted == QLatin1String("~") || wanted.startsWith(QLatin1String("~/"))) {
        wanted = m_home + wanted.mid(1);
    }
    if (wanted.startsWith(QLatin1Char('/')) && wanted != m_path) {
        navigate(wanted);
    }
}
