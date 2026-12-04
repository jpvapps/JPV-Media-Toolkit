# JPV Media Toolkit native engine (FFmpeg-based conversion, inspection,
# repair, recovery and authorised decryption).
# FFmpeg location:
#   - Windows / Android: -DJMT_FFMPEG_DIR=<dir with include/ and lib/> (CI downloads / builds it)
#   - Linux (tests): pkg-config (PKG_CONFIG_PATH pointing at an LGPL build)
cmake_minimum_required(VERSION 3.14)
project(jmt_engine LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
option(JMT_BUILD_TESTS "Build native tests" OFF)
option(JMT_WITH_PLAYER "Include the preview player (miniaudio)" ON)
set(JMT_FFMPEG_DIR "" CACHE PATH "FFmpeg install prefix (include/, lib/)")
set(JMT_FFMPEG_ANDROID_ROOT "" CACHE PATH "Android: folder with one FFmpeg prefix per ABI")
if(ANDROID AND JMT_FFMPEG_ANDROID_ROOT AND NOT JMT_FFMPEG_DIR)
  set(JMT_FFMPEG_DIR "${JMT_FFMPEG_ANDROID_ROOT}/${ANDROID_ABI}")
endif()

# New toolkit code (namespace jmt)
set(JMT_CORE
  ${CMAKE_CURRENT_SOURCE_DIR}/core/common.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/capabilities.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/inspect.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/identify.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/plan_validate.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/transcode.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/mp4atoms.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/health.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/repair.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/reconstruct.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/recover.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/crypto.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/core/frames.cpp)
# Reused unchanged from JPV Video Editor 1.1.0 (namespace ve): media access and
# the preview player (see docs/REUSE.md and docs/REUSED_FROM_VIDEO_EDITOR_1.1.0.sha256)
set(JMT_REUSED
  ${CMAKE_CURRENT_SOURCE_DIR}/reused/model.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/reused/media.cpp)
if(JMT_WITH_PLAYER)
  list(APPEND JMT_REUSED
    ${CMAKE_CURRENT_SOURCE_DIR}/reused/miniaudio_impl.c
    ${CMAKE_CURRENT_SOURCE_DIR}/reused/compositor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/reused/audio.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/reused/player.cpp)
endif()
add_library(jmt_core STATIC ${JMT_CORE} ${JMT_REUSED})
target_include_directories(jmt_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(JMT_WITH_PLAYER)
  target_compile_definitions(jmt_core PUBLIC JMT_WITH_PLAYER=1)
endif()

set(FF_LIBS avformat avcodec avfilter swscale swresample avutil)
if(JMT_FFMPEG_DIR)
  target_include_directories(jmt_core PUBLIC ${JMT_FFMPEG_DIR}/include)
  foreach(l ${FF_LIBS})
    find_library(FF_${l} NAMES ${l} PATHS ${JMT_FFMPEG_DIR}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    target_link_libraries(jmt_core PUBLIC ${FF_${l}})
  endforeach()
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(FF REQUIRED IMPORTED_TARGET libavformat libavcodec libavfilter libswscale libswresample libavutil)
  target_link_libraries(jmt_core PUBLIC PkgConfig::FF)
endif()
if(MSVC)
  target_compile_options(jmt_core PRIVATE /O2 /EHsc /utf-8 /bigobj /D_USE_MATH_DEFINES)
else()
  target_compile_options(jmt_core PRIVATE -O2 -fvisibility=hidden -Wall -Wno-unused-parameter -Wno-sign-compare)
endif()
if(ANDROID)
  target_link_libraries(jmt_core PUBLIC log dl m android)
elseif(WIN32)
  target_link_libraries(jmt_core PUBLIC ole32)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(jmt_core PUBLIC Threads::Threads dl m)
endif()

add_library(jmt_engine SHARED ${CMAKE_CURRENT_SOURCE_DIR}/jmt_api.cpp)
target_link_libraries(jmt_engine PRIVATE jmt_core)
if(ANDROID)
  # 16 KB page alignment (Android 15+ devices)
  target_link_options(jmt_engine PRIVATE "-Wl,-z,max-page-size=16384")
endif()

if(JMT_BUILD_TESTS)
  target_compile_definitions(jmt_core PUBLIC JMT_TEST_INTERNALS=1)
  add_executable(jmt_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main.cpp)
  target_link_libraries(jmt_tests PRIVATE jmt_core)
  add_executable(jmt_fuzz ${CMAKE_CURRENT_SOURCE_DIR}/tests/fuzz_main.cpp)
  target_link_libraries(jmt_fuzz PRIVATE jmt_core)
endif()
