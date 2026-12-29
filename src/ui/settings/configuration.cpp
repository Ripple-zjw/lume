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

namespace {
int ThemeIndexFromName(const std::wstring& name) {
  if (name == L"dark") return 1;
  if (name == L"light") return 2;
  return 0;
}

std::wstring ThemeNameFromIndex(int index) {
  if (index == 1) return L"dark";
  if (index == 2) return L"light";
  return L"system";
}

int AccentIndexFromName(const std::wstring& name) { return name == L"system" ? 1 : 0; }

std::wstring AccentNameFromIndex(int index) { return index == 1 ? L"system" : L""; }

}  // namespace

void SettingsWindow::Populate() {
  themeIndex_ = ThemeIndexFromName(settings_.theme);
  accentIndex_ = AccentIndexFromName(settings_.accent);
  const wchar_t* themeNames[] = {L"跟随系统", L"深色", L"浅色"};
  SetWindowTextW(themeButton_, themeNames[themeIndex_]);
  SetWindowTextW(accentButton_, accentIndex_ == 1 ? L"跟随系统强调色" : L"设计蓝 #6EA8FF");

  SetWindowTextW(hotkeyCapture_, settings_.hotkey.c_str());
  hotkeyConflict_ = false;
  pendingFileSearch_ = _wcsicmp(settings_.fileSearch.c_str(), L"everything") == 0 ? L"everything"
                                                                                   : L"local";
  SetWindowTextW(capEdit_, std::to_wstring(settings_.indexSizeMB).c_str());
  // 索引目录下拉框：当前生效目录 + 默认目录 + 最近使用过的目录（已不存在的会被过滤掉）。
  indexDirHistory_ = settings_.indexDirHistory;
  RebuildIndexDirChoices(settings_.indexDir);
  // 该控件是 BS_OWNERDRAW：BM_SETCHECK/BM_GETCHECK 对它无效，勾选状态直接取自设置。
  InvalidateRect(autostartCheck_, nullptr, FALSE);
  InvalidateRect(logLevelCheck_, nullptr, FALSE);
  InvalidateRect(showAnimCheck_, nullptr, FALSE);

  SendMessageW(rootsList_, LB_RESETCONTENT, 0, 0);
  for (const std::wstring& root : roots_) {
    SendMessageW(rootsList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(root.c_str()));
  }
  filters_ = settings_.filters;
  if (filters_.groups.empty()) filters_ = DefaultFilterSet();
  ClampFilterActive(&filters_);
  filterSelection_ = filters_.active;
  RebuildFilterGroups();
  LoadFilterGroupIntoEditors();
  SetWindowTextW(status_, L"");
  SetPage(0);
  UpdateSearchSourceLayout();
  // SetPage refreshes the index and about panels on first use.
}

bool SettingsWindow::ApplyConfiguration(bool close) {
  AppSettings updated = settings_;
  updated.theme = ThemeNameFromIndex(themeIndex_);
  if (accentIndex_ != AccentIndexFromName(settings_.accent))
    updated.accent = AccentNameFromIndex(accentIndex_);
  updated.fileSearch = pendingFileSearch_;

  wchar_t hotkeyText[128] = {};
  GetWindowTextW(hotkeyCapture_, hotkeyText, ARRAYSIZE(hotkeyText));
  HotkeyBinding binding;
  if (!ParseHotkey(hotkeyText, &binding)) {
    SetWindowTextW(status_, L"热键无效：需要至少一个修饰键（Ctrl/Alt/Shift/Win）与一个按键");
    return false;
  }
  if (hotkeyConflict_) {
    SetWindowTextW(status_, L"当前热键不可用，请重新捕获或换一个组合");
    return false;
  }
  updated.hotkey = binding.name;

  wchar_t capText[32] = {};
  GetWindowTextW(capEdit_, capText, ARRAYSIZE(capText));
  const long cap = wcstol(capText, nullptr, 10);
  if (cap < 64 || cap > 262144) {
    SetWindowTextW(status_, L"索引大小需在 64–262144 MB（最大 256GB）之间");
    return false;
  }
  updated.indexSizeMB = static_cast<int>(cap);
  // updated.autostart 已在点击「开机自动启动」时切换，无需再从控件读回勾选状态。

  std::wstring indexDir = SelectedIndexDir();
  const std::wstring defaultDir = DefaultIndexDir();
  if (!indexDir.empty()) {
    std::wstring error;
    if (!ValidateIndexDirectory(indexDir, &error)) {
      SetWindowTextW(status_, error.c_str());
      LogWarn(L"索引目录校验失败: %ls", error.c_str());
      return false;
    }
    // 与默认目录相同时存空值，保持“跟随默认目录”的语义（默认目录随环境变化）。
    if (!defaultDir.empty() && _wcsicmp(indexDir.c_str(), defaultDir.c_str()) == 0) {
      indexDir.clear();
    }
  }
  updated.indexDir = indexDir;
  if (!indexDir.empty()) RememberIndexDir(indexDir);
  // 历史里已经不存在的目录不再持久化，避免占满 5 个位置。
  std::vector<std::wstring> history;
  for (const std::wstring& entry : indexDirHistory_) {
    const std::wstring path = NormalizeDirectory(entry);
    if (path.empty() || !IsExistingDirectory(path)) continue;
    if (history.size() >= 5) break;
    history.push_back(path);
  }
  updated.indexDirHistory = history;

  std::vector<std::wstring> roots;
  for (const std::wstring& root : roots_) {
    if (GetFileAttributesW(root.c_str()) != INVALID_FILE_ATTRIBUTES) roots.push_back(root);
  }
  updated.fileRoots = roots;

  // 筛选组：先把编辑区的改动落到工作副本，再整组校验（重名 / 空规则 / 组数上限都在这里拦）。
  CommitFilterEdits();
  FilterSet filters = filters_;
  std::wstring filterError;
  if (!SanitizeFilterSet(&filters, &filterError)) {
    SetWindowTextW(status_, filterError.c_str());
    LogWarn(L"筛选组校验失败: %ls", filterError.c_str());
    return false;
  }
  updated.filters = filters;

  settings_ = updated;
  if (callbacks_.onSave) callbacks_.onSave(settings_);
  filters_ = settings_.filters;
  RebuildFilterGroups();
  LoadFilterGroupIntoEditors();
  if (currentPage_ == 1) RefreshIndexInfo();
  SetWindowTextW(status_, L"已应用");
  if (close) DestroyWindow(hwnd_);
  return true;
}
