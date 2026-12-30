# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(pltools_common LANGUAGES CXX)
  set(PLCOMMON_STANDALONE ON)
else()
  set(PLCOMMON_STANDALONE OFF)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(plcommon STATIC
  src/text.cc
  src/file_io.cc
  src/path.cc
  src/atomic_write.cc
  src/console.cc
  src/progress_window.cc
  src/exif.cc
  src/tiff_exif.cc
  src/inflate.cc
  src/iptc.cc
  src/job.cc
  src/wic.cc
)
add_library(pl::common ALIAS plcommon)

target_include_directories(plcommon PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_definitions(plcommon PUBLIC
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)

# WIC / COM / Win32 libraries required by the modules in this library are
# usage requirements so consuming tools do not need to duplicate them.
target_link_libraries(plcommon PUBLIC
  windowscodecs
  ole32
  propsys
  shell32
  user32
  gdi32
)

if(MSVC)
  target_compile_options(plcommon PRIVATE /W4 /utf-8 /permissive-)
  # Match the static CRT used by the pltools front-ends and their dependencies.
  set_target_properties(plcommon PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
  )
endif()

set(PLCOMMON_BUILD_TESTS ${PLCOMMON_STANDALONE} CACHE BOOL
    "Build the pltools common core tests")

if(PLCOMMON_BUILD_TESTS)
  enable_testing()
  add_executable(plcommon_tests
    tests/test_main.cc
  )
  target_link_libraries(plcommon_tests PRIVATE plcommon)
  target_compile_options(plcommon_tests PRIVATE /W4 /utf-8 /permissive-)
  set_target_properties(plcommon_tests PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
  )
  add_test(NAME plcommon_tests COMMAND plcommon_tests)
endif()
