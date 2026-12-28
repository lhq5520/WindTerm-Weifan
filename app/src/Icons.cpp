#include "Icons.h"

#include "wt/session/SessionProfile.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QToolButton>

#include <algorithm>
#include <sstream>
#include <string>

namespace {

using Icons::Glyph;

// The glyphs on a 24 x 24 grid: M x y (move), L x y (line), Z (close), R x y w h r (rounded
// rectangle), E x y rx ry (ellipse), A x y r start sweep (arc, in degrees).
const char* outline(Glyph glyph) {
    switch (glyph) {
    case Glyph::Terminal: return "R 3 4 18 16 2.5 M 7 9 L 10 12 L 7 15 M 12.5 15.5 L 17 15.5";
    case Glyph::Server: return "R 3 4 18 7 2 R 3 13 18 7 2 M 7 7.5 L 7.1 7.5 M 7 16.5 L 7.1 16.5 M 11 7.5 L 17 7.5 M 11 16.5 L 17 16.5";
    case Glyph::Network: return "E 12 12 9 9 E 12 12 4 9 M 3 12 L 21 12";
    case Glyph::Serial: return "M 3 8 L 21 8 L 18.5 17 L 5.5 17 Z M 8 11.5 L 8.1 11.5 M 12 11.5 L 12.1 11.5 M 16 11.5 L 16.1 11.5 M 10 14 L 10.1 14 M 14 14 L 14.1 14";
    case Glyph::Desktop: return "R 3 4 18 12 2 M 12 16 L 12 20 M 8 20 L 16 20";
    case Glyph::Folder: return "M 3 18.5 L 3 5.5 L 9.5 5.5 L 11.5 8 L 21 8 L 21 18.5 Z";
    case Glyph::NewTab: return "M 21 11 L 21 4 L 3 4 L 3 20 L 12 20 M 7 8.5 L 10 11.5 L 7 14.5 M 18 14.5 L 18 21.5 M 14.5 18 L 21.5 18";
    case Glyph::NewSession: return "R 3 4 18 7 2 M 12 20 L 5 20 L 3 18 L 3 13 L 12 13 M 7 7.5 L 7.1 7.5 M 11 7.5 L 17 7.5 M 7 16.5 L 7.1 16.5 M 18 14.5 L 18 21.5 M 14.5 18 L 21.5 18";
    case Glyph::Sidebar: return "R 3 4 18 16 2.5 M 9.5 4 L 9.5 20 M 5.5 8 L 7 8 M 5.5 11 L 7 11 M 5.5 14 L 7 14";
    case Glyph::SplitRight: return "R 3 4 18 16 2.5 M 12 4 L 12 20";
    case Glyph::SplitDown: return "R 3 4 18 16 2.5 M 3 12 L 21 12";
    case Glyph::Find: return "E 10.5 10.5 6.5 6.5 M 15.3 15.3 L 20.5 20.5";
    case Glyph::RemoteFiles: return "M 3 18.5 L 3 5.5 L 9.5 5.5 L 11.5 8 L 21 8 L 21 18.5 Z M 9 15.5 L 9 11 M 7.2 12.8 L 9 11 L 10.8 12.8 M 15 11 L 15 15.5 M 13.2 13.7 L 15 15.5 L 16.8 13.7";
    case Glyph::LocalFiles: return "M 3 18.5 L 3 5.5 L 9.5 5.5 L 11.5 8 L 21 8 L 21 18.5 Z M 7 12 L 17 12 M 7 15 L 14 15";
    case Glyph::Monitor: return "R 3 4 18 16 2.5 M 6 13 L 9 13 L 11 8 L 13.5 16 L 15 13 L 18 13";
    case Glyph::Send: return "M 3.5 11.5 L 20.5 4 L 14.5 20.5 L 11 13.5 Z M 11 13.5 L 20.5 4";
    case Glyph::Reconnect: return "A 12 12 8 60 -290 M 19.5 3.5 L 18.8 8.2 L 14 7.6";
    case Glyph::Palette: return "R 3 4 18 16 2.5 M 6.5 8.5 L 17.5 8.5 M 6.5 12.5 L 13 12.5 M 6.5 16 L 15 16";
    case Glyph::Settings: return "M 3 7 L 10 7 M 15 7 L 21 7 E 12.5 7 2.5 2.5 M 3 16.5 L 6 16.5 M 11 16.5 L 21 16.5 E 8.5 16.5 2.5 2.5";
    case Glyph::Home: return "M 3.5 11.5 L 12 4 L 20.5 11.5 M 5.5 10 L 5.5 20 L 18.5 20 L 18.5 10 M 10 20 L 10 14 L 14 14 L 14 20";
    case Glyph::Tools: return "M 4 20 L 13 11 A 16 8 4 -135 -270 M 14 3 L 16.5 5.5 L 18.5 7.5 L 21 10";
    case Glyph::Macro: return "E 12 12 9 9 M 10 8.5 L 16 12 L 10 15.5 Z";
    case Glyph::Up: return "M 12 20 L 12 5 M 6 11 L 12 5 L 18 11";
    case Glyph::NewFolder: return "M 3 18.5 L 3 5.5 L 9.5 5.5 L 11.5 8 L 21 8 L 21 18.5 Z M 12 10.5 L 12 16 M 9.2 13.2 L 14.8 13.2";
    case Glyph::Upload: return "M 4 15 L 4 20 L 20 20 L 20 15 M 12 16 L 12 4 M 7.5 8.5 L 12 4 L 16.5 8.5";
    case Glyph::Download: return "M 4 15 L 4 20 L 20 20 L 20 15 M 12 4 L 12 16 M 7.5 11.5 L 12 16 L 16.5 11.5";
    case Glyph::Trash: return "M 4 7 L 20 7 M 9 7 L 9 4 L 15 4 L 15 7 M 6 7 L 7 20 L 17 20 L 18 7 M 10 10.5 L 10.3 16.5 M 14 10.5 L 13.7 16.5";
    case Glyph::Follow: return "E 12 12 6 6 M 12 3 L 12 8 M 12 16 L 12 21 M 3 12 L 8 12 M 16 12 L 21 12";
    case Glyph::Hidden: return "M 2.5 12 L 7 7.5 L 12 6 L 17 7.5 L 21.5 12 L 17 16.5 L 12 18 L 7 16.5 Z E 12 12 2.8 2.8";
    case Glyph::Tunnel: return "M 3 19 L 3 12 A 12 12 9 180 -180 L 21 19 M 8 19 L 8 13 A 12 13 4 180 -180 L 16 19 M 2 19 L 22 19";
    case Glyph::Broadcast: return "E 12 12 1.6 1.6 A 12 12 5 45 -90 A 12 12 9 45 -90 A 12 12 5 135 90 A 12 12 9 135 90";
    case Glyph::Layout: return "R 3 4 18 16 2.5 M 12 4 L 12 20 M 3 12 L 21 12";
    case Glyph::Single: return "R 3 4 18 16 2.5";
    case Glyph::Import: return "M 13 4 L 4 4 L 4 20 L 20 20 L 20 11 M 20 4 L 11 13 M 11 7 L 11 13 L 17 13";
    case Glyph::Close: return "M 7 7 L 17 17 M 17 7 L 7 17";
    case Glyph::Plus: return "M 12 5 L 12 19 M 5 12 L 19 12";
    case Glyph::Lock: return "R 5 11 14 9.5 2 M 8 11 L 8 8 A 12 8 4 180 -180 L 16 11 M 12 14.5 L 12 17";
    case Glyph::Log: return "M 6 3.5 L 14 3.5 L 18.5 8 L 18.5 20.5 L 6 20.5 Z M 14 3.5 L 14 8 L 18.5 8 M 9 12 L 15.5 12 M 9 16 L 15.5 16";
    }
    return "";
}

QPainterPath pathOf(Glyph glyph) {
    QPainterPath path;
    std::istringstream in{std::string(outline(glyph))};
    in.imbue(std::locale::classic());
    char command = 0;
    while (in >> command) {
        qreal v[5] = {};
        const int count = command == 'Z' ? 0 : command == 'E' ? 4 : command == 'R' || command == 'A' ? 5 : 2;
        for (int i = 0; i < count; ++i) {
            in >> v[i];
        }
        switch (command) {
        case 'M': path.moveTo(v[0], v[1]); break;
        case 'L': path.lineTo(v[0], v[1]); break;
        case 'Z': path.closeSubpath(); break;
        case 'R': path.addRoundedRect(QRectF(v[0], v[1], v[2], v[3]), v[4], v[4]); break;
        case 'E': path.addEllipse(QPointF(v[0], v[1]), v[2], v[3]); break;
        case 'A': {
            const QRectF circle(v[0] - v[2], v[1] - v[2], 2 * v[2], 2 * v[2]);
            path.arcMoveTo(circle, v[3]);
            path.arcTo(circle, v[3], v[4]);
            break;
        }
        default: break;
        }
    }
    return path;
}

class GlyphEngine : public QIconEngine {
public:
    GlyphEngine(Glyph glyph, const QColor& color) : m_path(pathOf(glyph)), m_color(color) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        const QPalette palette = QGuiApplication::palette();
        QColor color = m_color.isValid() ? m_color : palette.color(QPalette::Active, QPalette::WindowText);
        if (mode == QIcon::Disabled) {
            color = palette.color(QPalette::Active, QPalette::WindowText);
            color.setAlphaF(0.35F);
        } else if (mode == QIcon::Selected) {
            color = palette.color(QPalette::Active, QPalette::HighlightedText);
        }
        const qreal side = std::min(rect.width(), rect.height());
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->translate(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2);
        painter->scale(side / 24, side / 24);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(m_path);
        painter->restore();
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(), size), mode, state);
        return result;
    }

    QIconEngine* clone() const override { return new GlyphEngine(*this); }

