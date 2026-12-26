// Kitty graphics protocol: commands, transmission, placement, deletion and responses.

#include "WtTest.h"

#include "wt/core/Base64.h"
#include "wt/terminal/KittyGraphics.h"
#include "wt/terminal/Terminal.h"

#include <chrono>
#include <limits>
#include <string>
#include <utility>

using namespace wt::terminal;

#define APC "\x1b_G"
#define ST "\x1b\\"
#define CSI "\x1b["

namespace {

struct Fixture {
    Terminal t{10, 20};
    std::string responses;

    Fixture() {
        t.setCellPixelSize(10, 20);
        t.setScrollbackLimit(100);
        t.setResponseHandler([this](std::string_view bytes) { responses.append(bytes); });
    }
    std::string take() { return std::exchange(responses, {}); }
    const Terminal::Image* image(std::uint32_t kittyImage) const {
        for (const Terminal::Image* placed : t.visibleImages()) {
            if (placed->kittyImage == kittyImage) {
                return placed;
            }
        }
        return nullptr;
    }
};

std::uint32_t pixel(const Bitmap& b, int x, int y) {
    return b.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(b.width) + static_cast<std::size_t>(x)];
}

std::string be32(std::uint32_t v) {
    return {static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8), static_cast<char>(v)};
}

// The start of a PNG file: signature and IHDR chunk (enough for the size check).
std::string pngHeader(std::uint32_t width, std::uint32_t height) {
    return std::string("\x89PNG\r\n\x1a\n", 8) + be32(13) + "IHDR" + be32(width) + be32(height) +
           std::string("\x08\x06\0\0\0", 5) + be32(0);
}

} // namespace

WT_TEST(kitty_command_parsing) {
    const auto c = parseKittyCommand("a=T,f=24,s=2,v=1,i=5,p=7,z=-3,c=4,r=2,X=3,Y=4,C=1,q=2,m=1,o=z,t=d,bogus,k=;AAAA");
    WT_REQUIRE(c.has_value());
    WT_CHECK_EQ(c->action, 'T');
    WT_CHECK_EQ(c->format, 24);
    WT_CHECK_EQ(c->width, 2);
    WT_CHECK_EQ(c->height, 1);
    WT_CHECK_EQ(c->id, 5u);
    WT_CHECK_EQ(c->placement, 7u);
    WT_CHECK_EQ(c->z, -3);
    WT_CHECK_EQ(c->columns, 4);
    WT_CHECK_EQ(c->rows, 2);
    WT_CHECK_EQ(c->offsetX, 3);
    WT_CHECK_EQ(c->offsetY, 4);
    WT_CHECK(c->keepCursor);
    WT_CHECK_EQ(c->quiet, 2);
    WT_CHECK(c->more);
    WT_CHECK_EQ(c->compression, 'z');
    WT_CHECK_EQ(c->medium, 'd');
    WT_CHECK_EQ(c->payload, std::string("AAAA"));
    const auto d = parseKittyCommand("a=d,d=I,i=4294967295,x=99999999999");
    WT_REQUIRE(d.has_value());
    WT_CHECK_EQ(d->deleteWhat, 'I');
    WT_CHECK_EQ(d->id, 4294967295u);
    WT_CHECK_EQ(d->x, std::numeric_limits<int>::max()); // saturated
    const auto defaults = parseKittyCommand("");
    WT_REQUIRE(defaults.has_value());
    WT_CHECK_EQ(defaults->action, 't');
    WT_CHECK_EQ(defaults->format, 32);
}

