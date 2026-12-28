# wt_session: Qt-free application model (themes, key bindings, settings, session profiles,
# reconnect policy, session logs, command history) and its JSON persistence.

add_library(wt_session STATIC
    include/wt/session/Address.h
    include/wt/session/Backoff.h
    include/wt/session/CommandHistory.h
    include/wt/session/HostStats.h
    include/wt/session/Import.h
    include/wt/session/Keymap.h
    include/wt/session/SessionLog.h
    include/wt/session/SessionProfile.h
    include/wt/session/Settings.h
    include/wt/session/Theme.h
    include/wt/session/Workspace.h
    src/Address.cpp
    src/Backoff.cpp
    src/CommandHistory.cpp
    src/HostStats.cpp
    src/Import.cpp
    src/Keymap.cpp
    src/SessionLog.cpp
    src/SessionProfile.cpp
    src/Settings.cpp
    src/Theme.cpp
    src/Workspace.cpp)
add_library(wt::session ALIAS wt_session)

target_include_directories(wt_session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(wt_session PUBLIC wt::core wt::terminal wt::platform)
wt_configure_target(wt_session)
