// XMODEM, YMODEM and ZMODEM: both sides against each other (also over a bad line), and against
// lrzsz where it is installed.

#include "WtTest.h"

#include "wt/platform/Files.h"
#include "wt/platform/Pty.h"
#include "wt/transfer/Transfer.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <random>
#include <thread>

using namespace wt;
using namespace wt::transfer;
using namespace std::chrono_literals;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int counter = 0;
        path = std::filesystem::temp_directory_path() /
               ("wt-transfer-" + std::to_string(std::random_device{}()) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::string file(const std::string& name) const { return platform::pathToUtf8(path / name); }
    std::string write(const std::string& name, const std::string& data) const {
        platform::writeFileAtomic(file(name), data);
        return file(name);
    }
    std::string read(const std::string& name) const { return platform::readFile(file(name)).value_or("<missing>"); }
};

std::string randomData(std::size_t size, unsigned seed = 1) {
    std::mt19937 random(seed);
    std::string data(size, '\0');
    for (char& c : data) {
        c = static_cast<char>(random());
    }
    return data;
}

struct Pair {
    std::string toReceiver;
    std::string toSender;
    std::unique_ptr<Transfer> sender;
    std::unique_ptr<Transfer> receiver;
};

// Runs both sides until they end. `disturb` may change what the receiver gets.
void run(Pair& pair, Options options, const std::string& directory,
         const std::function<void(std::string&)>& disturb = {}) {
    options.direction = Direction::Send;
    pair.sender = Transfer::create(options, {[&](std::string_view d) { pair.toReceiver += d; }, {}});
    options.direction = Direction::Receive;
    options.directory = directory;
    pair.receiver = Transfer::create(options, {[&](std::string_view d) { pair.toSender += d; }, {}});
    pair.sender->start();
    pair.receiver->start();
    for (int idle = 0; idle < 50 && !(pair.sender->finished() && pair.receiver->finished());) {
        std::string data = pair.toReceiver.substr(0, 20000);
        pair.toReceiver.erase(0, data.size());
        if (disturb) {
            disturb(data);
        }
        const std::string answer = std::move(pair.toSender);
        pair.toSender.clear();
        if (data.empty() && answer.empty()) {
            ++idle;
            if (pair.sender->timeoutMs() >= 1000) {
                pair.receiver->timeout();
            }
            if (idle % 3 == 0 || pair.sender->timeoutMs() < 1000) {
                pair.sender->timeout();
            }
            continue;
        }
        idle = 0;
        pair.receiver->receive(data);
        pair.sender->receive(answer);
    }
}

} // namespace

WT_TEST(transfer_all_protocols_round_trip) {
    TempDir source;
    for (const Protocol protocol : {Protocol::ZModem, Protocol::YModem, Protocol::XModem, Protocol::XModem1K}) {
        for (const std::size_t size : {0u, 1u, 128u, 1000u, 1024u, 300000u}) {
            const bool batch = protocol == Protocol::ZModem || protocol == Protocol::YModem;
            TempDir target;
            const std::string data = randomData(size);
            Options options;
            options.protocol = protocol;
            options.receiveName = "one.bin";
            options.files = {source.write("one.bin", data)};
            if (batch) {
                options.files.push_back(source.write("two words.txt", "hello\r\n"));
            }
            Pair pair;
            run(pair, options, target.file(""));
            WT_REQUIRE(pair.sender->finished() && pair.receiver->finished());
            WT_CHECK_EQ(pair.sender->error(), "");
            WT_CHECK_EQ(pair.receiver->error(), "");
            const std::string got = target.read("one.bin");
            WT_CHECK(batch ? got == data : got.substr(0, size) == data); // XMODEM fills the last block
            if (batch) {
                WT_CHECK_EQ(target.read("two words.txt"), "hello\r\n");
                WT_CHECK_EQ(pair.receiver->completedFiles().size(), std::size_t(2));
            }
        }
    }
}

