#include "wt/ssh/SshShell.h"

#include "Forwarding.h"
#include "Libssh2Init.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <poll.h>
#endif

namespace wt::ssh {

namespace {
// Opening another channel is done in blocking mode; the server gets this long to answer.
constexpr long kOpenTimeoutMs = 10000;
} // namespace

struct SshShell::Channel {
    LIBSSH2_CHANNEL* handle = nullptr; // service thread only (once it runs)
    ShellOptions options;
    Callbacks callbacks;
    std::string writing; // service thread only

    // Guarded by Service::mutex.
    std::string pendingWrite;
    bool resizePending = false;
    int rows = 0, columns = 0, pixelWidth = 0, pixelHeight = 0;
    bool closeRequested = false;
    bool released = false; // the service thread let go of it
    bool opened = false;
    bool failed = false;
    int closedStatus = -1;
    std::string closedError;
    std::atomic<bool> finished{false};
};

struct SshShell::Service {
    struct Command {
        bool add = true;
        int id = 0;
        PortForward forward;
    };

    std::shared_ptr<SshConnection> connection;
    SshConnection::ShellExtras extras;
    std::unique_ptr<detail::ForwardingEngine> engine;
    net::Socket wakeRead;                    // the I/O thread polls this
    std::shared_ptr<net::Socket> wakeWrite;  // other threads (and connect helpers) poke this
    std::thread thread;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::shared_ptr<Channel>> channels; // service thread only
    std::vector<std::shared_ptr<Channel>> waiting;  // guarded: to be opened
    std::vector<Command> commands;
    std::atomic<int> nextForwardId{1};
    std::atomic<bool> stop{false};
    std::atomic<bool> ended{false}; // the thread has left its loop: no more channels
    int users = 0;                  // guarded: shells that were not closed yet

    ~Service() { shutdown(); }

    void wake() {
        // Never block: if the pipe is full a wake-up is already pending.
        wakeWrite->trySend("x");
    }

    void finish(Channel& channel, int exitStatus, const std::string& error) {
        {
            std::lock_guard lock(mutex);
            if (channel.finished || channel.closeRequested) {
                return;
            }
            channel.closedStatus = exitStatus;
            channel.closedError = error;
        }
        channel.finished = true;
        if (channel.callbacks.onClosed) {
            channel.callbacks.onClosed(exitStatus, error);
        }
    }

    void finishAll(const std::string& error) {
        for (const auto& channel : channels) {
            finish(*channel, -1, error);
        }
    }

    // Reads all available output. False (with `error`) when the connection failed.
    bool readChannels(char* buffer, std::size_t size, bool& progress, std::string& error) {
        // Reading one stream can pull packets of the others (stderr, other shells, forwarded
        // channels) into libssh2's queues, so repeat until a full pass makes no progress.
        for (bool more = true; more;) {
            more = false;
            for (const auto& channel : channels) {
                if (channel->finished) {
                    continue;
                }
                for (int stream : {0, SSH_EXTENDED_DATA_STDERR}) {
                    for (;;) {
                        const auto n = libssh2_channel_read_ex(channel->handle, stream, buffer, size);
                        if (n > 0) {
                            more = true;
                            progress = true;
                            // (A command's error output is not part of its result.)
                            if (channel->callbacks.onData && (stream == 0 || channel->options.pty)) {
                                channel->callbacks.onData(std::string_view(buffer, static_cast<std::size_t>(n)));
                            }
                            continue;
                        }
                        if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
                            error = "Connection lost: " + libssh2Error(connection->session());
                            return false;
                        }
                        break;
                    }
                }
            }
        }
        return true;
    }

    // The remote shell exited: collect its status.
    void collectExit(Channel& channel) {
        LIBSSH2_SESSION* session = connection->session();
        libssh2_session_set_blocking(session, 1);
        libssh2_session_set_timeout(session, 2000);
        libssh2_channel_close(channel.handle);
        libssh2_channel_wait_closed(channel.handle);
        const int status = libssh2_channel_get_exit_status(channel.handle);
        char* signal = nullptr;
        std::size_t signalLength = 0;
        libssh2_channel_get_exit_signal(channel.handle, &signal, &signalLength, nullptr, nullptr, nullptr, nullptr);
        const std::string reason = signal ? "terminated by signal " + std::string(signal, signalLength) : "";
        if (signal) {
            libssh2_free(session, signal);
        }
        libssh2_session_set_timeout(session, 0);
        libssh2_session_set_blocking(session, 0);
        finish(channel, signal ? 128 : status, reason);
    }

