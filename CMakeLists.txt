cmake_minimum_required(VERSION 3.20)
project(Launcher VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# 导出 compile_commands.json，供 clangd / eglot / vscode 提供跳转、补全、诊断
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Test Concurrent)

add_subdirectory(third_party/QHotkey)

qt_add_executable(launcher WIN32
    src/main.cpp
    src/mainwindow.cpp
    src/core/matcher.cpp
    src/core/pinyin.cpp
    src/core/pinyin_data.cpp
    src/core/usagestore.cpp
    src/core/appsettings.cpp
    src/core/winkeyhook.cpp
    src/plugins/appplugin.cpp
    src/plugins/commandplugin.cpp
    src/plugins/fileplugin.cpp
    src/plugins/webplugin.cpp
    src/ui/resultdelegate.cpp
    src/ui/settingsdialog.cpp
    src/ui/hotkeyedit.cpp
    src/ui/helpdialog.cpp
    src/ui/workspaceswitcher.cpp
)

target_include_directories(launcher PRIVATE src)
target_link_libraries(launcher PRIVATE Qt6::Widgets Qt6::Concurrent qhotkey)

# MinGW 不像 MSVC 自动链接 COM 库，需显式链接（IShellLink / CLSID_ShellLink）
if(WIN32)
    target_link_libraries(launcher PRIVATE ole32 oleaut32 uuid dwmapi propsys shell32)
endif()

# ── 测试 ──────────────────────────────────────────────────────
# Matcher 为纯函数，单独编进测试可执行文件，仅依赖 Qt6::Test（含 Core）
if(WIN32)
    qt_add_executable(lterm WIN32
        src/terminal/main.cpp
        src/terminal/ptyprocess.cpp
        src/terminal/ptyprocess.h
        src/terminal/terminalwidget.cpp
        src/terminal/terminalwidget.h
        src/terminal/terminalwindow.cpp
        src/terminal/terminalwindow.h
        resources/terminal.qrc
    )
    target_include_directories(lterm PRIVATE
        src/terminal
        third_party/libghostty-vt/include
    )
    target_compile_definitions(lterm PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006)
    target_link_libraries(lterm PRIVATE
        Qt6::Widgets
        dwmapi
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libghostty-vt/lib/ghostty-vt.lib"
    )
    add_custom_command(TARGET lterm POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libghostty-vt/bin/ghostty-vt.dll"
            "$<TARGET_FILE_DIR:lterm>/ghostty-vt.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/conpty/x86_64/conpty.dll"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/conpty/x86_64/OpenConsole.exe"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/conpty/x86_64/OpenConsoleProxy.dll"
            "$<TARGET_FILE_DIR:lterm>/"
        COMMENT "Copy ghostty-vt.dll and bundled ConPTY next to lterm.exe"
    )
endif()

enable_testing()

qt_add_executable(matcher_test
    tests/test_matcher.cpp
    src/core/matcher.cpp
    src/core/pinyin.cpp
    src/core/pinyin_data.cpp
)
target_include_directories(matcher_test PRIVATE src)
target_link_libraries(matcher_test PRIVATE Qt6::Test)
add_test(NAME matcher_test COMMAND matcher_test)
