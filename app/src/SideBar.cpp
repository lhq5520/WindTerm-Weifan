#include "SideBar.h"

#include "Icons.h"
#include "LocalFilesPanel.h"
#include "SessionPanel.h"

#include <QAction>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using Icons::Glyph;

namespace {

QToolButton* wideButton(QAction* action, QWidget* parent) {
    auto* button = new QToolButton(parent);
    button->setDefaultAction(action);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setIconSize(QSize(18, 18));
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    button->setAutoRaise(true);
    return button;
}

} // namespace

SideBar::SideBar(AppContext* context, QWidget* parent)
    : QWidget(parent),
      m_buttons(new QButtonGroup(this)),
      m_pages(new QStackedWidget(this)),
      m_address(new QLineEdit(this)),
      m_sessions(new SessionPanel(context, this)) {
    setObjectName(QStringLiteral("sideBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto* rail = new QWidget(this);
    rail->setObjectName(QStringLiteral("sideRail"));
    rail->setAttribute(Qt::WA_StyledBackground);
    rail->setFixedWidth(62);
    m_rail = new QVBoxLayout(rail);
    m_rail->setContentsMargins(0, 6, 0, 0);
    m_rail->setSpacing(2);
    auto* content = new QWidget(this);
    content->setObjectName(QStringLiteral("sideContent"));
    content->setAttribute(Qt::WA_StyledBackground);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(6, 6, 6, 0);
    column->setSpacing(6);
    m_address->setObjectName(QStringLiteral("quickConnect"));
    m_address->setPlaceholderText(tr("Quick connect: user@host"));
    m_address->setToolTip(tr("For example: root@10.0.0.5, me@host:2222, telnet://switch, /dev/ttyUSB0@115200"));
    m_address->addAction(Icons::icon(Glyph::Send, QColor(0x3D, 0x8F, 0xE0)), QLineEdit::LeadingPosition);
    m_address->setClearButtonEnabled(true);
    column->addWidget(m_address);
    column->addWidget(m_pages, 1);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(rail);
    layout->addWidget(content, 1);

    m_buttons->setExclusive(true);
    addPage(Page::Sessions, Icons::icon(Glyph::Server, QColor(0x3D, 0x8F, 0xE0)), tr("Sessions"), m_sessions);
    addPage(Page::Files, Icons::folder(), tr("Files"), createFiles());
    addPage(Page::Tools, Icons::icon(Glyph::Tools, QColor(0x2F, 0xA5, 0xA0)), tr("Tools"), createTools());
    addPage(Page::Macros, Icons::icon(Glyph::Macro, QColor(0xA0, 0x6C, 0xD5)), tr("Macros"), createMacros());
    m_rail->addStretch(1);
    m_buttons->button(0)->setChecked(true);
    connect(m_buttons, &QButtonGroup::idClicked, this, [this](int id) { setPage(static_cast<Page>(id)); });
    connect(m_address, &QLineEdit::returnPressed, this, [this] { Q_EMIT connectRequested(m_address->text()); });
}

QToolButton* SideBar::addPage(Page page, const QIcon& icon, const QString& text, QWidget* content) {
    auto* button = new QToolButton(this);
    button->setCheckable(true);
    button->setIcon(icon);
    button->setIconSize(QSize(24, 24));
    button->setText(text);
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_rail->addWidget(button);
    m_buttons->addButton(button, static_cast<int>(page));
    m_pages->insertWidget(static_cast<int>(page), content);
    return button;
}

SideBar::Page SideBar::page() const {
    return static_cast<Page>(m_pages->currentIndex());
}

void SideBar::setPage(Page page) {
    if (page == Page::Files && !showsRemoteFiles()) {
        ensureLocalFiles();
    }
    m_buttons->button(static_cast<int>(page))->setChecked(true);
    if (m_pages->currentIndex() != static_cast<int>(page)) {
        m_pages->setCurrentIndex(static_cast<int>(page));
        Q_EMIT pageChanged(page);
    }
}

// ---------------------------------------------------------------------------------------------
// Files

QWidget* SideBar::createFiles() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    auto* group = new QButtonGroup(this);
    const auto source = [&](const QIcon& icon, const QString& text) {
        auto* button = new QToolButton(page);
        button->setObjectName(QStringLiteral("sourceButton"));
        button->setCheckable(true);
        button->setIcon(icon);
        button->setText(text);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        group->addButton(button);
        row->addWidget(button);
        return button;
    };
    m_localButton = source(Icons::icon(Glyph::Desktop), tr("This Computer"));
    m_remoteButton = source(Icons::icon(Glyph::Server), tr("Server"));
    m_localButton->setChecked(true);
    layout->addLayout(row);
    m_files = new QStackedWidget(page);
    m_noServer = new QLabel(tr("The files of a server appear here when its SSH session is connected."), page);
    m_noServer->setWordWrap(true);
    m_noServer->setAlignment(Qt::AlignCenter);
    m_noServer->setMargin(16);
    m_files->addWidget(m_noServer);
    layout->addWidget(m_files, 1);
    connect(m_localButton, &QToolButton::clicked, this, [this] { Q_EMIT remoteFilesRequested(false); });
    connect(m_remoteButton, &QToolButton::clicked, this, [this] { Q_EMIT remoteFilesRequested(true); });
    return page;
}

LocalFilesPanel* SideBar::ensureLocalFiles() {
    if (!m_local) {
        m_local = new LocalFilesPanel(m_files);
        m_files->addWidget(m_local);
        if (!showsRemoteFiles()) {
            m_files->setCurrentWidget(m_local);
        }
        Q_EMIT localFilesCreated(m_local);
    }
    return m_local;
}

void SideBar::showSource(bool remote) {
    (remote ? m_remoteButton : m_localButton)->setChecked(true);
}

void SideBar::showLocalFiles() {
    showSource(false);
    if (m_local || page() == Page::Files) {
        m_files->setCurrentWidget(ensureLocalFiles());
    }
}

void SideBar::showRemoteFiles(QWidget* panel) {
    showSource(true);
    if (panel && m_files->indexOf(panel) < 0) {
        m_files->addWidget(panel);
    }
    m_files->setCurrentWidget(panel ? panel : m_noServer);
}

bool SideBar::showsRemoteFiles() const {
    return m_remoteButton->isChecked();
}

// ---------------------------------------------------------------------------------------------
// Tools and macros

QWidget* SideBar::createTools() {
    auto* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget(area);
    list->setObjectName(QStringLiteral("toolList"));
    list->setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QVBoxLayout(list);
    layout->setContentsMargins(0, 0, 0, 6);
    layout->setSpacing(1);
    m_tools = new QVBoxLayout;
    m_tools->setSpacing(1);
    layout->addLayout(m_tools);
    layout->addStretch(1);
    area->setWidget(list);
    return area;
}

void SideBar::addToolHeading(const QString& text) {
    auto* label = new QLabel(text, this);
    label->setContentsMargins(8, 8, 0, 2);
    m_tools->addWidget(label);
}

void SideBar::addTool(QAction* action) {
    m_tools->addWidget(wideButton(action, this));
}

QWidget* SideBar::createMacros() {
    auto* page = new QWidget(this);
    page->setObjectName(QStringLiteral("toolList"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 6);
    m_macros = new QTreeWidget(page);
    m_macros->setHeaderHidden(true);
    m_macros->setRootIsDecorated(false);
    m_macros->setUniformRowHeights(true);
    m_noMacros = new QLabel(tr("Record what you type, or save commands, to run them here with a double click."), page);
    m_noMacros->setWordWrap(true);
    m_noMacros->setAlignment(Qt::AlignCenter);
    m_noMacros->setMargin(16);
    layout->addWidget(m_noMacros, 1);
    layout->addWidget(m_macros, 1);
    m_macroActions = new QVBoxLayout;
    m_macroActions->setSpacing(1);
    layout->addLayout(m_macroActions);
    connect(m_macros, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem* item) { Q_EMIT macroTriggered(m_macros->indexOfTopLevelItem(item)); });
    return page;
}

void SideBar::setMacros(const std::vector<wt::session::QuickCommand>& commands) {
    m_macros->clear();
    const QIcon icon = Icons::icon(Glyph::Macro, QColor(0xA0, 0x6C, 0xD5));
    for (const auto& command : commands) {
        const std::string& title = command.name.empty() ? command.text : command.name;
        auto* item = new QTreeWidgetItem(m_macros, {QString::fromStdString(title)});
        item->setIcon(0, icon);
        item->setToolTip(0, QString::fromStdString(command.text));
    }
    m_macros->setVisible(!commands.empty());
    m_noMacros->setVisible(commands.empty());
}

void SideBar::addMacroAction(QAction* action) {
    m_macroActions->addWidget(wideButton(action, this));
}
