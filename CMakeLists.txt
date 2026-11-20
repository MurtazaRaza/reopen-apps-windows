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
    src/core/geometry.cpp
    src/core/log.cpp
    src/core/paths.cpp
    src/core/snapshot.cpp
    src/core/strutil.cpp
    src/adapters/generic_adapter.cpp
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
    src/shell/cli.cpp)
target_include_directories(reopener_core PUBLIC src)
target_include_directories(reopener_core SYSTEM PUBLIC third_party)
target_link_libraries(reopener_core PUBLIC
    user32 advapi32 shell32 ole32 propsys dwmapi shcore secur32 ntdll userenv)

add_executable(reopener
    src/main.cpp
    res/reopener.rc
    res/reopener.manifest)
target_link_libraries(reopener PRIVATE reopener_core)

enable_testing()
add_executable(reopener_tests
    tests/test_main.cpp
    tests/test_cmdline.cpp
    tests/test_desktop_plan.cpp
    tests/test_generic_adapter.cpp
    tests/test_geometry.cpp
    tests/test_launch_plan.cpp
    tests/test_launcher.cpp
    tests/test_layout.cpp
    tests/test_matcher.cpp
    tests/test_snapshot.cpp
    tests/test_window_filter.cpp)
target_link_libraries(reopener_tests PRIVATE reopener_core)
add_test(NAME unit COMMAND reopener_tests)
