#include "XYModem.h"

#include "Crc.h"

#include <algorithm>

namespace wt::transfer {

namespace {

constexpr char kSoh = 0x01;
constexpr char kStx = 0x02;
constexpr char kEot = 0x04;
constexpr char kAck = 0x06;
constexpr char kNak = 0x15;
constexpr char kCan = 0x18;
constexpr char kSub = 0x1A;
constexpr int kMaxAttempts = 12;

std::uint8_t checksum(std::string_view data) {
    unsigned sum = 0;
    for (const char c : data) {
        sum += static_cast<unsigned char>(c);
    }
    return static_cast<std::uint8_t>(sum & 0xFFu);
}

const std::string kCancelSequence = std::string(8, kCan) + std::string(8, '\b');

} // namespace

// ---------------------------------------------------------------------------------------------
// Receiving

XYModemReceiver::XYModemReceiver(const Options& options, Callbacks callbacks)
    : Transfer(std::move(callbacks)),
      m_ymodem(options.protocol == Protocol::YModem),
      m_directory(options.directory),
      m_name(options.receiveName.empty() ? "xmodem.bin" : options.receiveName),
      m_awaitName(m_ymodem),
      m_expected(m_ymodem ? 0 : 1) {}

void XYModemReceiver::start() {
    if (!m_ymodem) {
        m_info.name = m_name;
        std::string error;
        if (!m_file.open(m_directory, m_info, &error)) {
            send(kCancelSequence);
            finish(error);
            return;
        }
        m_progress.file = safeFileName(m_name);
    }
    request();
}

void XYModemReceiver::request() {
    // 'C' asks for CRC blocks; very old senders only know checksums.
    const char c = m_useCrc ? 'C' : kNak;
    send({&c, 1});
}

void XYModemReceiver::reject() {
    m_blockSize = 0;
    m_block.clear();
    if (++m_attempts > kMaxAttempts) {
        cancel();
    } else {
        send({&kNak, 1});
    }
}

void XYModemReceiver::timeout() {
    if (finished()) {
        return;
    }
    if (m_started) {
        reject();
        return;
    }
    if (++m_attempts > kMaxAttempts) {
        cancel();
        return;
    }
    if (!m_ymodem && m_attempts == 4) {
        m_useCrc = false;
    }
    m_blockSize = 0;
    m_block.clear();
    request();
}

void XYModemReceiver::cancel() {
    if (!finished()) {
        send(kCancelSequence);
        finish(m_attempts > kMaxAttempts ? "the other side does not answer" : "cancelled");
    }
}

std::size_t XYModemReceiver::receive(std::string_view data) {
    std::size_t i = 0;
    while (i < data.size() && !finished()) {
        if (m_blockSize == 0) {
            const char c = data[i++];
            m_cancelCount = c == kCan ? m_cancelCount + 1 : 0;
            if (m_cancelCount >= 2) {
                finish("cancelled by the other side");
            } else if (c == kSoh || c == kStx) {
                m_blockSize = 2 + (c == kSoh ? 128u : 1024u) + (m_useCrc ? 2u : 1u);
                m_block.clear();
            } else if (c == kEot) {
                onEnd();
            }
            continue;
        }
        const std::size_t take = std::min(m_blockSize - m_block.size(), data.size() - i);
        m_block.append(data.substr(i, take));
        i += take;
        if (m_block.size() == m_blockSize) {
            onBlock();
        }
    }
    return i;
}

void XYModemReceiver::onBlock() {
    const std::string block = std::move(m_block);
    m_block.clear();
    const std::size_t trailer = m_useCrc ? 2 : 1;
    const std::string_view data = std::string_view(block).substr(2, block.size() - 2 - trailer);
    const auto number = static_cast<std::uint8_t>(block[0]);
    const auto byteAt = [&](std::size_t at) { return static_cast<std::uint8_t>(block[at]); };
    bool ok = (number ^ byteAt(1)) == 0xFF;
    if (m_useCrc) {
        const std::uint16_t crc = crc16(data);
        ok = ok && byteAt(block.size() - 2) == (crc >> 8) && byteAt(block.size() - 1) == (crc & 0xFF);
    } else {
        ok = ok && byteAt(block.size() - 1) == checksum(data);
    }
    if (!ok) {
        reject();
        return;
    }
    m_blockSize = 0;
    m_attempts = 0;
    if (number == static_cast<std::uint8_t>(m_expected - 1) && (m_started || m_expected == 1)) {
        send({&kAck, 1}); // our answer was lost: the same block again
        return;
    }
    if (number != m_expected) {
        cancel();
        return;
    }
    if (m_awaitName) {
        if (data.front() == '\0') { // no more files
            send({&kAck, 1});
            finish();
            return;
        }
        m_info = parseFileInfo(data);
        std::string error;
        if (!m_file.open(m_directory, m_info, &error)) {
            send(kCancelSequence);
            finish(error);
            return;
        }
        m_progress.file = safeFileName(m_info.name);
        m_progress.size = m_info.size;
        m_progress.done = 0;
        m_awaitName = false;
        m_expected = 1;
        send({&kAck, 1});
        request();
        reportProgress();
        return;
    }
    m_started = true;
    std::string_view content = data;
    if (m_info.sizeKnown) { // the last block is filled up
        content = content.substr(0, static_cast<std::size_t>(std::min<std::uint64_t>(content.size(), m_info.size - m_file.written())));
    }
    if (!m_file.write(content)) {
        send(kCancelSequence);
        finish("the file could not be written");
        return;
    }
    ++m_expected;
    m_progress.done = m_file.written();
    reportProgress();
    send({&kAck, 1});
}

void XYModemReceiver::onEnd() {
    if (m_awaitName) {
        send({&kAck, 1}); // repeated because our answer was lost
        return;
    }
    if (const auto path = m_file.complete()) {
        m_completed.push_back(*path);
    } else {
        send(kCancelSequence);
        finish("the file could not be written");
        return;
    }
    ++m_progress.filesDone;
    reportProgress();
    send({&kAck, 1});
    if (!m_ymodem) {
        finish();
        return;
    }
    m_awaitName = true;
    m_started = false;
    m_expected = 0;
    m_attempts = 0;
    request();
}

// ---------------------------------------------------------------------------------------------
// Sending

XYModemSender::XYModemSender(const Options& options, Callbacks callbacks)
    : Transfer(std::move(callbacks)),
      m_ymodem(options.protocol == Protocol::YModem),
      m_longBlocks(options.protocol != Protocol::XModem),
      m_paths(options.files) {
    if (!m_ymodem && m_paths.size() > 1) {
        m_paths.resize(1);
    }
    m_progress.files = static_cast<int>(m_paths.size());
}

bool XYModemSender::openFile() {
    if (m_index >= m_paths.size()) {
        send(kCancelSequence);
        finish("no file to send");
        return false;
    }
    m_file = std::make_unique<SourceFile>();
    std::string error;
    if (!m_file->open(m_paths[m_index], &error)) {
        send(kCancelSequence);
        finish(error);
        return false;
    }
    m_progress.file = m_file->info().name;
    m_progress.size = m_file->info().size;
    m_progress.done = 0;
    m_number = 1;
    m_offset = 0;
    m_blockBytes = 0;
    reportProgress();
    return true;
}

void XYModemSender::sendBlock(std::uint8_t number, std::string_view data, std::size_t size, char fill) {
    std::string payload(data);
    payload.resize(size, fill);
    m_last = size == 1024 ? kStx : kSoh;
    m_last += static_cast<char>(number);
    m_last += static_cast<char>(~number);
    m_last += payload;
    if (m_useCrc) {
        const std::uint16_t crc = crc16(payload);
        m_last += static_cast<char>(crc >> 8);
        m_last += static_cast<char>(crc & 0xFF);
    } else {
        m_last += static_cast<char>(checksum(payload));
    }
    send(m_last);
}

void XYModemSender::sendHeader() {
    if (m_index >= m_paths.size()) {
        m_phase = Phase::LastHeader;
        sendBlock(0, {}, 128, '\0');
        return;
    }
    if (!openFile()) {
        return;
    }
    m_phase = Phase::Header;
    const std::string info =
        formatFileInfo(m_file->info(), static_cast<int>(m_paths.size() - m_index), m_file->info().size);
    sendBlock(0, info, info.size() > 128 ? 1024 : 128, '\0');
}

void XYModemSender::sendData() {
    m_phase = Phase::Data;
    const std::uint64_t left = m_file->info().size - m_offset;
    if (left == 0) {
        // Some receivers discard what arrives right after their answer. A lost block would be
        // asked for again, a lost end mark is not: leave them a moment.
        m_phase = Phase::Settle;
        return;
    }
    // Short rests go in short blocks, which saves filling.
    const std::size_t size = m_longBlocks && left > 128 * 7 ? 1024 : 128;
    const std::string_view data = m_file->read(m_offset, size);
    if (m_file->failed()) {
        send(kCancelSequence);
        finish("the file could not be read");
        return;
    }
    m_blockBytes = data.size();
    sendBlock(m_number, data, size, kSub);
}

void XYModemSender::advance() { // the other side acknowledged what we sent last
    m_attempts = 0;
    switch (m_phase) {
    case Phase::Header: m_phase = Phase::WaitData; break;
    case Phase::Data:
        m_offset += m_blockBytes;
        ++m_number;
        m_progress.done = m_offset;
        reportProgress();
        sendData();
        break;
    case Phase::End:
        m_completed.push_back(m_paths[m_index]);
        ++m_index;
        ++m_progress.filesDone;
        reportProgress();
        if (m_ymodem) {
            m_phase = Phase::WaitStart; // the receiver asks for the next header
        } else {
            finish();
        }
        break;
    case Phase::LastHeader: finish(); break;
    case Phase::WaitStart:
    case Phase::WaitData:
    case Phase::Settle: break;
    }
}

void XYModemSender::repeat() {
    if (++m_attempts > kMaxAttempts) {
        cancel();
    } else if (!m_last.empty()) {
        send(m_last);
    }
}

std::size_t XYModemSender::receive(std::string_view data) {
    std::size_t i = 0;
    while (i < data.size() && !finished()) {
        const char c = data[i++];
        m_cancelCount = c == kCan ? m_cancelCount + 1 : 0;
        if (m_cancelCount >= 2) {
            finish("cancelled by the other side");
        } else if (c == kAck) {
            advance();
        } else if (c == 'C' || c == kNak) {
            if (m_phase == Phase::WaitStart) {
                m_useCrc = c == 'C';
                if (m_ymodem) {
                    sendHeader();
                } else if (openFile()) {
                    sendData();
                }
            } else if (m_phase == Phase::WaitData) {
                sendData();
            } else if (c == kNak && m_phase == Phase::End && ++m_attempts <= kMaxAttempts) {
                m_phase = Phase::Settle;
            } else if (c == kNak && m_phase != Phase::Settle) {
                repeat();
            }
            // More 'C's were sent before our first block arrived.
        }
    }
    return i;
}

int XYModemSender::timeoutMs() const {
    return m_phase == Phase::Settle ? 100 : m_phase == Phase::WaitStart ? 60000 : 15000;
}

void XYModemSender::timeout() {
    if (finished()) {
        return;
    }
    if (m_phase == Phase::Settle) {
        m_phase = Phase::End;
        m_last = kEot;
        send(m_last);
        return;
    }
    if (m_phase == Phase::WaitStart || m_phase == Phase::WaitData) {
        m_attempts = kMaxAttempts + 1;
        cancel();
    } else {
        repeat();
    }
}

void XYModemSender::cancel() {
    if (!finished()) {
        send(kCancelSequence);
        finish(m_attempts > kMaxAttempts ? "the other side does not answer" : "cancelled");
    }
}

} // namespace wt::transfer
