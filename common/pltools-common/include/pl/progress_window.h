// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Small topmost progress window shown when a pltools front-end is launched
// without a console (for example from DxO PhotoLab).
#pragma once

#include <cstddef>
#include <string>

namespace pl {

class ProgressWindow {
 public:
  ProgressWindow();
  ~ProgressWindow();
  ProgressWindow(const ProgressWindow&) = delete;
  ProgressWindow& operator=(const ProgressWindow&) = delete;

  // Creates the window on a dedicated UI thread. Returns false when the
  // window could not be created; the caller can simply continue without it.
  // The caller supplies the complete window title (typically "<tool> <ver>").
  bool Start(const std::wstring& title, size_t total);

  // done = number of completely processed inputs (0..total). With a single
  // input the window shows an animated indeterminate bar.
  void Update(size_t done);

  // Closes the window and joins the UI thread. Safe to call repeatedly.
  void Close();

 private:
  struct Impl;
  Impl* impl_;
};

}  // namespace pl
