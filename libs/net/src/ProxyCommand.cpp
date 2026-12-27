#include "wt/net/Proxy.h"

#include <algorithm>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace wt::net {

namespace {

std::string shellQuote(const std::string& text) {
    const bool plain = !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
               c == '_' || c == ':' || c == '@';
    });
    if (plain && text.front() != '-') {
        return text;
    }
    std::string out = "'";
    for (const char c : text) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

} // namespace

std::string expandProxyCommand(const std::string& command, const std::string& host, std::uint16_t port,
                               const std::string& user) {
    std::string out;
    for (std::size_t i = 0; i < command.size(); ++i) {
        if (command[i] != '%' || i + 1 >= command.size()) {
            out += command[i];
            continue;
        }
        switch (command[++i]) {
        case 'h': out += shellQuote(host); break;
        case 'p': out += std::to_string(port); break;
        case 'r': out += shellQuote(user); break;
        case '%': out += '%'; break;
        default: out += {'%', command[i]}; break;
        }
    }
    return out;
}

#ifdef _WIN32

core::Status startProxyCommand(const std::string&, Socket&) {
    return core::Status::error("proxy commands are not available on Windows");
}

#else

core::Status startProxyCommand(const std::string& command, Socket& out) {
    Socket theirs;
    if (auto status = socketPair(out, theirs); !status) {
        return status;
    }
    // "exec" saves a shell; everything the child needs is prepared before the fork.
    const std::string script = "exec " + command;
    const char* const arguments[] = {"/bin/sh", "-c", script.c_str(), nullptr};
    const long descriptors = std::min(::sysconf(_SC_OPEN_MAX), 65536L);
    const pid_t child = ::fork();
    if (child < 0) {
        const int code = errno;
        out.close();
        return core::Status::error(std::string("cannot start the proxy command: ") + std::strerror(code), code);
    }
    if (child == 0) {
        // The command becomes a grandchild so that nobody has to wait for it.
        if (::fork() != 0) {
            ::_exit(0);
        }
        ::setsid(); // Ctrl+C in a terminal that started the application must not reach it
        ::dup2(theirs.native(), 0);
        ::dup2(theirs.native(), 1);
        for (int fd = 3; fd < descriptors; ++fd) {
            ::close(fd);
        }
        for (int signal : {SIGPIPE, SIGINT, SIGTERM, SIGCHLD, SIGHUP}) {
            ::signal(signal, SIG_DFL);
        }
        ::execv(arguments[0], const_cast<char* const*>(arguments));
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    return core::Status::ok();
}

#endif

} // namespace wt::net
