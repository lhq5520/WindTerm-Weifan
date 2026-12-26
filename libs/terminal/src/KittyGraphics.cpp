#include "wt/terminal/KittyGraphics.h"

#include <algorithm>
#include <iterator>
#include <limits>

#ifdef WT_HAVE_ZLIB
#include <zlib.h>
#endif

namespace wt::terminal {
namespace {

// Integer value of a key; out-of-range values saturate.
std::int64_t parseInteger(std::string_view text, bool& ok) {
    ok = false;
    std::size_t i = 0;
    bool negative = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) {
        negative = text[i] == '-';
        ++i;
    }
    std::int64_t value = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
        value = std::min<std::int64_t>(value * 10 + (text[i] - '0'), std::int64_t(1) << 40);
        ok = true;
    }
    return negative ? -value : value;
}

int clampInt(std::int64_t value) {
    return static_cast<int>(std::clamp<std::int64_t>(value, 0, std::numeric_limits<int>::max()));
}

std::uint32_t clampU32(std::int64_t value) {
    return static_cast<std::uint32_t>(std::clamp<std::int64_t>(value, 0, std::numeric_limits<std::uint32_t>::max()));
}

bool sizeAllowed(std::int64_t width, std::int64_t height, const KittyLimits& limits) {
    return width > 0 && height > 0 && width <= limits.maxSide && height <= limits.maxSide &&
           static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <= limits.maxPixels;
}

std::uint32_t readBigEndian32(std::string_view data, std::size_t at) {
    return (std::uint32_t(std::uint8_t(data[at])) << 24) | (std::uint32_t(std::uint8_t(data[at + 1])) << 16) |
           (std::uint32_t(std::uint8_t(data[at + 2])) << 8) | std::uint8_t(data[at + 3]);
}

} // namespace

std::optional<KittyCommand> parseKittyCommand(std::string_view data) {
    KittyCommand command;
    const auto semicolon = data.find(';');
    const std::string_view control = data.substr(0, semicolon);
    if (semicolon != std::string_view::npos) {
        command.payload = std::string(data.substr(semicolon + 1));
    }
    for (std::size_t pos = 0; pos < control.size();) {
        auto comma = control.find(',', pos);
        if (comma == std::string_view::npos) {
            comma = control.size();
        }
        const std::string_view item = control.substr(pos, comma - pos);
        pos = comma + 1;
        if (item.size() < 3 || item[1] != '=') {
            continue; // malformed key: ignored
        }
        const char key = item[0];
        const std::string_view value = item.substr(2);
        // Keys with character values.
        switch (key) {
        case 'a': command.action = value[0]; continue;
        case 't': command.medium = value[0]; continue;
        case 'o': command.compression = value[0]; continue;
        case 'd': command.deleteWhat = value[0]; continue;
        case 'e': command.feature = value[0]; continue;
        default: break;
        }
        bool ok = false;
        const std::int64_t number = parseInteger(value, ok);
        if (!ok) {
            continue;
        }
        switch (key) {
        case 'f': command.format = clampInt(number); break;
        case 'i': command.id = clampU32(number); break;
        case 'I': command.number = clampU32(number); break;
        case 'p': command.placement = clampU32(number); break;
        case 'm': command.more = number == 1; break;
        case 'q': command.quiet = clampInt(number); break;
        case 's': command.width = clampInt(number); break;
        case 'v': command.height = clampInt(number); break;
        case 'x': command.x = clampInt(number); break;
        case 'y': command.y = clampInt(number); break;
        case 'w': command.w = clampInt(number); break;
        case 'h': command.h = clampInt(number); break;
        case 'X': command.offsetX = clampInt(number); break;
        case 'Y': command.offsetY = clampInt(number);
            command.background = clampU32(number);
            break;
        case 'c': command.columns = clampInt(number); break;
        case 'r': command.rows = clampInt(number); break;
        case 'C': command.keepCursor = number == 1; break;
        case 'U': command.unicodePlaceholder = number == 1; break;
        case 'z':
            command.z = static_cast<std::int32_t>(std::clamp<std::int64_t>(number, std::numeric_limits<std::int32_t>::min(),
                                                                           std::numeric_limits<std::int32_t>::max()));
            break;
        default: break; // S, O (file ranges) and keys we do not know
        }
    }
    return command;
}

