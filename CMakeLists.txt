cmake_minimum_required(VERSION 3.20)
project(wareast_esp C CXX)
enable_language(RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -s")
set(CMAKE_C_FLAGS_RELEASE "-O2 -s")

set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC
  ${IMGUI}/imgui.cpp
  ${IMGUI}/imgui_draw.cpp
  ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/backends/imgui_impl_dx11.cpp
  ${IMGUI}/backends/imgui_impl_win32.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_DEFINE_MATH_OPERATORS)

set(MH ${CMAKE_SOURCE_DIR}/third_party/minhook)
add_library(minhook STATIC
  ${MH}/src/buffer.c
  ${MH}/src/hook.c
  ${MH}/src/trampoline.c
  ${MH}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${MH}/include ${MH}/src)
target_compile_definitions(minhook PRIVATE _WIN32_WINNT=0x0601)

add_library(wareast_esp SHARED
  src/dllmain.cpp
  src/game.cpp
  src/esp.cpp
  src/hook.cpp
  src/menu.cpp)
target_include_directories(wareast_esp PRIVATE src)
target_compile_definitions(wareast_esp PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_link_libraries(wareast_esp PRIVATE imgui minhook d3d11 dxgi d3dcompiler dwmapi user32 gdi32)
set_target_properties(wareast_esp PROPERTIES
  PREFIX "" OUTPUT_NAME "wareast_esp"
  LINK_FLAGS "-static -static-libgcc -static-libstdc++ -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va")

add_executable(wareast_loader tools/loader.cpp)
set_target_properties(wareast_loader PROPERTIES
  OUTPUT_NAME "wareast_loader"
  LINK_FLAGS "-static -static-libgcc -static-libstdc++")

# v14 standalone launcher: DLL is embedded as RCDATA 101 and auto-injected.
# embed.rc lives in the build dir next to wareast_esp.dll so windres finds it.
configure_file(${CMAKE_SOURCE_DIR}/tools/embed.rc ${CMAKE_BINARY_DIR}/embed.rc COPYONLY)
set_source_files_properties(${CMAKE_BINARY_DIR}/embed.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_BINARY_DIR}/wareast_esp.dll")
add_executable(wareast tools/auto_loader.cpp ${CMAKE_BINARY_DIR}/embed.rc)
add_dependencies(wareast wareast_esp)
set_target_properties(wareast PROPERTIES
  OUTPUT_NAME "wareast"
  LINK_FLAGS "-static -static-libgcc -static-libstdc++ -Wl,--dynamicbase -Wl,--nxcompat -Wl,--high-entropy-va")
