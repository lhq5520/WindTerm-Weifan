// TerminalWidget: timestamps, syntax colours, bracket pairs, local mode and free type mode.

#include "TerminalSession.h"
#include "TerminalWidget.h"

#include "wt/terminal/KeyEncoder.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QUrl>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QKeyEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>

#include <algorithm>
#include <array>

using namespace wt::terminal;

namespace {

constexpr int kTimestampColumns = 13; // "12:34:56.789 "
constexpr int kBracketSearchCells = 20000;

#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifier kLocalControl = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kLocalControl = Qt::ControlModifier;
#endif

QColor fromRgb(std::uint32_t rgb) {
    return QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

struct SyntaxRules {
    QRegularExpression regex;
    static constexpr std::array<int, 6> kColors = {1, 3, 2, 6, 5, 4}; // palette colour per group

    SyntaxRules()
        : regex(QStringLiteral(
              // 1: problems
              R"re((\b(?:errors?|fail(?:ed|ure|ures)?|fatal|panic|critical|denied|refused|exception|abort(?:ed)?|)re"
              R"re(invalid|unreachable|timed out|segmentation fault|not found|no such file)\b)|)re"
              // 2: warnings
              R"re((\b(?:warn(?:ing|ings)?|deprecated|caution|skipp(?:ed|ing))\b)|)re"
              // 3: good news
              R"re((\b(?:ok|success(?:ful|fully)?|succeeded|passed|done|completed|enabled|active|running|connected)\b)|)re"
              // 4: addresses and identifiers
              R"re((\b\d{1,3}(?:\.\d{1,3}){3}(?::\d+|/\d+)?\b|\b[0-9a-f]{2}(?::[0-9a-f]{2}){5}\b|)re"
              R"re(\b[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\b)|)re"
              // 5: dates and times
              R"re((\b\d{4}-\d{2}-\d{2}(?:[T ]\d{2}:\d{2}(?::\d{2}(?:[.,]\d+)?)?(?:Z|[+-]\d{2}:?\d{2})?)?\b|)re"
              R"re(\b\d{2}:\d{2}:\d{2}(?:[.,]\d+)?\b)|)re"
              // 6: quoted text
              R"re(("[^"\n]{1,200}"|(?<!\w)'[^'\n]{1,200}'(?!\w)))re"),
              QRegularExpression::CaseInsensitiveOption) {
        regex.optimize();
    }
};

char32_t partnerOf(char32_t bracket, int& direction) {
    direction = 1;
    switch (bracket) {
    case U'(': return U')';
    case U'[': return U']';
    case U'{': return U'}';
    default: break;
    }
    direction = -1;
    switch (bracket) {
    case U')': return U'(';
    case U']': return U'[';
    case U'}': return U'{';
    default: return 0;
    }
}

} // namespace

// The column left of the text that shows when each line arrived.
class TimestampGutter : public QWidget {
public:
    explicit TimestampGutter(TerminalWidget* view) : QWidget(view), m_view(view) {
        setAttribute(Qt::WA_OpaquePaintEvent);
        setObjectName(QStringLiteral("timestampGutter"));
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPainter painter(this);
        m_view->paintGutter(painter, event->rect());
    }

private:
    TerminalWidget* m_view;
};

TerminalBehaviour TerminalBehaviour::fromSettings(const wt::session::WindowSettings& settings) {
    TerminalBehaviour behaviour;
    behaviour.timestamps = settings.timestamps;
    behaviour.matchBrackets = settings.matchBrackets;
    behaviour.highlightSyntax = settings.highlightSyntax;
    behaviour.freeType = settings.freeType;
    behaviour.hidePointerWhileTyping = settings.hidePointerWhileTyping;
    behaviour.rightClickPastes = settings.rightClick == wt::session::RightClick::Paste;
    return behaviour;
}

void TerminalWidget::setBehaviour(const TerminalBehaviour& behaviour) {
    if (m_behaviour == behaviour) {
        return;
    }
    m_behaviour = behaviour;
    showPointer();
    updateGutter();
    updateBrackets();
    viewport()->update();
}

void TerminalWidget::pasteFromClipboard() {
    requestPaste(QApplication::clipboard()->text());
}

void TerminalWidget::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls() || event->mimeData()->hasText()) {
        event->acceptProposedAction();
    }
}