    void release(Channel& channel) {
        if (channel.handle) {
            LIBSSH2_SESSION* session = connection->session();
            libssh2_session_set_blocking(session, 1);
            libssh2_session_set_timeout(session, 1000);
            libssh2_channel_free(channel.handle);
            libssh2_session_set_timeout(session, 0);
            libssh2_session_set_blocking(session, 0);
            channel.handle = nullptr;
        }
        std::lock_guard lock(mutex);
        channel.released = true;
        changed.notify_all();
    }

    // Opens the next waiting channel; only while libssh2 is not in the middle of anything else.
    bool openWaiting() {
        std::shared_ptr<Channel> next;
        {
            std::lock_guard lock(mutex);
            if (waiting.empty()) {
                return false;
            }
        }
        LIBSSH2_SESSION* session = connection->session();
        if (engine->isOpening() || (libssh2_session_block_directions(session) & LIBSSH2_SESSION_BLOCK_OUTBOUND)) {
            return false;
        }
        {
            std::lock_guard lock(mutex);
            next = waiting.front();
            waiting.erase(waiting.begin());
        }
        std::string error;
        libssh2_session_set_blocking(session, 1);
        libssh2_session_set_timeout(session, kOpenTimeoutMs);
        LIBSSH2_CHANNEL* handle = connection->openShellChannel(next->options, &error);
        libssh2_session_set_timeout(session, 0);
        libssh2_session_set_blocking(session, 0);
        {
            std::lock_guard lock(mutex);
            next->handle = handle;
            next->opened = handle != nullptr;
            next->failed = handle == nullptr;
            next->released = handle == nullptr;
            next->closedError = error;
            changed.notify_all();
        }
        if (handle) {
            channels.push_back(std::move(next));
        }
        return true;
    }

    void run() {
        serve();
        ended = true;
        std::lock_guard lock(mutex);
        for (const auto& channel : waiting) {
            channel->failed = true;
            channel->closedError = "the connection was closed";
        }
        waiting.clear();
        changed.notify_all();
    }

