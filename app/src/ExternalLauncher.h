#pragma once

#include "wt/session/SessionProfile.h"

#include <QString>
#include <QStringList>

// Sessions another installed program provides.
namespace ExternalLauncher {

struct Command {
    QString program;
    QStringList arguments;
    QString missing; // why there is no command (nothing suitable installed), else empty
};

// Mosh: the command to run in the terminal. Remote desktops: the client to start.
Command commandFor(const wt::session::ExternalSettings& settings);
// Starts the client of a remote desktop session on its own.
bool launch(const wt::session::ExternalSettings& settings, QString* error);

} // namespace ExternalLauncher
