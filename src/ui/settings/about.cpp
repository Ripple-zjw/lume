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

void SettingsWindow::CreateAboutPage() {
  auto addAbout = [this](HWND control) {
    aboutControls_.push_back(control);
    return control;
  };
  // ---- 关于页 ----
  aboutInfo_ = addAbout(CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX,
                                        Scale(20), Scale(64), Scale(500), Scale(330), hwnd_,
                                        nullptr, nullptr, nullptr));
  ApplyFont(aboutInfo_);
  copyInfoButton_ = addAbout(Button(L"复制版本信息", kIdCopyInfo, 20, 412, 140, 30));
  aboutHint_ = addAbout(CreateWindowExW(
      0, L"STATIC", L"含版本、系统、Everything 状态与数据目录", WS_CHILD | SS_LEFT | SS_NOPREFIX,
      Scale(170), Scale(418), Scale(340), Scale(20), hwnd_, nullptr, nullptr, nullptr));
  ApplyFont(aboutHint_);

}

std::wstring SettingsWindow::BuildAboutText() const {
  AboutInfo info;
  if (callbacks_.queryAbout) info = callbacks_.queryAbout();
  if (info.version.empty()) info.version = L"?";
  if (info.arch.empty()) info.arch = L"x64";

  const std::wstring search =
      _wcsicmp(info.fileSearch.c_str(), L"everything") == 0 ? L"Everything 全盘索引"
                                                            : L"Lume 本地索引";
  std::wstring text;
  text += L"Lume " + info.version + L"（免安装单 exe，静态链接）\n";
  text += L"\n";
  text += L"运行环境　" + info.os + L" · " + info.arch;
  if (!info.dpi.empty()) text += L" · DPI " + info.dpi;
  text += L"\n";
  text += L"搜索热键　" + info.hotkey + L"\n";
  text += L"文件搜索　" + search + L"\n";
  text += L"Everything　" + (info.everything.empty() ? L"未使用" : info.everything) + L"\n";
  text += L"\n";
  text += L"设置文件　" + info.settingsPath + L"\n";
  text += L"使用记录　" + info.usagePath + L"\n";
  text += L"日志　　　" + info.logPath + L"（" +
          (info.logLevel.empty() ? L"info" : info.logLevel) + L"）\n";
  text += L"索引目录　" + info.indexDir + L"\n";
  text += L"\n";
  text += L"组件　Direct2D / DirectWrite / DirectComposition；Everything SDK v2 源码内嵌\n";
  text += L"许可　Everything SDK © David Carpenter（MIT）；未链接 PCRE\n";
  return text;
}

void SettingsWindow::RefreshAboutInfo() {
  if (!aboutInfo_) return;
  SetWindowTextW(aboutInfo_, BuildAboutText().c_str());
}

void SettingsWindow::CopyAboutInfo() {
  const std::wstring text = BuildAboutText();
  if (!OpenClipboard(hwnd_)) {
    SetWindowTextW(status_, L"复制失败：剪贴板被占用，请稍后重试");
    return;
  }
  EmptyClipboard();
  const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (memory) {
    if (void* target = GlobalLock(memory)) {
      memcpy(target, text.c_str(), bytes);
      GlobalUnlock(memory);
      if (!SetClipboardData(CF_UNICODETEXT, memory)) {
        GlobalFree(memory);
        memory = nullptr;
      }
    } else {
      GlobalFree(memory);
      memory = nullptr;
    }
  }
  CloseClipboard();
  SetWindowTextW(status_, memory ? L"版本信息已复制到剪贴板" : L"复制失败：内存不足");
}
