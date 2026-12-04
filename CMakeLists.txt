cmake_minimum_required(VERSION 3.18)
project(wintopnv C RC)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(WTP_SOURCES
    src/app/main.c
    src/app/sampler.c
    src/app/graph.c
    src/app/stats.c
    src/app/proclist.c
    src/model/derive.c
    src/model/device.c
    src/model/history.c
    src/model/process.c
    src/platform/time.c
    src/platform/process.c
    src/providers/wddm.c
    src/providers/match.c
    src/providers/nvidia.c
    src/app/app.rc
)

add_executable(wintopnv WIN32 ${WTP_SOURCES})

target_compile_definitions(wintopnv PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_include_directories(wintopnv PRIVATE src src/app)
target_link_libraries(wintopnv PRIVATE
    comctl32 dxgi pdh psapi advapi32 user32 gdi32 shell32)

if(NOT MSVC)
    message(FATAL_ERROR "wintopnv builds only with MSVC (Visual Studio 2022, Desktop C++ workload)")
endif()
target_compile_options(wintopnv PRIVATE /W4 /WX)
# src/app/app.rc embeds the manifest; do not let the linker add a second one
target_link_options(wintopnv PRIVATE /MANIFEST:NO)
