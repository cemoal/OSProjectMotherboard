cmake_minimum_required(VERSION 3.20)
project(OSProjectMotherboard VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# Dependencies are pinned to exact commits, so every build gets the code that was tested.
# To move to a newer one, change the commit here, run the tests and update THIRD_PARTY_LICENSES.txt.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(raylib # 5.5
    URL https://github.com/raysan5/raylib/archive/c1ab645ca298a2801097931d1079b10ff7eb9df8.tar.gz)
FetchContent_Declare(imgui # 1.93.2 WIP, 2026-12-23
    URL https://github.com/ocornut/imgui/archive/34e18a4b854a19f7fe8bb4e1185d3e332ab0950f.tar.gz)
FetchContent_Declare(rlimgui # Raylib backend for Dear ImGui, 2026-11-09
    URL https://github.com/raylib-extras/rlImGui/archive/5c17e70e98ae9f50ca94bdcad0e3b3536b46a203.tar.gz)
FetchContent_MakeAvailable(raylib imgui rlimgui)

add_library(imgui_raylib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${rlimgui_SOURCE_DIR}/rlImGui.cpp
)
target_include_directories(imgui_raylib PUBLIC
    ${imgui_SOURCE_DIR}
    ${rlimgui_SOURCE_DIR}
)
target_link_libraries(imgui_raylib PUBLIC raylib)

# --- Main Application ---
# Everything but main() is a library, so the tests run the same code as the app
set(APP_SOURCES
    src/core/app_data.cpp
    src/core/brands.cpp
    src/core/exe_list.cpp
    src/core/part_notes.cpp
    src/core/exe_comparison.cpp
    src/core/exe_detail.cpp
    src/core/gpu_model.cpp
    src/core/intel_igpu.cpp
    src/core/memory_inside.cpp
    src/core/recording.cpp
    src/telemetry/mock_provider.cpp
    src/telemetry/gpu_detail.cpp
    src/telemetry/exe_detail.cpp
    src/telemetry/process_usage.cpp
    src/telemetry/background_provider.cpp
    src/telemetry/self_cost.cpp
    src/telemetry/linux_sensors.cpp
    src/telemetry/recording_player.cpp
    src/scene/motherboard_scene.cpp
    src/scene/logic_view.cpp
    src/scene/hardware.cpp
    src/scene/geometry.cpp
    src/scene/studio.cpp
    src/scene/board_model.cpp
    src/scene/board_layout.cpp
    src/scene/comparison.cpp
    src/scene/gpu_die.cpp
    src/scene/chip_inside.cpp
    src/scene/inside_layout.cpp
    src/scene/journey_route.cpp
    src/scene/memory_path.cpp
    src/scene/gpu_layout.cpp
    src/ui/hud.cpp
    src/ui/process_panel.cpp
    src/ui/start_screen.cpp
    src/ui/tour.cpp
    src/ui/exe_detail_panel.cpp
    src/ui/replay_bar.cpp
    src/ui/gpu_panel.cpp
    src/ui/logic_panel.cpp
    src/ui/inside_panel.cpp
    src/ui/memory_path_panel.cpp
    src/ui/style.cpp
)

if(UNIX AND NOT APPLE)
    list(APPEND APP_SOURCES src/telemetry/linux_provider.cpp src/telemetry/linux_hardware.cpp src/telemetry/process_usage_linux.cpp
        src/telemetry/exe_detail_linux.cpp src/telemetry/powershell_child.cpp)
elseif(WIN32)
    list(APPEND APP_SOURCES
        src/telemetry/windows_provider.cpp src/telemetry/windows_hardware.cpp src/telemetry/process_usage_windows.cpp
        src/telemetry/exe_detail_windows.cpp
    )
endif()

add_library(mb_app STATIC ${APP_SOURCES})
target_include_directories(mb_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(mb_app PUBLIC
    raylib
    imgui_raylib
    ${CMAKE_DL_LIBS}
)

add_executable(${PROJECT_NAME} src/main.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE mb_app)

if(WIN32)
    target_link_libraries(mb_app PUBLIC pdh dxgi psapi version setupapi)
    if(MINGW)
        # Without this the exe only starts where MSYS2's runtime DLLs are on PATH
        target_link_options(mb_app PUBLIC -static)
    endif()
endif()

if(MSVC)
    target_compile_options(mb_app PUBLIC /W4 /permissive- /utf-8)
else()
    target_compile_options(mb_app PUBLIC -Wall -Wextra -Wpedantic)
endif()

# --- Tests: no window, no sensors. ctest --test-dir <build folder> --output-on-failure
include(CTest)
if(BUILD_TESTING)
    add_executable(mb_tests tests/tests.cpp)
    target_link_libraries(mb_tests PRIVATE mb_app)
    if(UNIX AND NOT APPLE)
        set(LINUX_TESTS sensors)
    endif()
    foreach(group recording player controls start usage comparison detail detail_live hardware models laptop sockets brands parts inside opening journey host_link carry_in flip_flop mmu measured_only background ${LINUX_TESTS} provider pair)
        add_test(NAME ${group} COMMAND mb_tests ${group})
        set_tests_properties(${group} PROPERTIES TIMEOUT 60)
    endforeach()
endif()
