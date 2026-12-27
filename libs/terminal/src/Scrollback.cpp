#include "wt/terminal/Scrollback.h"

#include <algorithm>
#include <utility>

namespace wt::terminal {

namespace {

// Packed line: varint (content cells << 4 | ascii << 3 | wrapped << 2 | line size), varint number
// of attribute runs, zigzag varint time difference to the previous line, the runs (varint length,
// varint attribute index), the characters. Trailing default cells are left out.
// Characters: one byte per cell if the line is ASCII; otherwise a byte below 0x80 for ASCII, or
// 0x80 | width followed by three bytes; kTrailingHalf for the second half of a wide character.
constexpr unsigned char kTrailingHalf = 0xC0;

void putVarint(std::string& out, std::uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

std::uint64_t getVarint(const unsigned char*& in) {
    std::uint64_t value = 0;
    unsigned shift = 0;
    while (*in & 0x80) {
        value |= static_cast<std::uint64_t>(*in++ & 0x7F) << shift;
        shift += 7;
    }
    return value | static_cast<std::uint64_t>(*in++) << shift;
}

std::uint64_t zigzag(std::int64_t value) {
    return (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63);
}

std::int64_t unzigzag(std::uint64_t value) {
    return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1);
}

std::size_t attributeIndex(std::vector<CellAttributes>& table, const CellAttributes& attributes) {
    // Recently used attributes are likely to come again; a few duplicates do no harm.
    const std::size_t oldest = table.size() > 16 ? table.size() - 16 : 0;
    for (std::size_t i = table.size(); i-- > oldest;) {
        if (table[i] == attributes) {
            return i;
        }
    }
    table.push_back(attributes);
    return table.size() - 1;
}

} // namespace

const Line& Scrollback::operator[](std::size_t index) const {
    if (index >= m_packedLines) {
        return m_plain[index - m_packedLines];
    }
    const std::uint64_t sequence = m_firstPacked + index;
    const auto next = std::upper_bound(m_blocks.begin(), m_blocks.end(), sequence,
                                       [](std::uint64_t value, const Block& block) { return value < block.start; });
    const Block& block = *std::prev(next);
    CachedBlock* slot = &m_cache[0];
    for (CachedBlock& cached : m_cache) {
        if (cached.id == block.id) {
            slot = &cached;
            break;
        }
        if (cached.used < slot->used) {
            slot = &cached;
        }
    }
    if (slot->id != block.id) {
        slot->lines = unpack(block);
        slot->id = block.id;
    }
    slot->used = ++m_cacheClock;
    return slot->lines[static_cast<std::size_t>(sequence - block.start) + block.skip];
}

Line Scrollback::push(Line&& line) {
    m_plain.push_back(std::move(line));
    if (m_plain.size() <= kPlainLines) {
        return {};
    }
    Line oldest = std::move(m_plain.front());
    m_plain.pop_front();
    pack(oldest);
    return oldest;
}

Line Scrollback::popBack() {
    if (m_plain.empty()) {
        Block block = std::move(m_blocks.back());
        m_blocks.pop_back();
        forget(block.id);
        m_packedLines -= block.count();
        std::vector<Line> lines = unpack(block);
        for (std::size_t i = block.skip; i < lines.size(); ++i) {
            m_plain.push_back(std::move(lines[i]));
        }
    }
    Line line = std::move(m_plain.back());
    m_plain.pop_back();
    return line;
}

Line Scrollback::popFront() {
    if (m_packedLines == 0) {
        Line line = std::move(m_plain.front());
        m_plain.pop_front();
        return line;
    }
    Block& block = m_blocks.front();
    ++block.skip;
    ++block.start;
    ++m_firstPacked;
    --m_packedLines;
    if (block.count() == 0) {
        forget(block.id);
        m_blocks.pop_front();
    }
    return {};
}

void Scrollback::clear() {
    m_blocks.clear();
    m_plain.clear();
    m_packedLines = 0;
    for (CachedBlock& cached : m_cache) {
        cached = {};
    }
}

std::size_t Scrollback::packedBytes() const {
    std::size_t bytes = 0;
    for (const Block& block : m_blocks) {
        bytes += sizeof(Block) + block.data.capacity() + block.attributes.capacity() * sizeof(CellAttributes);
    }
    return bytes;
}

void Scrollback::forget(std::uint64_t id) const {
    for (CachedBlock& cached : m_cache) {
        if (cached.id == id) {
            cached = {};
        }
    }
}

void Scrollback::pack(const Line& line) {
    if (m_blocks.empty() || m_blocks.back().lines >= kBlockLines) {
        Block block;
        block.id = m_nextId++;
        block.start = m_firstPacked + m_packedLines;
        m_blocks.push_back(std::move(block));
    }
    Block& block = m_blocks.back();
    if (m_cacheClock > 0) {
        forget(block.id); // it is about to change
    }

    const Cell* cells = line.cells.data();
    std::size_t used = line.cells.size();
    const Cell blank;
    while (used > 0 && cells[used - 1].ch == U' ' && cells[used - 1] == blank) {
        --used;
    }
    char32_t bits = 0;
    bool narrow = true;
    std::size_t runs = 0;
    std::string& data = block.data;
    // The run list is collected first; its length goes in front of it.
    static thread_local std::string runList;
    runList.clear();
    for (std::size_t i = 0; i < used;) {
        const CellAttributes attributes = cells[i].attributes;
        std::size_t end = i;
        unsigned widths = 0;
        while (end < used && cells[end].attributes == attributes) {
            bits |= cells[end].ch;
            widths |= cells[end].width ^ 1u;
            ++end;
        }
        narrow = narrow && widths == 0;
        putVarint(runList, end - i);
        putVarint(runList, attributeIndex(block.attributes, attributes));
        ++runs;
        i = end;
    }
    const bool ascii = narrow && bits < 0x80;
    putVarint(data, static_cast<std::uint64_t>(used) << 4 | (ascii ? 8u : 0u) | (line.wrapped ? 4u : 0u) |
                        static_cast<unsigned>(line.size));
    putVarint(data, runs);
    putVarint(data, zigzag(line.time - block.lastTime));
    data += runList;
    const std::size_t offset = data.size();
    if (ascii) {
        data.resize(offset + used);
        for (std::size_t i = 0; i < used; ++i) {
            data[offset + i] = static_cast<char>(cells[i].ch);
        }
    } else {
        for (std::size_t i = 0; i < used; ++i) {
            const Cell& cell = cells[i];
            if (cell.width == 1 && cell.ch < 0x80) {
                data.push_back(static_cast<char>(cell.ch));
            } else if (cell.width == 0 && cell.ch == 0) {
                data.push_back(static_cast<char>(kTrailingHalf));
            } else {
                data.push_back(static_cast<char>(0x80 | cell.width));
                data.push_back(static_cast<char>(cell.ch & 0xFF));
                data.push_back(static_cast<char>((cell.ch >> 8) & 0xFF));
                data.push_back(static_cast<char>((cell.ch >> 16) & 0xFF));
            }
        }
    }
    block.lastTime = line.time;
    block.maxUsed = std::max(block.maxUsed, static_cast<std::uint32_t>(used));
    block.wrapped = block.wrapped || line.wrapped;
    ++block.lines;
    ++m_packedLines;
    if (block.lines == kBlockLines) {
        data.shrink_to_fit();
        block.attributes.shrink_to_fit();
    }
}

void Scrollback::packPlain() {
    for (const Line& line : m_plain) {
        pack(line);
    }
    m_plain.clear();
}

std::vector<Line> Scrollback::unpack(const Block& block) const {
    std::vector<Line> lines(block.lines);
    const auto* in = reinterpret_cast<const unsigned char*>(block.data.data());
    std::int64_t time = 0;
    for (Line& line : lines) {
        const std::uint64_t head = getVarint(in);
        const auto used = static_cast<std::size_t>(head >> 4);
        line.wrapped = (head & 4) != 0;
        line.size = static_cast<LineSize>(head & 3);
        const std::uint64_t runs = getVarint(in);
        time += unzigzag(getVarint(in));
        line.time = time;
        line.cells.resize(std::max(used, static_cast<std::size_t>(std::max(m_columns, 0))));
        std::size_t column = 0;
        for (std::uint64_t run = 0; run < runs; ++run) {
            const auto length = static_cast<std::size_t>(getVarint(in));
            const CellAttributes& attributes = block.attributes[static_cast<std::size_t>(getVarint(in))];
            for (const std::size_t end = column + length; column < end; ++column) {
                line.cells[column].attributes = attributes;
            }
        }
        if (head & 8) {
            for (std::size_t i = 0; i < used; ++i) {
                line.cells[i].ch = in[i];
            }
            in += used;
            continue;
        }
        for (std::size_t i = 0; i < used; ++i) {
            Cell& cell = line.cells[i];
            const unsigned char lead = *in++;
            if (lead < 0x80) {
                cell.ch = lead;
            } else if (lead == kTrailingHalf) {
                cell.ch = 0;
                cell.width = 0;
            } else {
                cell.width = lead & 3;
                cell.ch = static_cast<char32_t>(in[0] | (in[1] << 8) | (in[2] << 16));
                in += 3;
            }
        }
    }
    return lines;
}

void Scrollback::drainTo(Scrollback& target, const std::function<bool(std::size_t, std::size_t)>& keepBlock,
                         const std::function<void(std::size_t, Line&&)>& line) {
    std::size_t index = 0;
    while (!m_blocks.empty()) {
        Block block = std::move(m_blocks.front());
        m_blocks.pop_front();
        const std::size_t count = block.count();
        if (!block.wrapped && block.maxUsed <= static_cast<std::uint32_t>(target.m_columns) &&
            keepBlock(index, count)) {
            target.packPlain();
            block.id = target.m_nextId++;
            block.start = target.m_firstPacked + target.m_packedLines;
            target.m_packedLines += count;
            target.m_blocks.push_back(std::move(block));
        } else {
            std::vector<Line> lines = unpack(block);
            for (std::size_t i = 0; i < count; ++i) {
                line(index + i, std::move(lines[block.skip + i]));
            }
        }
        index += count;
    }
    for (Line& plain : m_plain) {
        line(index++, std::move(plain));
    }
    clear();
}

} // namespace wt::terminal
