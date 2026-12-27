#include "ZModem.h"

#include "Crc.h"

#include <algorithm>

namespace wt::transfer {

namespace {

constexpr char kPad = '*';
constexpr char kDle = 0x18; // also CAN
constexpr char kBinary16 = 'A';
constexpr char kHexFormat = 'B';
constexpr char kBinary32 = 'C';
constexpr char kXOn = 0x11;
constexpr char kXOff = 0x13;

// Capabilities in ZF0 of ZRINIT: full duplex, overlapped I/O, 32-bit checksums.
constexpr std::uint8_t kCanFullDuplex = 0x01;
constexpr std::uint8_t kCanOverlapIo = 0x02;
constexpr std::uint8_t kCanCrc32 = 0x20;
constexpr std::uint8_t kEscapeControls = 0x40;

constexpr std::size_t kBlock = 1024;             // the largest subpacket every receiver takes
constexpr std::size_t kMaxPacket = 16 * 1024;    // some senders use larger ones
constexpr std::uint64_t kAckInterval = 64 * 1024;
constexpr std::uint64_t kWindow = 1024 * 1024;   // unacknowledged data in flight
constexpr int kMaxErrors = 40;
constexpr int kMaxTimeouts = 6;

constexpr std::uint32_t flags(std::uint8_t zf0) {
    return static_cast<std::uint32_t>(zf0) << 24;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::array<char, 5> headerBytes(std::uint8_t type, std::uint32_t value) {
    return {static_cast<char>(type), static_cast<char>(value & 0xFFu), static_cast<char>((value >> 8) & 0xFFu),
            static_cast<char>((value >> 16) & 0xFFu), static_cast<char>((value >> 24) & 0xFFu)};
}

std::string crcBytes(bool wide, std::string_view a, std::string_view b) {
    std::string out;
    if (wide) {
        const std::uint32_t crc = ~crc32Update(crc32Update(0xFFFFFFFFu, a), b);
        for (int shift = 0; shift < 32; shift += 8) {
            out += static_cast<char>((crc >> shift) & 0xFFu);
        }
    } else {
        const std::uint16_t crc = crc16(b, crc16(a));
        out += static_cast<char>(crc >> 8);
        out += static_cast<char>(crc & 0xFFu);
    }
    return out;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Framing

ZModemBase::ZModemBase(const Options& options, Callbacks callbacks)
    : Transfer(std::move(callbacks)), m_escapeControls(options.escapeControls) {}

void ZModemBase::sendHexHeader(std::uint8_t type, std::uint32_t value) {
    const auto bytes = headerBytes(type, value);
    const std::string_view view(bytes.data(), bytes.size());
    std::string out{kPad, kPad, kDle, kHexFormat};
    for (const std::string& part : {std::string(view), crcBytes(false, view, {})}) {
        for (const char c : part) {
            constexpr char kDigits[] = "0123456789abcdef";
            out += kDigits[(static_cast<unsigned char>(c) >> 4) & 0xF];
            out += kDigits[static_cast<unsigned char>(c) & 0xF];
        }
    }
    out += "\r\n";
    if (type != kAck && type != kFin) {
        out += kXOn;
    }
    send(out);
}

void ZModemBase::appendEscaped(std::string& out, char c) const {
    const auto byte = static_cast<unsigned char>(c);
    // Control characters some link might act on; CR because of Telnet and "CR ~ ." style escapes.
    const bool special = c == kDle || (byte & 0x7F) == 0x10 || (byte & 0x7F) == 0x11 || (byte & 0x7F) == 0x13 ||
                         (byte & 0x7F) == 0x0D || (m_escapeControls && (byte & 0x60) == 0);
    if (special) {
        out += kDle;
        out += static_cast<char>(byte ^ 0x40);
    } else {
        out += c;
    }
}

void ZModemBase::sendBinaryHeader(std::uint8_t type, std::uint32_t value) {
    const auto bytes = headerBytes(type, value);
    const std::string_view view(bytes.data(), bytes.size());
    std::string out{kPad, kDle, m_crc32 ? kBinary32 : kBinary16};
    for (const char c : view) {
        appendEscaped(out, c);
    }
    for (const char c : crcBytes(m_crc32, view, {})) {
        appendEscaped(out, c);
    }
    send(out);
}

void ZModemBase::appendSubpacket(std::string& out, std::string_view data, char end) const {
    for (const char c : data) {
        appendEscaped(out, c);
    }
    out += kDle;
    out += end;
    for (const char c : crcBytes(m_crc32, data, {&end, 1})) {
        appendEscaped(out, c);
    }
    if (end == 'k') {
        out += kXOn;
    }
}

std::size_t ZModemBase::receive(std::string_view data) {
    m_timeouts = 0;
    std::size_t i = 0;
    while (i < data.size() && !finished()) {
        // Plain runs inside a subpacket are copied in one go.
        if (m_state == State::Data && !m_escaped) {
            std::size_t run = i;
            while (run < data.size() && data[run] != kDle && (data[run] & 0x7F) != kXOn && (data[run] & 0x7F) != kXOff) {
                ++run;
            }
            if (run > i) {
                m_cancelCount = 0;
                m_packet.append(data.substr(i, run - i));
                if (m_packet.size() > kMaxPacket) {
                    m_state = State::Idle;
                    onData({}, 'h', false);
                }
                i = run;
                continue;
            }
        }
        step(data[i++]);
    }
    return i;
}

void ZModemBase::step(char c) {
    if (c == kDle) {
        if (++m_cancelCount >= 5) {
            finish("cancelled by the other side");
            return;
        }
    } else {
        m_cancelCount = 0;
    }
    if (m_state != State::Idle && m_state != State::Pad && ((c & 0x7F) == kXOn || (c & 0x7F) == kXOff)) {
        return; // flow control is never part of the data
    }
    switch (m_state) {
    case State::Idle:
        if (c == kPad) {
            m_state = State::Pad;
        }
        return;
    case State::Pad:
        if (c == kDle) {
            m_state = State::Format;
        } else if (c != kPad) {
            m_state = State::Idle;
        }
        return;
    case State::Format:
        m_packet.clear();
        m_escaped = false;
        m_header32 = c == kBinary32;
        m_state = c == kHexFormat ? State::Hex : c == kBinary16 || c == kBinary32 ? State::Binary : State::Idle;
        return;
    case State::Hex:
        if (hexValue(c) < 0) {
            m_state = State::Idle;
            return;
        }
        m_packet += c;
        if (m_packet.size() == 14) {
            std::string bytes;
            for (std::size_t i = 0; i < m_packet.size(); i += 2) {
                bytes += static_cast<char>(hexValue(m_packet[i]) << 4 | hexValue(m_packet[i + 1]));
            }
            m_packet = bytes;
            headerDone(true);
        }
        return;
    case State::Binary:
    case State::Data:
    case State::DataCrc: break;
    }

    // Escaped bytes from here on.
    if (!m_escaped) {
        if (c == kDle) {
            m_escaped = true;
            return;
        }
    } else {
        if (c == kDle) { // more of them: maybe a cancel sequence
            return;
        }
        m_escaped = false;
        if (m_state == State::Data && c >= 'h' && c <= 'k') {
            m_dataEnd = c;
            m_checksum.clear();
            m_state = State::DataCrc;
            return;
        }
        if (c == 'l') {
            c = 0x7F;
        } else if (c == 'm') {
            c = static_cast<char>(0xFF);
        } else {
            c = static_cast<char>(c ^ 0x40);
        }
    }
    if (m_state == State::Binary) {
        m_packet += c;
        if (m_packet.size() == (m_header32 ? 9u : 7u)) {
            headerDone(true);
        }
    } else if (m_state == State::Data) {
        m_packet += c;
    } else {
        m_checksum += c;
        if (m_checksum.size() == (m_dataCrc32 ? 4u : 2u)) {
            const std::string packet = std::move(m_packet);
            m_packet.clear();
            const char end = m_dataEnd;
            const bool ok = m_checksum == crcBytes(m_dataCrc32, packet, {&end, 1});
            // After 'h' and 'k' a header follows. The handler may also decide to stop reading data.
            m_state = end == 'h' || end == 'k' ? State::Idle : State::Data;
            onData(packet, end, ok);
        }
    }
}

void ZModemBase::headerDone(bool ok) {
    m_state = State::Idle;
    const std::string_view packet = m_packet;
    ok = ok && packet.substr(5) == crcBytes(m_header32, packet.substr(0, 5), {});
    if (!ok) {
        return; // the timeout or the other side's repetition gets us going again
    }
    Header header;
    header.type = static_cast<std::uint8_t>(packet[0]);
    for (std::size_t i = 0; i < 4; ++i) {
        header.bytes[i] = static_cast<std::uint8_t>(packet[i + 1]);
    }
    m_packet.clear();
    onHeader(header);
}

void ZModemBase::timeout() {
    if (finished()) {
        return;
    }
    if (++m_timeouts > kMaxTimeouts) {
        cancel();
        return;
    }
    repeat();
}

void ZModemBase::cancel() {
    if (finished()) {
        return;
    }
    // The backspaces remove the cancel characters from a shell's command line.
    send(std::string(8, kDle) + std::string(8, '\b'));
    finish(m_timeouts > kMaxTimeouts ? "the other side does not answer" : "cancelled");
}

// ---------------------------------------------------------------------------------------------
// Receiving

void ZModemReceiver::start() {
    sendInit();
}

void ZModemReceiver::sendInit() {
    sendHexHeader(kRInit, flags(static_cast<std::uint8_t>(kCanFullDuplex | kCanOverlapIo | kCanCrc32 |
                                                          (m_escapeControls ? kEscapeControls : 0))));
}

void ZModemReceiver::repeat() {
    if (m_file.isOpen()) {
        sendHexHeader(kRPos, static_cast<std::uint32_t>(m_file.written()));
    } else {
        sendInit();
    }
}

void ZModemReceiver::onHeader(const Header& header) {
    switch (header.type) {
    case kRqInit:
        if (!m_file.isOpen()) {
            sendInit();
        }
        break;
    case kSInit:
        m_escapeControls = m_escapeControls || (header.bytes[3] & kEscapeControls) != 0;
        m_expect = Expect::Attention;
        expectData();
        break;
    case kFile:
        m_expect = Expect::FileInfo;
        expectData();
        break;
    case kData:
        if (m_file.isOpen() && header.position() == static_cast<std::uint32_t>(m_file.written())) {
            m_expect = Expect::FileData;
            expectData();
        } else if (m_file.isOpen()) {
            m_expect = Expect::Ignored;
            sendHexHeader(kRPos, static_cast<std::uint32_t>(m_file.written()));
        }
        break;
    case kEof:
        // A position that does not match belongs to data that is being sent again.
        if (m_file.isOpen() && header.position() == static_cast<std::uint32_t>(m_file.written())) {
            const auto path = m_file.complete();
            if (!path) {
                sendHexHeader(kFErr, 0);
                cancel();
                return;
            }
            m_completed.push_back(*path);
            ++m_progress.filesDone;
            reportProgress();
            sendInit();
        } else if (!m_file.isOpen()) {
            sendInit(); // our answer was lost
        }
        break;
    case kFin:
        sendHexHeader(kFin, 0);
        finish();
        break;
    case kFreeCount: sendHexHeader(kAck, 0xFFFFFFFFu); break;
    case kCommand: // running commands for the other side is out of the question
    case kChallenge: cancel(); break;
    case kAbort:
    case kFErr:
    case kCan: finish("the other side gave up"); break;
    case kNak: repeat(); break;
    default: break;
    }
}

void ZModemReceiver::onData(std::string_view data, char end, bool ok) {
    if (!ok) {
        ignoreData();
        if (++m_errors > kMaxErrors) {
            cancel();
        } else if (m_expect == Expect::FileData) {
            m_expect = Expect::Ignored;
            sendHexHeader(kRPos, static_cast<std::uint32_t>(m_file.written()));
        } else {
            sendHexHeader(kNak, 0);
        }
        return;
    }
    switch (m_expect) {
    case Expect::FileInfo: {
        const FileInfo info = parseFileInfo(data);
        std::string error;
        if (!m_file.open(m_directory, info, &error)) {
            cancel();
            return;
        }
        m_progress.file = safeFileName(info.name);
        m_progress.size = info.size;
        m_progress.done = 0;
        m_expect = Expect::Nothing;
        reportProgress();
        sendHexHeader(kRPos, 0);
        return;
    }
    case Expect::Attention: sendHexHeader(kAck, 1); return;
    case Expect::FileData:
        if (!m_file.write(data)) {
            sendHexHeader(kFErr, 0);
            cancel();
            return;
        }
        m_progress.done = m_file.written();
        reportProgress();
        if (end == 'j' || end == 'k') {
            sendHexHeader(kAck, static_cast<std::uint32_t>(m_file.written()));
        }
        return;
    case Expect::Nothing:
    case Expect::Ignored: ignoreData(); return;
    }
}

// ---------------------------------------------------------------------------------------------
// Sending

ZModemSender::ZModemSender(const Options& options, Callbacks callbacks)
    : ZModemBase(options, std::move(callbacks)), m_paths(options.files) {
    m_progress.files = static_cast<int>(m_paths.size());
}

void ZModemSender::start() {
    sendHexHeader(kRqInit, 0);
}

void ZModemSender::repeat() {
    switch (m_phase) {
    case Phase::Init: sendHexHeader(kRqInit, 0); break;
    case Phase::FileOffered: offerFile(); break;
    case Phase::Sending: beginData(m_acknowledged); break;
    case Phase::EndOfFile: sendBinaryHeader(kEof, static_cast<std::uint32_t>(m_file->info().size)); break;
    case Phase::Finishing: sendHexHeader(kFin, 0); break;
    }
}

void ZModemSender::offerFile() {
    while (!m_file && m_index < m_paths.size()) {
        auto file = std::make_unique<SourceFile>();
        std::string error;
        // Positions are 32 bits wide in this protocol.
        if (file->open(m_paths[m_index], &error) && file->info().size <= 0xFFFFFFFFull) {
            m_file = std::move(file);
        } else {
            cancel();
            return;
        }
    }
    if (!m_file) {
        m_phase = Phase::Finishing;
        sendHexHeader(kFin, 0);
        return;
    }
    m_phase = Phase::FileOffered;
    m_progress.file = m_file->info().name;
    m_progress.size = m_file->info().size;
    m_progress.done = 0;
    reportProgress();
    sendBinaryHeader(kFile, flags(1)); // binary: no newline conversion
    std::string out;
    appendSubpacket(out, formatFileInfo(m_file->info(), static_cast<int>(m_paths.size() - m_index), m_file->info().size), 'k');
    send(out);
}

void ZModemSender::nextFile(bool sent) {
    if (sent) {
        m_completed.push_back(m_paths[m_index]);
    }
    ++m_progress.filesDone;
    ++m_index;
    m_file.reset();
    offerFile();
}

void ZModemSender::beginData(std::uint64_t offset) {
    m_phase = Phase::Sending;
    m_offset = m_acknowledged = m_lastMark = offset;
    m_inFrame = false;
    pump();
}

void ZModemSender::pump() {
    const std::uint64_t size = m_file->info().size;
    std::string out;
    while (m_phase == Phase::Sending && m_offset - m_acknowledged < kWindow) {
        if (!m_inFrame) {
            if (!out.empty()) {
                send(out);
                out.clear();
            }
            sendBinaryHeader(kData, static_cast<std::uint32_t>(m_offset));
            m_inFrame = true;
        }
        const std::string_view block = m_file->read(m_offset, kBlock);
        if (m_file->failed()) {
            send(out);
            cancel();
            return;
        }
        m_offset += block.size();
        char end = 'i';
        if (m_offset >= size) {
            end = 'h';
        } else if (m_bufferSize != 0 && m_offset - m_lastMark + kBlock > m_bufferSize) {
            end = 'k'; // the receiver empties its buffer before it goes on
        } else if (m_offset - m_lastMark >= kAckInterval) {
            end = 'j';
        }
        appendSubpacket(out, block, end);
        if (end == 'j' || end == 'k') {
            m_lastMark = m_offset;
        }
        if (end == 'h') {
            send(out);
            out.clear();
            m_phase = Phase::EndOfFile;
            sendBinaryHeader(kEof, static_cast<std::uint32_t>(size));
        } else if (end == 'k') {
            m_inFrame = false;
            break;
        } else if (out.size() >= 64 * 1024) {
            send(out);
            out.clear();
        }
    }
    if (!out.empty()) {
        send(out);
    }
    m_progress.done = m_offset;
    reportProgress();
}

void ZModemSender::onHeader(const Header& header) {
    switch (header.type) {
    case kRInit:
        m_crc32 = (header.bytes[3] & kCanCrc32) != 0;
        m_escapeControls = m_escapeControls || (header.bytes[3] & kEscapeControls) != 0;
        m_bufferSize = header.bytes[0] | static_cast<std::uint32_t>(header.bytes[1]) << 8;
        if (m_phase == Phase::Init) {
            offerFile();
        } else if (m_phase == Phase::EndOfFile) {
            nextFile(true);
        }
        break;
    case kRPos:
        if (m_phase == Phase::FileOffered) {
            beginData(std::min<std::uint64_t>(header.position(), m_file->info().size));
        } else if (m_phase == Phase::Sending || m_phase == Phase::EndOfFile) {
            if (++m_errors > kMaxErrors) {
                cancel();
            } else {
                beginData(std::min<std::uint64_t>(header.position(), m_file->info().size));
            }
        }
        break;
    case kAck:
        if (m_phase == Phase::Sending) {
            const std::uint64_t position = header.position();
            if (position > m_acknowledged && position <= m_offset) {
                m_acknowledged = position;
            }
            pump();
        }
        break;
    case kSkip:
        if (m_phase == Phase::FileOffered || m_phase == Phase::Sending || m_phase == Phase::EndOfFile) {
            nextFile(false);
        }
        break;
    case kCrc:
        if (m_phase == Phase::FileOffered) { // "do I have this file already?"
            const std::uint64_t limit = header.position() != 0 ? header.position() : m_file->info().size;
            std::uint32_t crc = 0xFFFFFFFFu;
            for (std::uint64_t at = 0; at < limit;) {
                const std::string_view block =
                    m_file->read(at, static_cast<std::size_t>(std::min<std::uint64_t>(64 * 1024, limit - at)));
                if (block.empty()) {
                    break;
                }
                crc = crc32Update(crc, block);
                at += block.size();
            }
            sendHexHeader(kCrc, ~crc);
        }
        break;
    case kNak:
        if (++m_errors > kMaxErrors) {
            cancel();
        } else {
            repeat();
        }
        break;
    case kFin:
        if (m_phase == Phase::Finishing) {
            send("OO"); // over and out
            finish();
        } else {
            finish("the other side ended the transfer");
        }
        break;
    case kAbort:
    case kFErr:
    case kCan: finish("the other side gave up"); break;
    default: break;
    }
}

} // namespace wt::transfer
