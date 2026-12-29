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

SettingsWindow::~SettingsWindow() {
  if (hwnd_) DestroyWindow(hwnd_);
  if (font_) DeleteObject(font_);
  if (backgroundBrush_) DeleteObject(backgroundBrush_);
  if (controlBrush_) DeleteObject(controlBrush_);
}

int SettingsWindow::Scale(int value) const { return MulDiv(value, dpi_, 96); }

bool SettingsWindow::Show(HINSTANCE instance, HWND owner, const AppSettings& current,
                          Callbacks callbacks) {
  // Reopening an existing window must preserve its current page and unsaved edits.
  if (hwnd_) {
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd_);
    return true;
  }
  const auto start = GetTickCount64();
  settings_ = current;
  roots_ = current.fileRoots;
  callbacks_ = std::move(callbacks);

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = Thunk;
  wc.hInstance = instance;
  wc.lpszClassName = kClassName;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    LogError(L"设置窗注册失败: %lu", GetLastError());
    return false;
  }
  RegisterCaptureClass(instance);

  owner_ = owner;
  POINT cursor{};
  GetCursorPos(&cursor);
  const RECT work = WorkAreaForPoint(cursor);
  dpi_ = DpiForPoint(cursor);
  const int width = Scale(kWindowWidth);
  const int height = Scale(kWindowHeight);
  const int x = work.left + ((work.right - work.left) - width) / 2;
  const int y = work.top + ((work.bottom - work.top) - height) / 2;

  hwnd_ = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"Lume 设置",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, y, width,
                          height, owner, nullptr, instance, this);
  if (!hwnd_) {
    LogError(L"设置窗创建失败: %lu", GetLastError());
    return false;
  }
  CreateControls();
  Populate();
  // The first visible frame must already have the correct tab and values.
  LogDebug(L"设置首帧准备: visible=%d page=%d (%llu ms)", IsWindowVisible(hwnd_),
           currentPage_, GetTickCount64() - start);
  ShowWindow(hwnd_, SW_SHOW);
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
  SetForegroundWindow(hwnd_);
  RECT windowRect{};
  GetWindowRect(hwnd_, &windowRect);
  Log(L"设置窗已打开: %d,%d %dx%d", windowRect.left, windowRect.top,
      windowRect.right - windowRect.left, windowRect.bottom - windowRect.top);
  return true;
}

