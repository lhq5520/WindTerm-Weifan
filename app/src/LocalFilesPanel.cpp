#include "LocalFilesPanel.h"

#include "Icons.h"
#include "TextFileEditor.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

using Icons::Glyph;

LocalFilesPanel::LocalFilesPanel(QWidget* parent)
    : QWidget(parent), m_model(new QFileSystemModel(this)), m_view(new QTreeView(this)), m_pathEdit(new QLineEdit(this)) {
    m_model->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot);
    m_model->setReadOnly(true);
    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setItemsExpandable(false);
    m_view->setSortingEnabled(true);
    m_view->sortByColumn(0, Qt::AscendingOrder);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setDragEnabled(true);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setColumnHidden(2, true); // the type
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(1);
    const auto button = [&](Glyph glyph, const QString& tip, auto slot) {
        QToolButton* tool = Icons::button(glyph, tip, this);
        connect(tool, &QToolButton::clicked, this, slot);
        bar->addWidget(tool);
    };
    button(Glyph::Up, tr("Parent directory"), [this] { navigate(QDir(m_path).absoluteFilePath(QStringLiteral(".."))); });
    button(Glyph::Home, tr("Home directory"), [this] { navigate(QDir::homePath()); });
    button(Glyph::NewFolder, tr("New folder"), [this] { makeFolder(); });
    button(Glyph::Terminal, tr("Open a terminal here"), [this] { Q_EMIT terminalRequested(m_path); });
    bar->addStretch(1);
    m_hidden = Icons::button(Glyph::Hidden, tr("Show hidden files"), this);
    m_hidden->setObjectName(QStringLiteral("hiddenFiles"));
    m_hidden->setCheckable(true);
    connect(m_hidden, &QToolButton::toggled, this, &LocalFilesPanel::setShowsHidden);
    bar->addWidget(m_hidden);
    m_pathEdit->setObjectName(QStringLiteral("localPath"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addLayout(bar);
    layout->addWidget(m_pathEdit);
    layout->addWidget(m_view, 1);
    connect(m_pathEdit, &QLineEdit::returnPressed, this, [this] { navigate(m_pathEdit->text()); });
    connect(m_view, &QTreeView::activated, this, [this](const QModelIndex& index) {
        const QString path = m_model->filePath(index);
        if (m_model->isDir(index)) {
            navigate(path);
        } else {
            openFile(path);
        }
    });
    connect(m_view, &QTreeView::customContextMenuRequested, this, &LocalFilesPanel::showMenu);
    navigate(QDir::homePath());
}

void LocalFilesPanel::navigate(const QString& requested) {
    QString path = requested;
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/"))) {
        path = QDir::homePath() + path.mid(1);
    }
    path = QDir::cleanPath(path);
    if (!QFileInfo(path).isDir()) {
        m_pathEdit->setText(m_path);
        Q_EMIT errorOccurred(tr("%1 is not a folder").arg(requested));
        return;
    }
    m_path = path;
    m_pathEdit->setText(QDir::toNativeSeparators(path));
    m_view->setRootIndex(m_model->setRootPath(path));
    m_view->clearSelection();
}

QStringList LocalFilesPanel::selectedFiles() const {
    QStringList files;
    for (const QModelIndex& index : m_view->selectionModel()->selectedRows()) {
        files << m_model->filePath(index);
    }
    return files;
}

void LocalFilesPanel::openFile(const QString& path) {
    QFile file(path);
    if (file.size() <= TextFileEditor::kMaxSize && file.open(QIODevice::ReadOnly)) {
        const QByteArray contents = file.readAll();
        if (TextFileEditor::canEdit(contents)) {
            auto* editor = new TextFileEditor(QFileInfo(path).fileName(), contents, this);
            connect(editor, &TextFileEditor::saveRequested, editor, [editor, path](const QByteArray& bytes) {
                // Replaces the file in one step and keeps its permissions.
                QSaveFile out(QFileInfo(path).canonicalFilePath());
                out.setDirectWriteFallback(true);
                const bool ok = out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
                editor->saveFinished(ok ? QString() : out.errorString());
            });
            editor->show();
            return;
        }
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void LocalFilesPanel::showMenu(const QPoint& pos) {
    Q_EMIT menuAboutToShow();
    const QStringList files = selectedFiles();
    QMenu menu(this);
    if (files.size() == 1 && QFileInfo(files.first()).isFile()) {
        menu.addAction(tr("Open"), this, [this, files] { openFile(files.first()); });
    }
    if (!files.isEmpty()) {
        menu.addAction(tr("Insert into the Terminal"), this, [this, files] { Q_EMIT insertRequested(files); });
        QAction* upload = menu.addAction(tr("Upload to the Server"), this, [this, files] { Q_EMIT uploadRequested(files); });
        upload->setEnabled(m_uploadEnabled);
        menu.addSeparator();
        if (files.size() == 1) {
            menu.addAction(tr("Rename..."), this, [this, files] { rename(files.first()); });
        }
        menu.addAction(tr("Move to Trash"), this, [this, files] { moveToTrash(files); });
        menu.addSeparator();
    }
    menu.addAction(tr("New Folder..."), this, &LocalFilesPanel::makeFolder);
    const QString directory = files.size() == 1 && QFileInfo(files.first()).isDir() ? files.first() : m_path;
    menu.addAction(tr("Open a Terminal Here"), this, [this, directory] { Q_EMIT terminalRequested(directory); });
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

void LocalFilesPanel::makeFolder() {
    const QString name = QInputDialog::getText(this, tr("New Folder"), tr("Name:"));
    if (!name.isEmpty() && !QDir(m_path).mkdir(name)) {
        Q_EMIT errorOccurred(tr("%1 could not be created").arg(name));
    }
}

bool LocalFilesPanel::showsHidden() const {
    return m_hidden->isChecked();
}

void LocalFilesPanel::setShowsHidden(bool shown) {
    m_hidden->setChecked(shown);
    const QDir::Filters all = QDir::AllEntries | QDir::NoDotAndDotDot;
    m_model->setFilter(shown ? all | QDir::Hidden : all);
}

void LocalFilesPanel::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    m_view->setColumnHidden(3, width() < 340); // the date: names matter more in a narrow panel
}

void LocalFilesPanel::rename(const QString& path) {
    const QFileInfo info(path);
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name:"), QLineEdit::Normal, info.fileName(), &ok);
    // QFile::rename() refuses to overwrite.
    if (ok && !name.isEmpty() && name != info.fileName() && !QFile::rename(path, info.dir().filePath(name))) {
        Q_EMIT errorOccurred(tr("%1 could not be renamed").arg(info.fileName()));
    }
}

void LocalFilesPanel::moveToTrash(const QStringList& files) {
    const auto answer = QMessageBox::question(this, tr("Move to Trash"),
                                              tr("Move %n item(s) to the trash?", nullptr, static_cast<int>(files.size())));
    if (answer != QMessageBox::Yes) {
        return;
    }
    for (const QString& file : files) {
        if (!QFile::moveToTrash(file)) {
            Q_EMIT errorOccurred(tr("%1 could not be moved to the trash").arg(file));
        }
    }
}