WT_TEST(kitty_transmit_and_display) {
    Fixture f;
    f.t.feed("ab");
    f.t.feed(APC "a=T,f=24,s=2,v=1,i=5;/wAAAP8A" ST); // red, green
    WT_CHECK_EQ(f.take(), std::string(APC "i=5;OK" ST));
    const auto* image = f.image(5);
    WT_REQUIRE(image != nullptr);
    WT_CHECK_EQ(image->row, f.t.screenStart());
    WT_CHECK_EQ(image->column, 2);
    WT_CHECK_EQ(image->columns, 1);
    WT_CHECK_EQ(image->rows, 1);
    WT_CHECK_EQ(image->pixelWidth, 2);
    WT_CHECK_EQ(image->bitmap->width, 2);
    WT_CHECK_EQ(pixel(*image->bitmap, 0, 0), 0xFFFF0000u);
    WT_CHECK_EQ(pixel(*image->bitmap, 1, 0), 0xFF00FF00u);
    // The cursor moves past the image (its last row, after its last column).
    WT_CHECK_EQ(f.t.cursor().row, 0);
    WT_CHECK_EQ(f.t.cursor().column, 3);
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    // RGBA keeps its alpha; C=1 leaves the cursor alone.
    f.t.feed(APC "a=T,f=32,s=1,v=1,i=6,C=1;AAD/gA==" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=6;OK" ST));
    const Terminal::Image* rgba = f.image(6);
    WT_REQUIRE(rgba != nullptr);
    WT_CHECK_EQ(pixel(*rgba->bitmap, 0, 0), 0x800000FFu);
    WT_CHECK_EQ(f.t.cursor().column, 3);
}

WT_TEST(kitty_chunked_transmission_and_put) {
    Fixture f;
    // 40 x 30 RGB in two chunks: no answer before the last one; a=t places nothing.
    const std::string data = wt::core::base64Encode(std::string(40 * 30 * 3, '\x7f'));
    f.t.feed(std::string(APC "a=t,f=24,s=40,v=30,i=7,m=1;") + data.substr(0, 4096) + ST);
    WT_CHECK_EQ(f.take(), std::string());
    f.t.feed(std::string(APC "m=0;") + data.substr(4096) + ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=7;OK" ST));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    // Natural size with 10 x 20 cells: 4 columns, 2 rows; the cursor ends on the last row.
    f.t.feed(APC "a=p,i=7,p=1;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=7,p=1;OK" ST));
    const Terminal::Image* natural = f.image(7);
    WT_REQUIRE(natural != nullptr);
    WT_CHECK_EQ(natural->columns, 4);
    WT_CHECK_EQ(natural->rows, 2);
    WT_CHECK_EQ(f.t.cursor().row, 1);
    WT_CHECK_EQ(f.t.cursor().column, 4);
    // The same placement id moves the placement; c and r scale it to the cells.
    f.t.feed("\r\n" APC "a=p,i=7,p=1,c=2,r=3;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=7,p=1;OK" ST));
    WT_REQUIRE(f.t.visibleImages().size() == 1u);
    const Terminal::Image* moved = f.image(7);
    WT_REQUIRE(moved != nullptr);
    WT_CHECK_EQ(moved->row, f.t.screenStart() + 2);
    WT_CHECK_EQ(moved->columns, 2);
    WT_CHECK_EQ(moved->rows, 3);
    WT_CHECK_EQ(moved->pixelWidth, 20);
    WT_CHECK_EQ(moved->pixelHeight, 60);
    // Only one side given: the other keeps the aspect ratio (40 x 30 -> 20 x 15).
    f.t.feed(APC "a=p,i=7,p=2,c=2,C=1,q=1;" ST);
    WT_CHECK_EQ(f.take(), std::string()); // q=1: no OK
    WT_REQUIRE(f.t.visibleImages().size() == 2u);
    const Terminal::Image* scaled = f.t.visibleImages()[1];
    WT_CHECK_EQ(scaled->pixelWidth, 20);
    WT_CHECK_EQ(scaled->pixelHeight, 15);
    WT_CHECK_EQ(scaled->rows, 1);
    // A source rectangle and an offset inside the cell.
    f.t.feed(APC "a=p,i=7,p=3,x=10,y=5,w=8,h=6,X=4,Y=3,C=1,q=1;" ST);
    const Terminal::Image* cropped = f.t.visibleImages()[2];
    WT_CHECK_EQ(cropped->sourceX, 10);
    WT_CHECK_EQ(cropped->sourceY, 5);
    WT_CHECK_EQ(cropped->sourceWidth, 8);
    WT_CHECK_EQ(cropped->sourceHeight, 6);
    WT_CHECK_EQ(cropped->offsetX, 4);
    WT_CHECK_EQ(cropped->columns, 2); // 8 + 4 pixels
    // Unknown images; q=2 silences errors as well.
    f.t.feed(APC "a=p,i=99;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=99;ENOENT:no such image" ST));
    f.t.feed(APC "a=p,i=99,q=2;" ST);
    WT_CHECK_EQ(f.take(), std::string());
}

