#pragma once

#include <QColor>
#include <QIcon>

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
};

// `color` invalid: the text colour of the window.
QIcon icon(Glyph glyph, const QColor& color = {});
// The icon of a saved session, by its kind.
QIcon forSession(const wt::session::SessionProfile& profile);
QIcon folder();
QIcon localShell();

} // namespace Icons
