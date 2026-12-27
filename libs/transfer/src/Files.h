#pragma once

#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace wt::transfer {

// A name that is safe to create in the download directory, whatever the other side sent.
std::string safeFileName(std::string_view name);

struct FileInfo {
    std::string name;
    std::uint64_t size = 0;
    bool sizeKnown = false;
    std::int64_t modified = 0; // seconds since 1970, 0: unknown
};

// "name\0size mtime mode ..." as used by YMODEM and ZMODEM; the numbers after size are octal.
FileInfo parseFileInfo(std::string_view block);
std::string formatFileInfo(const FileInfo& info, int filesLeft, std::uint64_t bytesLeft);

class SourceFile {
public:
    bool open(const std::string& path, std::string* error);
    const FileInfo& info() const { return m_info; }
    // Reads up to `size` bytes at `offset`; empty at the end or on errors (see failed()).
    std::string_view read(std::uint64_t offset, std::size_t size);
    bool failed() const { return m_failed; }

private:
    std::ifstream m_stream;
    FileInfo m_info;
    std::uint64_t m_position = 0;
    std::string m_buffer;
    bool m_failed = false;
};

// A file being received: written as "<name>.part" and renamed when complete. Existing files are
// kept; the new one gets a number.
class TargetFile {
public:
    ~TargetFile() { abandon(); }
    bool open(const std::string& directory, const FileInfo& info, std::string* error);
    bool isOpen() const { return m_stream.is_open(); }
    bool write(std::string_view data);
    std::uint64_t written() const { return m_written; }
    // Closes and renames; returns the final path, nullopt on errors.
    std::optional<std::string> complete();
    void abandon(); // removes the partial file

private:
    std::ofstream m_stream;
    std::string m_directory;
    FileInfo m_info;
    std::string m_partPath;
    std::uint64_t m_written = 0;
};

} // namespace wt::transfer