WT_TEST(kitty_numbers_queries_and_errors) {
    Fixture f;
    // I without i: the terminal picks the id and reports it with the number.
    f.t.feed(APC "a=t,f=24,s=2,v=1,I=13;/wAAAP8A" ST);
    const std::string reply = f.take();
    WT_CHECK(reply.rfind(APC "i=", 0) == 0);
    WT_CHECK(reply.find(",I=13;OK" ST) != std::string::npos);
    f.t.feed(APC "a=p,I=13;" ST);
    WT_CHECK(f.take().find(",I=13;OK" ST) != std::string::npos);
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    // The usual support check: answered, nothing stored.
    f.t.feed(APC "i=31,s=1,v=1,a=q,t=d,f=24;AAAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=31;OK" ST));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    // Errors.
    f.t.feed(APC "a=t,t=f,i=40;L3RtcC94" ST); // a file name: refused
    WT_CHECK_EQ(f.take(), std::string(APC "i=40;EINVAL:only direct transmission (t=d) is supported" ST));
    f.t.feed(APC "a=t,f=24,s=4,v=4,i=41;/wAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=41;ENODATA:insufficient image data" ST));
    f.t.feed(APC "a=t,f=24,s=20000,v=1,i=42;/wAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=42;EFBIG:image too large" ST));
    f.t.feed(APC "a=t,f=24,s=1,v=1,i=43;@@@@" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=43;EINVAL:invalid or too much data" ST));
    f.t.feed(std::string(APC "a=t,f=100,i=44;") + wt::core::base64Encode(pngHeader(2, 2)) + ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=44;EINVAL:PNG is not supported" ST)); // no decoder installed
    f.t.feed(APC "a=T,f=24,s=1,v=1,i=45,U=1;AAAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=45;OK" ST)); // a virtual placement: nothing more is shown
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(1));
    f.t.feed(APC "a=f,i=99,f=24,s=1,v=1;AAAA" ST APC "a=a,i=99,s=3;" ST APC "a=c,i=99,r=1,c=2;" ST);
    const std::string missing = APC "i=99;ENOENT:no such image" ST;
    WT_CHECK_EQ(f.take(), missing + missing + missing);
    // Anonymous images are shown without any answer.
    f.t.feed(APC "a=T,f=24,s=1,v=1;AAAA" ST);
    WT_CHECK_EQ(f.take(), std::string());
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(2));
}

WT_TEST(kitty_png_and_zlib) {
    Fixture f;
    int decoded = 0;
    f.t.setPngDecoder([&decoded](std::string_view) -> std::optional<Bitmap> {
        ++decoded;
        Bitmap bitmap;
        bitmap.width = 3;
        bitmap.height = 2;
        bitmap.pixels.assign(6, 0xFF123456u);
        return bitmap;
    });
    f.t.feed(std::string(APC "a=T,f=100,i=50;") + wt::core::base64Encode(pngHeader(3, 2) + "IDAT...") + ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=50;OK" ST));
    WT_CHECK_EQ(decoded, 1);
    const Terminal::Image* png = f.image(50);
    WT_REQUIRE(png != nullptr);
    WT_CHECK_EQ(png->bitmap->width, 3);
    // The size in the header is checked before decoding.
    f.t.feed(std::string(APC "a=T,f=100,i=51;") + wt::core::base64Encode(pngHeader(20000, 2)) + ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=51;EFBIG:image too large" ST));
    f.t.feed(std::string(APC "a=T,f=100,i=52;") + wt::core::base64Encode("not a png at all, really not") + ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=52;EBADPNG:not a PNG image" ST));
    WT_CHECK_EQ(decoded, 1);

    // zlib-compressed RGB (red, green).
    f.t.feed(APC "a=T,f=24,s=2,v=1,o=z,i=53;eJz7z8DA8J8BAAf+Af8=" ST);
    if (zlibAvailable()) {
        WT_CHECK_EQ(f.take(), std::string(APC "i=53;OK" ST));
        const Terminal::Image* compressed = f.image(53);
        WT_REQUIRE(compressed != nullptr);
        WT_CHECK_EQ(pixel(*compressed->bitmap, 1, 0), 0xFF00FF00u);
        // More output than the image needs is refused (decompression bombs).
        f.t.feed(APC "a=T,f=24,s=1,v=1,o=z,i=54;eJz7z8DA8J8BAAf+Af8=" ST);
        WT_CHECK_EQ(f.take(), std::string(APC "i=54;EINVAL:cannot decompress the data" ST));
        WT_CHECK(!inflateZlib("not zlib", 100).has_value());
    } else {
        WT_CHECK_EQ(f.take(), std::string(APC "i=53;EINVAL:zlib compression is not supported" ST));
    }
}

WT_TEST(kitty_delete_commands) {
    Fixture f;
    f.t.feed(APC "a=t,f=24,s=1,v=1,i=1,q=1;AAAA" ST APC "a=t,f=24,s=1,v=1,i=2,q=1;AAAA" ST);
    f.t.feed(CSI "1;1H" APC "a=p,i=1,p=1,q=1;" ST);       // row 0, column 0
    f.t.feed(CSI "3;5H" APC "a=p,i=1,p=2,z=-1,q=1;" ST);  // row 2, column 4
    f.t.feed(CSI "5;10H" APC "a=p,i=2,q=1;" ST);          // row 4, column 9
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(3));
    f.t.feed(APC "a=d,d=p,x=5,y=3;" ST); // the cell at column 5, row 3 (1-based)
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(2));
    f.t.feed(APC "a=d,d=i,i=1,p=1;" ST);
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(2)); // lower case keeps the data
    f.t.feed(APC "a=d,d=I,i=1;" ST);
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    f.t.feed(CSI "5;10H" APC "a=d,d=c;" ST); // at the cursor
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    f.t.feed(CSI "1;1H" APC "a=p,i=2,q=1,z=7;" ST APC "a=d,d=z,z=6;" ST);
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    f.t.feed(APC "a=d,d=A;" ST); // everything, data too
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(0));
    // Sixel images are not kitty placements; RIS clears everything.
    f.t.feed("\x1bPq#0~" ST APC "a=d;" ST);
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    f.t.feed(APC "a=t,f=24,s=1,v=1,i=9,q=1;AAAA" ST "\x1b" "c");
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(0));
    WT_CHECK_EQ(f.take(), std::string()); // deletes are not answered
}

