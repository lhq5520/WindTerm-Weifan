#pragma once

#include "wt/session/SessionProfile.h"

#include <optional>
#include <string_view>

namespace wt::session {

// What one types to connect quickly: "host", "user@host:2222", "ssh -p 2222 user@host",
// "ssh://", "telnet://", "tcp://", "rdp://", "vnc://" and "mosh://" addresses, "[::1]:22", or a serial device
// ("/dev/ttyUSB0", "COM3", with "@115200" for the speed). Without a scheme it is SSH. nullopt if it
// is none of these.
std::optional<SessionProfile> profileFromAddress(std::string_view text);

} // namespace wt::session
