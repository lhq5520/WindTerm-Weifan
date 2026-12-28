#include "Chrome.h"

#include <QGuiApplication>
#include <QPalette>
#include <QWidget>

#include <utility>

Chrome::Colors Chrome::colors() {
    const QPalette palette = QGuiApplication::palette();
    const bool dark = palette.color(QPalette::Active, QPalette::WindowText).lightness() >
                      palette.color(QPalette::Active, QPalette::Window).lightness();
    if (dark) {
        return {QColor(0x26, 0x29, 0x2F), QColor(0x1D, 0x1F, 0x24), QColor(0x17, 0x19, 0x1D),
                QColor(0x3A, 0x3F, 0x48), QColor(0xDD, 0xE1, 0xE8), QColor(0x93, 0x9B, 0xA8),
                QColor(0x35, 0x3A, 0x43), QColor(0x2C, 0x4F, 0x7C), QColor(0x4F, 0xA3, 0xF7)};
    }
    return {QColor(0xEE, 0xF1, 0xF6), QColor(0xFF, 0xFF, 0xFF), QColor(0xFF, 0xFF, 0xFF),
            QColor(0xD2, 0xD9, 0xE3), QColor(0x22, 0x27, 0x2F), QColor(0x66, 0x70, 0x7F),
            QColor(0xDF, 0xE6, 0xF0), QColor(0xCF, 0xE3, 0xFC), QColor(0x1F, 0x74, 0xD8)};
}

QString Chrome::styleSheet() {
    static const QString sheet = QStringLiteral(R"(
QToolBar { background: @window; border: none; border-bottom: 1px solid @line; padding: 4px 6px; spacing: 2px; }
QToolBar::separator { background: @line; width: 1px; margin: 8px 6px; }
QToolBar QToolButton { color: @text; border: 1px solid transparent; border-radius: 6px; padding: 3px 7px; }
QToolBar QToolButton:hover { background: @hover; }
QToolBar QToolButton:pressed, QToolBar QToolButton:checked { background: @selected; }
QToolBar QToolButton:disabled { color: @muted; }
QToolBar QToolButton::menu-indicator { image: none; }

QTabBar { background: @window; }
QTabBar::tab { background: transparent; color: @muted; border: none; border-right: 1px solid @line;
               border-top: 2px solid transparent; padding: 6px 8px 6px 10px; min-width: 70px; max-width: 240px; }
#closeTab { background: transparent; border: none; border-radius: 4px; padding: 1px; margin: 0 6px 0 2px; }
#closeTab:hover { background: @line; }
QTabBar::tab:hover { background: @hover; color: @text; }
QTabBar::tab:selected { background: @panel; color: @text; border-top: 2px solid @accent; }

#newTabButton { background: transparent; border: none; border-radius: 6px; padding: 5px; margin: 2px 6px; }
#newTabButton:hover { background: @hover; }
#newTabButton::menu-indicator { image: none; }

QStatusBar { background: @window; border-top: 1px solid @line; color: @muted; }
QStatusBar::item { border: none; }
QStatusBar QLabel { color: @muted; padding: 1px 8px; }

#sideBar { background: @window; }
#sideRail { background: @window; border-right: 1px solid @line; }
#sideRail QToolButton { color: @muted; border: none; border-left: 3px solid transparent; border-radius: 0;
                        padding: 7px 2px; font-size: 11px; }
#sideRail QToolButton:hover { background: @hover; color: @text; }
#sideRail QToolButton:checked { background: @panel; color: @text; border-left: 3px solid @accent; }
#sideContent { background: @panel; }
#sideContent QTreeView, #sideContent QListView, #sideContent QScrollArea, #sideContent #toolList {
    background: @panel; color: @text; border: none; outline: none; }
#sideContent QTreeView::item { padding: 3px 2px; border: none; }
#sideContent QTreeView::item:hover { background: @hover; }
#sideContent QTreeView::item:selected { background: @selected; color: @text; }
#sideContent QHeaderView { background: @panel; }
#sideContent QHeaderView::section { background: @panel; color: @muted; border: none; border-bottom: 1px solid @line;
                                    padding: 3px 5px; }
#sideContent QLabel { color: @muted; }
#sideContent QToolButton { color: @text; border: 1px solid transparent; border-radius: 5px; padding: 3px; }
#sideContent QToolButton:hover { background: @hover; }
#sideContent QToolButton:pressed { background: @selected; }
#sideContent QToolButton:checked { background: @selected; }
#sideContent QToolButton:disabled { color: @muted; }
#sideContent #toolList QToolButton { padding: 4px 8px; text-align: left; font-size: 13px; }
#sideContent #sourceButton { padding: 4px 10px; border-radius: 5px; color: @muted; }
#sideContent #sourceButton:checked { color: @text; }

QLineEdit { background: @field; color: @text; border: 1px solid @line; border-radius: 6px; padding: 4px 6px;
            selection-background-color: @accent; selection-color: white; }
QLineEdit:focus { border: 1px solid @accent; }

#startPage, #startPage QScrollArea, #startContent { background: @panel; }
#startPage QLabel { color: @text; }
#startPage #startTitle { font-size: 26px; font-weight: 600; }
#startPage #startHint, #startPage #startEmpty { color: @muted; }
#startPage #startHeading { font-size: 14px; font-weight: 600; padding-top: 10px; }
#startPage #startAddress { font-size: 15px; padding: 9px 12px; border-radius: 8px; }
#startPage QPushButton { background: @accent; color: white; border: none; border-radius: 8px; padding: 10px 22px;
                         font-size: 14px; }
#startPage QPushButton:hover { background: @accentHover; }
#startPage QToolButton { background: @window; color: @text; border: 1px solid @line; border-radius: 10px;
                         padding: 12px 10px; }
#startPage QToolButton:hover { border: 1px solid @accent; background: @hover; }
#startPage #startSession { font-size: 13px; padding: 9px 12px; border-radius: 8px; text-align: left; }
)");
    const Colors c = colors();
    QString result = sheet;
    const std::pair<const char*, QColor> names[] = {
        {"@accentHover", c.accent.lighter(112)}, {"@accent", c.accent},     {"@window", c.window},
        {"@panel", c.panel},                     {"@field", c.field},       {"@line", c.line},
        {"@text", c.text},                       {"@muted", c.muted},       {"@hover", c.hover},
        {"@selected", c.selected},
    };
    for (const auto& [name, color] : names) {
        result.replace(QLatin1String(name), color.name());
    }
    return result;
}

void Chrome::apply(QWidget* widget) {
    const QString sheet = styleSheet();
    if (widget && widget->styleSheet() != sheet) {
        widget->setStyleSheet(sheet);
    }
}
