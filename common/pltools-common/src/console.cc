// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/console.h"

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <system_error>

#include "pl/text.h"

namespace pl {
namespace {

constexpr size_t kMaxLogSize = 2 * 1024 * 1024;

bool IsUsableHandle(HANDLE h) {
  return h != nullptr && h != INVALID_HANDLE_VALUE &&
         GetFileType(h) != FILE_TYPE_UNKNOWN;
}

bool IsRedirectedHandle(HANDLE h) {
  if (!h) return false;
  const DWORD type = GetFileType(h);
  return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
}

void WriteHandle(HANDLE h, const std::wstring& s) {
  if (!h || s.empty()) return;
  DWORD mode = 0;
  if (GetConsoleMode(h, &mode)) {
    size_t off = 0;
    while (off < s.size()) {
      DWORD chunk = (DWORD)std::min<size_t>(s.size() - off, 16384);
      DWORD written = 0;
      if (!WriteConsoleW(h, s.data() + off, chunk, &written, nullptr) ||
          written == 0)
        break;
      off += written;
    }
  } else {
    std::string u = WideToUtf8(s);
    size_t off = 0;
    while (off < u.size()) {
      DWORD chunk = (DWORD)std::min<size_t>(u.size() - off, 1u << 24);
      DWORD written = 0;
      if (!WriteFile(h, u.data() + off, chunk, &written, nullptr) ||
          written == 0)
        break;
      off += written;
    }
  }
}

std::wstring Timestamp() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t buf[32];
  swprintf(buf, 32, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth,
           st.wDay, st.wHour, st.wMinute, st.wSecond);
  return buf;
}

bool IsSimpleAppId(const std::wstring& id) {
  if (id.empty() || id.size() > 64) return false;
  for (wchar_t c : id) {
    const bool ok = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
                    (c >= L'0' && c <= L'9') || c == L'-' || c == L'_';
    if (!ok) return false;
  }
  return true;
}

}  // namespace

void ShowMessageBox(const std::wstring& title, const std::wstring& message,
                    bool is_error) {
  MessageBoxW(nullptr, message.c_str(), title.c_str(),
              (is_error ? MB_ICONERROR : MB_ICONINFORMATION) | MB_OK |
                  MB_SETFOREGROUND);
}

Output::~Output() { Close(); }

void Output::Init(const std::wstring& app_id, bool want_log) {
  std::lock_guard<std::mutex> lock(mutex_);
  app_id_ = IsSimpleAppId(app_id) ? app_id : L"pltools";
  h_out_ = GetStdHandle(STD_OUTPUT_HANDLE);
  h_err_ = GetStdHandle(STD_ERROR_HANDLE);
  if (!IsUsableHandle(h_out_)) h_out_ = nullptr;
  if (!IsUsableHandle(h_err_)) h_err_ = nullptr;
  // Attach to the parent console whenever possible (also when stdout is
  // redirected) so we can tell a terminal launch from a GUI launch such as
  // DxO PhotoLab. If no console exists, a progress window is used instead.
  if (GetConsoleWindow() == nullptr) AttachConsole(ATTACH_PARENT_PROCESS);
  if (!h_out_ && !h_err_ && GetConsoleWindow() != nullptr) {
    h_out_ = CreateFileW(L"CONOUT$", GENERIC_WRITE,
                         FILE_SHARE_WRITE | FILE_SHARE_READ, nullptr,
                         OPEN_EXISTING, 0, nullptr);
    if (h_out_ == INVALID_HANDLE_VALUE) h_out_ = nullptr;
    h_err_ = h_out_;
  }
  has_console_ = (h_out_ != nullptr || h_err_ != nullptr);
  has_redirected_stdio_ =
      IsRedirectedHandle(h_out_) || IsRedirectedHandle(h_err_);
  DWORD out_mode = 0;
  DWORD err_mode = 0;
  h_out_is_console_ = h_out_ != nullptr && GetConsoleMode(h_out_, &out_mode) != 0;
  const bool err_is_console =
      h_err_ != nullptr && GetConsoleMode(h_err_, &err_mode) != 0;
  is_console_attached_ =
      (GetConsoleWindow() != nullptr) || h_out_is_console_ || err_is_console;
  if (want_log) OpenLog();
}

void Output::BeginProgress(int total) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!h_out_is_console_ || total < 2) return;
  progress_total_ = total;
  DrawProgress(0);
}

