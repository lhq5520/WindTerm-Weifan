#include "wt/session/Settings.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace wt::session {
namespace {

template <typename Enum>
struct EnumName {
    Enum value;
    const char* name;
};

constexpr EnumName<CursorStyle> kCursorStyles[] = {
    {CursorStyle::Block, "block"}, {CursorStyle::Underline, "underline"}, {CursorStyle::Bar, "bar"}};
constexpr EnumName<BellStyle> kBellStyles[] = {
    {BellStyle::None, "none"}, {BellStyle::Visual, "visual"}, {BellStyle::Audible, "audible"}};
constexpr EnumName<LogFormat> kLogFormats[] = {{LogFormat::Text, "text"}, {LogFormat::Raw, "raw"}};
constexpr EnumName<CredentialStoreKind> kCredentialStores[] = {{CredentialStoreKind::Vault, "vault"},
                                                               {CredentialStoreKind::System, "system"}};
constexpr EnumName<UiTheme> kUiThemes[] = {
    {UiTheme::System, "system"}, {UiTheme::Light, "light"}, {UiTheme::Dark, "dark"}};
constexpr EnumName<RightClick> kRightClicks[] = {{RightClick::Menu, "menu"}, {RightClick::Paste, "paste"}};
constexpr EnumName<TriggerAction> kTriggerActions[] = {{TriggerAction::Highlight, "highlight"},
                                                       {TriggerAction::Notify, "notify"},
                                                       {TriggerAction::Beep, "beep"},
                                                       {TriggerAction::Send, "send"}};

template <typename Enum, std::size_t N>
const char* enumToString(const EnumName<Enum> (&table)[N], Enum value) {
    for (const auto& entry : table) {
        if (entry.value == value) {
            return entry.name;
        }
    }
    return table[0].name;
}

template <typename Enum, std::size_t N>
Enum enumFromJson(const EnumName<Enum> (&table)[N], const core::Json& json, Enum fallback, const char* key,
                  std::vector<std::string>* warnings) {
    if (json.isNull()) {
        return fallback;
    }
    const std::string text = json.toString();
    for (const auto& entry : table) {
        if (text == entry.name) {
            return entry.value;
        }
    }
    if (warnings) {
        warnings->push_back(std::string("invalid value for ") + key);
    }
    return fallback;
}

} // namespace

core::Json Settings::toJson() const {
    core::Json json;
    json["version"] = kVersion;
    core::Json& t = json["terminal"];
    t["fontFamily"] = terminal.fontFamily;
    t["fontSize"] = terminal.fontSize;
    t["theme"] = terminal.theme;
    t["scrollbackLines"] = terminal.scrollbackLines;
    t["cursorStyle"] = enumToString(kCursorStyles, terminal.cursorStyle);
    t["cursorBlink"] = terminal.cursorBlink;
    t["optionAsMeta"] = terminal.optionAsMeta;
    t["copyOnSelect"] = terminal.copyOnSelect;
    t["allowClipboardWrite"] = terminal.allowClipboardWrite;
    t["bell"] = enumToString(kBellStyles, terminal.bell);
    json["keybindings"] = keymap.toJson(Keymap::defaults());
    core::Json themes = core::Json::array();
    for (const Theme& theme : customThemes) {
        themes.push(themeToJson(theme));
    }
    json["customThemes"] = std::move(themes);
    json["confirmCloseRunning"] = confirmCloseRunning;
    json["knownHostsFile"] = knownHostsFile;
    json["transfer"]["downloadDirectory"] = transfer.downloadDirectory;
    json["transfer"]["autoReceive"] = transfer.autoReceive;
    json["transfer"]["editor"] = transfer.editor;
    core::Json& l = json["logging"];
    l["autoStart"] = logging.autoStart;
    l["directory"] = logging.directory;
    l["fileName"] = logging.fileName;
    l["format"] = enumToString(kLogFormats, logging.format);
    l["timestamps"] = logging.timestamps;
    core::Json rules = core::Json::array();
    for (const TriggerRule& rule : triggers) {
        core::Json r;
        r["name"] = rule.name;
        r["pattern"] = rule.pattern;
        r["caseSensitive"] = rule.caseSensitive;
        r["enabled"] = rule.enabled;
        r["action"] = enumToString(kTriggerActions, rule.action);
        r["foreground"] = rule.foreground;
        r["background"] = rule.background;
        r["text"] = rule.text;
        rules.push(std::move(r));
    }
    json["triggers"] = std::move(rules);
    core::Json& c = json["completion"];
    c["enabled"] = completion.enabled;
    c["minimumPrefix"] = completion.minimumPrefix;
    core::Json& sec = json["security"];
    sec["credentialStore"] = enumToString(kCredentialStores, security.credentialStore);
    sec["vaultLockMinutes"] = security.vaultLockMinutes;
    json["restoreWorkspace"] = restoreWorkspace;
    core::Json& w = json["window"];
    w["theme"] = enumToString(kUiThemes, window.theme);
    w["opacity"] = window.opacity;
    w["toolBar"] = window.toolBar;
    w["sessionPanel"] = window.sessionPanel;
    w["homeTab"] = window.homeTab;
    w["filesOnConnect"] = window.filesOnConnect;
    w["quickBar"] = window.quickBar;
    core::Json commands = core::Json::array();
    for (const QuickCommand& command : window.quickCommands) {
        core::Json q;
        q["name"] = command.name;
        q["text"] = command.text;
        q["enter"] = command.enter;
        commands.push(std::move(q));
    }
    w["quickCommands"] = std::move(commands);
    w["rightClick"] = enumToString(kRightClicks, window.rightClick);
    w["confirmMultilinePaste"] = window.confirmMultilinePaste;
    w["hidePointerWhileTyping"] = window.hidePointerWhileTyping;
    w["lockMinutes"] = window.lockMinutes;
    w["lockPassword"] = window.lockPassword;
    w["searchUrl"] = window.searchUrl;
    w["timestamps"] = window.timestamps;
    w["matchBrackets"] = window.matchBrackets;
    w["highlightSyntax"] = window.highlightSyntax;
    w["freeType"] = window.freeType;
    json["language"] = language;
    return json;
}