LRESULT CALLBACK SettingsWindow::Thunk(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    auto* self = static_cast<SettingsWindow*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && self->hwnd_ == hwnd) return self->Handle(message, wParam, lParam);
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT SettingsWindow::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_ERASEBKGND: {
      RECT rect{};
      GetClientRect(hwnd_, &rect);
      FillRect(reinterpret_cast<HDC>(wParam), &rect, backgroundBrush_);
      return 1;
    }
    case WM_CTLCOLORSTATIC: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      const HWND control = reinterpret_cast<HWND>(lParam);
      const int controlId = GetDlgCtrlID(control);
      const bool muted = controlId == kIdGeneralHint || controlId == kIdFilterHint;
      // 被禁用的控件（Everything 模式下的本地索引项 / 「全部」的编辑区）用灰色文字，
      // 否则禁用状态看起来和可编辑的一样。
      SetTextColor(dc, (muted || !IsWindowEnabled(control)) ? kMuted : kText);
      SetBkColor(dc, kBackground);
      SetBkMode(dc, TRANSPARENT);
      return reinterpret_cast<LRESULT>(backgroundBrush_);
    }
    case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      SetTextColor(dc, kText);
      SetBkColor(dc, kBackground);
      return reinterpret_cast<LRESULT>(backgroundBrush_);
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      const HWND control = reinterpret_cast<HWND>(lParam);
      SetTextColor(dc, IsWindowEnabled(control) ? kText : kMuted);
      SetBkColor(dc, kControl);
      return reinterpret_cast<LRESULT>(controlBrush_);
    }
    case WM_CTLCOLORLISTBOX: {
      HDC dc = reinterpret_cast<HDC>(wParam);
      const HWND control = reinterpret_cast<HWND>(lParam);
      SetTextColor(dc, IsWindowEnabled(control) ? kText : kMuted);
      SetBkColor(dc, kControl);
      return reinterpret_cast<LRESULT>(controlBrush_);
    }
    case WM_DRAWITEM: {
      const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
      if (item && item->CtlType == ODT_COMBOBOX) {
        DrawComboItem(item);
      } else {
        DrawButton(item);
      }
      return TRUE;
    }
    case WM_MEASUREITEM: {
      auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
      if (measure && measure->CtlType == ODT_COMBOBOX) {
        measure->itemHeight = static_cast<UINT>(Scale(24));
        return TRUE;
      }
      break;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wParam);
      if (id == kIdTheme) {
        themeIndex_ = (themeIndex_ + 1) % 3;
        const wchar_t* names[] = {L"跟随系统", L"深色", L"浅色"};
        SetWindowTextW(themeButton_, names[themeIndex_]);
        InvalidateRect(themeButton_, nullptr, TRUE);
        return 0;
      }
      if (id == kIdAccent) {
        accentIndex_ = accentIndex_ == 1 ? 0 : 1;
        SetWindowTextW(accentButton_,
                       accentIndex_ == 1 ? L"跟随系统强调色" : L"设计蓝 #6EA8FF");
        InvalidateRect(accentButton_, nullptr, TRUE);
        return 0;
      }
      if (id == kIdAutostart) {
        settings_.autostart = !settings_.autostart;
        InvalidateRect(autostartCheck_, nullptr, FALSE);
        Log(L"设置窗自启开关: %ls", settings_.autostart ? L"开" : L"关");
        return 0;
      }
      if (id == kIdLogLevel) {
        settings_.logLevel = _wcsicmp(settings_.logLevel.c_str(), L"debug") == 0 ? L"info"
                                                                                 : L"debug";
        InvalidateRect(logLevelCheck_, nullptr, FALSE);
        Log(L"设置窗日志开关: %ls（点「应用」或「保存」生效）", settings_.logLevel.c_str());
        SetWindowTextW(status_, _wcsicmp(settings_.logLevel.c_str(), L"debug") == 0
                                    ? L"已选详细日志（debug），点「应用」或「保存」生效"
                                    : L"已切回正常日志（info），点「应用」或「保存」生效");
        return 0;
      }
      if (id == kIdShowAnim) {
        settings_.showAnim = !settings_.showAnim;
        InvalidateRect(showAnimCheck_, nullptr, FALSE);
        Log(L"设置窗唤出动画开关: %ls（点「应用」或「保存」生效）", settings_.showAnim ? L"开" : L"关");
        SetWindowTextW(status_, settings_.showAnim
                                    ? L"已开启唤出动画（中心放大淡入），点「应用」或「保存」生效"
                                    : L"已关闭唤出动画（瞬时显示），点「应用」或「保存」生效");
        return 0;
      }
      if (id == kIdOpenLog) {
        const bool ok = callbacks_.onOpenLog ? callbacks_.onOpenLog() : false;
        SetWindowTextW(status_, ok ? L"已打开日志文件（Lume.log）"
                                   : L"打不开日志文件：路径见「关于」页");
        return 0;
      }
      if (id == kIdClearIndex) {
        if (callbacks_.onClearIndex) callbacks_.onClearIndex();
        SetWindowTextW(status_, L"已清除索引（未重建）：搜索暂时为空，点「重建索引」可立即重建");
        RefreshIndexInfo();
        return 0;
      }
      if (id == kIdRebuildIndex) {
        if (callbacks_.onRebuildIndex) callbacks_.onRebuildIndex();
        SetWindowTextW(status_, L"正在后台重建索引，完成后会写回快照…");
        RefreshIndexInfo();
        return 0;
      }
      if (id == kIdFileSearch) {
        pendingFileSearch_ = _wcsicmp(pendingFileSearch_.c_str(), L"everything") == 0
                                  ? L"local"
                                  : L"everything";
        UpdateSearchSourceLayout();
        RefreshIndexInfo();
        SetWindowTextW(status_, pendingFileSearch_ == L"everything"
                                    ? L"已切到 Everything（点「应用」或「保存」生效）：本地索引会被停用，"
                                      L"连上 Everything 后删除 files.idx"
                                    : L"已切回本地索引（点「应用」或「保存」生效）");
        return 0;
      }
      if (id == kIdIndexRefresh) {
        RefreshIndexInfo();
        SetWindowTextW(status_, L"索引状态已刷新");
        return 0;
      }
      if (id == kIdOpenIndexDir) {
        if (callbacks_.onOpenIndexDirectory) callbacks_.onOpenIndexDirectory();
        SetWindowTextW(status_, L"已打开索引文件目录");
        return 0;
      }
      if (id == kIdTabGeneral || id == kIdTabIndex || id == kIdTabFilter || id == kIdTabAbout) {
        int page = 1;
        if (id == kIdTabGeneral) page = 0;
        else if (id == kIdTabFilter) page = 2;
        else if (id == kIdTabAbout) page = 3;
        SetPage(page);
        SetWindowTextW(status_, L"");
        return 0;
      }
      // ---- 筛选页 ----
      if (id == kIdFilterEnable) {
        filters_.enabled = !filters_.enabled;
        InvalidateRect(filterEnableCheck_, nullptr, FALSE);
        SetWindowTextW(status_, filters_.enabled
                                    ? L"筛选组已启用（点「应用」或「保存」生效）"
                                    : L"筛选组已关闭（点「应用」或「保存」生效）");
        return 0;
      }
      if (id == kIdFilterGroups && HIWORD(wParam) == LBN_SELCHANGE) {
        CommitFilterEdits();
        const LRESULT selection = SendMessageW(filterGroupsList_, LB_GETCURSEL, 0, 0);
        filterSelection_ = (selection == LB_ERR) ? 0 : static_cast<int>(selection);
        LoadFilterGroupIntoEditors();
        return 0;
      }
      if (id == kIdFilterApps || id == kIdFilterFolders || id == kIdFilterNoExt) {
        if (FilterGroup* group = SelectedFilterGroup()) {
          if (id == kIdFilterApps) {
            group->includeApps = !group->includeApps;
          } else if (id == kIdFilterFolders) {
            group->includeFolders = !group->includeFolders;
          } else {
            group->includeNoExtension = !group->includeNoExtension;
          }
        }
        InvalidateRect(id == kIdFilterApps      ? filterAppsCheck_
                       : id == kIdFilterFolders ? filterFoldersCheck_
                                                : filterNoExtCheck_,
                       nullptr, FALSE);
        return 0;
      }
      if (id == kIdFilterAdd) {
        CommitFilterEdits();
        if (filters_.groups.size() >= kMaxFilterGroups) {
          SetWindowTextW(status_, L"筛选组已到上限（12 个），先删掉一组再新建");
          return 0;
        }
        FilterGroup group;
        wchar_t name[64] = {};
        for (int index = static_cast<int>(filters_.groups.size()) + 1;; ++index) {
          swprintf(name, ARRAYSIZE(name), L"筛选组%d", index);
          bool duplicate = false;
          for (const FilterGroup& existing : filters_.groups) {
            if (_wcsicmp(existing.name.c_str(), name) == 0) duplicate = true;
          }
          if (!duplicate) break;
        }
        group.name = name;
        filters_.groups.push_back(std::move(group));
        filterSelection_ = static_cast<int>(filters_.groups.size());
        RebuildFilterGroups();
        LoadFilterGroupIntoEditors();
        SetFocus(filterNameEdit_);
        SetWindowTextW(status_, L"已新建筛选组：填好名称与规则后点「应用」或「保存」");
        return 0;
      }
      if (id == kIdFilterRemove) {
        if (filterSelection_ <= 0 || filterSelection_ > static_cast<int>(filters_.groups.size())) {
          return 0;
        }
        filters_.groups.erase(filters_.groups.begin() + (filterSelection_ - 1));
        if (filterSelection_ > static_cast<int>(filters_.groups.size())) {
          filterSelection_ = static_cast<int>(filters_.groups.size());
        }
        RebuildFilterGroups();
        LoadFilterGroupIntoEditors();
        SetWindowTextW(status_, L"已删除筛选组（点「应用」或「保存」生效）");
        return 0;
      }
      if (id == kIdFilterUp || id == kIdFilterDown) {
        CommitFilterEdits();
        const int from = filterSelection_ - 1;
        const int to = from + (id == kIdFilterUp ? -1 : 1);
        if (from < 0 || to < 0 || to >= static_cast<int>(filters_.groups.size())) return 0;
        FilterGroup moved = filters_.groups[static_cast<size_t>(from)];
        filters_.groups[static_cast<size_t>(from)] = filters_.groups[static_cast<size_t>(to)];
        filters_.groups[static_cast<size_t>(to)] = std::move(moved);
        filterSelection_ = to + 1;
        RebuildFilterGroups();
        LoadFilterGroupIntoEditors();
        return 0;
      }
      if (id == kIdFilterReset) {
        const int answer =
            MessageBoxW(hwnd_, L"恢复默认会覆盖当前的筛选组（自定义的会丢失），继续吗？",
                        L"Lume 设置", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2);
        if (answer != IDYES) return 0;
        filters_ = DefaultFilterSet();
        filterSelection_ = 0;
        RebuildFilterGroups();
        LoadFilterGroupIntoEditors();
        SetWindowTextW(status_, L"已恢复默认筛选组（点「应用」或「保存」生效）");
        return 0;
      }
      if (id == kIdCopyInfo) {
        CopyAboutInfo();
        return 0;
      }
      if (id == kIdBrowseIndex) {
        const std::wstring picked = PickFolder(L"修改索引文件目录");
        if (!picked.empty()) {
          RememberIndexDir(picked);
          RebuildIndexDirChoices(picked);
          SetWindowTextW(status_, L"索引文件目录已改，点「应用」或「保存」生效");
        }
        return 0;
      }
      if (id == kIdIndexDefault) {
        const std::wstring defaults = DefaultIndexDir();
        if (defaults.empty()) return 0;
        RebuildIndexDirChoices(defaults);
        wchar_t message[512];
        swprintf(message, ARRAYSIZE(message), L"已切回默认索引目录（点「应用」或「保存」生效）：%ls",
                 defaults.c_str());
        SetWindowTextW(status_, message);
        return 0;
      }
      if (id == kIdIndexPath && HIWORD(wParam) == CBN_SELCHANGE) {
        SetWindowTextW(status_, L"索引文件目录已改，点「应用」或「保存」生效");
        return 0;
      }
      if (id == kIdApply) {
        ApplyConfiguration(false);
        return 0;
      }
      if (id == kIdSave) {
        ApplyConfiguration(true);
        return 0;
      }
      if (id == kIdCancel) {
        DestroyWindow(hwnd_);
        return 0;
      }
      if (id == kIdAdd) {
        AddRootViaDialog();
        return 0;
      }
      if (id == kIdRemove) {
        RemoveSelectedRoot();
        return 0;
      }
      if (id == kIdHotkeyCaptured) {
        wchar_t text[128] = {};
        GetWindowTextW(hotkeyCapture_, text, ARRAYSIZE(text));
        HotkeyBinding binding;
        if (!ParseHotkey(text, &binding)) {
          SetWindowTextW(status_, L"热键无效：需要至少一个修饰键与一个按键");
          hotkeyConflict_ = true;
          return 0;
        }
        if (binding.name == settings_.hotkey) {
          SetWindowTextW(status_, L"");
          hotkeyConflict_ = false;
          Log(L"热键捕获: %ls（当前值）", binding.name.c_str());
          return 0;
        }
        if (RegisterHotKey(hwnd_, 0x66, binding.modifiers | MOD_NOREPEAT, binding.virtualKey)) {
          UnregisterHotKey(hwnd_, 0x66);
          SetWindowTextW(status_, L"");
          hotkeyConflict_ = false;
          Log(L"热键捕获: %ls（可用）", binding.name.c_str());
        } else {
          wchar_t message[160];
          swprintf(message, ARRAYSIZE(message), L"%ls 已被其他程序占用，请换一个组合",
                   binding.name.c_str());
          SetWindowTextW(status_, message);
          hotkeyConflict_ = true;
          Log(L"热键捕获: %ls（被占用）", binding.name.c_str());
        }
        return 0;
      }
      break;
    }
    case WM_CLOSE:
      DestroyWindow(hwnd_);
      return 0;
    case WM_DESTROY:
      status_ = nullptr;
      themeButton_ = accentButton_ = hotkeyCapture_ = autostartCheck_ = logLevelCheck_ = nullptr;
      rootsList_ = nullptr;
      openLogButton_ = nullptr;
      capEdit_ = indexInfo_ = nullptr;
      indexDirCombo_ = nullptr;
      clearIndexButton_ = rebuildIndexButton_ = tabGeneral_ = tabIndex_ = nullptr;
      tabFilter_ = tabAbout_ = aboutInfo_ = copyInfoButton_ = aboutHint_ = nullptr;
      filterEnableCheck_ = filterGroupsList_ = nullptr;
      filterNameEdit_ = filterRulesEdit_ = nullptr;
      filterAppsCheck_ = filterFoldersCheck_ = filterNoExtCheck_ = nullptr;
      filterAddButton_ = filterRemoveButton_ = filterUpButton_ = filterDownButton_ = nullptr;
      filterResetButton_ = filterHint_ = nullptr;
      indexDirChoices_.clear();
      indexDirHistory_.clear();
      localOnlyControls_.clear();
      generalControls_.clear();
      indexControls_.clear();
      filterControls_.clear();
      aboutControls_.clear();
      break;
    case WM_NCDESTROY: {
      const HWND old = hwnd_;
      hwnd_ = nullptr;
      SetWindowLongPtrW(old, GWLP_USERDATA, 0);
      return DefWindowProcW(old, message, wParam, lParam);
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}