void Output::UpdateProgress(int done) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!h_out_is_console_ || progress_total_ < 2) return;
  DrawProgress(done);
}

void Output::EndProgress() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (progress_total_ <= 0) return;
  EraseProgress();
  progress_total_ = 0;
}

void Output::Info(const std::wstring& msg) {
  std::lock_guard<std::mutex> lock(mutex_);
  EraseProgress();
  if (h_out_) WriteHandle(h_out_, msg + L"\r\n");
  WriteLog(L"INFO  " + msg);
}

void Output::Error(const std::wstring& msg) {
  std::lock_guard<std::mutex> lock(mutex_);
  EraseProgress();
  if (h_err_) WriteHandle(h_err_, L"error: " + msg + L"\r\n");
  WriteLog(L"ERROR " + msg);
}

void Output::Raw(const std::wstring& msg) {
  std::lock_guard<std::mutex> lock(mutex_);
  EraseProgress();
  if (h_out_) WriteHandle(h_out_, msg);
}

void Output::Close() {
  std::lock_guard<std::mutex> lock(mutex_);
  EraseProgress();
  if (log_) {
    fclose(log_);
    log_ = nullptr;
  }
}

void Output::EraseProgress() {
  if (!progress_visible_ || !h_out_) return;
  std::wstring blank(progress_last_len_, L' ');
  WriteHandle(h_out_, L"\r" + blank + L"\r");
  progress_visible_ = false;
  progress_last_len_ = 0;
}

void Output::DrawProgress(int done) {
  if (!h_out_is_console_ || progress_total_ < 2) return;
  if (done < 0) done = 0;
  if (done > progress_total_) done = progress_total_;
  int digits = 1;
  for (int t = progress_total_; t >= 10; t /= 10) ++digits;
  int width = 80;
  CONSOLE_SCREEN_BUFFER_INFO csbi;
  if (GetConsoleScreenBufferInfo(h_out_, &csbi)) {
    int w = (int)(csbi.srWindow.Right - csbi.srWindow.Left) + 1;
    if (w > 0) width = w;
  }
  // Fixed characters: brackets, spaces, percent, parentheses and slashes.
  int bar = width - (11 + digits * 2);
  if (bar > 20) bar = 20;
  if (bar < 4) {
    EraseProgress();
    return;
  }
  int filled = (int)(((long long)done * bar) / progress_total_);
  if (filled > bar) filled = bar;
  int percent =
      (int)(((long long)done * 100 + progress_total_ / 2) / progress_total_);
  wchar_t tail[64];
  swprintf(tail, 64, L" %3d%% (%*d/%d)", percent, digits, done, progress_total_);
  std::wstring line;
  line.reserve((size_t)bar + 40);
  line += L'[';
  line.append((size_t)filled, L'#');
  line.append((size_t)(bar - filled), L'-');
  line += L']';
  line += tail;
  std::wstring out = L"\r" + line;
  if (progress_last_len_ > line.size()) {
    out.append(progress_last_len_ - line.size(), L' ');
  }
  out += L'\r';
  WriteHandle(h_out_, out);
  progress_visible_ = true;
  if (line.size() > progress_last_len_) progress_last_len_ = line.size();
}

void Output::OpenLog() {
  try {
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    std::error_code ec;
    std::filesystem::path dir;
    if (n > 0 && n < MAX_PATH) {
      dir = std::filesystem::path(local) / app_id_;
    } else {
      std::filesystem::path tmp = std::filesystem::temp_directory_path(ec);
      if (ec || tmp.empty()) return;
      dir = tmp / app_id_;
    }
    std::filesystem::create_directories(dir, ec);
    if (ec) return;
    std::filesystem::path file = dir / (app_id_ + L".log");
    if (std::filesystem::exists(file, ec) &&
        std::filesystem::file_size(file, ec) > kMaxLogSize) {
      std::filesystem::path old = dir / (app_id_ + L".log.old");
      std::filesystem::remove(old, ec);
      std::filesystem::rename(file, old, ec);
    }
    if (_wfopen_s(&log_, file.c_str(), L"ab") != 0) log_ = nullptr;
  } catch (...) {
    log_ = nullptr;
  }
}

void Output::WriteLog(const std::wstring& line) {
  if (!log_) return;
  std::string u = WideToUtf8(Timestamp() + L" " + line + L"\r\n");
  fwrite(u.data(), 1, u.size(), log_);
  fflush(log_);
}

}  // namespace pl
