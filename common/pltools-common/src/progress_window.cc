// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 QQK
#include "pl/progress_window.h"

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <mutex>
#include <thread>

namespace pl {
namespace {

constexpr wchar_t kWindowClass[] = L"PltCommonProgressWindow";
constexpr UINT kMsgUpdate = WM_APP + 1;
constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 80;
constexpr int kClientWidth = 340;
constexpr int kClientHeight = 68;

}  // namespace

struct ProgressWindow::Impl {
  std::mutex mutex;
  std::condition_variable cv;
  std::thread thread;
  HWND hwnd = nullptr;
  size_t total = 0;
  size_t done = 0;
  size_t phase = 0;  // UI thread only
  bool ready = false;
  bool closing = false;

  static ATOM EnsureClass() {
    static ATOM atom = []() -> ATOM {
      WNDCLASSEXW wc = {};
      wc.cbSize = sizeof(wc);
      wc.style = CS_HREDRAW | CS_VREDRAW;
      wc.lpfnWndProc = &Impl::WndProc;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      wc.lpszClassName = kWindowClass;
      return RegisterClassExW(&wc);
    }();
    return atom;
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam,
                                  LPARAM lparam) {
    Impl* self =
        reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
      case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wparam, lparam);
      }
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT:
        if (self) {
          self->Paint(hwnd);
        } else {
          PAINTSTRUCT ps;
          BeginPaint(hwnd, &ps);
          EndPaint(hwnd, &ps);
        }
        return 0;
      case WM_TIMER:
        if (self && wparam == kTimerId) {
          self->phase += 4;
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
        break;
      case kMsgUpdate:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
      case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
        PostQuitMessage(0);
        return 0;
      case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (self) {
          std::lock_guard<std::mutex> lock(self->mutex);
          if (self->hwnd == hwnd) self->hwnd = nullptr;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
      default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  void Run(const std::wstring& title) {
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    RECT rc = {0, 0, kClientWidth, kClientHeight};
    AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    RECT work = {};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
      x = work.left + ((work.right - work.left) - w) / 2;
      y = work.top + ((work.bottom - work.top) - h) / 2;
    }
    HWND created = CreateWindowExW(
        ex_style, kWindowClass, title.c_str(), style, x, y, w, h, nullptr,
        nullptr, GetModuleHandleW(nullptr), this);
    if (!created) {
      {
        std::lock_guard<std::mutex> lock(mutex);
        hwnd = nullptr;
        ready = true;
      }
      cv.notify_all();
      return;
    }
    bool should_close = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      should_close = closing;
    }
    if (!should_close) {
      // Show before signaling readiness so even a fast single-file run
      // briefly displays the window before the caller can close it.
      ShowWindow(created, SW_SHOWNOACTIVATE);
      UpdateWindow(created);
      if (total <= 1) SetTimer(created, kTimerId, kTimerMs, nullptr);
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      hwnd = created;
      ready = true;
      should_close = should_close || closing;
    }
    cv.notify_all();
    if (should_close) {
      DestroyWindow(created);
      return;
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  void Paint(HWND window) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(window, &ps);
    RECT rc;
    GetClientRect(window, &rc);
    size_t total_snapshot = 1;
    size_t done_snapshot = 0;
    {
      std::lock_guard<std::mutex> lock(mutex);
      total_snapshot = total;
      done_snapshot = done;
    }
    FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
    HGDIOBJ old_font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
    wchar_t text[80];
    if (total_snapshot <= 1) {
      wcscpy_s(text, L"Processing...");
    } else {
      if (done_snapshot > total_snapshot) done_snapshot = total_snapshot;
      const int percent = (int)(((long long)done_snapshot * 100 +
                                 (long long)total_snapshot / 2) /
                                (long long)total_snapshot);
      swprintf_s(text, ARRAYSIZE(text), L"%d%%  (%zu / %zu)", percent,
                 done_snapshot, total_snapshot);
    }
    RECT text_rc = {12, 7, rc.right - 12, 29};
    DrawTextW(dc, text, -1, &text_rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    RECT bar = {16, 34, rc.right - 16, 58};
    RECT inner = bar;
    InflateRect(&inner, -1, -1);
    HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(dc, &inner, white);
    DeleteObject(white);
    const int inner_width = inner.right - inner.left;
    HBRUSH green = CreateSolidBrush(RGB(6, 176, 37));
    if (total_snapshot <= 1) {
      int chunk = inner_width * 30 / 100;
      if (chunk < 12) chunk = inner_width;
      int span = inner_width - chunk;
      if (span < 1) span = 1;
      const int period = span * 2;
      int pos = (int)(phase % (size_t)period);
      if (pos > span) pos = period - pos;
      RECT filled = {inner.left + pos, inner.top, inner.left + pos + chunk,
                     inner.bottom};
      FillRect(dc, &filled, green);
    } else {
      if (done_snapshot > total_snapshot) done_snapshot = total_snapshot;
      const int filled_width = (int)(((long long)done_snapshot * inner_width) /
                                     (long long)total_snapshot);
      if (filled_width > 0) {
        RECT filled = {inner.left, inner.top, inner.left + filled_width,
                       inner.bottom};
        FillRect(dc, &filled, green);
      }
    }
    DeleteObject(green);
    FrameRect(dc, &bar, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SelectObject(dc, old_font);
    EndPaint(window, &ps);
  }
};

ProgressWindow::ProgressWindow() : impl_(new Impl()) {}

ProgressWindow::~ProgressWindow() {
  Close();
  delete impl_;
  impl_ = nullptr;
}

bool ProgressWindow::Start(const std::wstring& title, size_t total) {
  if (!impl_) return false;
  if (Impl::EnsureClass() == 0) return false;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->total = total;
    impl_->done = 0;
    impl_->phase = 0;
    impl_->ready = false;
    impl_->closing = false;
    impl_->hwnd = nullptr;
  }
  Impl* impl = impl_;
  try {
    impl->thread = std::thread([impl, title]() { impl->Run(title); });
  } catch (...) {
    return false;
  }
  std::unique_lock<std::mutex> lock(impl->mutex);
  const bool signaled = impl->cv.wait_for(
      lock, std::chrono::seconds(3), [impl]() { return impl->ready; });
  if (!signaled) impl->closing = true;
  return impl->hwnd != nullptr;
}

void ProgressWindow::Update(size_t done) {
  if (!impl_) return;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->done = done;
  if (impl_->hwnd) PostMessageW(impl_->hwnd, kMsgUpdate, 0, 0);
}

void ProgressWindow::Close() {
  if (!impl_ || !impl_->thread.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->closing = true;
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
  }
  impl_->thread.join();
}

}  // namespace pl
