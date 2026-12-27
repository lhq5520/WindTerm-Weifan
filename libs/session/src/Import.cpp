#include "wt/session/Import.h"

#include "wt/core/Utf8.h"
#include "wt/platform/Files.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <map>

namespace wt::session {

namespace {

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::vector<std::string_view> splitLines(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const auto end = text.find('\n');
        lines.push_back(trim(text.substr(0, end)));
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
    }
    return lines;
}

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> parts;
    for (;;) {
        const auto end = text.find(separator);
        parts.emplace_back(text.substr(0, end));
        if (end == std::string_view::npos) {
            return parts;
        }
        text.remove_prefix(end + 1);
    }
}

std::optional<int> number(std::string_view text, int base = 10) {
    int value = 0;
    text = trim(text);
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return error == std::errc() && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
}

std::uint16_t portOr(std::string_view text, std::uint16_t fallback, int base = 10) {
    const auto value = number(text, base);
    return value && *value > 0 && *value <= 65535 ? static_cast<std::uint16_t>(*value) : fallback;
}

// Registry exports and Xshell files are UTF-16 with a byte order mark.
std::string toUtf8(std::string_view bytes) {
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        return std::string(bytes.substr(3));
    }
    if (!bytes.starts_with("\xFF\xFE")) {
        return std::string(bytes);
    }
    std::string out;
    for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
        auto unit = [&](std::size_t at) {
            return static_cast<char32_t>(static_cast<unsigned char>(bytes[at]) |
                                         static_cast<unsigned char>(bytes[at + 1]) << 8);
        };
        char32_t ch = unit(i);
        if (ch >= 0xD800 && ch < 0xDC00 && i + 3 < bytes.size()) {
            ch = 0x10000 + ((ch - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
            i += 2;
        }
        core::appendUtf8(out, ch);
    }
    return out;
}

std::string percentDecode(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            if (const auto byte = number(text.substr(i + 1, 2), 16)) {
                out += static_cast<char>(*byte);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

// "[address:]port" or "[::1]:port".
void parseEndpoint(std::string_view text, std::string& host, std::uint16_t& port) {
    const auto colon = text.rfind(':');
    if (colon == std::string_view::npos) {
        port = portOr(text, 0);
        return;
    }
    host = std::string(text.substr(0, colon));
    if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
    }
    port = portOr(text.substr(colon + 1), 0);
}

SessionProfile newProfile(std::string name, SessionKind kind) {
    SessionProfile profile;
    profile.id = SessionStore::generateId();
    profile.name = std::move(name);
    profile.kind = kind;
    return profile;
}

// ---- OpenSSH

// A line's words; double quotes group.
std::vector<std::string> words(std::string_view line) {
    std::vector<std::string> out;
    std::string current;
    bool quoted = false;
    bool any = false;
    for (const char c : line) {
        if (c == '"') {
            quoted = !quoted;
            any = true;
        } else if (!quoted && (c == ' ' || c == '\t')) {
            if (any) {
                out.push_back(std::move(current));
                current.clear();
                any = false;
            }
        } else {
            current += c;
            any = true;
        }
    }
    if (any) {
        out.push_back(std::move(current));
    }
    return out;
}

bool globMatch(std::string_view pattern, std::string_view text) {
    while (!pattern.empty()) {
        if (pattern.front() == '*') {
            for (std::size_t i = 0; i <= text.size(); ++i) {
                if (globMatch(pattern.substr(1), text.substr(i))) {
                    return true;
                }
            }
            return false;
        }
        if (text.empty() || (pattern.front() != '?' && pattern.front() != text.front())) {
            return false;
        }
        pattern.remove_prefix(1);
        text.remove_prefix(1);
    }
    return text.empty();
}

struct SshBlock {
    std::vector<std::string> patterns; // empty: applies to every host
    std::vector<std::pair<std::string, std::string>> options; // lower-case name, value

    bool matches(const std::string& host) const {
        if (patterns.empty()) {
            return true;
        }
        bool matched = false;
        for (const std::string& pattern : patterns) {
            if (pattern.front() == '!') {
                if (globMatch(std::string_view(pattern).substr(1), host)) {
                    return false;
                }
            } else {
                matched = matched || globMatch(pattern, host);
            }
        }
        return matched;
    }
};

using IncludeReader = std::function<std::vector<std::string>(const std::string&)>;

void readSshConfig(std::string_view text, const IncludeReader& readInclude, std::vector<SshBlock>& blocks,
                   std::vector<std::string>& warnings, int depth) {
    for (std::string_view line : splitLines(text)) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const auto end = line.find_first_of(" \t=");
        const std::string key = lower(line.substr(0, end));
        std::string_view value = end == std::string_view::npos ? std::string_view() : trim(line.substr(end));
        if (!value.empty() && value.front() == '=') {
            value = trim(value.substr(1));
        }
        if (key == "host") {
            blocks.push_back({words(value), {}});
        } else if (key == "match") {
            if (lower(value) == "all") {
                blocks.push_back({{}, {}});
            } else {
                warnings.push_back("\"Match " + std::string(value) + "\" was skipped");
                blocks.push_back({{"!*"}, {}}); // never applies
            }
        } else if (key == "include") {
            if (readInclude && depth < 8) {
                const std::vector<std::string> scope = blocks.back().patterns;
                for (const std::string& pattern : words(value)) {
                    for (const std::string& file : readInclude(pattern)) {
                        readSshConfig(file, readInclude, blocks, warnings, depth + 1);
                    }
                }
                blocks.push_back({scope, {}}); // the including block goes on
            }
        } else {
            blocks.back().options.emplace_back(key, std::string(value));
        }
    }
}

