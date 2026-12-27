// Importing sessions of other programs.

#include "WtTest.h"

#include "wt/session/Import.h"

#include <algorithm>

using namespace wt::session;

namespace {

const SessionProfile* find(const ImportResult& result, const std::string& name) {
    const auto it = std::find_if(result.sessions.begin(), result.sessions.end(),
                                 [&](const SessionProfile& p) { return p.name == name; });
    return it == result.sessions.end() ? nullptr : &*it;
}

std::string utf16(const std::string& ascii) {
    std::string out = "\xFF\xFE";
    for (const char c : ascii) {
        out += c;
        out += '\0';
    }
    return out;
}

} // namespace

WT_TEST(import_ssh_config) {
    const std::string text = "# comment\n"
                             "Host web db\n"
                             "  HostName %h.example.org\n"
                             "  Port=2222\n"
                             "  LocalForward 8080 localhost:80\n"
                             "  DynamicForward 127.0.0.1:1080\n"
                             "Host db\n"
                             "  Port 9\n" // the first value wins
                             "  ProxyJump gate,ops@inner:2200\n"
                             "Host gate\n"
                             "  HostName 192.0.2.1\n"
                             "Host nc\n"
                             "  ProxyCommand nc -X 5 %h %p\n"
                             "Include extra\n"
                             "Match user root\n"
                             "  Port 1\n"
                             "Host * !nc\n"
                             "  User \"alice\"\n"
                             "  IdentityFile ~/.ssh/key\n"
                             "  ForwardAgent yes\n";
    const auto result = importSshConfig(text, [](const std::string& pattern) {
        return pattern == "extra" ? std::vector<std::string>{"Host included\n  Port 77\n"} : std::vector<std::string>{};
    });
    WT_CHECK_EQ(result.warnings.size(), std::size_t(1)); // the Match block
    const auto* web = find(result, "web");
    WT_REQUIRE(web != nullptr);
    WT_CHECK_EQ(web->ssh.host, "web.example.org");
    WT_CHECK_EQ(web->ssh.port, 2222);
    WT_CHECK_EQ(web->ssh.username, "alice");
    WT_CHECK_EQ(web->ssh.identityFile, "~/.ssh/key");
    WT_CHECK(web->ssh.forwardAgent);
    WT_REQUIRE(web->ssh.forwards.size() == 2);
    WT_CHECK_EQ(web->ssh.forwards[0].targetPort, 80);
    WT_CHECK(web->ssh.forwards[1].kind == ForwardKind::Dynamic);
    WT_CHECK_EQ(web->ssh.forwards[1].bindPort, 1080);

    const auto* db = find(result, "db");
    const auto* gate = find(result, "gate");
    WT_REQUIRE(db && gate);
    WT_CHECK_EQ(db->ssh.port, 2222);
    WT_CHECK(db->ssh.proxy.kind == ProxyKind::JumpHost);
    const auto inner = std::find_if(result.sessions.begin(), result.sessions.end(),
                                    [&](const SessionProfile& p) { return p.id == db->ssh.proxy.jumpProfileId; });
    WT_REQUIRE(inner != result.sessions.end());
    WT_CHECK_EQ(inner->ssh.host, "inner");
    WT_CHECK_EQ(inner->ssh.port, 2200);
    WT_CHECK_EQ(inner->ssh.username, "ops");
    WT_CHECK_EQ(inner->ssh.proxy.jumpProfileId, gate->id);

    const auto* nc = find(result, "nc");
    WT_REQUIRE(nc != nullptr);
    WT_CHECK(nc->ssh.proxy.kind == ProxyKind::Command);
    WT_CHECK_EQ(nc->ssh.proxy.command, "nc -X 5 %h %p");
    WT_CHECK(nc->ssh.username.empty());
    const auto* included = find(result, "included");
    WT_REQUIRE(included != nullptr);
    WT_CHECK_EQ(included->ssh.port, 77);
}

WT_TEST(import_putty) {
    const std::string text = "Windows Registry Editor Version 5.00\r\n\r\n"
                             "[HKEY_CURRENT_USER\\Software\\SimonTatham\\PuTTY\\Sessions\\Default%20Settings]\r\n"
                             "\"HostName\"=\"\"\r\n"
                             "[HKEY_CURRENT_USER\\Software\\SimonTatham\\PuTTY\\Sessions\\my%20box]\r\n"
                             "\"HostName\"=\"bob@box\"\r\n\"PortNumber\"=dword:000008ae\r\n\"Protocol\"=\"ssh\"\r\n"
                             "\"PublicKeyFile\"=\"C:\\\\keys\\\\id\"\r\n\"PortForwardings\"=\"L8080=db:5432,4D1080\"\r\n"
                             "[HKEY_CURRENT_USER\\Software\\SimonTatham\\PuTTY\\Sessions\\port]\r\n"
                             "\"Protocol\"=\"serial\"\r\n\"SerialLine\"=\"COM3\"\r\n\"SerialSpeed\"=dword:0001c200\r\n";
    const auto result = importPuttyRegistry(utf16(text));
    WT_REQUIRE(result.sessions.size() == 2);
    const auto& box = result.sessions[0];
    WT_CHECK_EQ(box.name, "my box");
    WT_CHECK_EQ(box.ssh.host, "box");
    WT_CHECK_EQ(box.ssh.username, "bob");
    WT_CHECK_EQ(box.ssh.port, 2222);
    WT_CHECK_EQ(box.ssh.identityFile, "C:\\keys\\id");
    WT_REQUIRE(box.ssh.forwards.size() == 2);
    WT_CHECK_EQ(box.ssh.forwards[0].targetHost, "db");
    WT_CHECK_EQ(box.ssh.forwards[1].bindPort, 1080);
    WT_CHECK_EQ(result.sessions[1].serial.line.baudRate, 115200);

    const auto raw = importPuttyFile("a%2Fb", "HostName=h\nProtocol=raw\nPortNumber=99\n");
    WT_REQUIRE(raw.sessions.size() == 1);
    WT_CHECK_EQ(raw.sessions[0].name, "a/b");
    WT_CHECK(raw.sessions[0].telnet.raw);
    WT_CHECK_EQ(raw.sessions[0].target(), "tcp://h:99");
}

