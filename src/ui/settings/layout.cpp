#include "ui/settings/controls.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>

#include <algorithm>

#include "core/log.h"
#include "platform/hotkey.h"
#include "platform/system.h"

using namespace settings_ui;

void SettingsWindow::ApplyFont(HWND control) {
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
}

HWND SettingsWindow::Label(const wchar_t* text, int x, int y, int width) {
  auto control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
      Scale(x), Scale(y), Scale(width), Scale(20), hwnd_, nullptr, nullptr, nullptr);
  ApplyFont(control);
  return control;
}

HWND SettingsWindow::Button(const wchar_t* text, int id, int x, int y, int width, int height) {
  auto control = CreateWindowExW(0, L"BUTTON", text,
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      Scale(x), Scale(y), Scale(width), Scale(height), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
  ApplyFont(control);
  return control;
}

void SettingsWindow::CreateControls() {
  if (font_) DeleteObject(font_);
  if (backgroundBrush_) DeleteObject(backgroundBrush_);
  if (controlBrush_) DeleteObject(controlBrush_);
  font_ = CreateFontW(-MulDiv(10, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                      DEFAULT_PITCH, L"Segoe UI Variable Text");
  backgroundBrush_ = CreateSolidBrush(kBackground);
  controlBrush_ = CreateSolidBrush(kControl);
  // 页签（共用，不属于任何一页）
  tabGeneral_ = Button(L"常规", kIdTabGeneral, 20, 12, 120, 34);
  tabIndex_ = Button(L"索引", kIdTabIndex, 146, 12, 120, 34);
  tabFilter_ = Button(L"筛选", kIdTabFilter, 272, 12, 120, 34);
  tabAbout_ = Button(L"关于", kIdTabAbout, 398, 12, 120, 34);

  CreateGeneralPage();
  CreateIndexPage();
  CreateFilterPage();
  CreateAboutPage();
  for (HWND control : generalControls_) ApplyFont(control);
  // ---- 共用 ----
  status_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, Scale(20),
                            Scale(454), Scale(500), Scale(40), hwnd_,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatus)), nullptr,
                            nullptr);
  ApplyFont(status_);

  Button(L"应用", kIdApply, 208, 498, 84, 32);
  Button(L"保存", kIdSave, 300, 498, 100, 32);
  Button(L"取消", kIdCancel, 410, 498, 96, 32);

  const BOOL dark = TRUE;
  DwmSetWindowAttribute(hwnd_, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
}

void SettingsWindow::SetPage(int page) {
  currentPage_ = (page >= 0 && page <= 3) ? page : 0;
  for (HWND control : generalControls_) {
    ShowWindow(control, currentPage_ == 0 ? SW_SHOW : SW_HIDE);
  }
  for (HWND control : indexControls_) {
    ShowWindow(control, currentPage_ == 1 ? SW_SHOW : SW_HIDE);
  }
  for (HWND control : filterControls_) {
    ShowWindow(control, currentPage_ == 2 ? SW_SHOW : SW_HIDE);
  }
  for (HWND control : aboutControls_) {
    ShowWindow(control, currentPage_ == 3 ? SW_SHOW : SW_HIDE);
  }
  InvalidateRect(tabGeneral_, nullptr, FALSE);
  InvalidateRect(tabIndex_, nullptr, FALSE);
  InvalidateRect(tabFilter_, nullptr, FALSE);
  InvalidateRect(tabAbout_, nullptr, FALSE);
  // 只在这一刻读一次状态，不自动轮询（避免状态块一直闪）。
  if (currentPage_ == 1) RefreshIndexInfo();
  if (currentPage_ == 3) RefreshAboutInfo();
}