std::string kittySupportedFeatures(std::string_view control, bool pngSupported) {
    const auto command = parseKittyCommand(control);
    if (!command) {
        return {};
    }
    const char action = command->feature;
    const bool transmits = action == 't' || action == 'T';
    const bool places = action == 'p' || action == 'T';
    const bool deletes = action == 'd';
    const bool frames = action == 'f';
    const bool animates = action == 'a';
    const bool composes = action == 'c';
    if (!transmits && !places && !deletes && !frames && !animates && !composes) {
        return {};
    }
    std::string reply = std::string("e=") + action;
    auto add = [&reply](bool supported, char key, const std::string& value) {
        if (supported) {
            reply += std::string(",") + key + "=" + value;
        }
    };
    auto positive = [&add](bool applies, char key, std::int64_t value) {
        add(applies && value > 0, key, std::to_string(value));
    };
    // Default values are never reported.
    const KittyLimits limits;
    add((transmits || frames) && (command->format == 24 || (command->format == 100 && pngSupported)), 'f',
        std::to_string(command->format));
    add((transmits || frames) && command->compression == 'z' && zlibAvailable(), 'o', "z");
    // s and v: the size of the data, or for a=a the animation state and the number of loops.
    positive(((transmits || frames) && command->width <= limits.maxSide) || (animates && command->width <= 3), 's',
             command->width);
    positive(((transmits || frames) && command->height <= limits.maxSide) || animates, 'v', command->height);
    positive(places || deletes, 'p', command->placement);
    positive(places || deletes || frames || composes, 'x', command->x);
    positive(places || deletes || frames || composes, 'y', command->y);
    positive(places || composes, 'w', command->w);
    positive(places || composes, 'h', command->h);
    positive(places || composes || (frames && command->offsetX == 1), 'X', command->offsetX);
    positive(places || composes, 'Y', command->offsetY);
    positive(frames, 'Y', command->background);
    positive(places || frames || animates || composes, 'c', command->columns);
    positive(places || frames || animates || composes, 'r', command->rows);
    add((places || deletes || frames || animates) && command->z != 0, 'z', std::to_string(command->z));
    add((places || composes) && command->keepCursor, 'C', "1");
    add(places && command->unicodePlaceholder, 'U', "1");
    constexpr std::string_view kDeletes = "AiInNcCfFpPqQxXyYzZrR"; // ('a' is the default)
    add(deletes && kDeletes.find(command->deleteWhat) != std::string_view::npos, 'd',
        std::string(1, command->deleteWhat));
    return reply;
}

