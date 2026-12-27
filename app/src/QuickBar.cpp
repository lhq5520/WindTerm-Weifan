#include "QuickBar.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <utility>

using wt::session::QuickCommand;

namespace {

QString titleOf(const QuickCommand& command) {
    return QString::fromStdString(command.name.empty() ? command.text.substr(0, 24) : command.name);
}

} // namespace

QuickBar::QuickBar(QWidget* parent) : QToolBar(tr("Quick Bar"), parent) {
    setObjectName(QStringLiteral("QuickBar"));
    setToolButtonStyle(Qt::ToolButtonTextOnly);
}

QByteArray QuickBar::bytesFor(const QuickCommand& command) {
    // A line break in the text is an Enter key as well.
    std::string bytes = wt::session::unescapeTriggerText(command.text);
    for (char& c : bytes) {
        if (c == '\n' && command.text.find("\\n") == std::string::npos) {
            c = '\r';
        }
    }
    if (command.enter) {
        bytes += '\r';
    }
    return QByteArray::fromStdString(bytes);
}

void QuickBar::setCommands(const std::vector<QuickCommand>& commands) {
    clear();
    for (const QuickCommand& command : commands) {
        QAction* button = addAction(titleOf(command).replace(QLatin1Char('&'), QStringLiteral("&&")));
        button->setToolTip(QString::fromStdString(command.text));
        connect(button, &QAction::triggered, this, [this, bytes = bytesFor(command)] { Q_EMIT commandTriggered(bytes); });
    }
    if (!commands.empty()) {
        addSeparator();
    }
    QAction* edit = addAction(commands.empty() ? tr("Add quick commands...") : tr("Edit..."));
    connect(edit, &QAction::triggered, this, &QuickBar::editRequested);
}

QuickCommandsDialog::QuickCommandsDialog(std::vector<QuickCommand> commands, QWidget* parent)
    : QDialog(parent),
      m_commands(std::move(commands)),
      m_list(new QTreeWidget(this)),
      m_name(new QLineEdit(this)),
      m_text(new QPlainTextEdit(this)),
      m_enter(new QCheckBox(tr("Press Enter afterwards"), this)) {
    setWindowTitle(tr("Quick Commands"));
    m_list->setHeaderLabels({tr("Name"), tr("Text")});
    m_list->setRootIsDecorated(false);
    auto* add = new QPushButton(tr("Add"), this);
    auto* remove = new QPushButton(tr("Remove"), this);
    auto* up = new QPushButton(tr("Move Up"), this);
    auto* down = new QPushButton(tr("Move Down"), this);
    auto* column = new QVBoxLayout;
    for (QPushButton* button : {add, remove, up, down}) {
        button->setAutoDefault(false);
        column->addWidget(button);
    }
    column->addStretch();
    auto* top = new QHBoxLayout;
    top->addWidget(m_list, 1);
    top->addLayout(column);
    m_text->setMaximumHeight(110);
    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Text:"), m_text);
    form->addRow(QString(), m_enter);
    auto* hint = new QLabel(tr("Special keys: \\r Enter, \\t Tab, \\e Escape, \\x03 Ctrl+C, \\\\ backslash."), this);
    hint->setWordWrap(true);
    form->addRow(QString(), hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top, 1);
    layout->addLayout(form);
    layout->addWidget(buttons);
    resize(560, 460);

    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        std::erase_if(m_commands, [](const QuickCommand& command) { return command.text.empty(); });
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &QuickCommandsDialog::loadCurrent);
    connect(m_name, &QLineEdit::textEdited, this, &QuickCommandsDialog::storeCurrent);
    connect(m_text, &QPlainTextEdit::textChanged, this, &QuickCommandsDialog::storeCurrent);
    connect(m_enter, &QCheckBox::toggled, this, &QuickCommandsDialog::storeCurrent);
    connect(add, &QPushButton::clicked, this, [this] {
        m_commands.push_back({tr("New command").toStdString(), {}, true});
        reload(static_cast<int>(m_commands.size()) - 1);
        m_name->setFocus();
        m_name->selectAll();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int index = currentIndex();
        if (index >= 0) {
            m_commands.erase(m_commands.begin() + index);
            reload(index);
        }
    });
    auto move = [this](int by) {
        const int from = currentIndex();
        const int to = from + by;
        if (from >= 0 && to >= 0 && to < static_cast<int>(m_commands.size())) {
            std::swap(m_commands[static_cast<std::size_t>(from)], m_commands[static_cast<std::size_t>(to)]);
            reload(to);
        }
    };
    connect(up, &QPushButton::clicked, this, [move] { move(-1); });
    connect(down, &QPushButton::clicked, this, [move] { move(1); });
    reload(0);
}

int QuickCommandsDialog::currentIndex() const {
    return m_list->currentItem() ? m_list->indexOfTopLevelItem(m_list->currentItem()) : -1;
}

void QuickCommandsDialog::reload(int current) {
    m_loading = true;
    m_list->clear();
    for (const QuickCommand& command : m_commands) {
        new QTreeWidgetItem(m_list, {titleOf(command), QString::fromStdString(command.text)});
    }
    m_loading = false;
    if (!m_commands.empty()) {
        m_list->setCurrentItem(m_list->topLevelItem(std::min(current, static_cast<int>(m_commands.size()) - 1)));
    }
    loadCurrent();
}

void QuickCommandsDialog::loadCurrent() {
    if (m_loading) {
        return;
    }
    const int index = currentIndex();
    m_loading = true;
    const QuickCommand command = index >= 0 ? m_commands[static_cast<std::size_t>(index)] : QuickCommand{};
    m_name->setText(QString::fromStdString(command.name));
    m_text->setPlainText(QString::fromStdString(command.text));
    m_enter->setChecked(command.enter);
    for (QWidget* field : {static_cast<QWidget*>(m_name), static_cast<QWidget*>(m_text), static_cast<QWidget*>(m_enter)}) {
        field->setEnabled(index >= 0);
    }
    m_loading = false;
}

void QuickCommandsDialog::storeCurrent() {
    const int index = currentIndex();
    if (m_loading || index < 0) {
        return;
    }
    QuickCommand& command = m_commands[static_cast<std::size_t>(index)];
    command.name = m_name->text().toStdString();
    command.text = m_text->toPlainText().toStdString();
    command.enter = m_enter->isChecked();
    m_list->currentItem()->setText(0, titleOf(command));
    m_list->currentItem()->setText(1, QString::fromStdString(command.text));
}
