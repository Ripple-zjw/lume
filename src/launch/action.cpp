#include "launch/action.h"
#include "launch/launcher.h"
#include "core/log.h"

bool ExecuteAction(const ResultRow& row, bool shift, bool ctrl) {
  if (row.action == RowAction::None || row.target.empty()) return false;
  std::wstring error;
  bool ok = false;
  if (row.action == RowAction::OpenSettings) {
    ok = OpenSettingsPage(row.target, &error);
    if (ok) {
      Log(L"设置页: %ls", row.target.c_str());
    } else {
      LogError(L"设置页打开失败: %ls -> %ls", row.target.c_str(), error.c_str());
    }
  } else if (row.action == RowAction::LaunchApp || row.action == RowAction::LaunchUwp) {
    AppEntry entry;
    entry.title = row.title;
    entry.detail = row.subtitle;
    entry.launchTarget = row.target;
    entry.iconKey = row.iconKey;
    entry.glyph = row.glyph;
    entry.color = row.color;
    entry.kind = (row.action == RowAction::LaunchUwp) ? LaunchKind::AppUserModelId
                                                      : LaunchKind::Shell;
    const LaunchMode mode =
        shift ? LaunchMode::Reveal : (ctrl ? LaunchMode::Elevated : LaunchMode::Normal);
    ok = LaunchEntry(entry, mode, &error);
    if (ok) {
      Log(L"启动: %ls (%ls)", row.title.c_str(),
          mode == LaunchMode::Reveal ? L"定位"
                                     : (mode == LaunchMode::Elevated ? L"管理员" : L"普通"));
    } else {
      LogError(L"启动失败: %ls -> %ls", row.title.c_str(), error.c_str());
    }
  } else {
    ok = shift ? RevealPath(row.target, &error) : OpenPath(row.target, &error);
    if (ok) {
      Log(L"%ls: %ls", shift ? L"定位" : L"打开", row.target.c_str());
    } else {
      LogError(L"打开失败: %ls -> %ls", row.target.c_str(), error.c_str());
    }
  }
  return ok;
}