private:
    QPainterPath m_path;
    QColor m_color;
};

class TileEngine : public GlyphEngine {
public:
    TileEngine(Glyph glyph, const QColor& color) : GlyphEngine(glyph, Qt::white), m_tile(color) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const qreal side = std::min(rect.width(), rect.height());
        const QRectF tile(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2, side, side);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setOpacity(mode == QIcon::Disabled ? 0.4 : 1.0);
        QLinearGradient fill(tile.topLeft(), tile.bottomLeft());
        fill.setColorAt(0, m_tile.lighter(118));
        fill.setColorAt(1, m_tile.darker(108));
        painter->setPen(Qt::NoPen);
        painter->setBrush(fill);
        painter->drawRoundedRect(tile, side * 0.22, side * 0.22);
        const int margin = static_cast<int>(side * 0.17);
        GlyphEngine::paint(painter, tile.toAlignedRect().adjusted(margin, margin, -margin, -margin), QIcon::Normal, state);
        painter->restore();
    }

    QIconEngine* clone() const override { return new TileEngine(*this); }

private:
    QColor m_tile;
};

} // namespace

QIcon Icons::tile(Glyph glyph, const QColor& color) {
    return QIcon(new TileEngine(glyph, color));
}

QIcon Icons::icon(Glyph glyph, const QColor& color) {
    return QIcon(new GlyphEngine(glyph, color));
}

