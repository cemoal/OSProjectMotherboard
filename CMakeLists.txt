cmake_minimum_required(VERSION 3.20)
project(OSProjectMotherboard VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# --- Raylib 5.5 ---
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG 5.5
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(raylib)

# --- Dear ImGui ---
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

# --- rlImGui (Raylib backend for Dear ImGui) ---
FetchContent_Declare(
    rlimgui
    GIT_REPOSITORY https://github.com/raylib-extras/rlImGui.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(rlimgui)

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
set(APP_SOURCES
    src/main.cpp
    src/core/gpu_model.cpp
    src/telemetry/mock_provider.cpp
    src/telemetry/gpu_detail.cpp
    src/telemetry/process_usage.cpp
    src/scene/motherboard_scene.cpp
    src/scene/board_layout.cpp
    src/scene/gpu_die.cpp
    src/scene/journey_route.cpp
    src/scene/memory_path.cpp
    src/scene/gpu_layout.cpp
    src/ui/hud.cpp
    src/ui/process_panel.cpp
    src/ui/gpu_panel.cpp
    src/ui/memory_path_panel.cpp
    src/ui/style.cpp
)

if(UNIX AND NOT APPLE)
    list(APPEND APP_SOURCES src/telemetry/linux_provider.cpp src/telemetry/linux_hardware.cpp src/telemetry/process_usage_linux.cpp)
elseif(WIN32)
    list(APPEND APP_SOURCES
        src/telemetry/windows_provider.cpp src/telemetry/windows_hardware.cpp src/telemetry/process_usage_windows.cpp
    )
endif()

add_executable(${PROJECT_NAME} ${APP_SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    raylib
    imgui_raylib
    ${CMAKE_DL_LIBS}
)

if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE pdh dxgi psapi)
    if(MINGW)
        # Without this the exe only starts where MSYS2's runtime DLLs are on PATH
        target_link_options(${PROJECT_NAME} PRIVATE -static)
    endif()
endif()

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wpedantic)
endif()
