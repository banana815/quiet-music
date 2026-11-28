cmake_minimum_required(VERSION 3.24)
project(QuietMusicNative VERSION 0.3.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "This target requires Windows and the MSVC C++ toolchain.")
endif()

add_executable(QuietMusicNative WIN32
  QuietMusic/main.cpp
  QuietMusic/backend.cpp
  QuietMusic/app.manifest
)
target_compile_features(QuietMusicNative PRIVATE cxx_std_20)
target_include_directories(QuietMusicNative PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/QuietMusic"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)
target_compile_definitions(QuietMusicNative PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00
)
target_compile_options(QuietMusicNative PRIVATE /W4 /permissive- /utf-8 /EHsc /guard:cf /sdl)
target_link_options(QuietMusicNative PRIVATE /guard:cf $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
set_property(TARGET QuietMusicNative PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_link_libraries(QuietMusicNative PRIVATE
  comctl32 user32 gdi32 shell32 winhttp shlwapi advapi32 ole32
)

set(QUIET_MUSIC_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../artifacts/native"
    CACHE PATH "Directory for the standalone frontend executable")
set_target_properties(QuietMusicNative PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${QUIET_MUSIC_OUTPUT_DIRECTORY}"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${QUIET_MUSIC_OUTPUT_DIRECTORY}"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${QUIET_MUSIC_OUTPUT_DIRECTORY}"
)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