std::string firstWord(const std::string& value) {
    const auto parts = words(value);
    return parts.empty() ? std::string() : parts.front();
}

SessionProfile sshProfileFor(const std::string& alias, const std::vector<SshBlock>& blocks, std::string& proxyJump) {
    SessionProfile profile = newProfile(alias, SessionKind::Ssh);
    SshSettings& ssh = profile.ssh;
    std::map<std::string, std::string> options; // the first value wins
    for (const SshBlock& block : blocks) {
        if (!block.matches(alias)) {
            continue;
        }
        for (const auto& [key, value] : block.options) {
            const bool local = key == "localforward";
            if (local || key == "remoteforward" || key == "dynamicforward") { // these add up
                const auto parts = words(value);
                PortForwardSettings forward;
                forward.kind = local ? ForwardKind::Local
                               : key == "remoteforward" && parts.size() > 1 ? ForwardKind::Remote
                                                                            : ForwardKind::Dynamic;
                if (parts.empty() || (key == "remoteforward" && parts.size() < 2) || (local && parts.size() < 2)) {
                    continue;
                }
                parseEndpoint(parts[0], forward.bindAddress, forward.bindPort);
                if (parts.size() > 1) {
                    parseEndpoint(parts[1], forward.targetHost, forward.targetPort);
                }
                ssh.forwards.push_back(std::move(forward));
            } else {
                options.emplace(key, value);
            }
        }
    }
    auto option = [&](const char* name) {
        const auto it = options.find(name);
        return it == options.end() ? std::string() : it->second;
    };
    auto yes = [&](const char* name) { return lower(firstWord(option(name))) == "yes"; };
    ssh.host = firstWord(option("hostname"));
    if (ssh.host.empty()) {
        ssh.host = alias;
    }
    if (const auto at = ssh.host.find("%h"); at != std::string::npos) {
        ssh.host.replace(at, 2, alias);
    }
    ssh.port = portOr(firstWord(option("port")), 22);
    ssh.username = firstWord(option("user"));
    ssh.identityFile = firstWord(option("identityfile"));
    ssh.certificateFile = firstWord(option("certificatefile"));
    ssh.forwardAgent = yes("forwardagent");
    ssh.forwardX11 = yes("forwardx11") || yes("forwardx11trusted");
    if (const auto seconds = number(option("serveraliveinterval"))) {
        ssh.keepAliveSeconds = std::clamp(*seconds, 0, 3600);
    }
    if (const auto seconds = number(option("connecttimeout")); seconds && *seconds > 0) {
        ssh.connectTimeoutSeconds = std::min(*seconds, 600);
    }
    if (const std::string command = option("remotecommand"); lower(command) != "none") {
        ssh.remoteCommand = command;
    }
    if (const std::string command = option("proxycommand"); !command.empty() && lower(command) != "none") {
        ssh.proxy.kind = ProxyKind::Command;
        ssh.proxy.command = command;
    }
    proxyJump = firstWord(option("proxyjump"));
    if (lower(proxyJump) == "none") {
        proxyJump.clear();
    }
    return profile;
}

