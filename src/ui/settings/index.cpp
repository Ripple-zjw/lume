#include "ui/settings/controls.h"
#include "search/file_index.h"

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

namespace settings_ui {
std::wstring Trim(const std::wstring& value) {
  const size_t first = value.find_first_not_of(L" \t\r\n");
  if (first == std::wstring::npos) return {};
  const size_t last = value.find_last_not_of(L" \t\r\n");
  return value.substr(first, last - first + 1);
}

std::wstring TrimTrailingSlashes(std::wstring value) {
  while (value.size() > 1 && (value.back() == L'\\' || value.back() == L'/')) value.pop_back();
  return value;
}

std::wstring NormalizeDirectory(const std::wstring& value) { return TrimTrailingSlashes(Trim(value)); }

bool IsExistingDirectory(const std::wstring& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

}  // namespace settings_ui

void SettingsWindow::CreateIndexPage() {
  auto addIndex = [this](HWND control) {
    indexControls_.push_back(control);
    return control;
  };
  // 只在「本地索引」来源下可用的控件：Everything 模式下整组禁用。
  auto addIndexLocal = [this](HWND control) {
    indexControls_.push_back(control);
    localOnlyControls_.push_back(control);
    return control;
  };
  // ---- 索引页 ----
  // 文件搜索来源：Lume 本地索引 <-> Everything（点了只改待应用值，应用/保存才生效）
  addIndex(Label(L"文件搜索来源", 20, 64, 90));
  searchSourceButton_ = addIndex(Button(L"Lume 本地索引", kIdFileSearch, 110, 60, 300, 30));

  addIndexLocal(Label(L"索引大小", 20, 100, 80));
  capEdit_ = addIndexLocal(CreateWindowExW(
      WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
      Scale(110), Scale(96), Scale(120), Scale(26), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCap)), nullptr, nullptr));
  ApplyFont(capEdit_);
  SendMessageW(capEdit_, EM_SETLIMITTEXT, 6, 0);
  addIndexLocal(Label(L"MB（64–262144，默认 512）", 242, 102, 280));

  addIndexLocal(Label(L"索引文件目录", 20, 136, 90));
  // 下拉框（CBS_DROPDOWNLIST）：不能手打，只能从「当前目录 / 默认目录 / 最近 5 个仍然存在的目录」里选。
  indexDirCombo_ = addIndexLocal(CreateWindowExW(
      0, L"COMBOBOX", nullptr,
      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
          CBS_HASSTRINGS,
      Scale(110), Scale(132), Scale(390), Scale(200), hwnd_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdIndexPath)), nullptr, nullptr));
  ApplyFont(indexDirCombo_);
  SetWindowTheme(indexDirCombo_, L"DarkMode_CFD", nullptr);
  // 目录相关的三个动作紧跟在输入框下面一行。
  addIndexLocal(Button(L"修改目录", kIdBrowseIndex, 110, 166, 92, 26));
  addIndexLocal(Button(L"打开索引目录", kIdOpenIndexDir, 208, 166, 120, 26));
  addIndexLocal(Button(L"恢复默认", kIdIndexDefault, 334, 166, 88, 26));

  indexInfo_ = addIndex(CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                                     Scale(20), Scale(202), Scale(500), Scale(72), hwnd_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdIndexInfo)),
                                     nullptr, nullptr));
  ApplyFont(indexInfo_);

  addIndexLocal(Label(L"文件索引目录（留空 = 桌面 / 文档 / 下载）", 20, 280, 460));
  rootsList_ = addIndexLocal(CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                         LBS_NOINTEGRALHEIGHT | LBS_NOTIFY,
                                     Scale(20), Scale(302), Scale(370), Scale(104), hwnd_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdRoots)),
                                     nullptr, nullptr));
  ApplyFont(rootsList_);
  SetWindowTheme(rootsList_, L"DarkMode_Explorer", nullptr);
  addIndexLocal(Button(L"添加…", kIdAdd, 406, 302, 100, 30));
  addIndexLocal(Button(L"移除", kIdRemove, 406, 338, 100, 30));
  clearIndexButton_ = addIndexLocal(Button(L"清除索引", kIdClearIndex, 20, 414, 104, 30));
  rebuildIndexButton_ = addIndexLocal(Button(L"重建索引", kIdRebuildIndex, 132, 414, 104, 30));
  addIndex(Button(L"刷新状态", kIdIndexRefresh, 244, 414, 100, 30));

}

