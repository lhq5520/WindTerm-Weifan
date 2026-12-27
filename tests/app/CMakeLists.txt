find_package(Qt6 REQUIRED COMPONENTS Test)

set(CMAKE_AUTOMOC ON)

function(wt_add_gui_test name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE wt_app Qt6::Test)
    wt_configure_target(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        LABELS "integration;gui"
        TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()

wt_add_gui_test(wt_protocol_app_tests ProtocolAppTests.cpp)
wt_add_gui_test(wt_window_tools_tests WindowToolsTests.cpp)
if(NOT WIN32) # tmux does not exist there
    wt_add_gui_test(wt_tmux_app_tests TmuxAppTests.cpp)
endif()
wt_add_gui_test(wt_transfer_app_tests TransferAppTests.cpp)
if(WT_SZ AND WT_RZ AND NOT WIN32)
    target_compile_definitions(wt_transfer_app_tests PRIVATE WT_SZ="${WT_SZ}" WT_RZ="${WT_RZ}")
endif()
if(WIN32)
    wt_add_gui_test(wt_windows_app_tests WindowsAppTests.cpp)
else()
    # These drive the app with /bin/sh scripts.
    wt_add_gui_test(wt_app_tests AppTests.cpp)
    wt_add_gui_test(wt_workspace_tests WorkspaceTests.cpp)
    wt_add_gui_test(wt_feature_tests FeatureTests.cpp)
    wt_add_gui_test(wt_credential_tests CredentialTests.cpp)
endif()

if(WT_HAVE_SSH AND NOT WIN32)
    wt_add_gui_test(wt_ssh_app_tests SshAppTests.cpp)
    target_include_directories(wt_ssh_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/support)
    set_tests_properties(wt_ssh_app_tests PROPERTIES LABELS "integration;gui;ssh" TIMEOUT 300)
endif()
