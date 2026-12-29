# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
cmake_minimum_required(VERSION 3.20)
project(pljpegli LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Match the /MT static CRT used by the jpegli tools (JPEGLI_STATIC=ON).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Paths to the jpegli source checkout and its CMake build tree.
set(JPEGLI_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../jpegli" CACHE PATH "jpegli source dir")
set(JPEGLI_BUILD "${CMAKE_CURRENT_SOURCE_DIR}/../build/jpegli" CACHE PATH "jpegli build dir")
get_filename_component(JPEGLI_ROOT "${JPEGLI_ROOT}" ABSOLUTE)
get_filename_component(JPEGLI_BUILD "${JPEGLI_BUILD}" ABSOLUTE)

find_package(Git QUIET)
set(JPEGLI_GIT_REV "unknown")
if(GIT_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
    WORKING_DIRECTORY "${JPEGLI_ROOT}"
    OUTPUT_VARIABLE JPEGLI_GIT_REV
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(JPEGLI_GIT_REV STREQUAL "")
    set(JPEGLI_GIT_REV "unknown")
  endif()
endif()

# The repository-root VERSION file is the single source of truth for the
# version (shared by CMake, build.ps1, the CI workflow and tools/release.ps1).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" PLJPEGLI_VERSION LIMIT_COUNT 1)
if(NOT PLJPEGLI_VERSION MATCHES [=[^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?(\+[0-9A-Za-z.-]+)?$]=])
  message(FATAL_ERROR "Invalid or missing VERSION file: '${PLJPEGLI_VERSION}'")
endif()

# Canonical BSD-3-Clause common core vendored at a fixed commit. The snapshot
# and pin file are verified by build.ps1 before configuring.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common/pltools-common" "${CMAKE_CURRENT_BINARY_DIR}/pltools-common")

add_executable(pljpegli WIN32
  src/main.cc
  src/exif.cc
  src/win_decode.cc
  src/encode.cc
)

target_compile_definitions(pljpegli PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
  PLJPEGLI_VERSION="${PLJPEGLI_VERSION}"
  JPEGLI_GIT_REV="${JPEGLI_GIT_REV}"
)

target_compile_options(pljpegli PRIVATE /W4 /utf-8 /permissive-)

target_include_directories(pljpegli PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  "${JPEGLI_ROOT}"                          # lib/jpegli/encode.h
  "${JPEGLI_BUILD}/lib/include/jpegli"      # generated jpeglib.h / jconfig.h
)

target_link_libraries(pljpegli PRIVATE
  plcommon
  "${JPEGLI_BUILD}/lib/jpegli-static.lib"
  "${JPEGLI_BUILD}/third_party/highway/hwy.lib"
)

# Also copy the exe next to the build output for convenience.
add_custom_command(TARGET pljpegli POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:pljpegli>" "${CMAKE_CURRENT_BINARY_DIR}/pljpegli.exe")