WT_TEST(kitty_placements_scroll_and_stack) {
    Fixture f;
    f.t.feed(CSI "?1049h" APC "a=T,f=24,s=1,v=1,i=3,q=2;AAAA" ST);
    WT_CHECK_EQ(f.t.visibleImages().size(), std::size_t(1));
    f.t.feed(CSI "?1049l");
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1)); // the data stays for later placements
    // Drawn by z-index; placements scroll with the text.
    f.t.feed(APC "a=p,i=3,z=5,C=1,q=2;" ST APC "a=p,i=3,z=-2,C=1,q=2;" ST APC "a=p,i=3,C=1,q=2;" ST);
    auto images = f.t.visibleImages();
    WT_REQUIRE(images.size() == 3u);
    WT_CHECK_EQ(images[0]->z, -2);
    WT_CHECK_EQ(images[1]->z, 0);
    WT_CHECK_EQ(images[2]->z, 5);
    const std::int64_t row = images[0]->row;
    for (int i = 0; i < 15; ++i) {
        f.t.feed("\r\nline");
    }
    WT_REQUIRE(f.t.visibleImages().size() == 3u);
    WT_CHECK_EQ(f.t.visibleImages()[0]->row, row);
    WT_CHECK(f.t.screenStart() > row);
}

#define PH "\U0010EEEE"
#define D0 "\u0305"
#define D1 "\u030D"
#define D2 "\u030E"

WT_TEST(kitty_placeholder_diacritics) {
    WT_CHECK_EQ(kittyDiacriticValue(0x0305), 0);
    WT_CHECK_EQ(kittyDiacriticValue(0x030D), 1);
    WT_CHECK_EQ(kittyDiacriticValue(0x030E), 2);
    WT_CHECK_EQ(kittyDiacriticValue(0x0301), -1); // fuses with letters: not used
    WT_CHECK_EQ(kittyDiacriticValue(U'a'), -1);
    for (int i = 0; i < kKittyDiacriticCount; ++i) {
        WT_CHECK_EQ(kittyDiacriticValue(kittyDiacritic(i)), i);
    }
    WT_CHECK(kittyDiacritic(-1) == 0 && kittyDiacritic(kKittyDiacriticCount) == 0);
}

