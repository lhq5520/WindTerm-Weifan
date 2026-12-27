#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace wt::transfer {

enum class Protocol { ZModem, YModem, XModem, XModem1K };
enum class Direction { Send, Receive };

struct Progress {
    std::string file;          // name of the current file
    std::uint64_t done = 0;    // bytes of the current file
    std::uint64_t size = 0;    // 0: unknown
    int filesDone = 0;
    int files = 0;             // 0: unknown (receiving)
};

struct Options {
    Protocol protocol = Protocol::ZModem;
    Direction direction = Direction::Receive;
    std::vector<std::string> files; // to send
    std::string directory;          // where received files go
    std::string receiveName;        // XMODEM does not transmit a name
    // For connections that treat control characters specially (ZMODEM only).
    bool escapeControls = false;
};

// One transfer. Feed it what the other side sends; it writes through `send`. Not thread-safe.
class Transfer {
public:
    struct Callbacks {
        std::function<void(std::string_view)> send;
        std::function<void()> progress;
    };

    static std::unique_ptr<Transfer> create(const Options& options, Callbacks callbacks);
    virtual ~Transfer() = default;

    virtual void start() = 0;
    // Returns how many bytes belonged to the transfer: fewer than given once it has ended.
    virtual std::size_t receive(std::string_view data) = 0;
    // Call when timeoutMs() (ask again after every call) passed without data: asks the other side
    // again, gives up after some attempts, or goes on after a deliberate pause.
    virtual void timeout() = 0;
    virtual int timeoutMs() const { return 10000; }
    // Tells the other side to stop.
    virtual void cancel() = 0;

    bool finished() const { return m_finished; }
    // Empty after a successful end.
    const std::string& error() const { return m_error; }
    const Progress& progress() const { return m_progress; }
    // Paths of the files that were completely received or sent.
    const std::vector<std::string>& completedFiles() const { return m_completed; }

protected:
    explicit Transfer(Callbacks callbacks) : m_callbacks(std::move(callbacks)) {}
    void send(std::string_view data) { m_callbacks.send(data); }
    void reportProgress() {
        if (m_callbacks.progress) {
            m_callbacks.progress();
        }
    }
    void finish(std::string error = {}) {
        if (!m_finished) {
            m_finished = true;
            m_error = std::move(error);
        }
    }

    Progress m_progress;
    std::vector<std::string> m_completed;

private:
    Callbacks m_callbacks;
    bool m_finished = false;
    std::string m_error;
};

// Finds the start of a ZMODEM transfer in terminal output: `sz` (the other side sends) or `rz` (it
// waits for files).
class ZModemDetector {
public:
    enum class Result { None, RemoteSends, RemoteReceives };
    // Returns what starts in `data`; `offset` is then where the rest of the output ends and the
    // transfer begins (0 if it began in an earlier call).
    Result feed(std::string_view data, std::size_t& offset);
    void reset() { m_matched = 0; }

private:
    std::size_t m_matched = 0;
};

} // namespace wt::transfer