// ---- PuTTY

std::optional<SessionProfile> puttyProfile(const std::string& name, const std::map<std::string, std::string>& values,
                                           std::vector<std::string>& warnings) {
    auto value = [&](const char* key) {
        const auto it = values.find(key);
        return it == values.end() ? std::string() : it->second;
    };
    const std::string protocol = lower(value("protocol"));
    if (protocol == "serial") {
        SessionProfile profile = newProfile(name, SessionKind::Serial);
        profile.serial.line.device = value("serialline");
        profile.serial.line.baudRate = number(value("serialspeed")).value_or(9600);
        return profile;
    }
    std::string host = value("hostname");
    if (host.empty()) {
        return std::nullopt; // "Default Settings"
    }
    std::string user = value("username");
    if (const auto at = host.rfind('@'); at != std::string::npos) {
        user = host.substr(0, at);
        host.erase(0, at + 1);
    }
    if (protocol == "telnet" || protocol == "raw") {
        SessionProfile profile = newProfile(name, SessionKind::Telnet);
        profile.telnet.host = host;
        profile.telnet.raw = protocol == "raw";
        profile.telnet.port = portOr(value("portnumber"), 23);
        return profile;
    }
    if (!protocol.empty() && protocol != "ssh") {
        warnings.push_back("\"" + name + "\": protocol " + protocol + " is not supported");
        return std::nullopt;
    }
    SessionProfile profile = newProfile(name, SessionKind::Ssh);
    SshSettings& ssh = profile.ssh;
    ssh.host = host;
    ssh.port = portOr(value("portnumber"), 22);
    ssh.username = user;
    ssh.identityFile = value("publickeyfile");
    if (lower(ssh.identityFile).ends_with(".ppk")) {
        warnings.push_back("\"" + name + "\": convert the key " + ssh.identityFile + " with PuTTYgen (OpenSSH format)");
        ssh.identityFile.clear();
    }
    ssh.remoteCommand = value("remotecommand");
    ssh.forwardAgent = value("agentfwd") == "1";
    ssh.forwardX11 = value("x11forward") == "1";
    const std::string proxy = value("proxymethod"); // 0 none, 1 SOCKS4, 2 SOCKS5, 3 HTTP
    if (proxy == "2" || proxy == "3") {
        ssh.proxy.kind = proxy == "2" ? ProxyKind::Socks5 : ProxyKind::HttpConnect;
        ssh.proxy.host = value("proxyhost");
        ssh.proxy.port = portOr(value("proxyport"), 0);
        ssh.proxy.username = value("proxyusername");
    }
    for (const std::string& item : split(value("portforwardings"), ',')) { // "L8080=db:5432", "4D1080"
        std::string_view text = trim(item);
        while (!text.empty() && (text.front() == '4' || text.front() == '6')) {
            text.remove_prefix(1);
        }
        if (text.size() < 2) {
            continue;
        }
        PortForwardSettings forward;
        forward.kind = text.front() == 'R'   ? ForwardKind::Remote
                       : text.front() == 'D' ? ForwardKind::Dynamic
                                             : ForwardKind::Local;
        const auto equals = text.find('=');
        parseEndpoint(text.substr(1, equals == std::string_view::npos ? equals : equals - 1), forward.bindAddress,
                      forward.bindPort);
        if (equals != std::string_view::npos) {
            parseEndpoint(text.substr(equals + 1), forward.targetHost, forward.targetPort);
        }
        ssh.forwards.push_back(std::move(forward));
    }
    return profile;
}

std::string registryString(std::string_view text) { // "a\\b" with backslash escapes
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            ++i;
        }
        out += text[i];
    }
    return out;
}

} // namespace

