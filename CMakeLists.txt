cmake_minimum_required(VERSION 3.24)

project(Reopener VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: the exe has to run from anywhere with nothing installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000C
    REOPENER_VERSION="${PROJECT_VERSION}")
add_compile_options(/W4 /permissive- /utf-8 /EHsc)

add_library(reopener_core STATIC
    src/core/cmdline.cpp
    src/core/config.cpp
    src/core/geometry.cpp
    src/core/log.cpp
    src/core/paths.cpp
    src/core/snapshot.cpp
    src/core/strutil.cpp
    src/adapters/adapters.cpp
    src/adapters/chrome_adapter.cpp
    src/adapters/cursor_adapter.cpp
    src/adapters/explorer_adapter.cpp
    src/adapters/generic_adapter.cpp
    src/adapters/unity_adapter.cpp
    src/capture/capture.cpp
    src/capture/logon.cpp
    src/capture/monitors.cpp
    src/capture/process_info.cpp
    src/capture/window_enum.cpp
    src/capture/window_filter.cpp
    src/restore/desktop_plan.cpp
    src/restore/launch_plan.cpp
    src/restore/launcher.cpp
    src/restore/layout.cpp
    src/restore/matcher.cpp
    src/restore/orchestrator.cpp
    src/restore/place_only.cpp
    src/restore/placer.cpp
    src/restore/window_watcher.cpp
    src/vdesk/vdesk_controller.cpp
    src/vdesk/vdesk_reader.cpp
    src/shell/cli.cpp
    src/shell/confirm.cpp
    src/shell/hotkey.cpp
    src/shell/power.cpp
    src/shell/preview.cpp
    src/shell/report.cpp
    src/shell/startup.cpp
    src/shell/tray.cpp
    src/shell/tray_icon.cpp)
target_include_directories(reopener_core PUBLIC src)
target_include_directories(reopener_core SYSTEM PUBLIC third_party)
target_link_libraries(reopener_core PUBLIC
    user32 gdi32 advapi32 shell32 ole32 propsys dwmapi shcore secur32 ntdll userenv version)

add_executable(reopener
    src/main.cpp
    res/reopener.rc
    res/reopener.manifest)
target_link_libraries(reopener PRIVATE reopener_core)

# The same program without a console, for what runs at sign-in: nothing may flash on screen.
add_executable(reopenerw WIN32
    src/mainw.cpp
    res/reopener.rc
    res/reopener.manifest)
target_link_libraries(reopenerw PRIVATE reopener_core)

enable_testing()
add_executable(reopener_tests
    tests/test_main.cpp
    tests/test_adapters.cpp
    tests/test_cmdline.cpp
    tests/test_config.cpp
    tests/test_desktop_plan.cpp
    tests/test_generic_adapter.cpp
    tests/test_geometry.cpp
    tests/test_launch_plan.cpp
    tests/test_launcher.cpp
    tests/test_layout.cpp
    tests/test_matcher.cpp
    tests/test_preview.cpp
    tests/test_snapshot.cpp
    tests/test_startup.cpp
    tests/test_window_filter.cpp)
target_link_libraries(reopener_tests PRIVATE reopener_core)
add_test(NAME unit COMMAND reopener_tests)

# A stand-in window for the smoke tests that must not start a real app (tests/smoke/unity.ps1).
add_executable(fakeapp WIN32 tests/helpers/fake_app.cpp res/reopener.manifest)
