#include "Files.h"

#include "wt/platform/Files.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace wt::transfer {

namespace fs = std::filesystem;

namespace {

// file_time_type has its own epoch (and libc++ before 20 lacks clock_cast), so go through "now".
std::int64_t toUnixTime(fs::file_time_type time) {
    const auto age = fs::file_time_type::clock::now() - time;
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() -
           std::chrono::duration_cast<std::chrono::seconds>(age).count();
}

fs::file_time_type fromUnixTime(std::int64_t seconds) {
    const auto now =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return fs::file_time_type::clock::now() - std::chrono::seconds(now - seconds);
}

bool isReservedOnWindows(std::string stem) {
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") {
        return true;
    }
    return stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '0' && stem[3] <= '9';
}

} // namespace

std::string safeFileName(std::string_view name) {
    if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos) {
        name.remove_prefix(slash + 1);
    }
    std::string out;
    for (const char c : name.substr(0, 200)) {
        const bool bad = static_cast<unsigned char>(c) < 0x20 || c == 0x7F || std::string_view(":*?\"<>|").find(c) != std::string_view::npos;
        out += bad ? '_' : c;
    }
    // Cutting must not split a UTF-8 character.
    if (name.size() > 200) {
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) {
            out.pop_back();
        }
        if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) {
            out.pop_back();
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) { // also covers "." and ".."
        out.pop_back();
    }
    // Hidden files (".bashrc") should not appear unnoticed.
    if (!out.empty() && out.front() == '.') {
        out.front() = '_';
    }
    if (out.empty()) {
        return "file";
    }
    return isReservedOnWindows(out.substr(0, out.find('.'))) ? "_" + out : out;
}

FileInfo parseFileInfo(std::string_view block) {
    FileInfo info;
    const auto end = block.find('\0');
    info.name = std::string(block.substr(0, end));
    if (end == std::string_view::npos) {
        return info;
    }
    std::string_view rest = block.substr(end + 1);
    rest = rest.substr(0, rest.find('\0'));
    const char* last = rest.data() + rest.size();
    const auto [next, error] = std::from_chars(rest.data(), last, info.size);
    info.sizeKnown = error == std::errc();
    if (info.sizeKnown && next != last && *next == ' ') {
        std::from_chars(next + 1, last, info.modified, 8);
    }
    return info;
}

std::string formatFileInfo(const FileInfo& info, int filesLeft, std::uint64_t bytesLeft) {
    char numbers[128];
    std::snprintf(numbers, sizeof(numbers), "%llu %llo 100644 0 %d %llu", static_cast<unsigned long long>(info.size),
                  static_cast<unsigned long long>(std::max<std::int64_t>(info.modified, 0)), filesLeft,
                  static_cast<unsigned long long>(bytesLeft));
    std::string out = info.name;
    out += '\0';
    out += numbers;
    out += '\0';
    return out;
}

bool SourceFile::open(const std::string& path, std::string* error) {
    const fs::path file = platform::pathFromUtf8(path);
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        *error = path + " is not a file";
        return false;
    }
    m_info.size = fs::file_size(file, ec);
    m_info.sizeKnown = !ec;
    if (const auto time = fs::last_write_time(file, ec); !ec) {
        m_info.modified = toUnixTime(time);
    }
    m_info.name = platform::pathToUtf8(file.filename());
    m_stream.open(file, std::ios::binary);
    if (!m_stream) {
        *error = "cannot read " + path;
        return false;
    }
    return true;
}

std::string_view SourceFile::read(std::uint64_t offset, std::size_t size) {
    if (offset >= m_info.size) {
        return {}; // a file that grows meanwhile is sent with its original size
    }
    if (offset != m_position) {
        m_stream.clear();
        m_stream.seekg(static_cast<std::streamoff>(offset));
        m_position = offset;
    }
    m_buffer.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size, m_info.size - offset)));
    m_stream.read(m_buffer.data(), static_cast<std::streamsize>(m_buffer.size()));
    const auto count = static_cast<std::size_t>(m_stream.gcount());
    m_failed = count != m_buffer.size();
    m_position += count;
    return std::string_view(m_buffer).substr(0, count);
}

bool TargetFile::open(const std::string& directory, const FileInfo& info, std::string* error) {
    abandon();
    m_directory = directory;
    m_info = info;
    m_info.name = safeFileName(info.name);
    m_written = 0;
    const fs::path folder = platform::pathFromUtf8(directory);
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::path part;
    for (int i = 0; i < 1000; ++i) {
        part = folder / platform::pathFromUtf8(m_info.name + (i == 0 ? "" : "." + std::to_string(i)) + ".part");
        if (!fs::exists(fs::symlink_status(part, ec))) {
            break;
        }
    }
    m_stream.clear();
    m_stream.open(part, std::ios::binary | std::ios::trunc);
    if (!m_stream) {
        *error = "cannot write to " + directory;
        return false;
    }
    m_partPath = platform::pathToUtf8(part);
    return true;
}

bool TargetFile::write(std::string_view data) {
    m_stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    m_written += data.size();
    return m_stream.good();
}

std::optional<std::string> TargetFile::complete() {
    m_stream.close();
    if (m_stream.fail()) {
        abandon();
        return std::nullopt;
    }
    const fs::path part = platform::pathFromUtf8(m_partPath);
    const fs::path folder = platform::pathFromUtf8(m_directory);
    const fs::path wanted = platform::pathFromUtf8(m_info.name);
    std::error_code ec;
    if (m_info.modified > 0) {
        fs::last_write_time(part, fromUnixTime(m_info.modified), ec); // not essential
    }
    for (int i = 0; i < 10000; ++i) {
        fs::path target = folder / wanted;
        if (i > 0) {
            fs::path numbered = wanted.stem();
            numbered += " (" + std::to_string(i) + ")";
            numbered += wanted.extension();
            target = folder / numbered;
        }
        if (fs::exists(fs::symlink_status(target, ec))) {
            continue;
        }
        fs::rename(part, target, ec);
        if (ec) {
            break;
        }
        m_partPath.clear();
        return platform::pathToUtf8(target);
    }
    abandon();
    return std::nullopt;
}

void TargetFile::abandon() {
    if (m_stream.is_open()) {
        m_stream.close();
    }
    if (!m_partPath.empty()) {
        std::error_code ec;
        fs::remove(platform::pathFromUtf8(m_partPath), ec);
        m_partPath.clear();
    }
}

} // namespace wt::transfer