QIcon Icons::folder() {
    return icon(Glyph::Folder, QColor(0xD9, 0x9A, 0x2B));
}

QIcon Icons::localShell() {
    return icon(Glyph::Terminal, QColor(0x4C, 0xA8, 0x5C));
}

QIcon Icons::forSession(const wt::session::SessionProfile& profile) {
    using wt::session::SessionKind;
    switch (profile.kind) {
    case SessionKind::Ssh: return icon(Glyph::Server, QColor(0x3D, 0x8F, 0xE0));
    case SessionKind::Telnet: return icon(Glyph::Network, QColor(0x2F, 0xA5, 0xA0));
    case SessionKind::Serial: return icon(Glyph::Serial, QColor(0xD0, 0x7A, 0x3C));
    case SessionKind::External: return icon(Glyph::Desktop, QColor(0xA0, 0x6C, 0xD5));
    case SessionKind::Local: break;
    }
    return localShell();
}

QToolButton* Icons::button(Glyph glyph, const QString& tip, QWidget* parent) {
    auto* tool = new QToolButton(parent);
    tool->setIcon(icon(glyph));
    tool->setIconSize(QSize(18, 18));
    tool->setToolTip(tip);
    tool->setAccessibleName(tip);
    tool->setAutoRaise(true);
    return tool;
}