WT_TEST(kitty_placeholders_show_virtual_placements) {
    Fixture f;
    f.t.feed(APC "a=T,U=1,f=24,s=1,v=1,i=42,c=3,r=2,q=2;AAAA" ST);
    WT_CHECK_EQ(f.t.cursor().column, 0); // nothing is placed, the cursor stays
    WT_CHECK_EQ(f.t.cursor().row, 0);
    // Explicit rows and columns; then only the row; then everything inherited.
    f.t.feed(CSI "38;5;42m" PH D0 D0 PH D0 D1 "\r\n" PH D1 PH PH "\r\nx" PH);
    auto runs = f.t.placeholderRuns(f.t.line(0));
    WT_REQUIRE(runs.size() == 1u);
    WT_CHECK_EQ(runs[0].column, 0);
    WT_CHECK_EQ(runs[0].columns, 2);
    WT_CHECK_EQ(runs[0].imageColumn, 0);
    WT_CHECK_EQ(runs[0].imageRow, 0);
    WT_CHECK_EQ(runs[0].placementColumns, 3);
    WT_CHECK_EQ(runs[0].placementRows, 2);
    WT_CHECK(f.t.hasVirtualPlacement(runs[0].bitmap.get()));
    runs = f.t.placeholderRuns(f.t.line(1));
    WT_REQUIRE(runs.size() == 1u);
    WT_CHECK_EQ(runs[0].columns, 3);
    WT_CHECK_EQ(runs[0].imageRow, 1);
    runs = f.t.placeholderRuns(f.t.line(2)); // nothing to inherit from: the first cell
    WT_REQUIRE(runs.size() == 1u);
    WT_CHECK_EQ(runs[0].column, 1);
    WT_CHECK_EQ(runs[0].imageRow, 0);
    WT_CHECK_EQ(runs[0].imageColumn, 0);
    // Cells outside the placement, of another image, or without a colour show nothing.
    f.t.feed("\r\n" PH D2 D0 CSI "38;5;43m" PH D0 D0 CSI "39m" PH D0 D0);
    WT_CHECK(f.t.placeholderRuns(f.t.line(3)).empty());
    // Text written over a placeholder removes that part.
    f.t.feed(CSI "2;2Hx");
    WT_CHECK_EQ(f.t.placeholderRuns(f.t.line(1)).size(), std::size_t(2));
}

WT_TEST(kitty_placeholder_ids) {
    Fixture f;
    // 24-bit colour plus the most significant byte in the third mark, inherited by the next cell.
    f.t.feed(APC "a=t,f=24,s=1,v=1,i=33554474,q=2;AAAA" ST); // 42 + (2 << 24)
    f.t.feed(APC "a=p,U=1,i=33554474,p=7,c=2,r=1,q=2;" ST APC "a=p,U=1,i=33554474,p=8,c=4,r=1,q=2;" ST);
    f.t.feed(CSI "38;2;0;0;42m" PH D0 D0 D2 PH D0 D1);
    auto runs = f.t.placeholderRuns(f.t.line(0));
    WT_REQUIRE(runs.size() == 1u);
    WT_CHECK_EQ(runs[0].columns, 2);
    WT_CHECK_EQ(runs[0].placementColumns, 4); // any placement: the newest
    f.t.feed("\r\n" CSI "58;5;7m" PH D0 D0 D2); // the underline colour names the placement
    runs = f.t.placeholderRuns(f.t.line(1));
    WT_REQUIRE(runs.size() == 1u);
    WT_CHECK_EQ(runs[0].placementColumns, 2);
    // Placing it again with the same id replaces it.
    f.t.feed(APC "a=p,U=1,i=33554474,p=7,c=5,r=1,q=2;" ST);
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(2));
    WT_CHECK_EQ(f.t.placeholderRuns(f.t.line(1))[0].placementColumns, 5);
}

WT_TEST(kitty_virtual_placement_sizes_and_deletion) {
    Fixture f; // cells of 10 x 20 pixels
    f.t.feed(std::string(APC "a=t,f=24,s=40,v=20,i=1,q=2;") + wt::core::base64Encode(std::string(2400, 'x')) + ST);
    f.t.feed(CSI "38;5;1m" PH);
    auto size = [&f](const char* keys) {
        f.t.feed(std::string(APC "a=p,U=1,i=1,q=2") + keys + ";" ST);
        const auto runs = f.t.placeholderRuns(f.t.line(0));
        return runs.empty() ? std::string() : std::to_string(runs[0].placementColumns) + "x" + std::to_string(runs[0].placementRows);
    };
    WT_CHECK_EQ(size(""), std::string("4x1"));
    WT_CHECK_EQ(size(",c=8"), std::string("8x2"));
    WT_CHECK_EQ(size(",r=3"), std::string("12x3"));
    WT_CHECK_EQ(size(",c=5,r=5"), std::string("5x5"));
    // Only deleting by image reaches virtual placements; until then the data stays, too.
    f.t.feed(APC "a=d,d=A;" ST APC "a=d,d=C;" ST CSI "2J");
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(1));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
    f.t.takeDamage();
    f.t.feed(APC "a=d,d=I,i=1;" ST);
    WT_CHECK(f.t.takeDamage().full);
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(0));
    // New data for an id and RIS remove them as well.
    f.t.feed(APC "a=T,U=1,f=24,s=1,v=1,i=1,q=2;AAAA" ST APC "a=t,f=24,s=1,v=1,i=1,q=2;AAAA" ST);
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(0));
    f.t.feed(APC "a=p,U=1,i=1,q=2;" ST "\x1b" "c");
    WT_CHECK_EQ(f.t.virtualPlacementCount(), std::size_t(0));
}