void SettingsWindow::UpdateSearchSourceLayout() {
  const bool local = _wcsicmp(pendingFileSearch_.c_str(), L"everything") != 0;
  for (HWND control : localOnlyControls_) {
    if (control) EnableWindow(control, local ? TRUE : FALSE);
  }
  if (searchSourceButton_) {
    SetWindowTextW(searchSourceButton_, local ? L"Lume 本地索引" : L"Everything 全盘索引");
    InvalidateRect(searchSourceButton_, nullptr, FALSE);
  }
}

void SettingsWindow::RefreshIndexInfo() {
  if (!indexInfo_) return;
  IndexStatus status;
  if (callbacks_.queryIndex) {
    status = callbacks_.queryIndex();
  } else {
    status.limitMB = settings_.indexSizeMB;
  }

  const bool everythingMode = _wcsicmp(pendingFileSearch_.c_str(), L"everything") == 0;
  const bool snapshotPresent = status.snapshotBytes > 0;
  const double snapshotMb = static_cast<double>(status.snapshotBytes) / (1024.0 * 1024.0);

  if (everythingMode) {
    // Everything 模式：显示连接状态与本地快照去留，不再显示本地索引详情。
    EverythingStatus everything;
    if (callbacks_.queryEverything) everything = callbacks_.queryEverything();

    wchar_t value[512] = {};
    if (!everything.available) {
      std::wstring reason = everything.error;
      if (reason.empty()) reason = L"未检测到正在运行的 Everything";
      swprintf(value, ARRAYSIZE(value), L"连接：%ls", reason.c_str());
    } else if (!everything.dbLoaded) {
      swprintf(value, ARRAYSIZE(value), L"连接：已连接 · Everything %ls（索引未就绪，稍后自动可用）",
               everything.version.c_str());
    } else {
      swprintf(value, ARRAYSIZE(value), L"连接：已连接 · Everything %ls · 索引就绪",
               everything.version.c_str());
    }

    std::wstring text = L"来源：Everything（全盘索引，不使用本地索引）\n";
    text += value;
    text += L"\n";
    if (snapshotPresent) {
      wchar_t snapshotLine[192] = {};
      swprintf(snapshotLine, ARRAYSIZE(snapshotLine),
               L"本地快照：保留 %.1f MB（连上 Everything 后删除）", snapshotMb);
      text += snapshotLine;
    } else {
      text += L"本地快照：已删除（此模式不写本地索引）";
    }
    text += L"\n提示：切回「本地索引」需要重建（512 MB 预算约 20.8 s）。";
    SetWindowTextW(indexInfo_, text.c_str());
    return;
  }

  const double megabytes = snapshotMb;
  const double percent = status.limitMB > 0 ? 100.0 * megabytes / status.limitMB : 0.0;
  wchar_t sizeLine[256] = {};
  if (status.snapshotBytes == 0) {
    swprintf(sizeLine, ARRAYSIZE(sizeLine), L"大小：尚未生成快照（上限 %d MB）", status.limitMB);
  } else {
    swprintf(sizeLine, ARRAYSIZE(sizeLine),
             L"大小：%.1f MB（上限 %d MB，占用 %.1f%%）　条目：%zu 条", megabytes, status.limitMB,
             percent, status.entries);
  }

  wchar_t stateLine[192] = {};
  if (status.rebuilding) {
    swprintf(stateLine, ARRAYSIZE(stateLine), L"状态：正在重建索引…　条目：%zu 条", status.entries);
  } else if (status.lastRebuildDurationMs > 0) {
    swprintf(stateLine, ARRAYSIZE(stateLine), L"状态：空闲（上次重建 %.1f s）",
             static_cast<double>(status.lastRebuildDurationMs) / 1000.0);
  } else {
    wcscpy_s(stateLine, ARRAYSIZE(stateLine), L"状态：空闲");
  }

  std::wstring text = L"来源：Lume 本地索引　快照：files.idx";
  if (!status.snapshotWritable) text += L"（目录不可用）";
  text += L"\n";
  text += sizeLine;
  text += L"\n";
  text += stateLine;
  text += L"\n";
  if (!status.directory.empty()) {
    text += L"目录：" + status.directory;
  } else if (!status.defaultDirectory.empty()) {
    text += L"目录：默认（" + status.defaultDirectory + L"）";
  } else {
    text += L"目录：默认（%LOCALAPPDATA%\\Lume）";
  }
  if (!status.directory.empty() && !status.defaultDirectory.empty() &&
      _wcsicmp(status.directory.c_str(), status.defaultDirectory.c_str()) == 0) {
    text += L"（默认）";
  }
  SetWindowTextW(indexInfo_, text.c_str());
}