WT_TEST(transfer_recovers_from_a_bad_line) {
    TempDir source;
    const std::string data = randomData(400000, 7);
    for (const Protocol protocol : {Protocol::ZModem, Protocol::YModem}) {
        TempDir target;
        Options options;
        options.protocol = protocol;
        options.files = {source.write("noisy", data)};
        std::mt19937 random(3);
        int hits = 0;
        Pair pair;
        run(pair, options, target.file(""), [&](std::string& bytes) {
            if (bytes.size() > 1000 && hits < 8 && random() % 3 == 0) {
                ++hits;
                const std::size_t at = random() % bytes.size();
                if (random() % 2 == 0) {
                    bytes[at] = static_cast<char>(bytes[at] ^ 0x15);
                } else {
                    bytes.erase(at, 50);
                }
            }
        });
        WT_CHECK(hits > 2);
        WT_CHECK_EQ(pair.receiver->error(), "");
        WT_CHECK(target.read("noisy") == data);
    }
}

WT_TEST(transfer_escapes_control_characters_on_request) {
    TempDir source;
    TempDir target;
    Options options;
    options.escapeControls = true;
    std::string all;
    for (int i = 0; i < 256; ++i) {
        all += static_cast<char>(i);
    }
    options.files = {source.write("all", all)};
    Pair pair;
    std::string line;
    run(pair, options, target.file(""), [&](std::string& bytes) { line += bytes; });
    WT_CHECK(target.read("all") == all);
    // Only the frame characters themselves remain.
    WT_CHECK_EQ(line.find('\0'), std::string::npos);
    WT_CHECK_EQ(line.find('\x03'), std::string::npos);
}

WT_TEST(transfer_names_from_the_other_side_are_harmless) {
    TempDir source;
    TempDir target;
    target.write("a.txt", "old");
    Options options;
    options.files = {source.write("a.txt", "new")};
    Pair pair;
    run(pair, options, target.file(""));
    WT_CHECK_EQ(target.read("a.txt"), "old"); // never overwritten
    WT_CHECK_EQ(target.read("a (1).txt"), "new");

    // A YMODEM header with a path that points elsewhere.
    TempDir inner;
    const std::string directory = inner.file("sub");
    std::string sent;
    Options receive;
    receive.protocol = Protocol::YModem;
    receive.directory = directory;
    auto receiver = Transfer::create(receive, {[&](std::string_view d) { sent += d; }, {}});
    receiver->start();
    std::string block = std::string("../../.evil") + '\0' + "3" + '\0';
    block.resize(128, '\0');
    unsigned crc = 0;
    for (const char c : block) {
        crc ^= static_cast<unsigned>(static_cast<unsigned char>(c)) << 8;
        for (int i = 0; i < 8; ++i) {
            crc = ((crc & 0x8000u) != 0 ? (crc << 1) ^ 0x1021u : crc << 1) & 0xFFFFu;
        }
    }
    receiver->receive(std::string("\x01") + '\0' + '\xFF' + block + static_cast<char>(crc >> 8) + static_cast<char>(crc & 0xFF));
    WT_CHECK_EQ(receiver->progress().file, "_evil");
    receiver->receive(std::string("\x18\x18\x18\x18\x18"));
    WT_CHECK(receiver->finished());
    WT_CHECK(!receiver->error().empty());
    receiver.reset();
    WT_CHECK(std::filesystem::is_empty(inner.path / "sub")); // no partial file is left
}

WT_TEST(transfer_detects_zmodem_in_output) {
    ZModemDetector detector;
    std::size_t offset = 99;
    WT_CHECK(detector.feed("plain * text ** \x18 B0", offset) == ZModemDetector::Result::None);
    WT_CHECK(detector.feed("rz\r***\x18" "B0", offset) == ZModemDetector::Result::None);
    WT_CHECK(detector.feed("0000", offset) == ZModemDetector::Result::RemoteSends);
    WT_CHECK_EQ(offset, std::size_t(0));
    WT_CHECK(detector.feed("ab**\x18" "B0100", offset) == ZModemDetector::Result::RemoteReceives);
    WT_CHECK_EQ(offset, std::size_t(2));
}