WT_TEST(kitty_placeholders_survive_reflow) {
    Fixture f;
    f.t.feed(APC "a=T,U=1,f=24,s=1,v=1,i=33554474,c=8,r=2,q=2;AAAA" ST);
    f.t.feed(CSI "38;5;42m" PH D1 D0 D2 PH PH PH PH PH PH PH);
    f.t.resize(10, 5); // the second half loses its left neighbour
    auto check = [&f](int row, int columns, int imageColumn) {
        const auto runs = f.t.placeholderRuns(f.t.line(row));
        WT_REQUIRE(runs.size() == 1u);
        WT_CHECK_EQ(runs[0].columns, columns);
        WT_CHECK_EQ(runs[0].imageColumn, imageColumn);
        WT_CHECK_EQ(runs[0].imageRow, 1);
    };
    check(0, 5, 0);
    check(1, 3, 5);
    f.t.resize(10, 20);
    check(0, 8, 0);
}

WT_TEST(kitty_feature_queries) {
    Fixture f;
    f.t.feed(APC "a=q,i=31,e=T,U=1,C=1,k=2;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=31,e=T,C=1,U=1;OK" ST));
    f.t.feed(APC "a=q,i=32,e=f,r=1,X=1,Y=4278190335;" ST APC "a=q,i=32,e=a,s=3,v=1;" ST APC "a=q,i=32,e=c,C=1;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=32,e=f,X=1,Y=4278190335,r=1;OK" ST APC "i=32,e=a,s=3,v=1;OK" ST APC
                                          "i=32,e=c,C=1;OK" ST));
    f.t.feed(APC "a=q,i=32,e=w,r=1;" ST); // no such action
    WT_CHECK_EQ(f.take(), std::string(APC "i=32;OK" ST));
    f.t.feed(APC "a=q,i=33,e=t,f=100,t=f,U=1;" ST); // no PNG decoder, no files, not a placing action
    WT_CHECK_EQ(f.take(), std::string(APC "i=33,e=t;OK" ST));
    f.t.feed(APC "a=q,i=34,e=d,d=I;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=34,e=d,d=I;OK" ST));
    // In the middle of a chunked transmission.
    f.t.feed(APC "a=t,f=24,s=2,v=1,i=5,m=1;AAAA" ST APC "a=q,i=35,e=p;" ST APC "m=0;AAAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=35,e=p;OK" ST APC "i=5;OK" ST));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
}

WT_TEST(kitty_compose_bitmap) {
    Bitmap target{2, 2, {0xFF000000u, 0xFF000000u, 0x00000000u, 0x80FF0000u}};
    const Bitmap source{2, 2, {0x80FFFFFFu, 0xFF112233u, 0x40102030u, 0x800000FFu}};
    composeBitmap(target, source, 0, 0, 2, 2, 0, 0, false);
    WT_CHECK_EQ(target.pixels[0], 0xFF808080u); // half transparent white over black
    WT_CHECK_EQ(target.pixels[1], 0xFF112233u);
    WT_CHECK_EQ(target.pixels[2], 0x40102030u); // over nothing
    WT_CHECK_EQ(target.pixels[3] >> 24, 0xC0u);
    composeBitmap(target, source, 0, 0, 2, 2, 1, 1, true); // clipped, copied with its alpha
    WT_CHECK_EQ(target.pixels[3], 0x80FFFFFFu);
    WT_CHECK_EQ(target.pixels[0], 0xFF808080u);
    composeBitmap(target, source, 5, 0, 2, 2, 0, 0, true); // outside: nothing happens
    composeBitmap(target, source, 0, 0, 2, 2, 0, 7, true);
    WT_CHECK_EQ(target.pixels[0], 0xFF808080u);
}

namespace {

// Base64 of one RGB pixel, twice (a 2 x 1 image).
constexpr const char* kRed = "/wAA/wAA";
constexpr const char* kGreen = "AP8AAP8A";
constexpr const char* kBlue = "AAD/AAD/";

// A shown 2 x 1 image with id 1 and frames red, green, blue (gaps 0, 50, 100 ms).
void feedAnimation(Fixture& f) {
    f.t.feed(std::string(APC "a=T,f=24,s=2,v=1,i=1,q=2;") + kRed + ST);
    f.t.feed(std::string(APC "a=f,f=24,s=2,v=1,i=1,z=50,q=2;") + kGreen + ST);
    f.t.feed(std::string(APC "a=f,f=24,s=2,v=1,i=1,z=100,q=2;") + kBlue + ST);
}

std::uint32_t shown(const Fixture& f, int x = 0) {
    const Terminal::Image* image = f.image(1);
    return image && image->bitmap ? pixel(*image->bitmap, x, 0) : 0;
}

} // namespace

