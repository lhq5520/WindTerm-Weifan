#include "SessionPanel.h"

#include "AppContext.h"
#include "Icons.h"
#include "SessionDialogs.h"

#include <QApplication>
#include <QClipboard>
#include <QHash>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSet>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

using wt::session::SessionKind;
using wt::session::SessionProfile;

namespace {

constexpr int kIdRole = Qt::UserRole;
constexpr int kPathRole = Qt::UserRole + 1;  // folders: "/Work/Lab"
constexpr int kShellRole = Qt::UserRole + 2; // the entry for a local shell

std::string idOf(const QTreeWidgetItem* item) {
    return item ? item->data(0, kIdRole).toString().toStdString() : std::string();
}

} // namespace

SessionPanel::SessionPanel(AppContext* context, QWidget* parent)
    : QWidget(parent),
      m_context(context),
      m_filter(new QLineEdit(this)),
      m_tree(new QTreeWidget(this)),
      m_hint(new QLabel(this)) {
    m_filter->setPlaceholderText(tr("Filter sessions"));
    m_filter->setClearButtonEnabled(true);
    m_tree->setColumnCount(1);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setIndentation(14);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setExpandsOnDoubleClick(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_hint->setText(tr("No saved sessions yet.") + QStringLiteral("<br><a href=\"new\">") + tr("New SSH session") +
                    QStringLiteral("</a><br><a href=\"import\">") + tr("Import sessions") + QStringLiteral("</a>"));
    m_hint->setTextFormat(Qt::RichText);
    m_hint->setWordWrap(true);
    m_hint->setContentsMargins(6, 4, 6, 8);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(m_filter);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_hint);
    connect(m_filter, &QLineEdit::textChanged, this, &SessionPanel::applyFilter);
    connect(m_filter, &QLineEdit::returnPressed, this, &SessionPanel::openFirstMatch);
    // (A double click, or a single one where the system opens things that way.)
    connect(m_tree, &QTreeWidget::itemActivated, this, &SessionPanel::open);
    m_tree->installEventFilter(this);
    connect(m_tree, &QWidget::customContextMenuRequested, this, &SessionPanel::showMenu);
    connect(m_hint, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == QLatin1String("import")) {
            Q_EMIT importRequested();
        } else {
            SessionProfile profile;
            profile.kind = SessionKind::Ssh;
            Q_EMIT createRequested(profile);
        }
    });
    connect(m_context, &AppContext::sessionsChanged, this, &SessionPanel::reload);
    reload();
}

void SessionPanel::fill(QTreeWidget* tree, const wt::session::SessionStore& store) {
    QHash<QString, QTreeWidgetItem*> folders;
    const QIcon folderIcon = Icons::folder();
    const auto folderItem = [&](const QString& path) {
        QTreeWidgetItem* parent = tree->invisibleRootItem();
        QString prefix;
        for (const QString& part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            prefix += QLatin1Char('/') + part;
            QTreeWidgetItem*& item = folders[prefix];
            if (!item) {
                item = new QTreeWidgetItem(parent, {part});
                item->setIcon(0, folderIcon);
                item->setData(0, kPathRole, prefix);
                item->setExpanded(true);
            }
            parent = item;
        }
        return parent;
    };
    for (const auto& profile : store.profiles()) {
        const QString target = QString::fromStdString(profile.target());
        const QString notes = QString::fromStdString(profile.notes);
        auto* item = new QTreeWidgetItem(folderItem(QString::fromStdString(profile.group)),
                                         {QString::fromStdString(profile.name), target});
        item->setIcon(0, Icons::forSession(profile));
        item->setData(0, kIdRole, QString::fromStdString(profile.id));
        item->setToolTip(0, notes.isEmpty() ? target : target + QLatin1Char('\n') + notes);
    }
}

void SessionPanel::reload() {
    // Keep what is selected and which folders are closed.
    const std::string selected = idOf(m_tree->currentItem());
    QSet<QString> closed;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->childCount() > 0 && !(*it)->isExpanded()) {
            closed.insert((*it)->data(0, kPathRole).toString());
        }
    }
    m_tree->clear();
    auto* shell = new QTreeWidgetItem(m_tree, {tr("Local Shell")});
    shell->setIcon(0, Icons::localShell());
    shell->setData(0, kShellRole, true);
    fill(m_tree, m_context->sessions());
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        (*it)->setExpanded(!closed.contains((*it)->data(0, kPathRole).toString()));
        if (!selected.empty() && idOf(*it) == selected) {
            m_tree->setCurrentItem(*it);
        }
    }
    m_hint->setVisible(m_context->sessions().profiles().empty());
    applyFilter();
}