bool SettingsWindow::ValidateIndexDirectory(const std::wstring& path, std::wstring* error) const {
  if (PathIsRelativeW(path.c_str())) {
    if (error) *error = L"索引文件目录需要绝对路径";
    return false;
  }
  const DWORD attributes = GetFileAttributesW(path.c_str());
  if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    if (error) *error = L"索引文件目录指向的是文件，请选择文件夹";
    return false;
  }
  if (!EnsureDirectory(path)) {
    if (error) *error = L"索引文件目录无法创建：" + path;
    return false;
  }
  const std::wstring probe = path + L"\\.lume-write-test.tmp";
  HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    if (error) *error = L"索引文件目录不可写：" + path;
    return false;
  }
  CloseHandle(file);
  return true;
}

std::wstring SettingsWindow::PickFolder(const wchar_t* title) {
  BROWSEINFOW info{};
  info.hwndOwner = hwnd_;
  info.lpszTitle = title;
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
  if (!item) return {};
  wchar_t path[MAX_PATH] = {};
  std::wstring result;
  if (SHGetPathFromIDListW(item, path)) result = path;
  CoTaskMemFree(item);
  return result;
}

void SettingsWindow::AddRootViaDialog() {
  const std::wstring picked = PickFolder(L"选择要索引的文件夹");
  if (picked.empty()) return;
  roots_.push_back(picked);
  SendMessageW(rootsList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(picked.c_str()));
}

void SettingsWindow::RemoveSelectedRoot() {
  const LRESULT selection = SendMessageW(rootsList_, LB_GETCURSEL, 0, 0);
  if (selection == LB_ERR) return;
  SendMessageW(rootsList_, LB_DELETESTRING, static_cast<WPARAM>(selection), 0);
  if (selection < static_cast<LRESULT>(roots_.size())) roots_.erase(roots_.begin() + selection);
}

std::wstring SettingsWindow::DefaultIndexDir() const {
  return NormalizeDirectory(FileIndex::DefaultIndexDirectory());
}

std::wstring SettingsWindow::SelectedIndexDir() const {
  if (!indexDirCombo_) return {};
  const LRESULT selection = SendMessageW(indexDirCombo_, CB_GETCURSEL, 0, 0);
  if (selection == CB_ERR) return {};
  const size_t index = static_cast<size_t>(selection);
  return index < indexDirChoices_.size() ? indexDirChoices_[index] : std::wstring();
}

void SettingsWindow::RememberIndexDir(const std::wstring& directory) {
  const std::wstring path = NormalizeDirectory(directory);
  if (path.empty()) return;
  std::vector<std::wstring> history;
  history.push_back(path);
  for (const std::wstring& entry : indexDirHistory_) {
    if (history.size() >= 5) break;
    const std::wstring existing = NormalizeDirectory(entry);
    if (existing.empty() || _wcsicmp(existing.c_str(), path.c_str()) == 0) continue;
    history.push_back(existing);
  }
  indexDirHistory_ = history;
}

void SettingsWindow::RebuildIndexDirChoices(const std::wstring& selected) {
  if (!indexDirCombo_) return;
  const std::wstring selectedPath = NormalizeDirectory(selected);
  const std::wstring defaultDir = DefaultIndexDir();

  indexDirChoices_.clear();
  auto add = [&](const std::wstring& value) {
    const std::wstring path = NormalizeDirectory(value);
    if (path.empty()) return;
    for (const std::wstring& existing : indexDirChoices_) {
      if (_wcsicmp(existing.c_str(), path.c_str()) == 0) return;
    }
    indexDirChoices_.push_back(path);
  };

  add(selectedPath);                       // 当前值（目录缺失时也要显示）
  add(defaultDir);                         // 默认目录，随时可以切回
  for (const std::wstring& entry : indexDirHistory_) {
    if (IsExistingDirectory(NormalizeDirectory(entry))) add(entry);  // 已不存在的不进下拉
  }

  SendMessageW(indexDirCombo_, CB_RESETCONTENT, 0, 0);
  int selection = 0;
  for (size_t i = 0; i < indexDirChoices_.size(); ++i) {
    SendMessageW(indexDirCombo_, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(indexDirChoices_[i].c_str()));
    if (!selectedPath.empty() && _wcsicmp(indexDirChoices_[i].c_str(), selectedPath.c_str()) == 0) {
      selection = static_cast<int>(i);
    }
  }
  SendMessageW(indexDirCombo_, CB_SETCURSEL, static_cast<WPARAM>(selection), 0);
}