ImportResult importSshConfig(std::string_view text, const IncludeReader& readInclude) {
    ImportResult result;
    std::vector<SshBlock> blocks{{{}, {}}}; // options before the first Host line
    readSshConfig(toUtf8(text), readInclude, blocks, result.warnings, 0);

    std::vector<std::string> aliases;
    for (const SshBlock& block : blocks) {
        for (const std::string& pattern : block.patterns) {
            if (pattern.find_first_of("*?!") == std::string::npos &&
                std::find(aliases.begin(), aliases.end(), pattern) == aliases.end()) {
                aliases.push_back(pattern);
            }
        }
    }
    std::vector<std::string> jumps(aliases.size());
    for (std::size_t i = 0; i < aliases.size(); ++i) {
        result.sessions.push_back(sshProfileFor(aliases[i], blocks, jumps[i]));
    }
    // ProxyJump: "a,b" goes through a to b to the target.
    auto resolve = [&](const std::string& hop, const std::string& previousId) -> std::string {
        const auto known = std::find(aliases.begin(), aliases.end(), hop);
        if (known != aliases.end() && previousId.empty()) {
            return result.sessions[static_cast<std::size_t>(known - aliases.begin())].id;
        }
        std::string spec = hop.starts_with("ssh://") ? hop.substr(6) : hop;
        std::string ignored;
        std::string user;
        if (const auto at = spec.rfind('@'); at != std::string::npos) {
            user = spec.substr(0, at);
            spec.erase(0, at + 1);
        }
        std::uint16_t port = 0;
        if (const auto colon = spec.rfind(':'); colon != std::string::npos && spec.find(':') == colon) {
            port = portOr(std::string_view(spec).substr(colon + 1), 0);
            spec.erase(colon);
        }
        SessionProfile profile = sshProfileFor(spec, blocks, ignored);
        profile.name = hop + (previousId.empty() ? "" : " (jump)");
        if (!user.empty()) {
            profile.ssh.username = user;
        }
        if (port != 0) {
            profile.ssh.port = port;
        }
        if (!previousId.empty()) {
            profile.ssh.proxy = {};
            profile.ssh.proxy.kind = ProxyKind::JumpHost;
            profile.ssh.proxy.jumpProfileId = previousId;
        }
        for (const SessionProfile& existing : result.sessions) {
            if (existing.name == profile.name && existing.ssh.proxy == profile.ssh.proxy) {
                return existing.id;
            }
        }
        result.sessions.push_back(profile);
        return profile.id;
    };
    for (std::size_t i = 0; i < jumps.size(); ++i) {
        if (jumps[i].empty()) {
            continue;
        }
        std::string id;
        for (const std::string& hop : split(jumps[i], ',')) {
            id = resolve(std::string(trim(hop)), id);
        }
        result.sessions[i].ssh.proxy = {};
        result.sessions[i].ssh.proxy.kind = ProxyKind::JumpHost;
        result.sessions[i].ssh.proxy.jumpProfileId = id;
    }
    return result;
}

ImportResult importPuttyRegistry(std::string_view text) {
    ImportResult result;
    std::string name;
    std::map<std::string, std::string> values;
    auto finish = [&] {
        if (!name.empty()) {
            if (auto profile = puttyProfile(name, values, result.warnings)) {
                result.sessions.push_back(std::move(*profile));
            }
        }
        name.clear();
        values.clear();
    };
    const std::string utf8 = toUtf8(text);
    for (std::string_view line : splitLines(utf8)) {
        if (line.starts_with('[')) {
            finish();
            constexpr std::string_view kSessions = "\\Sessions\\";
            if (const auto at = line.find(kSessions); at != std::string_view::npos && line.ends_with(']')) {
                name = percentDecode(line.substr(at + kSessions.size(), line.size() - at - kSessions.size() - 1));
            }
            continue;
        }
        const auto equals = line.find("\"=");
        if (name.empty() || !line.starts_with('"') || equals == std::string_view::npos) {
            continue;
        }
        const std::string key = lower(line.substr(1, equals - 1));
        std::string_view value = line.substr(equals + 2);
        if (value.starts_with("dword:")) {
            values[key] = std::to_string(number(value.substr(6), 16).value_or(0));
        } else if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
            values[key] = registryString(value.substr(1, value.size() - 2));
        }
    }
    finish();
    return result;
}

ImportResult importPuttyFile(std::string_view fileName, std::string_view text) {
    ImportResult result;
    std::map<std::string, std::string> values;
    for (std::string_view line : splitLines(text)) {
        if (const auto equals = line.find('='); equals != std::string_view::npos) {
            values[lower(line.substr(0, equals))] = std::string(line.substr(equals + 1));
        }
    }
    if (auto profile = puttyProfile(percentDecode(fileName), values, result.warnings)) {
        result.sessions.push_back(std::move(*profile));
    }
    return result;
}