WT_TEST(transfer_survives_garbage) {
    TempDir target;
    for (unsigned seed = 0; seed < 60; ++seed) {
        for (const Protocol protocol : {Protocol::ZModem, Protocol::YModem, Protocol::XModem}) {
            for (const Direction direction : {Direction::Receive, Direction::Send}) {
                Options options;
                options.protocol = protocol;
                options.direction = direction;
                options.directory = target.file("");
                auto transfer = Transfer::create(options, {[](std::string_view) {}, {}});
                transfer->start();
                std::string data = randomData(3000, seed);
                for (std::size_t i = 0; i + 4 < data.size(); i += 97) {
                    data.replace(i, 4, "*\x18" "A\x04"); // plenty of frame starts
                }
                WT_CHECK(transfer->receive(data) <= data.size());
                transfer->cancel();
                WT_CHECK(transfer->finished());
            }
        }
    }
}

#ifdef WT_SZ
namespace {

// Runs one of lrzsz's programs in a PTY against our side.
void runAgainst(const std::string& program, const std::vector<std::string>& arguments, const std::string& directory,
                Options options, std::unique_ptr<Transfer>& transfer) {
    platform::PtyOptions pty;
    pty.program = program;
    pty.arguments = arguments;
    pty.workingDirectory = directory;
    auto process = platform::createPty();
    WT_REQUIRE(process->start(pty).isOk());
    std::string out;
    transfer = Transfer::create(options, {[&](std::string_view d) { out += d; }, {}});
    transfer->start();
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    auto lastData = std::chrono::steady_clock::now();
    char buffer[65536];
    while (!transfer->finished() && std::chrono::steady_clock::now() < deadline) {
        bool idle = true;
        if (std::chrono::steady_clock::now() - lastData > std::chrono::milliseconds(transfer->timeoutMs())) {
            transfer->timeout();
            lastData = std::chrono::steady_clock::now();
        }
        if (process->waitForReadable(out.empty() ? 20ms : 0ms)) {
            const auto r = process->read(buffer, sizeof(buffer));
            if (r.state == platform::IoState::Ok) {
                idle = false;
                lastData = std::chrono::steady_clock::now();
                if (options.protocol != Protocol::ZModem) {
                    // rz drops input that arrives within microseconds of its answer, which no real
                    // connection manages.
                    std::this_thread::sleep_for(1ms);
                }
                transfer->receive({buffer, r.bytes});
            } else if (r.state != platform::IoState::WouldBlock) {
                break;
            }
        }
        if (!out.empty()) {
            const auto r = process->write(out);
            if (r.state == platform::IoState::Ok) {
                out.erase(0, r.bytes);
            } else if (idle) {
                process->waitForReadable(1ms);
            }
        }
    }
    // Send the farewell and let the program end by itself.
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!process->pollExit() && std::chrono::steady_clock::now() < end) {
        if (!out.empty()) {
            const auto r = process->write(out);
            out.erase(0, r.state == platform::IoState::Ok ? r.bytes : 0);
        }
        if (process->waitForReadable(5ms)) {
            process->read(buffer, sizeof(buffer));
        }
    }
}

} // namespace

WT_TEST(transfer_works_with_lrzsz) {
    TempDir source;
    const std::string small = source.write("small.txt", "small\n");
    struct Case {
        Protocol protocol;
        const char* flag;
    };
    for (const Case& c : {Case{Protocol::ZModem, "--zmodem"}, Case{Protocol::YModem, "--ymodem"}}) {
        const std::string data = randomData(c.protocol == Protocol::ZModem ? 3000000 : 200000, 5);
        const std::string path = source.write("big.bin", data);
        TempDir received;
        Options options;
        options.protocol = c.protocol;
        options.directory = received.file("");
        std::unique_ptr<Transfer> transfer;
        runAgainst(WT_SZ, {c.flag, path, small}, source.file(""), options, transfer);
        WT_CHECK_EQ(transfer->error(), "");
        WT_CHECK(received.read("big.bin") == data);
        WT_CHECK_EQ(received.read("small.txt"), "small\n");

        TempDir uploaded;
        options.direction = Direction::Send;
        options.files = {path, small};
        runAgainst(WT_RZ, {c.flag}, uploaded.file(""), options, transfer);
        WT_CHECK_EQ(std::string(c.flag) + transfer->error(), std::string(c.flag));
        WT_CHECK(uploaded.read("big.bin") == data);
        WT_CHECK_EQ(uploaded.read("small.txt"), "small\n");
    }
}
#endif