WT_TEST(kitty_animation_frames_are_composed) {
    Fixture f;
    feedAnimation(f);
    WT_CHECK_EQ(shown(f), 0xFFFF0000u);
    f.t.feed(APC "a=a,i=1,c=3;" ST); // client driven
    WT_CHECK_EQ(f.take(), std::string(APC "i=1;OK" ST));
    WT_CHECK_EQ(shown(f), 0xFF0000FFu);
    // A one-pixel change (opaque red, RGBA) on top of frame 2, sent in two chunks.
    f.t.feed(APC "a=f,i=1,c=2,x=1,s=1,v=1,f=32,m=1,q=2;/wAA" ST APC "a=f,m=0;/w==" ST);
    f.t.feed(APC "a=a,i=1,c=4,q=2;" ST);
    WT_CHECK_EQ(shown(f, 0), 0xFF00FF00u);
    WT_CHECK_EQ(shown(f, 1), 0xFFFF0000u);
    // A background colour (RGBA) below a partial frame; editing the frame that is shown.
    f.t.feed(APC "a=f,i=1,Y=16711816,x=1,s=1,v=1,f=24,q=2;/wAA" ST APC "a=a,i=1,c=5,q=2;" ST);
    WT_CHECK_EQ(shown(f, 0), 0x8800FF00u);
    f.t.takeDamage();
    f.t.feed(APC "a=f,i=1,r=5,s=1,v=1,f=24,q=2;AAD/" ST);
    WT_CHECK_EQ(shown(f, 0), 0xFF0000FFu);
    WT_CHECK_EQ(shown(f, 1), 0xFFFF0000u);
    const auto damage = f.t.takeDamage();
    WT_CHECK(!damage.full && damage.rows == std::vector<int>{0}); // only the image's rows
    // Errors.
    f.t.feed(APC "a=f,i=1,c=9,s=1,v=1,f=24;AAAA" ST APC "a=a,i=1,c=9;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=1;ENOENT:no such frame" ST APC "i=1;ENOENT:no such frame" ST));
    // Composing: the second pixel of frame 1 onto the first of frame 5.
    f.t.feed(APC "a=c,i=1,r=1,c=5,w=1,h=1,X=1;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=1;OK" ST));
    WT_CHECK_EQ(shown(f, 0), 0xFFFF0000u);
    f.t.feed(APC "a=c,i=1,r=1,c=5,w=2,X=1;" ST APC "a=c,i=1,r=5,c=5;" ST APC "a=c,i=1,r=8,c=5;" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=1;EINVAL:the rectangle is outside the image" ST APC
                                          "i=1;EINVAL:the rectangles overlap" ST APC "i=1;ENOENT:no such frame" ST));
}

WT_TEST(kitty_animation_runs) {
    using namespace std::chrono_literals;
    Fixture f;
    feedAnimation(f);
    const auto start = std::chrono::steady_clock::time_point{} + 1h;
    WT_CHECK(!f.t.advanceAnimations(start).has_value()); // stopped
    f.t.feed(APC "a=a,i=1,s=3,v=3,q=2;" ST);             // two loops
    // The root frame has no gap: it is skipped at once.
    WT_CHECK(f.t.advanceAnimations(start) == 50ms);
    WT_CHECK_EQ(shown(f), 0xFF00FF00u);
    WT_CHECK(f.t.advanceAnimations(start + 20ms) == 30ms);
    WT_CHECK_EQ(shown(f), 0xFF00FF00u);
    WT_CHECK(f.t.advanceAnimations(start + 50ms) == 100ms);
    WT_CHECK_EQ(shown(f), 0xFF0000FFu);
    WT_CHECK(f.t.advanceAnimations(start + 150ms) == 50ms);
    WT_CHECK_EQ(shown(f), 0xFF00FF00u);
    f.t.advanceAnimations(start + 200ms);
    WT_CHECK(!f.t.advanceAnimations(start + 300ms).has_value()); // done, on the last frame
    WT_CHECK_EQ(shown(f), 0xFF0000FFu);
    WT_CHECK(!f.t.advanceAnimations(start + 900ms).has_value());
    // Loading mode waits at the last frame until another one arrives; a gap for the root frame.
    f.t.feed(APC "a=a,i=1,s=1,q=2;" ST APC "a=a,i=1,s=2,v=1,c=3,q=2;" ST APC "a=a,i=1,r=1,z=70,q=2;" ST);
    WT_CHECK(f.t.advanceAnimations(start + 1000ms) == 100ms);
    WT_CHECK(!f.t.advanceAnimations(start + 1100ms).has_value());
    f.t.feed(std::string(APC "a=f,f=24,s=2,v=1,i=1,q=2;") + kGreen + ST);
    WT_CHECK(f.t.advanceAnimations(start + 1200ms) == 40ms); // the default gap
    WT_CHECK_EQ(shown(f), 0xFF00FF00u);
    f.t.feed(APC "a=a,i=1,s=3,q=2;" ST);
    WT_CHECK(f.t.advanceAnimations(start + 1240ms) == 70ms);
    WT_CHECK_EQ(shown(f), 0xFFFF0000u);
    // Nothing runs while the image is not shown.
    f.t.feed(APC "a=d;" ST);
    WT_CHECK(!f.t.advanceAnimations(start + 2000ms).has_value());
}