ImportResult importMobaXterm(std::string_view text) {
    ImportResult result;
    std::string group;
    bool bookmarks = false;
    const std::string utf8 = toUtf8(text);
    for (std::string_view line : splitLines(utf8)) {
        if (line.starts_with('[')) {
            bookmarks = line.starts_with("[Bookmarks");
            group.clear();
            continue;
        }
        const auto equals = line.find('=');
        if (!bookmarks || equals == std::string_view::npos) {
            continue;
        }
        const std::string name(trim(line.substr(0, equals)));
        const std::string_view value = trim(line.substr(equals + 1));
        if (name == "SubRep") {
            group = std::string(value);
            std::replace(group.begin(), group.end(), '\\', '/');
            continue;
        }
        // "#<icon>#<type>%<host>%<port>%<user>%...#<terminal settings>"
        const auto parts = split(value, '#');
        if (name == "ImgNum" || parts.size() < 3) {
            continue;
        }
        const auto fields = split(parts[2], '%');
        auto field = [&](std::size_t index) { return index < fields.size() ? fields[index] : std::string(); };
        const int type = number(field(0)).value_or(-1);
        std::string user = field(3);
        if (user.size() > 2 && user.front() == '[' && user.back() == ']') {
            user = user.substr(1, user.size() - 2); // the name of a stored credential
        }
        if (user == "<default>") {
            user.clear();
        }
        SessionProfile profile;
        if (type == 0) {
            profile = newProfile(name, SessionKind::Ssh);
            profile.ssh.host = field(1);
            profile.ssh.port = portOr(field(2), 22);
            profile.ssh.username = user;
            profile.ssh.remoteCommand = field(7);
            if (const std::string key = field(14); !key.empty() && key.find("_Dir_") == std::string::npos) {
                if (lower(key).ends_with(".ppk")) {
                    result.warnings.push_back("\"" + name + "\": convert the key " + key + " to the OpenSSH format");
                } else {
                    profile.ssh.identityFile = key;
                }
            }
            if (const std::string gateway = field(8); !gateway.empty()) {
                SessionProfile jump = newProfile(gateway, SessionKind::Ssh);
                jump.group = group;
                jump.ssh.host = gateway;
                jump.ssh.port = portOr(field(9), 22);
                jump.ssh.username = field(10);
                const auto known = std::find_if(result.sessions.begin(), result.sessions.end(), [&](const auto& other) {
                    return other.kind == SessionKind::Ssh && other.ssh.host == jump.ssh.host &&
                           other.ssh.port == jump.ssh.port && other.ssh.username == jump.ssh.username;
                });
                profile.ssh.proxy.kind = ProxyKind::JumpHost;
                profile.ssh.proxy.jumpProfileId = known != result.sessions.end() ? known->id : jump.id;
                if (known == result.sessions.end()) {
                    result.sessions.push_back(std::move(jump));
                }
            }
        } else if (type == 1) {
            profile = newProfile(name, SessionKind::Telnet);
            profile.telnet.host = field(1);
            profile.telnet.port = portOr(field(2), 23);
        } else if (type == 4 || type == 5) {
            profile = newProfile(name, SessionKind::External);
            profile.external.protocol = type == 4 ? ExternalProtocol::Rdp : ExternalProtocol::Vnc;
            profile.external.host = field(1);
            profile.external.port = portOr(field(2), type == 4 ? 3389 : 5900);
            profile.external.username = type == 4 ? user : std::string();
        } else {
            result.warnings.push_back("\"" + name + "\": this kind of session is not supported");
            continue;
        }
        profile.group = group;
        result.sessions.push_back(std::move(profile));
    }
    return result;
}

ImportResult importXshell(std::string_view name, std::string_view text) {
    ImportResult result;
    std::map<std::string, std::string> values; // "section/key"
    std::string section;
    const std::string utf8 = toUtf8(text);
    for (std::string_view line : splitLines(utf8)) {
        if (line.starts_with('[') && line.ends_with(']')) {
            section = lower(line.substr(1, line.size() - 2));
        } else if (const auto equals = line.find('='); equals != std::string_view::npos) {
            values[section + "/" + lower(line.substr(0, equals))] = std::string(line.substr(equals + 1));
        }
    }
    const std::string protocol = lower(values["connection/protocol"]);
    const std::string host = values["connection/host"];
    if (host.empty() || (!protocol.empty() && protocol != "ssh" && protocol != "telnet")) {
        result.warnings.push_back("\"" + std::string(name) + "\": this kind of session is not supported");
        return result;
    }
    const bool telnet = protocol == "telnet";
    SessionProfile profile = newProfile(std::string(name), telnet ? SessionKind::Telnet : SessionKind::Ssh);
    if (telnet) {
        profile.telnet.host = host;
        profile.telnet.port = portOr(values["connection/port"], 23);
    } else {
        profile.ssh.host = host;
        profile.ssh.port = portOr(values["connection/port"], 22);
        profile.ssh.username = values["connection:authentication/username"];
    }
    result.sessions.push_back(std::move(profile));
    return result;
}

