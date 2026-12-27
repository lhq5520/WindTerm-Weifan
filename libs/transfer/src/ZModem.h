#pragma once

#include "Files.h"

#include "wt/transfer/Transfer.h"

#include <array>

namespace wt::transfer {

// Frames, escaping and checksums common to both directions.
class ZModemBase : public Transfer {
public:
    std::size_t receive(std::string_view data) override;
    void timeout() override;
    void cancel() override;

protected:
    enum Frame : std::uint8_t {
        kRqInit, kRInit, kSInit, kAck, kFile, kSkip, kNak, kAbort, kFin, kRPos, kData, kEof, kFErr, kCrc, kChallenge,
        kCompl, kCan, kFreeCount, kCommand
    };
    struct Header {
        std::uint8_t type = 0;
        std::array<std::uint8_t, 4> bytes{};
        std::uint32_t position() const {
            return bytes[0] | static_cast<std::uint32_t>(bytes[1]) << 8 | static_cast<std::uint32_t>(bytes[2]) << 16 |
                   static_cast<std::uint32_t>(bytes[3]) << 24;
        }
    };

    ZModemBase(const Options& options, Callbacks callbacks);

    virtual void onHeader(const Header& header) = 0;
    // A data subpacket with its end mark ('h' last, no reply; 'i' more follows; 'j' acknowledge;
    // 'k' last, acknowledge). `ok` is false for checksum errors.
    virtual void onData(std::string_view data, char end, bool ok) = 0;
    virtual void repeat() = 0; // ask again after a timeout

    void sendHexHeader(std::uint8_t type, std::uint32_t value);
    void sendBinaryHeader(std::uint8_t type, std::uint32_t value);
    void appendSubpacket(std::string& out, std::string_view data, char end) const;
    void expectData() { m_state = State::Data; m_packet.clear(); m_dataCrc32 = m_header32; }
    void ignoreData() { m_state = State::Idle; }

    bool m_crc32 = false; // for what we send
    bool m_escapeControls = false;

private:
    enum class State { Idle, Pad, Format, Hex, Binary, Data, DataCrc };

    void appendEscaped(std::string& out, char c) const;
    void headerDone(bool ok);
    void step(char c);

    State m_state = State::Idle;
    bool m_escaped = false; // the previous byte was ZDLE
    int m_cancelCount = 0;
    int m_timeouts = 0;
    bool m_header32 = false;
    bool m_dataCrc32 = false;
    std::string m_packet; // header or subpacket being read
    char m_dataEnd = 0;
    std::string m_checksum;
};

class ZModemReceiver : public ZModemBase {
public:
    ZModemReceiver(const Options& options, Callbacks callbacks) : ZModemBase(options, std::move(callbacks)), m_directory(options.directory) {}
    void start() override;

private:
    enum class Expect { Nothing, FileInfo, Attention, FileData, Ignored };
    void onHeader(const Header& header) override;
    void onData(std::string_view data, char end, bool ok) override;
    void repeat() override;
    void sendInit();

    std::string m_directory;
    TargetFile m_file;
    Expect m_expect = Expect::Nothing;
    int m_errors = 0;
};

class ZModemSender : public ZModemBase {
public:
    ZModemSender(const Options& options, Callbacks callbacks);
    void start() override;

private:
    enum class Phase { Init, FileOffered, Sending, EndOfFile, Finishing };
    void onHeader(const Header& header) override;
    void onData(std::string_view, char, bool) override {}
    void repeat() override;
    void offerFile();
    void nextFile(bool sent);
    void beginData(std::uint64_t offset);
    void pump();

    std::vector<std::string> m_paths;
    std::size_t m_index = 0;
    std::unique_ptr<SourceFile> m_file;
    Phase m_phase = Phase::Init;
    std::uint64_t m_offset = 0;      // next byte to send
    std::uint64_t m_acknowledged = 0;
    std::uint64_t m_lastMark = 0;    // where an acknowledgement was last requested
    std::uint32_t m_bufferSize = 0;  // the receiver's; 0: it can keep up with a stream
    bool m_inFrame = false;
    int m_errors = 0;
};

} // namespace wt::transfer