WT_TEST(kitty_animation_frame_deletion) {
    Fixture f;
    feedAnimation(f);
    f.t.feed(APC "a=a,i=1,c=2,q=2;" ST APC "a=d,d=f,i=1,r=1;" ST); // the root: green takes its place
    WT_CHECK_EQ(shown(f), 0xFF00FF00u);
    f.t.feed(APC "a=d,d=f,i=1,r=1;" ST);
    WT_CHECK_EQ(shown(f), 0xFF0000FFu);
    f.t.feed(APC "a=d,d=f,i=1;" ST); // the last one stays with the lower case
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(1));
    f.t.feed(APC "a=d,d=F,i=1;" ST);
    WT_CHECK_EQ(f.t.imageCount(), std::size_t(0));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(0));
    // A delete command aborts an unfinished transmission.
    f.t.feed(APC "a=t,f=24,s=2,v=1,i=5,m=1;AAAA" ST APC "a=d;" ST);
    f.t.feed(APC "a=t,f=24,s=1,v=1,i=6;AAAA" ST);
    WT_CHECK_EQ(f.take(), std::string(APC "i=6;OK" ST));
    WT_CHECK_EQ(f.t.kittyImageCount(), std::size_t(1));
}

WT_TEST(kitty_random_commands_are_harmless) {
    static constexpr const char* kPieces[] = {"a=T", "a=t", "a=p", "a=d", "a=q", "a=f", "f=24", "f=32", "f=100",
                                              "s=1", "s=3", "v=1", "v=2", "i=1", "i=2", "I=4", "p=1", "m=1", "m=0",
                                              "q=1", "c=3", "r=2", "x=1", "y=2", "w=5", "h=0", "X=99", "Y=7", "C=1",
                                              "z=-1", "U=1", "o=z", "t=f", "d=A", "d=i", "d=p", "d=r", "e=T", "a=a", "a=c", "s=2", "v=5",
                                              "z=9", "c=1", "r=1", "d=f", "d=F", "garbage", ""};
    static constexpr const char* kPayloads[] = {"", "AAAA", "/wAAAP8A", "AAAAAAAAAAAAAAAA", "@@", "eJz7z8DA8J8BAAf+Af8="};
    std::uint32_t state = 777;
    auto next = [&state] {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    };
    Fixture f;
    for (int round = 0; round < 4000; ++round) {
        std::string control;
        const std::uint32_t pieces = next() % 7;
        for (std::uint32_t i = 0; i < pieces; ++i) {
            control += (i ? "," : "") + std::string(kPieces[next() % std::size(kPieces)]);
        }
        f.t.feed(std::string(APC) + control + ";" + kPayloads[next() % std::size(kPayloads)] + ST);
        f.t.advanceAnimations(std::chrono::steady_clock::time_point{} + std::chrono::milliseconds(round * 7));
        if (next() % 50 == 0) {
            f.t.feed("\r\n");
        }
    }
    for (const Terminal::Image* image : f.t.visibleImages()) {
        WT_REQUIRE(image->bitmap != nullptr);
        WT_CHECK(image->rows > 0 && image->columns > 0);
        WT_CHECK(image->pixelWidth > 0 && image->pixelHeight > 0);
        WT_CHECK(image->sourceX + image->sourceWidth <= image->bitmap->width);
        WT_CHECK(image->sourceY + image->sourceHeight <= image->bitmap->height);
    }
}