ImportResult importSecureCrt(std::string_view name, std::string_view text) {
    ImportResult result;
    std::map<std::string, std::string> values;
    const std::string utf8 = toUtf8(text);
    for (std::string_view line : splitLines(utf8)) { // S:"Hostname"=example.com, D:"[SSH2] Port"=00000016
        const auto equals = line.find("\"=");
        if (line.size() > 3 && line.substr(1, 2) == ":\"" && equals != std::string_view::npos) {
            values[lower(line.substr(3, equals - 3))] = std::string(line.substr(equals + 2));
        }
    }
    const std::string protocol = lower(values["protocol name"]);
    const std::string host = values["hostname"];
    if (host.empty() || (protocol != "ssh2" && protocol != "ssh1" && protocol != "telnet" && protocol != "raw")) {
        result.warnings.push_back("\"" + std::string(name) + "\": this kind of session is not supported");
        return result;
    }
    if (protocol == "telnet" || protocol == "raw") {
        SessionProfile profile = newProfile(std::string(name), SessionKind::Telnet);
        profile.telnet.host = host;
        profile.telnet.raw = protocol == "raw";
        profile.telnet.port = portOr(values["port"], 23, 16);
        result.sessions.push_back(std::move(profile));
    } else {
        SessionProfile profile = newProfile(std::string(name), SessionKind::Ssh);
        profile.ssh.host = host;
        profile.ssh.port = portOr(values["[ssh2] port"], 22, 16);
        profile.ssh.username = values["username"];
        result.sessions.push_back(std::move(profile));
    }
    return result;
}

ImportResult importSessionFile(const std::string& path) {
    ImportResult result;
    std::string error;
    const auto text = platform::readFile(path, &error);
    if (!text) {
        result.warnings.push_back(error);
        return result;
    }
    namespace fs = std::filesystem;
    const fs::path file = platform::pathFromUtf8(path);
    const std::string stem = platform::pathToUtf8(file.stem());
    const std::string extension = lower(platform::pathToUtf8(file.extension()));
    const std::string head = toUtf8(std::string_view(*text).substr(0, 4096));
    if (extension == ".reg" || head.find("\\PuTTY\\") != std::string::npos) {
        return importPuttyRegistry(*text);
    }
    if (extension == ".mxtsessions" || head.find("[Bookmarks") != std::string::npos ||
        text->find("\n[Bookmarks") != std::string::npos) {
        return importMobaXterm(*text);
    }
    if (extension == ".xsh") {
        return importXshell(stem, *text);
    }
    if (head.find("S:\"") != std::string::npos && head.find("D:\"") != std::string::npos) {
        return importSecureCrt(stem, *text);
    }
    if (head.find("HostName=") != std::string::npos && head.find("Protocol=") != std::string::npos) {
        return importPuttyFile(platform::pathToUtf8(file.filename()), *text);
    }
    const fs::path directory = file.parent_path();
    return importSshConfig(*text, [&directory](const std::string& pattern) {
        std::string expanded = pattern;
        if (expanded.starts_with("~/")) {
            expanded = platform::homeDirectory() + expanded.substr(1);
        }
        fs::path wanted = platform::pathFromUtf8(expanded);
        if (wanted.is_relative()) {
            wanted = directory / wanted;
        }
        // Wildcards in the last component, like "config.d/*".
        std::vector<fs::path> files;
        std::error_code ec;
        const std::string leaf = platform::pathToUtf8(wanted.filename());
        for (fs::directory_iterator it(wanted.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && globMatch(leaf, platform::pathToUtf8(it->path().filename()))) {
                files.push_back(it->path());
            }
        }
        std::sort(files.begin(), files.end());
        std::vector<std::string> texts;
        for (const fs::path& each : files) {
            if (auto content = platform::readFile(platform::pathToUtf8(each))) {
                texts.push_back(std::move(*content));
            }
        }
        return texts;
    });
}

} // namespace wt::session