    void serve() {
        LIBSSH2_SESSION* session = connection->session();
        char buffer[32768];
        std::vector<detail::PollRequest> requests;
        while (!stop) {
            std::vector<Command> todo;
            std::vector<std::shared_ptr<Channel>> closing;
            {
                std::lock_guard lock(mutex);
                for (const auto& channel : channels) {
                    channel->writing += channel->pendingWrite;
                    channel->pendingWrite.clear();
                    if (channel->closeRequested) {
                        closing.push_back(channel);
                    }
                }
                todo.swap(commands);
            }
            for (const auto& channel : closing) {
                std::erase(channels, channel);
                release(*channel);
            }
            for (const Command& command : todo) {
                if (command.add) {
                    engine->add(command.id, command.forward);
                } else {
                    engine->remove(command.id);
                }
            }
            bool progress = !todo.empty() || !closing.empty();
            bool blockedWriting = false;
            for (const auto& channel : channels) {
                if (channel->finished) {
                    continue;
                }
                // Outgoing keystrokes. (libssh2 wants the same call again after EAGAIN, so later
                // channels wait while one is blocked.)
                while (!channel->writing.empty() && !blockedWriting) {
                    const auto n = libssh2_channel_write(channel->handle, channel->writing.data(), channel->writing.size());
                    if (n == LIBSSH2_ERROR_EAGAIN || n == 0) {
                        blockedWriting = true;
                        break;
                    }
                    if (n < 0) {
                        finishAll("Connection lost: " + libssh2Error(session));
                        return;
                    }
                    channel->writing.erase(0, static_cast<std::size_t>(n));
                    progress = true;
                }
                // Window size changes.
                bool resize = false;
                int r = 0, c = 0, pw = 0, ph = 0;
                {
                    std::lock_guard lock(mutex);
                    resize = channel->resizePending;
                    r = channel->rows, c = channel->columns, pw = channel->pixelWidth, ph = channel->pixelHeight;
                }
                if (resize) {
                    const int rc = libssh2_channel_request_pty_size_ex(channel->handle, c, r, pw, ph);
                    if (rc != LIBSSH2_ERROR_EAGAIN) {
                        std::lock_guard lock(mutex);
                        if (channel->rows == r && channel->columns == c && channel->pixelWidth == pw &&
                            channel->pixelHeight == ph) {
                            channel->resizePending = false;
                        }
                    }
                }
            }
            std::string error;
            if (!readChannels(buffer, sizeof(buffer), progress, error)) {
                finishAll(error);
                return;
            }
            // Port forwards, agent and X11 channels.
            std::string fatal;
            progress |= engine->process(fatal);
            if (!fatal.empty()) {
                finishAll(fatal);
                return;
            }
            // Forwarded channels may have queued shell output while reading their own data.
            if (!readChannels(buffer, sizeof(buffer), progress, error)) {
                finishAll(error);
                return;
            }
            bool running = false;
            for (const auto& channel : channels) {
                if (!channel->finished && libssh2_channel_eof(channel->handle)) {
                    collectExit(*channel);
                    progress = true;
                }
                running = running || !channel->finished;
            }
            progress |= openWaiting();
            if (!running) {
                std::lock_guard lock(mutex);
                if (waiting.empty() && std::none_of(channels.begin(), channels.end(),
                                                    [](const auto& channel) { return !channel->finished; })) {
                    return; // nothing left to serve
                }
            }
            int nextKeepAlive = 0;
            if (libssh2_keepalive_send(session, &nextKeepAlive) != 0) {
                finishAll("Connection lost: " + libssh2Error(session));
                return;
            }
            if (progress) {
                continue; // more may be possible right away
            }
            const int timeoutMs = nextKeepAlive > 0 ? std::min(nextKeepAlive * 1000, 1000) : 1000;
            const int directions = libssh2_session_block_directions(session);
            const bool sessionWrite = blockedWriting || (directions & LIBSSH2_SESSION_BLOCK_OUTBOUND);
            requests.clear();
            engine->pollRequests(requests);
#ifdef _WIN32
            std::vector<WSAPOLLFD> fds;
            fds.push_back({static_cast<SOCKET>(connection->socket()),
                           static_cast<SHORT>(POLLRDNORM | (sessionWrite ? POLLWRNORM : 0)), 0});
            fds.push_back({static_cast<SOCKET>(wakeRead.native()), POLLRDNORM, 0});
            for (const auto& request : requests) {
                fds.push_back({static_cast<SOCKET>(request.fd),
                               static_cast<SHORT>((request.read ? POLLRDNORM : 0) | (request.write ? POLLWRNORM : 0)), 0});
            }
            WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeoutMs);
            const bool woken = fds[1].revents != 0;
#else
            std::vector<pollfd> fds;
            fds.push_back({connection->socket(), static_cast<short>(POLLIN | (sessionWrite ? POLLOUT : 0)), 0});
            fds.push_back({wakeRead.native(), POLLIN, 0});
            for (const auto& request : requests) {
                fds.push_back({request.fd, static_cast<short>((request.read ? POLLIN : 0) | (request.write ? POLLOUT : 0)), 0});
            }
            ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeoutMs);
            const bool woken = fds[1].revents != 0;
#endif
            if (woken) {
                char drain[256];
                std::size_t n = 0;
                wakeRead.receiveSome(drain, sizeof(drain), n);
            }
        }
    }

    // Ends the thread and frees every channel.
    void shutdown() {
        if (!thread.joinable()) {
            return;
        }
        stop = true;
        wake();
        thread.join();
        LIBSSH2_SESSION* session = connection->session();
        libssh2_session_set_blocking(session, 1);
        libssh2_session_set_timeout(session, 1000);
        if (engine) {
            engine->shutdown(); // keeps the final status for forwards()
        }
        for (const auto& channel : channels) {
            if (channel->handle) {
                libssh2_channel_free(channel->handle);
                channel->handle = nullptr;
            }
        }
        channels.clear();
    }
};

SshShell::SshShell(std::shared_ptr<Service> service, std::shared_ptr<Channel> channel)
    : m_service(std::move(service)), m_channel(std::move(channel)) {
    std::lock_guard lock(m_service->mutex);
    ++m_service->users;
}

std::unique_ptr<SshShell> SshShell::start(std::shared_ptr<SshConnection> connection, const ShellOptions& options,
                                          Callbacks callbacks, std::string* error) {
    auto service = std::make_shared<Service>();
    auto channel = std::make_shared<Channel>();
    channel->handle = connection->openShellChannel(options, error, &service->extras);
    if (!channel->handle) {
        return nullptr;
    }
    service->wakeWrite = std::make_shared<net::Socket>();
    if (auto status = net::socketPair(service->wakeRead, *service->wakeWrite); !status) {
        if (error) {
            *error = status.message();
        }
        libssh2_channel_free(channel->handle);
        return nullptr;
    }
    service->wakeRead.setNonBlocking(true);
    service->connection = std::move(connection);
    channel->options = options;
    channel->callbacks = std::move(callbacks);
    channel->opened = true;
    channel->rows = options.rows;
    channel->columns = options.columns;
    channel->pixelWidth = options.pixelWidth;
    channel->pixelHeight = options.pixelHeight;
    for (const std::string& warning : service->extras.warnings) {
        if (channel->callbacks.onNotice) {
            channel->callbacks.onNotice(warning);
        }
    }
    // Listening sockets are opened here (on the caller's thread) so the first status is known.
    std::shared_ptr<net::Socket> wake = service->wakeWrite;
    service->engine = std::make_unique<detail::ForwardingEngine>(*service->connection, options.forwarding,
                                                                 service->extras, channel->callbacks.onNotice,
                                                                 [wake] { wake->trySend("x"); });
    service->nextForwardId = static_cast<int>(options.forwarding.ports.size()) + 1;
    service->connection->setBlocking(false);
    service->channels.push_back(channel);
    Service* raw = service.get();
    service->thread = std::thread([raw] { raw->run(); });
    return std::unique_ptr<SshShell>(new SshShell(std::move(service), std::move(channel)));
}

