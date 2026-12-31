// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
//
// Console, stderr and per-user log output. The application identifier is used
// for the log directory and file name (%LOCALAPPDATA%\<id>\<id>.log).
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <mutex>
#include <string>

namespace pl {

// Shows a foreground message box. Callers decide when a dialog is appropriate
// (for example only when no console is attached and gui_errors is enabled).
void ShowMessageBox(const std::wstring& title, const std::wstring& message,
                    bool is_error);

// Console/log output. Info/Error/Raw and the progress methods may be called
// concurrently from worker threads. Init() and Close() must not overlap other
// calls (normally Init() runs before workers start and Close() after they join).
class Output {
 public:
  Output() = default;
  ~Output();
  Output(const Output&) = delete;
  Output& operator=(const Output&) = delete;

  // `app_id` must be a simple ASCII identifier such as "plavif".
  void Init(const std::wstring& app_id, bool want_log);

  bool has_console() const { return has_console_; }
  bool is_console_attached() const { return is_console_attached_; }
  bool has_redirected_stdio() const { return has_redirected_stdio_; }

  // Simple file-level progress bar for 2 or more inputs on a real console.
  // Nothing is written to the log file and nothing is shown when stdout is
  // redirected or the process has no console (a progress window is used then).
  void BeginProgress(int total);
  void UpdateProgress(int done);
  void EndProgress();

  void Info(const std::wstring& msg);
  void Error(const std::wstring& msg);
  void Raw(const std::wstring& msg);

  void Close();

 private:
  void EraseProgress();
  void DrawProgress(int done);
  void OpenLog();
  void WriteLog(const std::wstring& line);

  std::wstring app_id_;
  HANDLE h_out_ = nullptr;
  HANDLE h_err_ = nullptr;
  bool has_console_ = false;
  bool is_console_attached_ = false;
  bool has_redirected_stdio_ = false;
  bool h_out_is_console_ = false;
  int progress_total_ = 0;
  bool progress_visible_ = false;
  size_t progress_last_len_ = 0;
  FILE* log_ = nullptr;
  std::mutex mutex_;
};

}  // namespace pl