namespace {

// The marks of the protocol's rowcolumn-diacritics.txt, in order: combining class 230 marks of
// Unicode 6.0 that have no decomposition and do not fuse with other characters.
constexpr char32_t kDiacritics[] = {
    0x0305, 0x030D, 0x030E, 0x0310, 0x0312, 0x033D, 0x033E, 0x033F, 0x0346, 0x034A, 0x034B, 0x034C,
    0x0350, 0x0351, 0x0352, 0x0357, 0x035B, 0x0363, 0x0364, 0x0365, 0x0366, 0x0367, 0x0368, 0x0369,
    0x036A, 0x036B, 0x036C, 0x036D, 0x036E, 0x036F, 0x0483, 0x0484, 0x0485, 0x0486, 0x0487, 0x0592,
    0x0593, 0x0594, 0x0595, 0x0597, 0x0598, 0x0599, 0x059C, 0x059D, 0x059E, 0x059F, 0x05A0, 0x05A1,
    0x05A8, 0x05A9, 0x05AB, 0x05AC, 0x05AF, 0x05C4, 0x0610, 0x0611, 0x0612, 0x0613, 0x0614, 0x0615,
    0x0616, 0x0617, 0x0657, 0x0658, 0x0659, 0x065A, 0x065B, 0x065D, 0x065E, 0x06D6, 0x06D7, 0x06D8,
    0x06D9, 0x06DA, 0x06DB, 0x06DC, 0x06DF, 0x06E0, 0x06E1, 0x06E2, 0x06E4, 0x06E7, 0x06E8, 0x06EB,
    0x06EC, 0x0730, 0x0732, 0x0733, 0x0735, 0x0736, 0x073A, 0x073D, 0x073F, 0x0740, 0x0741, 0x0743,
    0x0745, 0x0747, 0x0749, 0x074A, 0x07EB, 0x07EC, 0x07ED, 0x07EE, 0x07EF, 0x07F0, 0x07F1, 0x07F3,
    0x0816, 0x0817, 0x0818, 0x0819, 0x081B, 0x081C, 0x081D, 0x081E, 0x081F, 0x0820, 0x0821, 0x0822,
    0x0823, 0x0825, 0x0826, 0x0827, 0x0829, 0x082A, 0x082B, 0x082C, 0x082D, 0x0951, 0x0953, 0x0954,
    0x0F82, 0x0F83, 0x0F86, 0x0F87, 0x135D, 0x135E, 0x135F, 0x17DD, 0x193A, 0x1A17, 0x1A75, 0x1A76,
    0x1A77, 0x1A78, 0x1A79, 0x1A7A, 0x1A7B, 0x1A7C, 0x1B6B, 0x1B6D, 0x1B6E, 0x1B6F, 0x1B70, 0x1B71,
    0x1B72, 0x1B73, 0x1CD0, 0x1CD1, 0x1CD2, 0x1CDA, 0x1CDB, 0x1CE0, 0x1DC0, 0x1DC1, 0x1DC3, 0x1DC4,
    0x1DC5, 0x1DC6, 0x1DC7, 0x1DC8, 0x1DC9, 0x1DCB, 0x1DCC, 0x1DD1, 0x1DD2, 0x1DD3, 0x1DD4, 0x1DD5,
    0x1DD6, 0x1DD7, 0x1DD8, 0x1DD9, 0x1DDA, 0x1DDB, 0x1DDC, 0x1DDD, 0x1DDE, 0x1DDF, 0x1DE0, 0x1DE1,
    0x1DE2, 0x1DE3, 0x1DE4, 0x1DE5, 0x1DE6, 0x1DFE, 0x20D0, 0x20D1, 0x20D4, 0x20D5, 0x20D6, 0x20D7,
    0x20DB, 0x20DC, 0x20E1, 0x20E7, 0x20E9, 0x20F0, 0x2CEF, 0x2CF0, 0x2CF1, 0x2DE0, 0x2DE1, 0x2DE2,
    0x2DE3, 0x2DE4, 0x2DE5, 0x2DE6, 0x2DE7, 0x2DE8, 0x2DE9, 0x2DEA, 0x2DEB, 0x2DEC, 0x2DED, 0x2DEE,
    0x2DEF, 0x2DF0, 0x2DF1, 0x2DF2, 0x2DF3, 0x2DF4, 0x2DF5, 0x2DF6, 0x2DF7, 0x2DF8, 0x2DF9, 0x2DFA,
    0x2DFB, 0x2DFC, 0x2DFD, 0x2DFE, 0x2DFF, 0xA66F, 0xA67C, 0xA67D, 0xA6F0, 0xA6F1, 0xA8E0, 0xA8E1,
    0xA8E2, 0xA8E3, 0xA8E4, 0xA8E5, 0xA8E6, 0xA8E7, 0xA8E8, 0xA8E9, 0xA8EA, 0xA8EB, 0xA8EC, 0xA8ED,
    0xA8EE, 0xA8EF, 0xA8F0, 0xA8F1, 0xAAB0, 0xAAB2, 0xAAB3, 0xAAB7, 0xAAB8, 0xAABE, 0xAABF, 0xAAC1,
    0xFE20, 0xFE21, 0xFE22, 0xFE23, 0xFE24, 0xFE25, 0xFE26, 0x10A0F, 0x10A38, 0x1D185, 0x1D186, 0x1D187,
    0x1D188, 0x1D189, 0x1D1AA, 0x1D1AB, 0x1D1AC, 0x1D1AD, 0x1D242, 0x1D243, 0x1D244,
};
static_assert(std::size(kDiacritics) == static_cast<std::size_t>(kKittyDiacriticCount));

} // namespace

