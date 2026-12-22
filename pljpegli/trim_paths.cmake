# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 QQK
#
# Injected via CMAKE_PROJECT_INCLUDE into every CMake project of the build
# (libjpeg-turbo, jpegli, pljpegli) so that MSVC does not embed the builder's
# absolute source paths in __FILE__ strings inside the binaries.
#
# PLJPEGLI_TRIM_ROOT is passed by build.ps1 at configure time and is never
# hard-coded in the repository.
if(MSVC AND DEFINED PLJPEGLI_TRIM_ROOT AND NOT PLJPEGLI_TRIM_ROOT STREQUAL "")
  file(TO_NATIVE_PATH "${PLJPEGLI_TRIM_ROOT}" _pljpegli_trim_root)
  string(REGEX REPLACE "[/\\\\]+$" "" _pljpegli_trim_root "${_pljpegli_trim_root}")
  add_compile_options(
    "$<$<COMPILE_LANGUAGE:C,CXX>:/d1trimfile:${_pljpegli_trim_root}>")
endif()
