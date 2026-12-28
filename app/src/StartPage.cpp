#include "StartPage.h"

#include "AppContext.h"
#include "Icons.h"

#include <QApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

using Icons::Glyph;

StartPage::StartPage(AppContext* context, QWidget* parent)
    : QWidget(parent),
      m_context(context),
      m_address(new QLineEdit(this)),
      m_heading(new QLabel(this)),
      m_empty(new QLabel(tr("Sessions you save appear here."), this)),
      m_sessions(new QGridLayout) {
    setObjectName(QStringLiteral("startPage"));
    setAttribute(Qt::WA_StyledBackground);
    auto* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(area);
    auto* canvas = new QWidget(area);
    canvas->setObjectName(QStringLiteral("startContent"));
    area->setWidget(canvas);
    auto* centre = new QHBoxLayout(canvas);
    auto* content = new QWidget(canvas);
    content->setMaximumWidth(760);
    centre->addStretch(1);
    centre->addWidget(content, 20);
    centre->addStretch(1);
    auto* column = new QVBoxLayout(content);
    column->setContentsMargins(20, 28, 20, 20);
    column->setSpacing(12);

    auto* title = new QLabel(QApplication::applicationDisplayName(), content);
    title->setObjectName(QStringLiteral("startTitle"));
    title->setAlignment(Qt::AlignCenter);
    column->addWidget(title);

    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    m_address->setObjectName(QStringLiteral("startAddress"));
    m_address->setPlaceholderText(tr("user@host, or an address like telnet://switch"));
    auto* connectButton = new QPushButton(tr("Connect"), content);
    connectButton->setCursor(Qt::PointingHandCursor);
    row->addWidget(m_address, 1);
    row->addWidget(connectButton);
    column->addLayout(row);
    const auto submit = [this] { Q_EMIT connectRequested(m_address->text()); };
    connect(m_address, &QLineEdit::returnPressed, this, submit);
    connect(connectButton, &QPushButton::clicked, this, submit);

    auto* cards = new QHBoxLayout;
    cards->setSpacing(10);
    const auto card = [&](Glyph glyph, const QColor& color, const QString& text, auto signal) {
        auto* button = new QToolButton(content);
        button->setIcon(Icons::tile(glyph, color));
        button->setIconSize(QSize(38, 38));
        button->setText(text);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setCursor(Qt::PointingHandCursor);
        connect(button, &QToolButton::clicked, this, signal);
        cards->addWidget(button);
    };
    card(Glyph::Terminal, QColor(0x43, 0xA0, 0x57), tr("Local Terminal"), &StartPage::localShellRequested);
    card(Glyph::NewSession, QColor(0x35, 0x82, 0xDB), tr("New Session"), &StartPage::newSessionRequested);
    card(Glyph::Folder, QColor(0xDB, 0x95, 0x2A), tr("Files"), &StartPage::filesRequested);
    card(Glyph::Import, QColor(0x8E, 0x63, 0xCE), tr("Import Sessions"), &StartPage::importRequested);
    column->addLayout(cards);

    m_heading->setObjectName(QStringLiteral("startHeading"));
    m_empty->setObjectName(QStringLiteral("startEmpty"));
    column->addWidget(m_heading);
    column->addWidget(m_empty);
    m_sessions->setSpacing(8);
    for (int i = 0; i < kColumns; ++i) {
        m_sessions->setColumnStretch(i, 1);
    }
    column->addLayout(m_sessions);
    column->addStretch(1);
    setFocusProxy(m_address);
    connect(m_context, &AppContext::sessionsChanged, this, &StartPage::reload);
    connect(m_context, &AppContext::recentChanged, this, &StartPage::reload);
    reload();
}

void StartPage::reload() {
    while (QLayoutItem* item = m_sessions->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater(); // perhaps the one that was clicked just now
        }
        delete item;
    }
    std::vector<wt::session::SessionProfile> shown = m_context->recentSessions();
    m_heading->setText(shown.empty() ? tr("Saved Sessions") : tr("Recent Sessions"));
    for (const auto& profile : m_context->sessions().profiles()) { // fill up with the others
        const bool there = std::any_of(shown.begin(), shown.end(), [&](const auto& p) { return p.id == profile.id; });
        if (!there) {
            shown.push_back(profile);
        }
    }
    shown.resize(std::min(shown.size(), static_cast<std::size_t>(kMaxSessions)));
    m_count = static_cast<int>(shown.size());
    m_empty->setVisible(shown.empty());
    for (int i = 0; i < m_count; ++i) {
        const auto& profile = shown[static_cast<std::size_t>(i)];
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("startSession"));
        button->setIcon(Icons::forSession(profile));
        button->setIconSize(QSize(22, 22));
        button->setText(QString::fromStdString(profile.name).replace(QLatin1Char('&'), QStringLiteral("&&")));
        button->setToolTip(QString::fromStdString(profile.target()));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setCursor(Qt::PointingHandCursor);
        connect(button, &QToolButton::clicked, this, [this, id = profile.id] {
            if (const auto* saved = m_context->sessions().find(id)) {
                const wt::session::SessionProfile copy = *saved;
                Q_EMIT openRequested(copy);
            }
        });
        m_sessions->addWidget(button, i / kColumns, i % kColumns);
    }
}
