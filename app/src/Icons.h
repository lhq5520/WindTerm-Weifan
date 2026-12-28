#pragma once

#include <QColor>
#include <QIcon>

class QToolButton;

namespace wt::session {
struct SessionProfile;
}

// Line icons drawn by the application: sharp at every size, and in the colours of the window's
// theme, also when it changes while the window is open.
namespace Icons {

enum class Glyph {
    Terminal,
    Server,
    Network,
    Serial,
    Desktop,
    Folder,
    NewTab,
    NewSession,
    Sidebar,
    SplitRight,
    SplitDown,
    Find,
    RemoteFiles,
    LocalFiles,
    Monitor,
    Send,
    Reconnect,
    Palette,
    Settings,
    Home,
    Tools,
    Macro,
    Up,
    NewFolder,
    Upload,
    Download,
    Trash,
    Follow,
    Hidden,
    Tunnel,
    Broadcast,
    Layout,
    Single,
    Import,
    Close,
    Plus,
    Lock,
    Log,
};

// `color` invalid: the text colour of the window.
QIcon icon(Glyph glyph, const QColor& color = {});
// The same in white on a coloured tile, for big buttons.
QIcon tile(Glyph glyph, const QColor& color);
// The icon of a saved session, by its kind.
QIcon forSession(const wt::session::SessionProfile& profile);
QIcon folder();
QIcon localShell();
// A flat button for the head of a panel.
QToolButton* button(Glyph glyph, const QString& tip, QWidget* parent);

} // namespace Icons
