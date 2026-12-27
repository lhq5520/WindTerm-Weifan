// Time to paint a full terminal screen (offscreen, at the scale of a high-density display).
//
//   QT_QPA_PLATFORM=offscreen wt_paint_bench [frames]

#include "SessionBackend.h"
#include "TerminalSession.h"
#include "TerminalWidget.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

std::string screenful(int kind, int seed) {
    std::string out = "\x1b[H";
    for (int row = 0; row < 50; ++row) {
        int column = 0;
        while (column < 196) {
            const int value = (seed * 31 + row * 7 + column * 13) & 0xFF;
            if (kind == 1) {
                out += "\x1b[38;5;" + std::to_string(value) + (value % 3 ? ";49m" : ";48;5;236m");
            }
            if (kind == 2) {
                out += "中文";
                column += 4;
            } else {
                for (int i = 0; i < 4; ++i, ++column) {
                    out.push_back(static_cast<char>('!' + (value + i * 11) % 90));
                }
            }
        }
        out += "\x1b[0m\x1b[K\r\n";
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const int frames = argc > 1 ? std::max(1, std::atoi(argv[1])) : 100;
    const char* names[] = {"ascii", "coloured", "cjk"};
    for (int kind = 0; kind < 3; ++kind) {
        TerminalSession session;
        TerminalWidget widget;
        widget.setSession(&session);
        widget.resize(widget.sizeForGrid(50, 200));
        widget.show();
        QImage image(widget.size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        qint64 painting = 0;
        for (int frame = 0; frame < frames; ++frame) {
            session.terminal().feed(screenful(kind, frame));
            QElapsedTimer timer;
            timer.start();
            widget.viewport()->render(&image);
            painting += timer.nsecsElapsed();
        }
        std::printf("%-10s %6.2f ms per frame (%d x %d cells)\n", names[kind],
                    static_cast<double>(painting) / 1e6 / frames, session.terminal().columns(), session.terminal().rows());
    }
    // Scrolling back a line at a time through a history of coloured text.
    {
        TerminalSession session;
        TerminalWidget widget;
        widget.setSession(&session);
        widget.resize(widget.sizeForGrid(50, 200));
        widget.show();
        QImage image(widget.size() * 2, QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(2);
        for (int i = 0; i < 6; ++i) {
            session.terminal().feed(screenful(1, i));
        }
        std::string lines;
        for (int i = 0; i < 500; ++i) {
            lines += "\x1b[3" + std::to_string(i % 8) + "m" + std::string(150, static_cast<char>('a' + i % 26)) + "\x1b[0m\r\n";
        }
        session.terminal().feed(lines);
        widget.verticalScrollBar()->setRange(0, static_cast<int>(session.terminal().scrollbackSize()));
        widget.viewport()->render(&image);
        QElapsedTimer timer;
        timer.start();
        for (int frame = 0; frame < frames; ++frame) {
            widget.verticalScrollBar()->setValue(100 + frame % 200);
            widget.viewport()->render(&image);
        }
        std::printf("%-10s %6.2f ms per frame\n", "scrolling", static_cast<double>(timer.nsecsElapsed()) / 1e6 / frames);
    }
#ifndef Q_OS_WIN
    // End to end: a program writes 100 MB to a terminal that is shown.
    {
        TerminalSession session;
        TerminalWidget widget;
        widget.setSession(&session);
        widget.resize(widget.sizeForGrid(50, 200));
        widget.show();
        TerminalSession::Options options;
        options.program = QStringLiteral("/bin/sh");
        options.arguments = {QStringLiteral("-c"), QStringLiteral("yes 'The quick brown fox jumps over the lazy dog 0123456789 The quick brown fox jumps' | head -c 100000000")};
        QObject::connect(&session, &TerminalSession::finished, &app, &QApplication::quit);
        QElapsedTimer timer;
        timer.start();
        if (session.start(options)) {
            QApplication::exec();
            std::printf("%-10s %6.1f MB/s\n", "yes", 100000.0 / static_cast<double>(timer.elapsed()));
        }
    }
#endif
    return 0;
}