void TerminalWidget::dragMoveEvent(QDragMoveEvent* event) {
    event->acceptProposedAction();
}

void TerminalWidget::dropEvent(QDropEvent* event) {
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            files << url.toLocalFile();
        }
    }
    event->acceptProposedAction();
    setFocus();
    if (!files.isEmpty()) {
        Q_EMIT filesDropped(files);
    } else {
        requestPaste(event->mimeData()->text());
    }
}

void TerminalWidget::requestPaste(const QString& text) {
    if (m_localMode) {
        setLocalMode(false);
    }
    if (m_pasteHandler && !text.isEmpty()) {
        m_pasteHandler(text);
    } else {
        paste(text);
    }
}

void TerminalWidget::hidePointer() {
    if (m_behaviour.hidePointerWhileTyping && !m_pointerHidden) {
        m_pointerHidden = true;
        viewport()->setCursor(Qt::BlankCursor);
    }
}

void TerminalWidget::showPointer() {
    if (m_pointerHidden) {
        m_pointerHidden = false;
        viewport()->setCursor(Qt::IBeamCursor);
    }
}

// ---------------------------------------------------------------------------------------------
// Timestamps

void TerminalWidget::updateGutter() {
    const int width = m_behaviour.timestamps ? kTimestampColumns * m_cellWidth : 0;
    if (width > 0 && !m_gutter) {
        m_gutter = new TimestampGutter(this);
    }
    if (viewportMargins().left() != width) {
        setViewportMargins(width, 0, 0, 0);
    }
    if (m_gutter) {
        m_gutter->setVisible(width > 0);
        const QRect view = viewport()->geometry();
        m_gutter->setGeometry(view.left() - width, view.top(), width, view.height());
        m_gutter->update();
    }
}

QString TerminalWidget::timestampText(int viewportRow) const {
    if (!m_session) {
        return {};
    }
    const std::int64_t row = rowAt(viewportRow);
    const Line* line = row >= 0 ? m_session->terminal().absoluteLine(row) : nullptr;
    return line && line->time > 0 ? QDateTime::fromMSecsSinceEpoch(line->time).toString(QStringLiteral("HH:mm:ss.zzz"))
                                  : QString();
}

