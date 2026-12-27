#include "wt/session/HostStats.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>

namespace wt::session {

namespace {

constexpr std::string_view kBegin = "@@begin\n";
constexpr std::string_view kEnd = "@@end\n";
constexpr std::size_t kMaxReport = 256 * 1024;

std::vector<std::string_view> fields(std::string_view line) {
    std::vector<std::string_view> out;
    for (;;) {
        const auto start = line.find_first_not_of(" \t\r");
        if (start == std::string_view::npos) {
            return out;
        }
        line.remove_prefix(start);
        const auto end = std::min(line.find_first_of(" \t\r"), line.size());
        out.push_back(line.substr(0, end));
        line.remove_prefix(end);
    }
}

std::uint64_t integer(std::string_view text) {
    std::uint64_t value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

double decimal(std::string_view text) { // from_chars for doubles is missing in some libraries
    std::string copy(text);
    std::replace(copy.begin(), copy.end(), ',', '.');
    return std::strtod(copy.c_str(), nullptr);
}

bool isRealInterface(std::string_view name) {
    for (const std::string_view prefix : {"lo", "docker", "veth", "br-", "virbr", "gif", "stf", "utun", "awdl", "llw", "bridge", "anpi", "ap"}) {
        if (name.starts_with(prefix)) {
            return false;
        }
    }
    return true;
}

} // namespace

std::string hostStatsScript(int seconds) {
    // Sections start with "@name". The first failing echo (nobody reads any more) ends the loop.
    return R"SH(LC_ALL=C; export LC_ALL
while echo @@begin; do
echo @system; uname -sr
echo @cores; getconf _NPROCESSORS_ONLN 2>/dev/null
if [ -r /proc/stat ]; then
echo @stat; head -n 1 /proc/stat
echo @meminfo; cat /proc/meminfo
echo @load; cat /proc/loadavg
echo @uptime; cat /proc/uptime
echo @netdev; cat /proc/net/dev
echo @ps; ps -eo pid,pcpu,pmem,comm --sort=-pcpu 2>/dev/null | head -n 9
else
echo @pscpu; ps -A -o %cpu 2>/dev/null | awk '{s+=$1} END {print s}'
echo @memsize; sysctl -n hw.memsize 2>/dev/null || sysctl -n hw.physmem 2>/dev/null
echo @vmstat; vm_stat 2>/dev/null
echo @load; sysctl -n vm.loadavg 2>/dev/null | tr -d '{}'
echo @boottime; date +%s; sysctl -n kern.boottime 2>/dev/null
echo @netstat; netstat -ibn 2>/dev/null
echo @ps; ps -A -o pid,pcpu,pmem,comm -r 2>/dev/null | head -n 9
fi
echo @df; df -kP 2>/dev/null
echo @@end || exit
sleep )SH" +
           std::to_string(std::max(1, seconds)) + "\ndone\n";
}

std::optional<HostStats> HostStatsReader::feed(std::string_view data, double now) {
    m_buffer.append(data);
    std::optional<HostStats> result;
    for (;;) {
        const auto end = m_buffer.find(kEnd);
        if (end == std::string::npos) {
            break;
        }
        const auto begin = m_buffer.rfind(kBegin, end);
        if (begin != std::string::npos) {
            result = parse(std::string_view(m_buffer).substr(begin + kBegin.size(), end - begin - kBegin.size()), now);
        }
        m_buffer.erase(0, end + kEnd.size());
    }
    if (m_buffer.size() > kMaxReport) { // not our script's output
        m_buffer.clear();
    }
    return result;
}

HostStats HostStatsReader::parse(std::string_view report, double now) {
    HostStats stats;
    std::string_view section;
    int line = 0; // within the section
    std::uint64_t received = 0;
    std::uint64_t sent = 0;
    bool haveNetwork = false;
    std::uint64_t available = 0;
    std::uint64_t swapFree = 0;
    std::uint64_t pageSize = 4096;
    std::int64_t clock = 0;
    std::string previousInterface;
    while (!report.empty()) {
        const auto end = std::min(report.find('\n'), report.size());
        const std::string_view text = report.substr(0, end);
        report.remove_prefix(std::min(end + 1, report.size()));
        if (text.starts_with('@')) {
            section = text.substr(1);
            line = 0;
            continue;
        }
        ++line;
        const auto f = fields(text);
        if (f.empty()) {
            continue;
        }
        if (section == "system") {
            stats.system = std::string(text);
        } else if (section == "cores") {
            stats.cores = static_cast<int>(integer(f[0]));
        } else if (section == "stat" && f[0] == "cpu" && f.size() >= 5) {
            std::uint64_t total = 0;
            for (std::size_t i = 1; i < std::min<std::size_t>(f.size(), 9); ++i) { // guest time is part of user time
                total += integer(f[i]);
            }
            const std::uint64_t idle = integer(f[4]) + (f.size() > 5 ? integer(f[5]) : 0);
            const std::uint64_t busy = total > idle ? total - idle : 0;
            if (m_total != 0 && total > m_total && busy >= m_busy) {
                stats.cpu = std::min(100.0, 100.0 * static_cast<double>(busy - m_busy) / static_cast<double>(total - m_total));
            }
            m_busy = busy;
            m_total = total;
        } else if (section == "pscpu") {
            stats.cpu = std::min(100.0, decimal(f[0]) / std::max(1, stats.cores));
        } else if (section == "meminfo" && f.size() >= 2) {
            const std::uint64_t bytes = integer(f[1]) * 1024;
            if (f[0] == "MemTotal:") {
                stats.memoryTotal = bytes;
            } else if (f[0] == "MemAvailable:") {
                available = bytes;
            } else if (f[0] == "SwapTotal:") {
                stats.swapTotal = bytes;
            } else if (f[0] == "SwapFree:") {
                swapFree = bytes;
            }
        } else if (section == "memsize") {
            stats.memoryTotal = integer(f[0]);
        } else if (section == "vmstat") {
            if (const auto at = text.find("page size of "); at != std::string_view::npos) {
                pageSize = std::max<std::uint64_t>(1, integer(text.substr(at + 13)));
            } else if (text.starts_with("Pages free:") || text.starts_with("Pages inactive:") ||
                       text.starts_with("Pages speculative:") || text.starts_with("Pages purgeable:")) {
                available += integer(f.back()) * pageSize;
            }
        } else if (section == "load" && f.size() >= 3) {
            for (std::size_t i = 0; i < 3; ++i) {
                stats.load[i] = decimal(f[i]);
            }
        } else if (section == "uptime") {
            stats.uptime = static_cast<std::int64_t>(decimal(f[0]));
        } else if (section == "boottime") {
            if (line == 1) {
                clock = static_cast<std::int64_t>(integer(f[0]));
            } else if (const auto at = text.find("sec = "); at != std::string_view::npos) {
                stats.uptime = clock - static_cast<std::int64_t>(integer(text.substr(at + 6)));
            }
        } else if (section == "netdev") {
            // "eth0: received packets ... (8 columns) sent ..."; the number may follow the colon directly.
            const auto colon = text.find(':');
            if (colon != std::string_view::npos) {
                const auto name = fields(text.substr(0, colon));
                const auto counters = fields(text.substr(colon + 1));
                if (!name.empty() && counters.size() >= 9 && isRealInterface(name[0])) {
                    received += integer(counters[0]);
                    sent += integer(counters[8]);
                    haveNetwork = true;
                }
            }
        } else if (section == "netstat") {
            // Name Mtu Network [Address] Ipkts Ierrs Ibytes Opkts Oerrs Obytes Coll; one line per
            // address, the first one is the link itself.
            if (f.size() >= 10 && f[2].starts_with("<Link") && isRealInterface(f[0]) && f[0] != previousInterface) {
                received += integer(f[f.size() - 5]);
                sent += integer(f[f.size() - 2]);
                haveNetwork = true;
                previousInterface = std::string(f[0]);
            }
        } else if (section == "ps" && line > 1 && f.size() >= 4) {
            HostStats::Process process;
            process.pid = static_cast<int>(integer(f[0]));
            process.cpu = decimal(f[1]);
            process.memory = decimal(f[2]);
            std::string_view name = text.substr(static_cast<std::size_t>(f[3].data() - text.data()));
            if (const auto slash = name.rfind('/'); slash != std::string_view::npos && slash + 1 < name.size()) {
                name.remove_prefix(slash + 1);
            }
            process.name = std::string(name);
            stats.processes.push_back(std::move(process));
        } else if (section == "df" && line > 1 && f.size() >= 6 && f[0].starts_with('/')) {
            HostStats::Disk disk;
            disk.total = integer(f[1]) * 1024;
            // What is not available: file systems may share the space or reserve some of it.
            const std::uint64_t left = integer(f[3]) * 1024;
            disk.used = disk.total > left ? disk.total - left : 0;
            disk.mount = std::string(text.substr(static_cast<std::size_t>(f[5].data() - text.data())));
            if (disk.total > 0 && !disk.mount.starts_with("/System/Volumes/") && !disk.mount.starts_with("/snap/") &&
                !disk.mount.starts_with("/private/var/run/") && !disk.mount.starts_with("/Library/Developer/")) {
                stats.disks.push_back(std::move(disk));
            }
        }
    }
    stats.memoryUsed = stats.memoryTotal > available ? stats.memoryTotal - available : 0;
    stats.swapUsed = stats.swapTotal > swapFree ? stats.swapTotal - swapFree : 0;
    if (haveNetwork) {
        const double elapsed = now - m_time;
        if (m_time >= 0 && elapsed > 0 && received >= m_received && sent >= m_sent) {
            stats.received = static_cast<double>(received - m_received) / elapsed;
            stats.sent = static_cast<double>(sent - m_sent) / elapsed;
        }
        m_received = received;
        m_sent = sent;
        m_time = now;
    }
    return stats;
}

} // namespace wt::session