std::string unescapeTriggerText(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 >= text.size()) {
            out += text[i];
            continue;
        }
        switch (text[++i]) {
        case 'r': out += '\r'; break;
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'e': out += '\x1b'; break;
        case '\\': out += '\\'; break;
        case 'x': {
            unsigned value = 0;
            const char* const end = text.data() + std::min(text.size(), i + 3);
            const auto result = std::from_chars(text.data() + i + 1, end, value, 16);
            if (result.ec == std::errc() && result.ptr == text.data() + i + 3) {
                out += static_cast<char>(value);
                i += 2;
            } else {
                out += "\\x";
            }
            break;
        }
        default:
            out += '\\';
            out += text[i];
            break;
        }
    }
    return out;
}

std::string escapeTriggerText(std::string_view bytes) {
    std::string out;
    for (const char c : bytes) {
        switch (c) {
        case '\r': out += "\\r"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\x1b': out += "\\e"; break;
        case '\\': out += "\\\\"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) {
                constexpr char kDigits[] = "0123456789abcdef";
                out += "\\x";
                out += kDigits[static_cast<unsigned char>(c) >> 4];
                out += kDigits[c & 0xF];
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

Settings Settings::fromJson(const core::Json& json, std::vector<std::string>* warnings) {
    Settings s;
    const core::Json& t = json["terminal"];
    s.terminal.fontFamily = t["fontFamily"].toString();
    s.terminal.fontSize = t["fontSize"].toDouble(0);
    if (!std::isfinite(s.terminal.fontSize) || s.terminal.fontSize < 0 || s.terminal.fontSize > 200) {
        if (warnings) {
            warnings->push_back("fontSize out of range");
        }
        s.terminal.fontSize = 0;
    }
    s.terminal.theme = t["theme"].toString(kDefaultThemeName);
    const auto scrollback = t["scrollbackLines"].toInt(s.terminal.scrollbackLines);
    s.terminal.scrollbackLines = static_cast<int>(std::clamp<std::int64_t>(scrollback, kMinScrollback, kMaxScrollback));
    if (s.terminal.scrollbackLines != scrollback && warnings) {
        warnings->push_back("scrollbackLines clamped");
    }
    s.terminal.cursorStyle = enumFromJson(kCursorStyles, t["cursorStyle"], CursorStyle::Block, "cursorStyle", warnings);
    s.terminal.cursorBlink = t["cursorBlink"].toBool(false);
    s.terminal.optionAsMeta = t["optionAsMeta"].toBool(false);
    s.terminal.copyOnSelect = t["copyOnSelect"].toBool(false);
    s.terminal.allowClipboardWrite = t["allowClipboardWrite"].toBool(false);
    s.terminal.bell = enumFromJson(kBellStyles, t["bell"], BellStyle::Visual, "bell", warnings);
    s.keymap = Keymap::fromJson(json["keybindings"], Keymap::defaults(), warnings);
    for (const core::Json& item : json["customThemes"].items()) {
        std::string error;
        if (auto theme = themeFromJson(item, &error)) {
            s.customThemes.push_back(std::move(*theme));
        } else if (warnings) {
            warnings->push_back(error);
        }
    }
    s.confirmCloseRunning = json["confirmCloseRunning"].toBool(true);
    s.knownHostsFile = json["knownHostsFile"].toString();
    s.transfer.downloadDirectory = json["transfer"]["downloadDirectory"].toString();
    s.transfer.editor = json["transfer"]["editor"].toString();
    s.transfer.autoReceive = json["transfer"]["autoReceive"].toBool(false);
    const core::Json& l = json["logging"];
    s.logging.autoStart = l["autoStart"].toBool(false);
    s.logging.directory = l["directory"].toString();
    s.logging.fileName = l["fileName"].toString(LoggingSettings{}.fileName);
    if (s.logging.fileName.empty()) {
        s.logging.fileName = LoggingSettings{}.fileName;
    }
    s.logging.format = enumFromJson(kLogFormats, l["format"], LogFormat::Text, "logging.format", warnings);
    s.logging.timestamps = l["timestamps"].toBool(true);
    for (const core::Json& r : json["triggers"].items()) {
        TriggerRule rule;
        rule.name = r["name"].toString();
        rule.pattern = r["pattern"].toString();
        if (rule.pattern.empty()) {
            if (warnings) {
                warnings->push_back("trigger \"" + rule.name + "\" has no pattern");
            }
            continue;
        }
        rule.caseSensitive = r["caseSensitive"].toBool(false);
        rule.enabled = r["enabled"].toBool(true);
        rule.action = enumFromJson(kTriggerActions, r["action"], TriggerAction::Highlight, "trigger action", warnings);
        rule.foreground = r["foreground"].toString();
        rule.background = r["background"].toString();
        for (std::string* color : {&rule.foreground, &rule.background}) {
            if (!color->empty() && !parseHexColor(*color)) {
                if (warnings) {
                    warnings->push_back("trigger \"" + rule.name + "\": invalid colour " + *color);
                }
                color->clear();
            }
        }
        rule.text = r["text"].toString();
        s.triggers.push_back(std::move(rule));
    }
    const core::Json& c = json["completion"];
    s.completion.enabled = c["enabled"].toBool(true);
    s.completion.minimumPrefix = static_cast<int>(std::clamp<std::int64_t>(c["minimumPrefix"].toInt(2), 1, 20));
    const core::Json& sec = json["security"];
    s.security.credentialStore = enumFromJson(kCredentialStores, sec["credentialStore"], CredentialStoreKind::Vault,
                                              "security.credentialStore", warnings);
    s.security.vaultLockMinutes =
        static_cast<int>(std::clamp<std::int64_t>(sec["vaultLockMinutes"].toInt(30), 0, 7 * 24 * 60));
    s.restoreWorkspace = json["restoreWorkspace"].toBool(true);
    const core::Json& w = json["window"];
    const WindowSettings defaults;
    s.window.theme = enumFromJson(kUiThemes, w["theme"], UiTheme::System, "window.theme", warnings);
    s.window.opacity = static_cast<int>(std::clamp<std::int64_t>(w["opacity"].toInt(100), 20, 100));
    s.window.toolBar = w["toolBar"].toBool(defaults.toolBar);
    s.window.sessionPanel = w["sessionPanel"].toBool(defaults.sessionPanel);
    s.window.homeTab = w["homeTab"].toBool(defaults.homeTab);
    s.window.filesOnConnect = w["filesOnConnect"].toBool(defaults.filesOnConnect);
    s.window.quickBar = w["quickBar"].toBool(defaults.quickBar);
    for (const core::Json& q : w["quickCommands"].items()) {
        QuickCommand command{q["name"].toString(), q["text"].toString(), q["enter"].toBool(true)};
        if (!command.text.empty()) {
            s.window.quickCommands.push_back(std::move(command));
        }
    }
    s.window.rightClick = enumFromJson(kRightClicks, w["rightClick"], RightClick::Menu, "window.rightClick", warnings);
    s.window.confirmMultilinePaste = w["confirmMultilinePaste"].toBool(defaults.confirmMultilinePaste);
    s.window.hidePointerWhileTyping = w["hidePointerWhileTyping"].toBool(defaults.hidePointerWhileTyping);
    s.window.lockMinutes = static_cast<int>(std::clamp<std::int64_t>(w["lockMinutes"].toInt(0), 0, 24 * 60));
    s.window.lockPassword = w["lockPassword"].toString();
    s.window.searchUrl = w["searchUrl"].toString(defaults.searchUrl);
    if (!s.window.searchUrl.starts_with("https://") && !s.window.searchUrl.starts_with("http://")) {
        s.window.searchUrl = defaults.searchUrl;
    }
    s.window.timestamps = w["timestamps"].toBool(defaults.timestamps);
    s.window.matchBrackets = w["matchBrackets"].toBool(defaults.matchBrackets);
    s.window.highlightSyntax = w["highlightSyntax"].toBool(defaults.highlightSyntax);
    s.window.freeType = w["freeType"].toBool(defaults.freeType);
    s.language = json["language"].toString();
    if (s.language.size() > 16 || s.language.find_first_not_of(
                                      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != std::string::npos) {
        if (warnings) {
            warnings->push_back("invalid language \"" + s.language + "\"");
        }
        s.language.clear();
    }
    if (!findTheme(s.terminal.theme, s.customThemes)) {
        if (warnings) {
            warnings->push_back("unknown theme \"" + s.terminal.theme + "\"");
        }
        s.terminal.theme = std::string(kDefaultThemeName);
    }
    return s;
}

Theme Settings::activeTheme() const {
    if (auto theme = findTheme(terminal.theme, customThemes)) {
        return *theme;
    }
    return builtinThemes().front();
}

} // namespace wt::session