int kittyDiacriticValue(char32_t mark) {
    const auto it = std::lower_bound(std::begin(kDiacritics), std::end(kDiacritics), mark);
    return it != std::end(kDiacritics) && *it == mark ? static_cast<int>(it - std::begin(kDiacritics)) : -1;
}

char32_t kittyDiacritic(int value) {
    return value >= 0 && value < kKittyDiacriticCount ? kDiacritics[value] : U'\0';
}

void composeBitmap(Bitmap& target, const Bitmap& source, int sourceX, int sourceY, int w, int h, int x, int y,
                   bool replace) {
    if (sourceX < 0 || sourceY < 0 || x < 0 || y < 0 || sourceX >= source.width || sourceY >= source.height ||
        x >= target.width || y >= target.height) {
        return;
    }
    w = std::min({w, source.width - sourceX, target.width - x});
    h = std::min({h, source.height - sourceY, target.height - y});
    auto blend = [](std::uint32_t over, std::uint32_t under) -> std::uint32_t {
        const std::uint32_t alpha = over >> 24;
        const std::uint32_t underAlpha = under >> 24;
        if (alpha == 0xFF || underAlpha == 0) {
            return over;
        }
        if (alpha == 0) {
            return under;
        }
        // Straight (not premultiplied) alpha; weights are scaled by 255.
        const std::uint32_t overWeight = alpha * 255;
        const std::uint32_t underWeight = underAlpha * (255 - alpha);
        const std::uint32_t total = overWeight + underWeight;
        std::uint32_t result = ((total + 127) / 255) << 24;
        for (int shift = 0; shift <= 16; shift += 8) {
            const std::uint32_t channel =
                (((over >> shift) & 0xFF) * overWeight + ((under >> shift) & 0xFF) * underWeight + total / 2) / total;
            result |= channel << shift;
        }
        return result;
    };
    for (int row = 0; row < h; ++row) {
        const auto from = static_cast<std::size_t>(sourceY + row) * static_cast<std::size_t>(source.width) +
                          static_cast<std::size_t>(sourceX);
        const auto to = static_cast<std::size_t>(y + row) * static_cast<std::size_t>(target.width) +
                        static_cast<std::size_t>(x);
        for (std::size_t i = 0; i < static_cast<std::size_t>(std::max(0, w)); ++i) {
            const std::uint32_t over = source.pixels[from + i];
            std::uint32_t& under = target.pixels[to + i];
            under = replace ? over : blend(over, under);
        }
    }
}

bool zlibAvailable() {
#ifdef WT_HAVE_ZLIB
    return true;
#else
    return false;
#endif
}

