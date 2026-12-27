#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wt::session {

struct HostStats {
    struct Disk {
        std::string mount;
        std::uint64_t total = 0; // bytes
        std::uint64_t used = 0;
    };
    struct Process {
        int pid = 0;
        double cpu = 0; // percent of one core
        double memory = 0;
        std::string name;
    };

    std::string system;
    int cores = 0;
    double cpu = -1; // percent of all cores; -1: not known yet
    std::uint64_t memoryTotal = 0;
    std::uint64_t memoryUsed = 0;
    std::uint64_t swapTotal = 0;
    std::uint64_t swapUsed = 0;
    double load[3] = {0, 0, 0};
    std::int64_t uptime = 0;   // seconds
    double received = -1;      // bytes per second on all real interfaces; -1: not known yet
    double sent = -1;
    std::vector<Disk> disks;
    std::vector<Process> processes; // the busiest first
};

// A POSIX shell script that prints the state of the machine every `seconds`, until its output is
// closed. Works on Linux, macOS and the BSDs with the standard tools, without root.
std::string hostStatsScript(int seconds);

// Reads the script's output.
class HostStatsReader {
public:
    // Returns the newest complete report in `data`, if any. `now` is a clock in seconds, used for
    // the rates.
    std::optional<HostStats> feed(std::string_view data, double now);

private:
    HostStats parse(std::string_view report, double now);

    std::string m_buffer;
    std::uint64_t m_busy = 0; // CPU counters of the previous report
    std::uint64_t m_total = 0;
    std::uint64_t m_received = 0;
    std::uint64_t m_sent = 0;
    double m_time = -1;
};

} // namespace wt::session
