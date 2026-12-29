#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include <shellapi.h>
#include "app/version.h"
#include "launch/launcher.h"
#include "platform/autostart.h"
#include "platform/system.h"
#include "platform/hotkey.h"

void LauncherWindow::OpenSettings() {
  if (!settingsWindow_) settingsWindow_ = std::make_unique<SettingsWindow>();
  SettingsWindow::Callbacks callbacks;
  callbacks.onSave = [this](const AppSettings& updated) {
    const bool keyChanged = settings_.hotkey != updated.hotkey;
    ApplySettings(updated);
    if (keyChanged && onHotkeyRequest_) onHotkeyRequest_(updated);
    if (onSettingsChanged_) onSettingsChanged_(settings_);
  };
  callbacks.queryIndex = [this]() { return QueryIndexStatus(); };
  callbacks.queryEverything = [this]() { return QueryEverythingStatus(); };
  callbacks.queryAbout = [this]() { return QueryAboutInfo(); };
  callbacks.onClearIndex = [this]() { ClearFileIndex(); };
  callbacks.onRebuildIndex = [this]() { RebuildFileIndex(); };
  callbacks.onOpenIndexDirectory = [this]() { OpenIndexDirectory(); };
  callbacks.onOpenLog = [this]() { return OpenLogFile(); };
  settingsWindow_->Show(instance_, hwnd_, settings_, std::move(callbacks));
}

IndexStatus LauncherWindow::QueryIndexStatus() const {
  return search_.Status();
}

void LauncherWindow::ClearFileIndex() {
  if (FileSearchIsEverything()) {
    Log(L"当前文件搜索来源是 Everything，本地索引操作已跳过");
    return;
  }
  Log(L"用户手动清除文件索引（不重建）");
  search_.Clear();
  RefreshResults();
  StartContentFade();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::RebuildFileIndex() {
  if (FileSearchIsEverything()) {
    Log(L"当前文件搜索来源是 Everything，本地索引操作已跳过");
    return;
  }
  Log(L"用户手动重建文件索引");
  search_.Rebuild();
}

void LauncherWindow::OpenIndexDirectory() {
  if (FileSearchIsEverything()) {
    Log(L"当前文件搜索来源是 Everything，没有本地索引目录");
    return;
  }
  std::wstring directory = search_.Directory();
  if (directory.empty()) {
    LogWarn(L"打开索引目录失败: 目录为空");
    return;
  }
  if (!EnsureDirectory(directory)) {
    LogError(L"打开索引目录失败: 无法创建 %ls", directory.c_str());
    return;
  }
  std::wstring error;
  if (!OpenPath(directory, &error)) {
    LogError(L"打开索引目录失败: %ls", error.c_str());
  }
}

bool LauncherWindow::OpenLogFile() {
  const std::wstring path = LogPath();
  if (path.empty()) {
    LogWarn(L"打开日志失败: 还没有日志文件");
    return false;
  }
  std::wstring error;
  if (OpenPath(path, &error)) {
    Log(L"打开日志: %ls", path.c_str());
    return true;
  }
  // 文件还不存在（或没有关联程序）时退回打开所在目录。
  const size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) {
    const std::wstring directory = path.substr(0, slash);
    if (OpenPath(directory, &error)) {
      Log(L"打开日志目录: %ls", directory.c_str());
      return true;
    }
  }
  LogError(L"打开日志失败: %ls", error.c_str());
  return false;
}

void LauncherWindow::TestHotkeyCapture(const std::wstring& combo) {
  if (!settingsWindow_ || !settingsWindow_->visible()) {
    Log(L"热键捕获测试: 设置窗未打开");
    return;
  }
  HWND settings = settingsWindow_->hwnd();
  HWND capture = FindWindowExW(settings, nullptr, L"LumeHotkeyCapture", nullptr);
  if (!capture) {
    Log(L"热键捕获测试: 找不到捕获框");
    return;
  }
  HotkeyBinding binding;
  if (!ParseHotkey(combo, &binding)) {
    Log(L"热键捕获测试: 无法解析 %ls", combo.c_str());
    return;
  }

  SetForegroundWindow(settings);
  SetFocus(capture);
  Sleep(120);  // 等 WM_SETFOCUS 安装低级键盘钩子

  std::vector<INPUT> inputs;
  auto addKey = [&](UINT virtualKey, bool up) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(virtualKey);
    if (up) input.ki.dwFlags = KEYEVENTF_KEYUP;
    inputs.push_back(input);
  };
  if (binding.modifiers & MOD_CONTROL) addKey(VK_CONTROL, false);
  if (binding.modifiers & MOD_ALT) addKey(VK_MENU, false);
  if (binding.modifiers & MOD_SHIFT) addKey(VK_SHIFT, false);
  if (binding.modifiers & MOD_WIN) addKey(VK_LWIN, false);
  addKey(binding.virtualKey, false);
  addKey(binding.virtualKey, true);
  if (binding.modifiers & MOD_WIN) addKey(VK_LWIN, true);
  if (binding.modifiers & MOD_SHIFT) addKey(VK_SHIFT, true);
  if (binding.modifiers & MOD_ALT) addKey(VK_MENU, true);
  if (binding.modifiers & MOD_CONTROL) addKey(VK_CONTROL, true);
  SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));

  // 抽送消息，让钩子投递的捕获消息被处理。
  const DWORD deadline = GetTickCount() + 400;
  MSG message{};
  while (GetTickCount() < deadline) {
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    Sleep(10);
  }

  wchar_t text[128] = {};
  GetWindowTextW(capture, text, ARRAYSIZE(text));
  Log(L"热键捕获测试: 合成 %ls -> 捕获框 \"%ls\"", combo.c_str(), text);
}

