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

void SettingsWindow::CreateGeneralPage() {
  auto addGeneral = [this](HWND control) {
    generalControls_.push_back(control);
    return control;
  };
  // ---- 常规页 ----
  addGeneral(Label(L"主题", 20, 70, 80));
  themeButton_ = addGeneral(Button(L"跟随系统", kIdTheme, 110, 64, 300, 30));
  addGeneral(Label(L"强调色", 20, 108, 80));
  accentButton_ = addGeneral(Button(L"设计蓝 #6EA8FF", kIdAccent, 110, 102, 300, 30));
  addGeneral(Label(L"热键", 20, 146, 80));
  hotkeyCapture_ = addGeneral(CreateWindowExW(
      0, kCaptureClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, Scale(110), Scale(142),
      Scale(300), Scale(30), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdHotkeyCaptured)), nullptr, nullptr));
  ApplyFont(hotkeyCapture_);

  // BS_AUTOCHECKBOX 与 BS_OWNERDRAW 共用低位类型字段：两者按位或后类型变成 BS_OWNERDRAW，
  // 控件既不再自动切换勾选，也不再响应 BM_GETCHECK/BM_SETCHECK。所以这里只用 BS_OWNERDRAW，
  // 勾选状态由 settings_.autostart 维护（见 Handle 的 WM_COMMAND 与 DrawButton）。
  autostartCheck_ = addGeneral(CreateWindowExW(
      0, L"BUTTON", L"开机自动启动", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      Scale(20), Scale(184), Scale(300), Scale(26), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAutostart)), nullptr, nullptr));
  ApplyFont(autostartCheck_);
  // 日志等级开关：勾上 = debug（每次按键/悬停都记），不勾 = info（正常使用）。
  logLevelCheck_ = addGeneral(CreateWindowExW(
      0, L"BUTTON", L"详细日志（开发排查用）", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      Scale(20), Scale(216), Scale(300), Scale(26), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLogLevel)), nullptr, nullptr));
  ApplyFont(logLevelCheck_);
  openLogButton_ = addGeneral(Button(L"打开日志", kIdOpenLog, 330, 216, 110, 26));
  showAnimCheck_ = addGeneral(CreateWindowExW(
      0, L"BUTTON", L"唤出动画（轻盈上浮）", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
      Scale(20), Scale(248), Scale(300), Scale(26), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdShowAnim)), nullptr, nullptr));
  ApplyFont(showAnimCheck_);
  addGeneral(CreateWindowExW(
      0, L"STATIC",
      L"快捷操作\n\n"
      L"Tab  切换筛选组          Enter  打开选中项\n"
      L"Shift + Enter  在文件夹中定位          Ctrl + Enter  以管理员身份运行\n"
      L"Esc  隐藏搜索面板",
      WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, Scale(20), Scale(300), Scale(500),
      Scale(110), hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdGeneralHint)), nullptr,
      nullptr));

}
