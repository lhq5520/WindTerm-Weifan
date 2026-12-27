# wt_transfer: Qt-free file transfer protocols that run inside a terminal session (XMODEM, YMODEM,
# ZMODEM). They are state machines: bytes in, bytes out, no threads and no clock of their own.

add_library(wt_transfer STATIC
    include/wt/transfer/Transfer.h
    src/Crc.h
    src/Files.cpp
    src/Files.h
    src/Transfer.cpp
    src/XYModem.cpp
    src/XYModem.h
    src/ZModem.cpp
    src/ZModem.h)
add_library(wt::transfer ALIAS wt_transfer)

target_include_directories(wt_transfer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(wt_transfer PUBLIC wt::core wt::platform)
wt_configure_target(wt_transfer)
