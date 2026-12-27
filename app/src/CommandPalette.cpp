#include "CommandPalette.h"

#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>
#include <vector>

namespace {
constexpr int kMaxWidth = 640;
constexpr int kMaxHeight = 380;
constexpr int kMaxShown = 200;
} // namespace

CommandPalette::CommandPalette(QWidget* parent)
    : QFrame(parent), m_input(new QLineEdit(this)), m_list(new QListWidget(this)) {
    setObjectName(QStringLiteral("commandPalette"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->addWidget(m_input);
    layout->addWidget(m_list, 1);
    m_input->installEventFilter(this);
    connect(m_input, &QLineEdit::textChanged, this, &CommandPalette::refresh);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_list->setCurrentItem(item);
        runCurrent();
    });
    hide();
}

void CommandPalette::open(QList<Entry> entries, const QString& placeholder) {
    m_entries = std::move(entries);
    m_input->setPlaceholderText(placeholder);
    m_input->clear();
    refresh();
    const int width = std::min(kMaxWidth, parentWidget()->width() - 20);
    setGeometry((parentWidget()->width() - width) / 2, 30, width, std::min(kMaxHeight, parentWidget()->height() - 60));
    show();
    raise();
    m_input->setFocus();
}

void CommandPalette::setFilter(const QString& text) {
    m_input->setText(text);
}

QStringList CommandPalette::visibleTitles() const {
    QStringList titles;
    for (int i = 0; i < m_list->count(); ++i) {
        titles << m_entries[m_list->item(i)->data(Qt::UserRole).toInt()].title;
    }
    return titles;
}

std::optional<int> CommandPalette::score(const QString& typed, const QString& text) {
    int total = 0;
    qsizetype at = 0;
    qsizetype previous = -2;
    for (const QChar c : typed) {
        if (c.isSpace()) {
            continue;
        }
        // Prefer the start of a word over the next occurrence.
        qsizetype found = -1;
        for (qsizetype i = at; i < text.size(); ++i) {
            if (text[i].toCaseFolded() != c.toCaseFolded()) {
                continue;
            }
            const bool wordStart = i == 0 || !text[i - 1].isLetterOrNumber();
            if (found < 0) {
                found = i;
            }
            if (i == previous + 1) {
                found = i;
                break;
            }
            if (wordStart) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            return std::nullopt;
        }
        if (found == previous + 1) {
            total += 8;
        }
        if (found == 0 || !text[found - 1].isLetterOrNumber()) {
            total += 6;
        }
        previous = found;
        at = found + 1;
    }
    return total * 4 - static_cast<int>(text.size()) / 4;
}

void CommandPalette::refresh() {
    std::vector<std::pair<int, int>> matches; // score, index
    const QString typed = m_input->text();
    for (int i = 0; i < m_entries.size(); ++i) {
        std::optional<int> best = score(typed, m_entries[i].title);
        if (!best) {
            best = score(typed, m_entries[i].title + QLatin1Char(' ') + m_entries[i].detail);
        }
        if (best) {
            matches.emplace_back(typed.isEmpty() ? 0 : *best, i);
        }
    }
    std::stable_sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (matches.size() > static_cast<std::size_t>(kMaxShown)) {
        matches.resize(static_cast<std::size_t>(kMaxShown));
    }
    m_list->clear();
    for (const auto& [value, index] : matches) {
        const Entry& entry = m_entries[index];
        auto* item = new QListWidgetItem(
            entry.detail.isEmpty() ? entry.title : QStringLiteral("%1   —   %2").arg(entry.title, entry.detail), m_list);
        item->setData(Qt::UserRole, index);
    }
    m_list->setCurrentRow(0);
}

void CommandPalette::runCurrent() {
    const QListWidgetItem* item = m_list->currentItem();
    const auto run = item ? m_entries[item->data(Qt::UserRole).toInt()].run : std::function<void()>();
    dismiss();
    if (run) {
        run();
    }
}

void CommandPalette::dismiss() {
    if (isVisible()) {
        hide();
        Q_EMIT closed(); // the window moves the focus back before the command runs
    }
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        const int row = m_list->currentRow();
        const int last = m_list->count() - 1;
        switch (key->key()) {
        case Qt::Key_Escape: dismiss(); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: runCurrent(); return true;
        case Qt::Key_Down: m_list->setCurrentRow(row >= last ? 0 : row + 1); return true;
        case Qt::Key_Up: m_list->setCurrentRow(row <= 0 ? last : row - 1); return true;
        case Qt::Key_PageDown: m_list->setCurrentRow(std::min(last, row + 10)); return true;
        case Qt::Key_PageUp: m_list->setCurrentRow(std::max(0, row - 10)); return true;
        default: break;
        }
    } else if (watched == m_input && event->type() == QEvent::FocusOut) {
        dismiss();
    }
    return QFrame::eventFilter(watched, event);
}
