#pragma once

#include "Files.h"

#include "wt/transfer/Transfer.h"

namespace wt::transfer {

// XMODEM (one file without a name, 128 or 1024 byte blocks) and YMODEM (names, sizes, batches).
class XYModemReceiver : public Transfer {
public:
    XYModemReceiver(const Options& options, Callbacks callbacks);
    void start() override;
    std::size_t receive(std::string_view data) override;
    void timeout() override;
    int timeoutMs() const override { return m_started ? 10000 : 3000; }
    void cancel() override;

private:
    void onBlock();
    void onEnd();
    void request();
    void reject();

    bool m_ymodem;
    std::string m_directory;
    std::string m_name;
    TargetFile m_file;
    FileInfo m_info;
    bool m_started = false;   // data of the current file arrived
    bool m_useCrc = true;
    bool m_awaitName;         // YMODEM: block 0 comes next
    std::uint8_t m_expected;  // block number
    int m_attempts = 0;
    int m_cancelCount = 0;
    std::string m_block;
    std::size_t m_blockSize = 0; // of the block being read, with its frame; 0: between blocks
};

class XYModemSender : public Transfer {
public:
    XYModemSender(const Options& options, Callbacks callbacks);
    void start() override {}
    std::size_t receive(std::string_view data) override;
    void timeout() override;
    int timeoutMs() const override;
    void cancel() override;

private:
    enum class Phase { WaitStart, Header, WaitData, Data, Settle, End, LastHeader };
    void advance();
    void sendBlock(std::uint8_t number, std::string_view data, std::size_t size, char fill);
    void sendData();
    void sendHeader();
    void repeat();
    bool openFile();

    bool m_ymodem;
    bool m_longBlocks;
    std::vector<std::string> m_paths;
    std::size_t m_index = 0;
    std::unique_ptr<SourceFile> m_file;
    Phase m_phase = Phase::WaitStart;
    bool m_useCrc = true;
    std::uint8_t m_number = 1;
    std::uint64_t m_offset = 0;
    std::size_t m_blockBytes = 0; // file bytes in the block on its way
    std::string m_last;
    int m_attempts = 0;
    int m_cancelCount = 0;
};

} // namespace wt::transfer