WT_TEST(import_mobaxterm_xshell_securecrt) {
    const auto moba = importMobaXterm("[Bookmarks]\r\nSubRep=\r\nImgNum=42\r\n"
                                      "one=#109#0%10.0.0.1%22%root%%-1%-1%%%%%0%0#MobaFont%10\r\n"
                                      "[Bookmarks_1]\r\nSubRep=Lab\\East\r\nImgNum=41\r\n"
                                      "two=#109#0%10.0.0.2%2200%[cred]%%-1%-1%top%gate%2222%jumper%0%0#x\r\n"
                                      "sw=#98#1%switch%23%#x\r\n"
                                      "win=#91#4%pc%3389%admin%0#x\r\n");
    WT_REQUIRE(moba.sessions.size() == 5); // and the gateway
    WT_CHECK_EQ(find(moba, "one")->ssh.username, "root");
    const auto* two = find(moba, "two");
    WT_REQUIRE(two != nullptr);
    WT_CHECK_EQ(two->group, "Lab/East");
    WT_CHECK_EQ(two->ssh.username, "cred");
    WT_CHECK_EQ(two->ssh.remoteCommand, "top");
    WT_CHECK_EQ(two->ssh.proxy.jumpProfileId, find(moba, "gate")->id);
    WT_CHECK(find(moba, "sw")->kind == SessionKind::Telnet);
    WT_CHECK_EQ(find(moba, "win")->target(), "rdp://admin@pc:3389");

    const auto xshell = importXshell("srv", utf16("[CONNECTION]\r\nHost=srv.lan\r\nPort=2022\r\nProtocol=SSH\r\n"
                                                  "[CONNECTION:AUTHENTICATION]\r\nUserName=eve\r\n"));
    WT_REQUIRE(xshell.sessions.size() == 1);
    WT_CHECK_EQ(xshell.sessions[0].ssh.username, "eve");
    WT_CHECK_EQ(xshell.sessions[0].ssh.port, 2022);

    const auto crt = importSecureCrt("c", "S:\"Protocol Name\"=SSH2\r\nS:\"Hostname\"=h\r\nS:\"Username\"=u\r\n"
                                          "D:\"[SSH2] Port\"=000008ae\r\n");
    WT_REQUIRE(crt.sessions.size() == 1);
    WT_CHECK_EQ(crt.sessions[0].ssh.port, 2222);
}

WT_TEST(import_survives_garbage) {
    for (const std::string& text : {std::string(), std::string("\xFF\xFE\x01"), std::string("[Bookmarks\n=##\n=#1#%%%#\nx=#1#0\n"),
                                   std::string("Host\nHost \"\nInclude\nPort\n"), std::string("[\\Sessions\\]\n\"\"=\n\"a\"=\"\n")}) {
        importSshConfig(text);
        importPuttyRegistry(text);
        importPuttyFile("%", text);
        importMobaXterm(text);
        importXshell("x", text);
        importSecureCrt("x", text);
    }
}

WT_TEST(session_profiles_keep_connection_options) {
    SessionProfile p;
    p.id = "x";
    p.name = "x";
    p.kind = SessionKind::Ssh;
    p.ssh.host = "h";
    p.ssh.shareConnection = false;
    p.ssh.proxy.kind = ProxyKind::Command;
    p.ssh.proxy.command = "nc %h %p";
    p.loginCommands = "cd /srv\nls";
    p.openOnStart = true;
    auto back = SessionProfile::fromJson(p.toJson());
    WT_REQUIRE(back.has_value());
    WT_CHECK(*back == p);
    SessionProfile e;
    e.id = "y";
    e.name = "y";
    e.kind = SessionKind::External;
    e.external = {ExternalProtocol::Vnc, "screen", 5901, "me"};
    back = SessionProfile::fromJson(e.toJson());
    WT_REQUIRE(back.has_value());
    WT_CHECK(*back == e);
    SessionStore store;
    WT_CHECK(store.validate(e).empty());
    e.external.host = "-oProxyCommand=x"; // must not become an option of the client
    WT_CHECK(!store.validate(e).empty());
}