void LauncherWindow::ApplySettings(const AppSettings& settings) {
  const bool autostartChanged = settings.autostart != settings_.autostart;
  settings_ = settings;
  // 日志等级随设置即时生效：设置窗里勾/不勾「详细日志」，不用重启进程。
  const LogLevel wanted = LogLevelFromText(settings_.logLevel);
  if (wanted != LogLevelCurrent()) {
    Log(L"日志等级: %ls -> %ls（来自设置）", LogLevelName(LogLevelCurrent()), LogLevelName(wanted));
    LogSetLevel(wanted);
  }
  // 组被删/改过之后 active 可能越界：收敛到合法范围再查询。
  ClampFilterActive(&settings_.filters);
  SetTheme(MakeTheme(ParseThemeMode(settings_.theme), ParseAccent(settings_.accent)));
  std::wstring error;
  if (autostartChanged && !SetAutostart(settings_.autostart, &error)) {
    settings_.autostart = !settings_.autostart;
    LogError(L"应用自启设置失败: %ls", error.c_str());
  }

  search_.Configure(settings_);
  RefreshResults();
  StartContentFade();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::HandleTrayCommand(UINT command) {
  switch (command) {
    case kTrayShow:
      ShowAndFocus();
      break;
    case kTrayAutostart: {
      settings_.autostart = !settings_.autostart;
      std::wstring error;
      if (!SetAutostart(settings_.autostart, &error)) {
        settings_.autostart = !settings_.autostart;
        LogError(L"切换自启失败: %ls", error.c_str());
      }
      if (onSettingsChanged_) onSettingsChanged_(settings_);
      break;
    }
    case kTraySettings:
      OpenSettings();
      break;
    case kTrayExit:
      Log(L"托盘退出");
      PostQuitMessage(0);
      break;
    default:
      break;
  }
}

void LauncherWindow::SetOnSettingsChanged(std::function<void(const AppSettings&)> callback) {
  onSettingsChanged_ = std::move(callback);
}

void LauncherWindow::SetOnHotkeyRequest(std::function<void(const AppSettings&)> callback) {
  onHotkeyRequest_ = std::move(callback);
}

bool LauncherWindow::FileSearchIsEverything() const {
  return search_.external();
}

EverythingStatus LauncherWindow::QueryEverythingStatus() const {
  return search_.Connection();
}

AboutInfo LauncherWindow::QueryAboutInfo() const {
  AboutInfo info;
  info.version = kAppVersion;
  const OsVersion os = QueryOsVersion();
  // Windows 11 从 build 22000 起；本程序又要求 22621+，这里只做展示用。
  wchar_t osText[96] = {};
  swprintf(osText, ARRAYSIZE(osText), L"Windows %ls（build %lu）",
           os.build >= 22000 ? L"11" : L"10", os.build);
  info.os = osText;
  info.arch = L"x64";
  wchar_t dpi[64] = {};
  swprintf(dpi, ARRAYSIZE(dpi), L"%u (%u%%)", dpi_, dpi_ * 100u / 96u);
  info.dpi = dpi;
  info.hotkey = settings_.hotkey;
  info.settingsPath = SettingsStore::Path();
  info.usagePath = UsageStore::DefaultPath();
  info.logPath = LogPath();
  info.logLevel = LogLevelName(LogLevelCurrent());
  info.indexDir = search_.Directory();
  info.fileSearch = FileSearchIsEverything() ? L"everything" : L"local";
  if (FileSearchIsEverything()) {
    const EverythingStatus status = search_.Connection();
    if (!status.available) {
      info.everything = status.error.empty() ? L"未运行" : status.error;
    } else {
      info.everything = status.version + (status.dbLoaded ? L"（已连接，索引就绪）"
                                                          : L"（已连接，索引未就绪）");
    }
  }
  return info;
}
