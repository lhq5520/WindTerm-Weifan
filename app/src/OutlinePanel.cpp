#include "OutlinePanel.h"

#include "TerminalSession.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
constexpr int kRowRole = Qt::UserRole;
constexpr int kRefreshMs = 250;
} // namespace

OutlinePanel::OutlinePanel(QWidget* parent)
    : QWidget(parent), m_filter(new QLineEdit(this)), m_list(new QTreeWidget(this)) {
    m_filter->setPlaceholderText(tr("Filter commands"));
    m_filter->setClearButtonEnabled(true);
    m_list->setColumnCount(2);
    m_list->setHeaderLabels({tr("Command"), tr("Time")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_filter);
    layout->addWidget(m_list);
    m_timer.setSingleShot(true);
    m_timer.setInterval(kRefreshMs);
    connect(&m_timer, &QTimer::timeout, this, &OutlinePanel::refresh);
    connect(m_filter, &QLineEdit::textChanged, this, &OutlinePanel::applyFilter);
    connect(m_list, &QTreeWidget::itemClicked, this, &OutlinePanel::open);
    connect(m_list, &QTreeWidget::itemActivated, this, &OutlinePanel::open);
    connect(m_list, &QWidget::customContextMenuRequested, this, &OutlinePanel::showMenu);
}

void OutlinePanel::setView(TerminalWidget* view) {
    if (view == m_view) {
        return;
    }
    if (m_view) {
        disconnect(m_view, nullptr, this, nullptr);
        if (m_view->session()) {
            disconnect(m_view->session(), nullptr, &m_timer, nullptr);
        }
    }
    m_view = view;
    m_list->clear();
    m_revision = 0;
    if (!view || !view->session()) {
        return;
    }
    connect(view, &TerminalWidget::commandsChanged, this, &OutlinePanel::refresh);
    // Shells with integration announce their commands in the output.
    connect(view->session(), &TerminalSession::outputReceived, &m_timer, [this] {
        if (!m_timer.isActive()) {
            m_timer.start();
        }
    });
    refresh();
}

void OutlinePanel::refresh() {
    if (!m_view || !m_view->session()) {
        return;
    }
    const wt::terminal::Terminal& term = m_view->session()->terminal();
    if (term.commandsRevision() == m_revision) {
        return;
    }
    m_revision = term.commandsRevision();
    m_list->clear();
    QList<QTreeWidgetItem*> items;
    for (const auto& command : term.commands()) {
        auto* item = new QTreeWidgetItem;
        const QString text = QString::fromStdString(command.text);
        item->setText(0, text);
        item->setToolTip(0, command.exitCode ? tr("%1\nExit code %2").arg(text).arg(*command.exitCode) : text);
        if (command.time > 0) {
            item->setText(1, QDateTime::fromMSecsSinceEpoch(command.time).toString(QStringLiteral("HH:mm:ss")));
        }
        if (command.exitCode.value_or(0) != 0) {
            item->setForeground(0, QColor(0xD0, 0x45, 0x45));
        }
        if (command.folded) {
            QFont font = item->font(0);
            font.setItalic(true);
            item->setFont(0, font);
        }
        item->setData(0, kRowRole, static_cast<qlonglong>(command.start.row));
        items.append(item);
    }
    m_list->addTopLevelItems(items);
    applyFilter();
    m_list->scrollToBottom();
}

void OutlinePanel::applyFilter() {
    const QString text = m_filter->text();
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_list->topLevelItem(i);
        item->setHidden(!item->text(0).contains(text, Qt::CaseInsensitive));
    }
}

void OutlinePanel::open(QTreeWidgetItem* item) {
    if (m_view && item) {
        m_view->showCommand(item->data(0, kRowRole).toLongLong());
    }
}

void OutlinePanel::showMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_list->itemAt(pos);
    if (!item || !m_view) {
        return;
    }
    const std::int64_t row = item->data(0, kRowRole).toLongLong();
    const QString text = item->text(0);
    QMenu menu(this);
    menu.addAction(tr("Fold/Unfold Output"), m_view, [view = m_view.data(), row] { view->toggleFold(row); });
    menu.addAction(tr("Copy Output"), m_view, [view = m_view.data(), row] {
        view->selectOutput(row);
        view->copySelection();
    });
    menu.addSeparator();
    menu.addAction(tr("Copy Command"), this, [text] { QApplication::clipboard()->setText(text); });
    menu.addAction(tr("Insert into the Terminal"), m_view, [view = m_view.data(), text] { view->paste(text); });
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}