void TerminalWidget::paintGutter(QPainter& painter, const QRect& area) const {
    const ColorPalette& palette = m_session ? m_session->terminal().palette() : m_appearance.theme.palette;
    const QColor background = fromRgb(palette.background);
    const QColor text = fromRgb(palette.foreground);
    painter.fillRect(area, background);
    if (!m_session) {
        return;
    }
    painter.setFont(m_fonts[0]);
    painter.setPen(QColor((text.red() + background.red()) / 2, (text.green() + background.green()) / 2,
                          (text.blue() + background.blue()) / 2));
    const int last = std::min(m_session->terminal().rows() - 1, area.bottom() / m_cellHeight);
    for (int row = std::max(0, area.top() / m_cellHeight); row <= last; ++row) {
        if (const QString time = timestampText(row); !time.isEmpty()) {
            painter.drawText(QPointF(0, row * m_cellHeight + m_ascent), time);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Syntax colours for plain output

void TerminalWidget::syntaxHighlights(std::int64_t absoluteRow, std::vector<RowHighlight>& out) const {
    const Terminal& term = m_session->terminal();
    if (term.isAlternateScreen()) {
        return; // full-screen programs have their own colours
    }
    const Line* line = term.absoluteLine(absoluteRow);
    if (!line) {
        return;
    }
    // One UTF-16 unit per cell keeps offsets and columns the same; what the rules look for is ASCII.
    const int columns = std::min<int>(static_cast<int>(line->cells.size()), term.columns());
    QString text(columns, QLatin1Char(' '));
    bool any = false;
    for (int column = 0; column < columns; ++column) {
        const Cell& cell = line->cells[static_cast<std::size_t>(column)];
        if (cell.width == 0 || cell.ch > 0xFFFF) {
            text[column] = QChar(0xFFFF);
        } else if (cell.ch > U' ') {
            text[column] = QChar(static_cast<char16_t>(cell.ch));
            any = true;
        }
    }
    if (!any) {
        return;
    }
    static const SyntaxRules kRules;
    for (auto it = kRules.regex.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const int group = match.lastCapturedIndex();
        if (group >= 1 && group <= static_cast<int>(SyntaxRules::kColors.size())) {
            out.push_back({static_cast<int>(match.capturedStart()), static_cast<int>(match.capturedEnd()) - 1,
                           Highlight::Syntax, SyntaxRules::kColors[static_cast<std::size_t>(group - 1)]});
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Bracket pairs

std::optional<GridPoint> TerminalWidget::matchingBracket(GridPoint point) const {
    const Terminal& term = m_session->terminal();
    auto charAt = [&](GridPoint p) -> char32_t {
        const Line* line = term.absoluteLine(p.row);
        return line && p.column >= 0 && p.column < static_cast<int>(line->cells.size())
                   ? line->cells[static_cast<std::size_t>(p.column)].ch
                   : 0;
    };
    const char32_t bracket = charAt(point);
    int direction = 0;
    const char32_t partner = partnerOf(bracket, direction);
    if (partner == 0) {
        return std::nullopt;
    }
    int depth = 0;
    GridPoint at = point;
    const Line* line = term.absoluteLine(at.row);
    for (int i = 0; i < kBracketSearchCells && line; ++i) {
        const char32_t ch = at.column < static_cast<int>(line->cells.size()) ? line->cells[static_cast<std::size_t>(at.column)].ch : 0;
        if (ch == bracket) {
            ++depth;
        } else if (ch == partner && --depth == 0) {
            return at;
        }
        at.column += direction;
        if (at.column < 0 || at.column >= term.columns()) {
            at.row += direction;
            at.column = direction > 0 ? 0 : term.columns() - 1;
            line = term.absoluteLine(at.row);
        }
    }
    return std::nullopt;
}

void TerminalWidget::updateBrackets() {
    std::optional<std::pair<GridPoint, GridPoint>> pair;
    if (m_behaviour.matchBrackets && m_session) {
        const Terminal& term = m_session->terminal();
        std::array<std::optional<GridPoint>, 3> candidates;
        candidates[0] = m_pointerCell;
        const GridPoint cursor{term.screenStart() + term.cursor().row, term.cursor().column};
        candidates[1] = cursor;
        if (cursor.column > 0) {
            candidates[2] = GridPoint{cursor.row, cursor.column - 1};
        }
        for (const auto& candidate : candidates) {
            if (candidate) {
                if (const auto other = matchingBracket(*candidate)) {
                    pair = {*candidate, *other};
                    break;
                }
            }
        }
    }
    if (pair == m_brackets) {
        return;
    }
    for (const auto& changed : {m_brackets, pair}) {
        if (changed && m_session) {
            updateRow(viewportRowOf(changed->first.row));
            updateRow(viewportRowOf(changed->second.row));
        }
    }
    m_brackets = pair;
}

void TerminalWidget::drawBrackets(QPainter& painter) const {
    if (!m_brackets) {
        return;
    }
    QColor color = fromRgb(m_session->terminal().palette().foreground);
    color.setAlpha(150);
    painter.setPen(color);
    painter.setBrush(Qt::NoBrush);
    for (const GridPoint& point : {m_brackets->first, m_brackets->second}) {
        if (const int row = viewportRowOf(point.row); row >= 0) {
            painter.drawRect(point.column * m_cellWidth, row * m_cellHeight, m_cellWidth - 1,
                             m_cellHeight - 1);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Local mode

void TerminalWidget::setLocalMode(bool enabled) {
    if (enabled == isLocalMode() || (enabled && !m_session)) {
        return;
    }
    if (enabled) {
        hideCompletion();
        m_localMode = std::make_unique<CopyMode>(m_session->terminal());
        if (!isScrolledToBottom()) {
            m_localMode->setCursor({viewportTopRow() + m_session->terminal().rows() / 2, 0});
        }
    } else {
        m_localMode.reset();
        m_session->terminal().clearSelection();
        scrollToBottom();
    }
    viewport()->update();
    Q_EMIT localModeChanged(enabled);
}

void TerminalWidget::handleLocalModeKey(QKeyEvent* event) {
    event->accept();
    m_localMode->setViewTop(viewportTopRow());
    CopyMode::Result result = CopyMode::Result::Ignored;
    std::optional<CopyMode::Key> key;
    switch (event->key()) {
    case Qt::Key_Left: key = CopyMode::Key::Left; break;
    case Qt::Key_Right: key = CopyMode::Key::Right; break;
    case Qt::Key_Up: key = CopyMode::Key::Up; break;
    case Qt::Key_Down: key = CopyMode::Key::Down; break;
    case Qt::Key_Home: key = CopyMode::Key::Home; break;
    case Qt::Key_End: key = CopyMode::Key::End; break;
    case Qt::Key_PageUp: key = CopyMode::Key::PageUp; break;
    case Qt::Key_PageDown: key = CopyMode::Key::PageDown; break;
    case Qt::Key_Escape: key = CopyMode::Key::Escape; break;
    default: break;
    }
    if (key) {
        result = m_localMode->key(*key);
    } else if ((event->modifiers() & kLocalControl) && event->key() >= Qt::Key_Space && event->key() <= Qt::Key_AsciiTilde) {
        char32_t ch = static_cast<char32_t>(event->key());
        result = m_localMode->character(ch >= U'A' && ch <= U'Z' ? ch - U'A' + U'a' : ch, true);
    } else if (!event->text().isEmpty()) {
        result = m_localMode->character(event->text().toUcs4().front());
    }
    switch (result) {
    case CopyMode::Result::Exit: setLocalMode(false); return;
    case CopyMode::Result::Copy:
        copySelection();
        setLocalMode(false);
        return;
    case CopyMode::Result::Search: Q_EMIT searchRequested(); return;
    case CopyMode::Result::SearchNext:
    case CopyMode::Result::SearchPrevious: {
        Q_EMIT searchStepRequested(result == CopyMode::Result::SearchNext);
        if (m_localMode && m_currentMatch >= 0) {
            m_localMode->setCursor(m_searchMatches[static_cast<std::size_t>(m_currentMatch)].start);
        }
        break;
    }
    case CopyMode::Result::Ignored:
    case CopyMode::Result::Handled: break;
    }
    if (!m_localMode) {
        return;
    }
    // Keep the cursor in view, scrolling no more than needed.
    const std::int64_t row = m_localMode->cursor().row;
    if (visibleIndex(row) < 0) {
        toggleFold(row); // it moved into a folded part
    }
    const int rows = m_session->terminal().rows();
    QScrollBar* bar = verticalScrollBar();
    const int index = m_session->terminal().isAlternateScreen() ? 0 : visibleIndex(row);
    if (index < bar->value()) {
        bar->setValue(index);
    } else if (index >= bar->value() + rows) {
        bar->setValue(index - rows + 1);
    }
    viewport()->update();
}

void TerminalWidget::drawLocalCursor(QPainter& painter) const {
    if (!m_localMode) {
        return;
    }
    const GridPoint cursor = m_localMode->cursor();
    const int row = viewportRowOf(cursor.row);
    const Terminal& term = m_session->terminal();
    const Line* line = term.absoluteLine(cursor.row);
    if (row < 0 || !line) {
        return;
    }
    const Cell& cell = line->cells[static_cast<std::size_t>(cursor.column)];
    const QRect rect(cursor.column * m_cellWidth, row * m_cellHeight,
                     m_cellWidth * std::max<int>(1, cell.width), m_cellHeight);
    painter.fillRect(rect, QColor(0xE5, 0xC0, 0x7B)); // unlike the program's cursor
    const std::u32string_view text = term.cellText(cell);
    painter.setFont(m_fonts[0]);
    painter.setPen(Qt::black);
    painter.drawText(QPointF(rect.left(), rect.top() + m_ascent),
                     QString::fromUcs4(text.data(), static_cast<qsizetype>(text.size())));
}

// ---------------------------------------------------------------------------------------------
// Commands and folding

void TerminalWidget::updateFolds() {
    const Terminal& term = m_session->terminal();
    const auto& commands = term.commands();
    const bool changed = term.commandsRevision() != m_foldRevision;
    if (changed) {
        m_foldRevision = term.commandsRevision();
        m_folded.clear();
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (commands[i].folded) {
                m_folded.push_back(i);
            }
        }
    }
    const bool shown = !m_folded.empty() && !term.isAlternateScreen();
    if (!shown) {
        m_hidden.clear();
        m_foldsShown = false;
        return;
    }
    if (changed || !m_foldsShown) {
        m_foldsShown = true;
        m_hidden.clear();
        for (const std::size_t index : m_folded) {
            if (const auto range = term.commandOutput(index)) {
                m_hidden.push_back(*range);
            }
        }
        return;
    }
    // Only the history's start and the end of the last command's output can have moved.
    const std::int64_t start = term.historyStart();
    const auto kept = std::find_if(m_hidden.begin(), m_hidden.end(), [&](const auto& range) { return range.second >= start; });
    m_hidden.erase(m_hidden.begin(), kept);
    if (!m_hidden.empty()) {
        m_hidden.front().first = std::max(m_hidden.front().first, start);
    }
    if (m_folded.back() + 1 == commands.size()) {
        const auto range = term.commandOutput(m_folded.back());
        if (!m_hidden.empty() && m_hidden.back().second > commands.back().start.row) {
            m_hidden.pop_back();
        }
        if (range) {
            m_hidden.push_back(*range);
        }
    }
}

std::int64_t TerminalWidget::rowAt(int viewportRow) const {
    if (m_hidden.empty()) {
        return viewportTopRow() + viewportRow;
    }
    const Terminal& term = m_session->terminal();
    std::int64_t row = term.historyStart() + verticalScrollBar()->value() + viewportRow;
    for (const auto& [first, last] : m_hidden) {
        if (row < first) {
            break;
        }
        row += last - first + 1;
    }
    return row < term.screenStart() + term.rows() ? row : -1;
}

int TerminalWidget::visibleIndex(std::int64_t absoluteRow) const {
    std::int64_t index = absoluteRow - m_session->terminal().historyStart();
    for (const auto& [first, last] : m_hidden) {
        if (absoluteRow < first) {
            break;
        }
        if (absoluteRow <= last) {
            return -1;
        }
        index -= last - first + 1;
    }
    return static_cast<int>(std::max<std::int64_t>(index, -1));
}

int TerminalWidget::viewportRowOf(std::int64_t absoluteRow) const {
    const Terminal& term = m_session->terminal();
    const std::int64_t row = m_hidden.empty() ? absoluteRow - viewportTopRow()
                             : visibleIndex(absoluteRow) < 0
                                 ? -1
                                 : visibleIndex(absoluteRow) - static_cast<std::int64_t>(verticalScrollBar()->value());
    return row >= 0 && row < term.rows() ? static_cast<int>(row) : -1;
}

std::optional<std::size_t> TerminalWidget::commandAt(std::int64_t absoluteRow) const {
    if (!m_session || m_session->terminal().isAlternateScreen()) {
        return std::nullopt;
    }
    const auto& commands = m_session->terminal().commands();
    const auto after = std::upper_bound(commands.begin(), commands.end(), absoluteRow,
                                        [](std::int64_t row, const Terminal::Command& c) { return row < c.promptRow; });
    if (after == commands.begin()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(after - commands.begin() - 1);
}

bool TerminalWidget::toggleFold(std::int64_t absoluteRow) {
    const auto index = commandAt(absoluteRow);
    if (!index) {
        return false;
    }
    Terminal& term = m_session->terminal();
    const bool folded = term.commands()[*index].folded;
    if (!folded && !term.commandOutput(*index)) {
        return false;
    }
    // The command line stays where it is, if possible.
    const std::int64_t line = term.commands()[*index].start.row;
    const int before = viewportRowOf(line);
    const bool bottom = isScrolledToBottom();
    term.setCommandFolded(*index, !folded);
    updateScrollBar(bottom && !folded);
    if (!bottom || folded) {
        const int wanted = visibleIndex(line) - std::max(0, before);
        verticalScrollBar()->setValue(std::clamp(wanted, 0, verticalScrollBar()->maximum()));
    }
    m_hoverLink.reset();
    viewport()->update();
    if (m_gutter) {
        m_gutter->update();
    }
    Q_EMIT commandsChanged();
    return true;
}

void TerminalWidget::setAllFolded(bool folded) {
    if (!m_session) {
        return;
    }
    Terminal& term = m_session->terminal();
    for (std::size_t i = 0; i < term.commands().size(); ++i) {
        // The newest stays open: that is what the user is looking at.
        if (!folded || (i + 1 < term.commands().size() && term.commandOutput(i))) {
            term.setCommandFolded(i, folded);
        }
    }
    updateScrollBar(true);
    m_hoverLink.reset();
    viewport()->update();
    if (m_gutter) {
        m_gutter->update();
    }
    Q_EMIT commandsChanged();
}

std::pair<QRect, QString> TerminalWidget::foldBadge(int viewportRow) const {
    const std::int64_t row = m_hidden.empty() ? -1 : rowAt(viewportRow);
    if (row < 0) {
        return {};
    }
    const auto range = std::lower_bound(m_hidden.begin(), m_hidden.end(), std::pair{row + 1, std::int64_t{0}});
    if (range == m_hidden.end() || range->first != row + 1) {
        return {};
    }
    const std::int64_t count = range->second - range->first + 1;
    const QString text = count == 1 ? tr("1 line") : tr("%1 lines").arg(count);
    const int width = QFontMetrics(m_fonts[0]).horizontalAdvance(text) + 2 * m_cellWidth;
    return {QRect(viewport()->width() - width - m_cellWidth, viewportRow * m_cellHeight, width, m_cellHeight), text};
}

bool TerminalWidget::isFoldBadge(const QPoint& pos) const {
    return foldBadge(pos.y() / m_cellHeight).first.contains(pos);
}

void TerminalWidget::drawFoldBadges(QPainter& painter) const {
    if (m_hidden.empty()) {
        return;
    }
    const Terminal& term = m_session->terminal();
    const QColor color = fromRgb(term.palette().foreground);
    QColor fill = color;
    fill.setAlpha(48);
    painter.setFont(m_fonts[0]);
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (int row = 0; row < term.rows(); ++row) {
        const auto [rect, text] = foldBadge(row);
        if (!rect.isEmpty()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawRoundedRect(rect.adjusted(0, 1, 0, -1), 4, 4);
            painter.setPen(color);
            painter.drawText(rect, Qt::AlignCenter, text);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
}

void TerminalWidget::stepCommand(int direction) {
    if (!m_session || m_session->terminal().isAlternateScreen()) {
        return;
    }
    const auto& commands = m_session->terminal().commands();
    const std::int64_t top = viewportTopRow();
    std::int64_t target = -1;
    for (const auto& command : commands) {
        if (direction < 0 && command.promptRow < top) {
            target = command.promptRow;
        } else if (direction > 0 && command.promptRow > top) {
            target = command.promptRow;
            break;
        }
    }
    if (target >= 0) {
        verticalScrollBar()->setValue(std::clamp(visibleIndex(target), 0, verticalScrollBar()->maximum()));
    } else if (direction > 0) {
        scrollToBottom();
    }
}

void TerminalWidget::showCommand(std::int64_t absoluteRow) {
    if (m_session && !m_session->terminal().isAlternateScreen()) {
        verticalScrollBar()->setValue(std::clamp(visibleIndex(absoluteRow), 0, verticalScrollBar()->maximum()));
    }
}

std::int64_t TerminalWidget::currentRow() const {
    if (!m_session) {
        return -1;
    }
    if (m_menuRow) {
        return *m_menuRow;
    }
    if (m_localMode) {
        return m_localMode->cursor().row;
    }
    const Terminal& term = m_session->terminal();
    if (const auto selection = term.selectionRange()) {
        return selection->start.row;
    }
    // Scrolled up: the command at the top of the view, else the newest.
    return isScrolledToBottom() ? term.screenStart() + term.rows() : viewportTopRow();
}

void TerminalWidget::selectOutput(std::int64_t absoluteRow) {
    if (const auto index = commandAt(absoluteRow)) {
        Terminal& term = m_session->terminal();
        if (const auto range = term.commandOutput(*index)) {
            term.startSelection({range->first, 0}, SelectionMode::Character);
            term.extendSelection({range->second, term.columns() - 1});
            finishSelection();
            viewport()->update();
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Free type mode: the command line behaves like a text field

std::optional<std::pair<GridPoint, GridPoint>> TerminalWidget::editableRange() const {
    if (!m_session || !m_session->isRunning() || m_session->terminal().isAlternateScreen()) {
        return std::nullopt;
    }
    const Terminal& term = m_session->terminal();
    const GridPoint cursor{term.screenStart() + term.cursor().row, term.cursor().column};
    std::int64_t first = cursor.row;
    while (const Line* previous = term.absoluteLine(first - 1)) {
        if (!previous->wrapped) {
            break;
        }
        --first;
    }
    std::int64_t last = cursor.row;
    for (const Line* line = term.absoluteLine(last); line && line->wrapped && term.absoluteLine(last + 1);
         line = term.absoluteLine(last)) {
        ++last;
    }
    GridPoint begin{first, 0};
    const auto& marks = term.shellMarks();
    if (marks.commandStart && marks.commandStart->row >= first && !(cursor < *marks.commandStart)) {
        begin = *marks.commandStart;
    } else if (m_promptEnd && m_promptEnd->row >= first && !(cursor < *m_promptEnd)) {
        begin = *m_promptEnd;
    } else {
        begin = cursor; // the prompt's end is not known: only the text behind the cursor is safe
    }
    const Line* line = term.absoluteLine(last);
    int end = line ? static_cast<int>(line->cells.size()) : 0;
    while (end > 0 && line->cells[static_cast<std::size_t>(end - 1)].width != 0 &&
           (line->cells[static_cast<std::size_t>(end - 1)].ch == U' ' || line->cells[static_cast<std::size_t>(end - 1)].ch == 0)) {
        --end;
    }
    GridPoint stop{last, end};
    if (stop < cursor) {
        stop = cursor; // blanks were typed at the end
    }
    return std::pair{begin, stop};
}

int TerminalWidget::charactersBetween(GridPoint from, GridPoint to) const {
    const Terminal& term = m_session->terminal();
    int count = 0;
    for (GridPoint at = from; at < to;) {
        const Line* line = term.absoluteLine(at.row);
        if (!line) {
            break;
        }
        if (at.column < static_cast<int>(line->cells.size())) {
            const Cell& cell = line->cells[static_cast<std::size_t>(at.column)];
            count += cell.width != 0 && !cell.attributes.has(WidePadding) ? 1 : 0;
        }
        if (++at.column >= term.columns()) {
            at = {at.row + 1, 0};
        }
    }
    return count;
}

void TerminalWidget::moveShellCursor(GridPoint target) {
    const auto range = editableRange();
    if (!range || target.row < range->first.row || target.row > range->second.row) {
        return;
    }
    target = std::clamp(target, range->first, range->second, [](const GridPoint& a, const GridPoint& b) { return a < b; });
    const Terminal& term = m_session->terminal();
    const GridPoint cursor{term.screenStart() + term.cursor().row, term.cursor().column};
    const bool left = target < cursor;
    const int steps = left ? charactersBetween(target, cursor) : charactersBetween(cursor, target);
    KeyboardModes modes;
    modes.cursorKeysApplication = term.modes().cursorKeysApplication;
    modes.kittyFlags = term.kittyKeyboardFlags();
    const std::string arrow = encodeKey(left ? Key::Left : Key::Right, NoModifier, modes);
    std::string bytes;
    for (int i = 0; i < steps; ++i) {
        bytes += arrow;
    }
    sendUserInput(bytes);
}

bool TerminalWidget::deleteSelectedInput() {
    const auto range = editableRange();
    const auto selection = m_session->terminal().selectionRange();
    if (!range || !selection || selection->block || selection->start < range->first ||
        !(selection->start < range->second)) {
        return false;
    }
    GridPoint end{selection->end.row, selection->end.column + 1};
    if (range->second < end) {
        end = range->second;
    }
    const int count = charactersBetween(selection->start, end);
    m_session->terminal().clearSelection();
    moveShellCursor(end);
    sendUserInput(std::string(static_cast<std::size_t>(count), '\x7f'));
    viewport()->update();
    return true;
}