void SessionPanel::applyFilter() {
    const QString text = m_filter->text().trimmed();
    // A folder is shown with everything in it when its own name matches.
    const auto apply = [&text](const auto& self, QTreeWidgetItem* item, bool parentMatches) -> bool {
        const bool matches = parentMatches || item->text(0).contains(text, Qt::CaseInsensitive) ||
                             item->text(1).contains(text, Qt::CaseInsensitive);
        bool shown = matches;
        for (int i = 0; i < item->childCount(); ++i) {
            shown = self(self, item->child(i), matches) || shown;
        }
        item->setHidden(!shown);
        if (shown && !text.isEmpty() && item->childCount() > 0) {
            item->setExpanded(true);
        }
        return shown;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        apply(apply, m_tree->topLevelItem(i), text.isEmpty());
    }
}

void SessionPanel::open(QTreeWidgetItem* item) {
    if (!item) {
        return;
    }
    if (item->data(0, kShellRole).toBool()) {
        Q_EMIT localShellRequested();
    } else if (const auto* profile = m_context->sessions().find(idOf(item))) {
        const SessionProfile copy = *profile; // opening may change the list
        Q_EMIT openRequested(copy);
    }
}

bool SessionPanel::eventFilter(QObject* watched, QEvent* event) {
    // Item views do not activate with Return on macOS.
    if (watched == m_tree && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            QTreeWidgetItem* item = m_tree->currentItem();
            if (item && item->childCount() > 0) {
                item->setExpanded(!item->isExpanded());
            } else {
                open(item);
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SessionPanel::openFirstMatch() {
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if (!(*it)->isHidden() && (*it)->childCount() == 0) {
            QTreeWidgetItem* item = *it;
            m_filter->clear();
            open(item);
            return;
        }
    }
}

void SessionPanel::showMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    const std::string id = idOf(item);
    const bool shell = item && item->data(0, kShellRole).toBool();
    // New sessions go to the folder that was clicked.
    std::string group;
    if (const auto* profile = m_context->sessions().find(id)) {
        group = profile->group;
    } else if (item) {
        group = item->data(0, kPathRole).toString().mid(1).toStdString();
    }
    QMenu menu(this);
    if (shell || !id.empty()) {
        QAction* first = menu.addAction(tr("Open"), this, [this, item] { open(item); });
        menu.setDefaultAction(first);
    }
    if (!id.empty()) {
        menu.addAction(tr("Edit..."), this, [this, id] { edit(id); });
        menu.addAction(tr("Duplicate"), this, [this, id] {
            if (m_context->sessions().duplicate(id)) {
                save();
            }
        });
        menu.addAction(tr("Copy Address"), this,
                       [target = item->text(1)] { QApplication::clipboard()->setText(target); });
        menu.addAction(tr("Delete"), this, [this, id] { remove(id); });
    }
    if (!menu.isEmpty()) {
        menu.addSeparator();
    }
    const auto create = [&](const QString& text, SessionKind kind) {
        menu.addAction(text, this, [this, kind, group] {
            SessionProfile profile;
            profile.kind = kind;
            profile.group = group;
            Q_EMIT createRequested(profile);
        });
    };
    create(tr("New SSH..."), SessionKind::Ssh);
    create(tr("New Telnet..."), SessionKind::Telnet);
    create(tr("New Serial..."), SessionKind::Serial);
    create(tr("New Local..."), SessionKind::Local);
    create(tr("Mosh / RDP / VNC..."), SessionKind::External);
    menu.addSeparator();
    menu.addAction(tr("Import..."), this, &SessionPanel::importRequested);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void SessionPanel::save() {
    if (!m_context->saveSessions()) { // (reloads the list through sessionsChanged())
        Q_EMIT failed(tr("Could not save sessions: %1").arg(m_context->lastError()));
    }
}

void SessionPanel::edit(const std::string& id) {
    const auto* profile = m_context->sessions().find(id);
    if (!profile) {
        return;
    }
    SessionEditDialog dialog(m_context, *profile, this);
    dialog.setWindowTitle(tr("Edit Session"));
    if (dialog.exec() == QDialog::Accepted) {
        m_context->sessions().upsert(dialog.profile());
        save();
    }
}

void SessionPanel::remove(const std::string& id) {
    const auto* profile = m_context->sessions().find(id);
    if (!profile) {
        return;
    }
    const auto answer = QMessageBox::question(this, tr("Sessions"),
                                              tr("Delete the session \"%1\"?").arg(QString::fromStdString(profile->name)));
    if (answer == QMessageBox::Yes) {
        m_context->sessions().remove(id);
        save();
    }
}
