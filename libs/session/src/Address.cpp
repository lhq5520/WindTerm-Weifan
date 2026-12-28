#include "wt/session/Address.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <string>
#include <vector>

namespace wt::session {

namespace {

bool isSpace(char c) {
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return out;
}

std::optional<int> number(std::string_view text, int minimum, int maximum) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value < minimum || value > maximum) {
        return std::nullopt;
    }
    return value;
}

std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> out;
    while (!(text = trim(text)).empty()) {
        const auto end = std::find_if(text.begin(), text.end(), isSpace);
        out.push_back(text.substr(0, static_cast<std::size_t>(end - text.begin())));
        text.remove_prefix(out.back().size());
    }
    return out;
}

struct Place {
    std::string user;
    std::string host;
    int port = 0; // 0: not given
};

std::optional<Place> placeFrom(std::string_view text) {
    Place place;
    if (const auto at = text.rfind('@'); at != std::string_view::npos) {
        place.user = text.substr(0, at);
        if (const auto colon = place.user.find(':'); colon != std::string::npos) {
            return std::nullopt; // a password does not belong into an address
        }
        text.remove_prefix(at + 1);
    }
    std::string_view port;
    if (!text.empty() && text.front() == '[') { // [::1]:22
        const auto close = text.find(']');
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        place.host = text.substr(1, close - 1);
        text.remove_prefix(close + 1);
        if (!text.empty()) {
            if (text.front() != ':') {
                return std::nullopt;
            }
            port = text.substr(1);
            if (port.empty()) {
                return std::nullopt;
            }
        }
    } else if (std::count(text.begin(), text.end(), ':') == 1) {
        const auto colon = text.find(':');
        place.host = text.substr(0, colon);
        port = text.substr(colon + 1);
        if (port.empty()) {
            return std::nullopt;
        }
    } else {
        place.host = text; // a name, or an IPv6 address
    }
    const bool valid = !place.host.empty() && place.host.front() != '-' &&
                       std::all_of(place.host.begin(), place.host.end(), [](char c) {
                           const auto byte = static_cast<unsigned char>(c);
                           return byte >= 0x80 || std::isalnum(byte) || c == '.' || c == '-' || c == '_' || c == ':' || c == '%';
                       });
    if (!valid || (!place.user.empty() && place.user.front() == '-')) {
        return std::nullopt;
    }
    if (!port.empty()) {
        const auto value = number(port, 1, 65535);
        if (!value) {
            return std::nullopt;
        }
        place.port = *value;
    }
    return place;
}

std::optional<SessionProfile> serialFrom(std::string_view text) {
    std::string_view device = text;
    int baud = 0;
    if (const auto at = text.rfind('@'); at != std::string_view::npos) {
        const auto value = number(text.substr(at + 1), 1, 100000000);
        if (!value) {
            return std::nullopt;
        }
        baud = *value;
        device = text.substr(0, at);
    }
    const std::string name = lower(device);
    const bool com = name.size() > 3 && name.starts_with("com") && number(std::string_view(name).substr(3), 1, 9999);
    if (!com && !(device.starts_with("/dev/") && device.size() > 5)) {
        return std::nullopt;
    }
    SessionProfile profile;
    profile.kind = SessionKind::Serial;
    profile.serial.line.device = device;
    if (baud > 0) {
        profile.serial.line.baudRate = baud;
    }
    profile.name = device;
    return profile;
}

} // namespace

std::optional<SessionProfile> profileFromAddress(std::string_view text) {
    text = trim(text);
    if (auto serial = serialFrom(text)) {
        return serial;
    }
    std::string scheme = "ssh";
    int port = 0;
    std::string user;
    std::string identity;
    if (const auto colon = text.find("://"); colon != std::string_view::npos) {
        scheme = lower(text.substr(0, colon));
        text.remove_prefix(colon + 3);
        if (const auto slash = text.find('/'); slash != std::string_view::npos) {
            text = text.substr(0, slash);
        }
    } else {
        std::vector<std::string_view> parts = words(text);
        if (parts.size() > 1) {
            const std::string program = lower(parts.front());
            if (program == "telnet" && (parts.size() == 2 || parts.size() == 3)) { // telnet host [port]
                scheme = program;
                if (parts.size() == 3) {
                    const auto value = number(parts[2], 1, 65535);
                    if (!value) {
                        return std::nullopt;
                    }
                    port = *value;
                }
                text = parts[1];
            } else if (program == "ssh" || program == "mosh") {
                scheme = program;
                text = {};
                for (std::size_t i = 1; i < parts.size(); ++i) {
                    const std::string_view part = parts[i];
                    if (part.starts_with("-")) {
                        if (part.size() < 2 || std::string_view("pli").find(part[1]) == std::string_view::npos) {
                            return std::nullopt; // better than leaving an option out silently
                        }
                        std::string_view value = part.substr(2);
                        if (value.empty()) {
                            if (++i == parts.size()) {
                                return std::nullopt;
                            }
                            value = parts[i];
                        }
                        if (part[1] == 'p') {
                            const auto given = number(value, 1, 65535);
                            if (!given) {
                                return std::nullopt;
                            }
                            port = *given;
                        } else {
                            (part[1] == 'l' ? user : identity) = value;
                        }
                    } else if (text.empty()) {
                        text = part;
                    } else {
                        return std::nullopt; // a remote command
                    }
                }
            } else {
                return std::nullopt;
            }
        }
    }
    auto place = placeFrom(text);
    if (!place) {
        return std::nullopt;
    }
    if (place->port == 0) {
        place->port = port;
    }
    if (place->user.empty()) {
        place->user = user;
    }
    SessionProfile profile;
    profile.name = place->user.empty() ? place->host : place->user + "@" + place->host;
    const auto givenPort = static_cast<std::uint16_t>(place->port);
    if (scheme == "ssh") {
        profile.kind = SessionKind::Ssh;
        profile.ssh.host = place->host;
        profile.ssh.username = place->user;
        profile.ssh.identityFile = identity;
        profile.ssh.port = givenPort != 0 ? givenPort : profile.ssh.port;
        return profile;
    }
    if (!identity.empty()) {
        return std::nullopt;
    }
    if (scheme == "telnet" || scheme == "tcp") {
        profile.kind = SessionKind::Telnet;
        profile.name = place->host;
        profile.telnet.host = place->host;
        profile.telnet.raw = scheme == "tcp";
        if (profile.telnet.raw && givenPort == 0) {
            return std::nullopt;
        }
        profile.telnet.port = givenPort != 0 ? givenPort : profile.telnet.port;
        return profile;
    }
    if (scheme == "rdp" || scheme == "vnc" || scheme == "mosh") {
        profile.kind = SessionKind::External;
        profile.external.protocol = scheme == "rdp"   ? ExternalProtocol::Rdp
                                    : scheme == "vnc" ? ExternalProtocol::Vnc
                                                      : ExternalProtocol::Mosh;
        profile.external.host = place->host;
        profile.external.port = givenPort;
        profile.external.username = place->user;
        return profile;
    }
    return std::nullopt;
}

} // namespace wt::session
