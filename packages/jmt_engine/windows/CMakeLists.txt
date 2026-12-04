# Builds the native engine DLL and bundles it - together with the FFmpeg DLLs -
# with the Flutter Windows app, so users never install FFmpeg themselves.
#
# FFmpeg: JMT_FFMPEG_DIR (CMake cache variable or environment variable) points at
# an LGPL shared build with include/, lib/ and bin/ (e.g. BtbN
# ffmpeg-n8.0-latest-win64-lgpl-shared-8.0). scripts/fetch_ffmpeg_windows.ps1
# downloads it. Same FFmpeg build as JPV Video Editor 1.1.0.
cmake_minimum_required(VERSION 3.14)
set(PROJECT_NAME "jmt_engine")
project(${PROJECT_NAME} LANGUAGES C CXX)

if(NOT JMT_FFMPEG_DIR AND DEFINED ENV{JMT_FFMPEG_DIR})
  set(JMT_FFMPEG_DIR "$ENV{JMT_FFMPEG_DIR}" CACHE PATH "" FORCE)
endif()
if(NOT JMT_FFMPEG_DIR)
  message(FATAL_ERROR "jmt_engine: set JMT_FFMPEG_DIR to an FFmpeg LGPL shared build (see BUILD_GUIDE.md)")
endif()

set(JMT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../src" "${CMAKE_CURRENT_BINARY_DIR}/shared")

file(GLOB JMT_FFMPEG_DLLS "${JMT_FFMPEG_DIR}/bin/*.dll")
set(jmt_engine_bundled_libraries
  $<TARGET_FILE:jmt_engine>
  ${JMT_FFMPEG_DLLS}
  PARENT_SCOPE
)
