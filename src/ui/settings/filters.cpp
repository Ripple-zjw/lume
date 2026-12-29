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

void SettingsWindow::CreateFilterPage() {
  auto addFilter = [this](HWND control) {
    filterControls_.push_back(control);
    return control;
  };

  // ---- 筛选页 ----
  auto checkbox = [&](const wchar_t* text, int id, int x, int y, int w) {
    HWND control = CreateWindowExW(0, L"BUTTON", text,
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, Scale(x),
                                   Scale(y), Scale(w), Scale(24), hwnd_,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr,
                                   nullptr);
    ApplyFont(control);
    return control;
  };
  filterEnableCheck_ =
      addFilter(checkbox(L"在搜索框下方显示筛选组", kIdFilterEnable, 20, 64, 300));
  addFilter(Label(L"筛选组", 20, 98, 80));
  filterGroupsList_ = addFilter(CreateWindowExW(
      WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY,
      Scale(20), Scale(116), Scale(180), Scale(170), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFilterGroups)), nullptr, nullptr));
  ApplyFont(filterGroupsList_);
  SetWindowTheme(filterGroupsList_, L"DarkMode_Explorer", nullptr);
  filterAddButton_ = addFilter(Button(L"新建", kIdFilterAdd, 20, 294, 84, 26));
  filterRemoveButton_ = addFilter(Button(L"删除", kIdFilterRemove, 112, 294, 84, 26));
  filterUpButton_ = addFilter(Button(L"上移", kIdFilterUp, 20, 328, 84, 26));
  filterDownButton_ = addFilter(Button(L"下移", kIdFilterDown, 112, 328, 84, 26));
  filterResetButton_ = addFilter(Button(L"恢复默认", kIdFilterReset, 20, 364, 176, 26));

  addFilter(Label(L"名称", 212, 98, 60));
  filterNameEdit_ = addFilter(CreateWindowExW(
      WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
      Scale(212), Scale(116), Scale(308), Scale(26), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFilterName)), nullptr, nullptr));
  ApplyFont(filterNameEdit_);
  SendMessageW(filterNameEdit_, EM_SETLIMITTEXT, kMaxFilterNameLength, 0);
  addFilter(Label(L"规则：扩展名，空格 / 逗号 / 分号分隔", 212, 148, 308));
  filterRulesEdit_ = addFilter(CreateWindowExW(
      WS_EX_CLIENTEDGE, L"EDIT", L"",
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL,
      Scale(212), Scale(168), Scale(308), Scale(100), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFilterRules)), nullptr, nullptr));
  ApplyFont(filterRulesEdit_);
  filterAppsCheck_ = addFilter(
      checkbox(L"包含应用索引（开始菜单 / 商店应用）", kIdFilterApps, 212, 274, 308));
  filterFoldersCheck_ = addFilter(checkbox(L"包含文件夹", kIdFilterFolders, 212, 298, 308));
  filterNoExtCheck_ =
      addFilter(checkbox(L"包含无扩展名文件（README 等）", kIdFilterNoExt, 212, 322, 308));

  filterHint_ = addFilter(CreateWindowExW(
      0, L"STATIC",
      L"「全部」固定在最前，不能改名或删除；规则改动点「应用」或「保存」后生效。\n"
      L"搜索框下方用 Tab / Shift+Tab 循环，Ctrl+1..9 直达，也可以直接点芯片。",
      WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, Scale(20), Scale(400), Scale(500),
      Scale(44), hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFilterHint)), nullptr,
      nullptr));
  ApplyFont(filterHint_);

}

FilterGroup* SettingsWindow::SelectedFilterGroup() {
  if (filterSelection_ <= 0 || filterSelection_ > static_cast<int>(filters_.groups.size())) {
    return nullptr;
  }
  return &filters_.groups[static_cast<size_t>(filterSelection_ - 1)];
}

void SettingsWindow::RebuildFilterGroups() {
  if (!filterGroupsList_) return;
  SendMessageW(filterGroupsList_, LB_RESETCONTENT, 0, 0);
  SendMessageW(filterGroupsList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全部"));
  for (const FilterGroup& group : filters_.groups) {
    SendMessageW(filterGroupsList_, LB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(group.name.c_str()));
  }
  const int count = static_cast<int>(filters_.groups.size()) + 1;
  filterSelection_ = std::clamp(filterSelection_, 0, count - 1);
  SendMessageW(filterGroupsList_, LB_SETCURSEL, static_cast<WPARAM>(filterSelection_), 0);
  UpdateFilterControlState();
}

void SettingsWindow::LoadFilterGroupIntoEditors() {
  if (!filterNameEdit_ || !filterRulesEdit_) return;
  const FilterGroup* group = SelectedFilterGroup();
  if (!group) {
    SetWindowTextW(filterNameEdit_, L"全部（内置：不筛选）");
    SetWindowTextW(filterRulesEdit_, L"");
  } else {
    SetWindowTextW(filterNameEdit_, group->name.c_str());
    std::wstring rules;
    for (const std::wstring& extension : group->extensions) {
      if (!rules.empty()) rules.push_back(L' ');
      rules += extension;
    }
    SetWindowTextW(filterRulesEdit_, rules.c_str());
  }
  UpdateFilterControlState();
}

void SettingsWindow::CommitFilterEdits() {
  FilterGroup* group = SelectedFilterGroup();
  if (!group) return;
  wchar_t name[64] = {};
  GetWindowTextW(filterNameEdit_, name, ARRAYSIZE(name));
  group->name = name;
  wchar_t rules[4096] = {};
  GetWindowTextW(filterRulesEdit_, rules, ARRAYSIZE(rules));
  group->extensions = ParseExtensionList(rules);
}

void SettingsWindow::UpdateFilterControlState() {
  const bool hasGroup = SelectedFilterGroup() != nullptr;
  HWND editable[] = {filterNameEdit_,      filterRulesEdit_,    filterAppsCheck_,
                     filterFoldersCheck_,  filterNoExtCheck_,   filterRemoveButton_,
                     filterUpButton_,      filterDownButton_};
  for (HWND control : editable) {
    if (control) EnableWindow(control, hasGroup ? TRUE : FALSE);
  }
  HWND boxes[] = {filterEnableCheck_, filterAppsCheck_, filterFoldersCheck_, filterNoExtCheck_};
  for (HWND control : boxes) {
    if (control) InvalidateRect(control, nullptr, FALSE);
  }
}