std::unique_ptr<SshShell> SshShell::share(const SshShell& other, const ShellOptions& options, Callbacks callbacks,
                                          std::string* error) {
    const std::shared_ptr<Service> service = other.m_service;
    auto channel = std::make_shared<Channel>();
    channel->options = options;
    channel->options.forwarding = {};
    channel->callbacks = std::move(callbacks);
    channel->rows = options.rows;
    channel->columns = options.columns;
    channel->pixelWidth = options.pixelWidth;
    channel->pixelHeight = options.pixelHeight;
    auto fail = [error](const std::string& message) {
        if (error) {
            *error = message;
        }
        return nullptr;
    };
    // Counts as a user from now on, so that the connection stays while we wait.
    std::unique_ptr<SshShell> shell(new SshShell(service, channel));
    std::unique_lock lock(service->mutex);
    if (service->ended || service->stop) {
        return lock.unlock(), fail("the connection was closed");
    }
    service->waiting.push_back(channel);
    service->wake();
    service->changed.wait_for(lock, std::chrono::milliseconds(kOpenTimeoutMs + 5000),
                              [&] { return channel->opened || channel->failed || service->ended.load(); });
    if (!channel->opened) {
        std::erase(service->waiting, channel);
        channel->closeRequested = true;
        const std::string message = channel->closedError.empty() ? "the server did not answer" : channel->closedError;
        return lock.unlock(), fail(message);
    }
    lock.unlock();
    return shell;
}

SshShell::~SshShell() {
    close();
}

void SshShell::write(std::string_view data) {
    {
        std::lock_guard lock(m_service->mutex);
        m_channel->pendingWrite.append(data);
    }
    m_service->wake();
}

void SshShell::resize(int rows, int columns, int pixelWidth, int pixelHeight) {
    if (!m_channel->options.pty) {
        return;
    }
    {
        std::lock_guard lock(m_service->mutex);
        m_channel->rows = rows;
        m_channel->columns = columns;
        m_channel->pixelWidth = pixelWidth;
        m_channel->pixelHeight = pixelHeight;
        m_channel->resizePending = true;
    }
    m_service->wake();
}

void SshShell::close() {
    if (m_closed) {
        return;
    }
    m_closed = true;
    bool last = false;
    {
        std::unique_lock lock(m_service->mutex);
        m_channel->closeRequested = true;
        last = --m_service->users == 0;
        if (!last) {
            m_service->wake();
            // Callbacks have stopped once the service thread let go of the channel.
            m_service->changed.wait_for(lock, std::chrono::milliseconds(500),
                                        [this] { return m_channel->released || m_service->ended.load(); });
        }
    }
    if (last) {
        m_service->shutdown();
    }
}

std::shared_ptr<SshConnection> SshShell::connection() const {
    return m_service->connection;
}

bool SshShell::hasFinished() const {
    return m_channel->finished.load();
}

int SshShell::exitStatus() const {
    std::lock_guard lock(m_service->mutex);
    return m_channel->closedStatus;
}

std::string SshShell::closeError() const {
    std::lock_guard lock(m_service->mutex);
    return m_channel->closedError;
}

int SshShell::addForward(const PortForward& forward) {
    const int id = m_service->nextForwardId++;
    {
        std::lock_guard lock(m_service->mutex);
        m_service->commands.push_back({true, id, forward});
    }
    m_service->wake();
    return id;
}

void SshShell::removeForward(int id) {
    {
        std::lock_guard lock(m_service->mutex);
        m_service->commands.push_back({false, id, {}});
    }
    m_service->wake();
}

std::vector<ForwardStatus> SshShell::forwards() const {
    return m_service->engine ? m_service->engine->status() : std::vector<ForwardStatus>{};
}

bool SshShell::agentForwarding() const {
    return m_service->extras.agentForwarding;
}

bool SshShell::x11Forwarding() const {
    return m_service->extras.x11Forwarding;
}

} // namespace wt::ssh