std::optional<std::string> inflateZlib(std::string_view data, std::size_t limit) {
#ifdef WT_HAVE_ZLIB
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        return std::nullopt;
    }
    std::string out;
    char buffer[16384];
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(std::min<std::size_t>(data.size(), std::numeric_limits<uInt>::max()));
    int rc = Z_OK;
    while (rc == Z_OK) {
        stream.next_out = reinterpret_cast<Bytef*>(buffer);
        stream.avail_out = sizeof(buffer);
        rc = inflate(&stream, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            break;
        }
        out.append(buffer, sizeof(buffer) - stream.avail_out);
        if (out.size() > limit) {
            rc = Z_MEM_ERROR;
            break;
        }
        if (rc == Z_OK && stream.avail_in == 0 && stream.avail_out != 0) {
            rc = Z_DATA_ERROR; // truncated stream
        }
    }
    inflateEnd(&stream);
    if (rc != Z_STREAM_END) {
        return std::nullopt;
    }
    return out;
#else
    (void)data;
    (void)limit;
    return std::nullopt;
#endif
}

KittyDecodeResult decodeKittyImage(const KittyCommand& command, std::string data, const KittyDecoders& decoders,
                                   const KittyLimits& limits) {
    KittyDecodeResult result;
    const bool raw = command.format == 24 || command.format == 32;
    if (!raw && command.format != 100) {
        result.error = "EINVAL:unknown format " + std::to_string(command.format);
        return result;
    }
    const std::size_t bytesPerPixel = command.format == 24 ? 3 : 4;
    if (raw && !sizeAllowed(command.width, command.height, limits)) {
        result.error = command.width > 0 && command.height > 0 ? "EFBIG:image too large" : "EINVAL:missing s or v";
        return result;
    }
    const std::size_t expected = raw ? static_cast<std::size_t>(command.width) * static_cast<std::size_t>(command.height) *
                                           bytesPerPixel
                                     : limits.maxPixels * 4;
    if (command.compression == 'z') {
        if (!zlibAvailable()) {
            result.error = "EINVAL:zlib compression is not supported";
            return result;
        }
        auto inflated = inflateZlib(data, expected);
        if (!inflated) {
            result.error = "EINVAL:cannot decompress the data";
            return result;
        }
        data = std::move(*inflated);
    } else if (command.compression != 0) {
        result.error = "EINVAL:unknown compression";
        return result;
    }

    if (command.format == 100) {
        // Check the size in the IHDR chunk before decoding.
        static constexpr char kSignature[] = "\x89PNG\r\n\x1a\n";
        if (data.size() < 24 || data.compare(0, 8, kSignature, 8) != 0 || data.compare(12, 4, "IHDR") != 0) {
            result.error = "EBADPNG:not a PNG image";
            return result;
        }
        if (!sizeAllowed(readBigEndian32(data, 16), readBigEndian32(data, 20), limits)) {
            result.error = "EFBIG:image too large";
            return result;
        }
        if (!decoders.png) {
            result.error = "EINVAL:PNG is not supported";
            return result;
        }
        auto bitmap = decoders.png(data);
        if (!bitmap || !sizeAllowed(bitmap->width, bitmap->height, limits) ||
            bitmap->pixels.size() != static_cast<std::size_t>(bitmap->width) * static_cast<std::size_t>(bitmap->height)) {
            result.error = "EBADPNG:cannot decode the PNG image";
            return result;
        }
        result.bitmap = std::move(bitmap);
        return result;
    }

    if (data.size() < expected) {
        result.error = "ENODATA:insufficient image data";
        return result;
    }
    Bitmap bitmap;
    bitmap.width = command.width;
    bitmap.height = command.height;
    bitmap.pixels.resize(static_cast<std::size_t>(command.width) * static_cast<std::size_t>(command.height));
    const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
    for (std::size_t i = 0; i < bitmap.pixels.size(); ++i) {
        const unsigned char* p = bytes + i * bytesPerPixel;
        const std::uint32_t alpha = bytesPerPixel == 4 ? p[3] : 0xFFu;
        bitmap.pixels[i] = (alpha << 24) | (std::uint32_t(p[0]) << 16) | (std::uint32_t(p[1]) << 8) | p[2];
    }
    result.bitmap = std::move(bitmap);
    return result;
}

} // namespace wt::terminal
