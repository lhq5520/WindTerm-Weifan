#pragma once

#include "wt/terminal/Cell.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace wt::terminal {

// History of the primary screen. The newest lines are kept as they are; older ones are packed
// into blocks (about one byte per ASCII character instead of 28 per cell) and unpacked on demand,
// so that millions of lines fit into memory. Every line is `columns()` cells wide.
class Scrollback {
public:
    // A line stays plain until this many newer ones exist.
    static constexpr std::size_t kPlainLines = 256;
    static constexpr std::size_t kBlockLines = 128;

    // Pointers into the history stay valid until it is modified or lines of kCachedBlocks other
    // blocks have been read.
    static constexpr std::size_t kCachedBlocks = 8;

    std::size_t size() const { return m_packedLines + m_plain.size(); }
    bool empty() const { return size() == 0; }
    int columns() const { return m_columns; }
    // Only for an empty history.
    void setColumns(int columns) { m_columns = columns; }

    const Line& operator[](std::size_t index) const;

    // Appends a line; returns a line whose buffer is no longer needed (possibly an empty one).
    Line push(Line&& line);
    Line popBack();
    // Removes the oldest line; returns its buffer if it was a plain one.
    Line popFront();
    void clear();

    // Bytes used by the packed lines (for tests and diagnostics).
    std::size_t packedBytes() const;

    // Empties the history from the oldest to the newest line. `keepBlock(first, count)` may move
    // a whole packed block to `target` when none of its lines is autowrapped or has more than
    // `target.columns()` cells of content: it is asked with the index of the first line and the
    // number of lines. All other lines go to `line(index, line)`.
    void drainTo(Scrollback& target, const std::function<bool(std::size_t first, std::size_t count)>& keepBlock,
                 const std::function<void(std::size_t index, Line&& line)>& line);

private:
    struct Block {
        std::uint64_t id = 0;
        std::uint64_t start = 0;  // sequence number of the first line that is left
        std::uint32_t lines = 0;  // packed lines, including `skip`
        std::uint32_t skip = 0;   // lines dropped from the front
        std::uint32_t maxUsed = 0; // most cells of content in a line
        bool wrapped = false;     // some line continues on the next one
        std::int64_t lastTime = 0;
        std::vector<CellAttributes> attributes;
        std::string data;

        std::size_t count() const { return lines - skip; }
    };
    struct CachedBlock {
        std::uint64_t id = 0; // 0 = unused
        std::uint64_t used = 0;
        std::vector<Line> lines;
    };

    void pack(const Line& line);
    void packPlain();
    std::vector<Line> unpack(const Block& block) const;
    void forget(std::uint64_t id) const;

    int m_columns = 0;
    std::deque<Block> m_blocks;
    std::deque<Line> m_plain;
    std::size_t m_packedLines = 0;
    std::uint64_t m_firstPacked = 0; // sequence number of the oldest packed line
    std::uint64_t m_nextId = 1;
    mutable std::array<CachedBlock, kCachedBlocks> m_cache;
    mutable std::uint64_t m_cacheClock = 0;
};

} // namespace wt::terminal
