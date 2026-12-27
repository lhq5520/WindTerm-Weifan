// The server monitor's script and parser.

#include "WtTest.h"

#include "wt/session/HostStats.h"

#include <cstdio>

using namespace wt::session;

namespace {

std::string linuxReport(int busy, int idle, long received) {
    return "@@begin\n@system\nLinux 6.1.0\n@cores\n4\n@stat\ncpu  " + std::to_string(busy) + " 0 0 " + std::to_string(idle) +
           " 0 0 0 0 0 0\n@meminfo\nMemTotal: 1000 kB\nMemFree: 100 kB\nMemAvailable: 400 kB\nSwapTotal: 50 kB\nSwapFree: 20 kB\n"
           "@load\n0.50 1.25 2.00 1/200 999\n@uptime\n3600.52 100.0\n@netdev\nInter-| Receive\n face |bytes\n"
           "    lo: 999 0 0 0 0 0 0 0 999 0 0 0 0 0 0 0\n  eth0:" +
           std::to_string(received) +
           " 0 0 0 0 0 0 0 500 0 0 0 0 0 0 0\n@ps\n  PID %CPU %MEM COMMAND\n   12 99.5  1.0 my prog\n"
           "@df\nFilesystem 1024-blocks Used Available Capacity Mounted on\n/dev/sda1 100 60 40 60% /\ntmpfs 9 1 8 1% /run\n"
           "/dev/sdb1 200 0 200 0% /mnt/my disk\n@@end\n";
}

} // namespace

WT_TEST(host_stats_from_linux) {
    HostStatsReader reader;
    const std::string first = linuxReport(100, 900, 1000);
    WT_CHECK(!reader.feed(first.substr(0, 50), 0).has_value()); // incomplete
    auto stats = reader.feed(first.substr(50), 0);
    WT_REQUIRE(stats.has_value());
    WT_CHECK_EQ(stats->cpu, -1.0);
    WT_CHECK_EQ(stats->received, -1.0);
    WT_CHECK_EQ(stats->system, "Linux 6.1.0");
    WT_CHECK_EQ(stats->cores, 4);
    WT_CHECK_EQ(stats->memoryUsed, std::uint64_t(600 * 1024));
    WT_CHECK_EQ(stats->swapUsed, std::uint64_t(30 * 1024));
    WT_CHECK_EQ(stats->load[1], 1.25);
    WT_CHECK_EQ(stats->uptime, std::int64_t(3600));
    WT_REQUIRE(stats->disks.size() == 2);
    WT_CHECK_EQ(stats->disks[0].used, std::uint64_t(60 * 1024));
    WT_CHECK_EQ(stats->disks[1].mount, "/mnt/my disk");
    WT_REQUIRE(stats->processes.size() == 1);
    WT_CHECK_EQ(stats->processes[0].name, "my prog");
    stats = reader.feed("noise" + linuxReport(150, 950, 5000), 2);
    WT_REQUIRE(stats.has_value());
    WT_CHECK_EQ(stats->cpu, 50.0);
    WT_CHECK_EQ(stats->received, 2000.0);
    WT_CHECK_EQ(stats->sent, 0.0);
}

WT_TEST(host_stats_survive_garbage) {
    HostStatsReader reader;
    WT_CHECK(!reader.feed(std::string(1000000, 'x'), 0).has_value());
    WT_CHECK(reader.feed("@@begin\n@stat\ncpu\n@df\n/ \n/\n@ps\n1\n1\n@vmstat\npage size of 0\n@netdev\n:\nx: 1\n@@end\n", 1).has_value());
    WT_CHECK(!reader.feed("@@end\n", 1).has_value());
}

#ifndef _WIN32
WT_TEST(host_stats_script_runs_here) {
    // One round of the real script on this machine; head closes the pipe, which ends the loop.
    const std::string script = hostStatsScript(1);
    std::string quoted = "'";
    for (const char c : script) {
        quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    quoted += "'";
    std::FILE* pipe = ::popen(("/bin/sh -c " + quoted + " 2>/dev/null | sed '/@@end/q'").c_str(), "r");
    WT_REQUIRE(pipe != nullptr);
    std::string output;
    char buffer[4096];
    while (const auto n = std::fread(buffer, 1, sizeof(buffer), pipe)) {
        output.append(buffer, n);
    }
    ::pclose(pipe);
    HostStatsReader reader;
    const auto stats = reader.feed(output, 0);
    WT_REQUIRE(stats.has_value());
    WT_CHECK(!stats->system.empty());
    WT_CHECK(stats->cores > 0);
    WT_CHECK(stats->memoryTotal > 0);
    WT_CHECK(stats->memoryUsed > 0 && stats->memoryUsed < stats->memoryTotal);
    WT_CHECK(stats->uptime > 0);
    WT_CHECK(!stats->disks.empty());
    WT_CHECK(!stats->processes.empty());
}
#endif
