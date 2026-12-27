#pragma once

#include "wt/session/SessionProfile.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wt::session {

struct ImportResult {
    std::vector<SessionProfile> sessions; // with ids; jump hosts refer to each other by id
    std::vector<std::string> warnings;    // what could not be taken over
};

// OpenSSH client configuration: one session per concrete Host name, with the options of all
// matching blocks. `readInclude` returns the texts of the files an Include line names.
ImportResult importSshConfig(std::string_view text,
                             const std::function<std::vector<std::string>(const std::string& pattern)>& readInclude = {});
// Exported registry keys (.reg) of PuTTY and KiTTY.
ImportResult importPuttyRegistry(std::string_view text);
// One file of ~/.putty/sessions; the file name is the (escaped) session name.
ImportResult importPuttyFile(std::string_view fileName, std::string_view text);
// MobaXterm's "Export all sessions" (.mxtsessions) or its MobaXterm.ini.
ImportResult importMobaXterm(std::string_view text);
// An Xshell session (.xsh); `name` is the file name without the extension.
ImportResult importXshell(std::string_view name, std::string_view text);
// A SecureCRT session (.ini).
ImportResult importSecureCrt(std::string_view name, std::string_view text);

// Reads a file and picks the importer by its name and contents.
ImportResult importSessionFile(const std::string& path);

} // namespace wt::session
