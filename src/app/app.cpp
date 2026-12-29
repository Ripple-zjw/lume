#include "app/app.h"

#include "app/settings.h"
#include "core/log.h"
#include "diagnostics/startup.h"
#include "platform/hotkey.h"
#include "platform/system.h"
#include "ui/icon_cache.h"
#include "ui/renderer.h"
#include "ui/scene.h"
#include "ui/window.h"

namespace {

constexpr int kHotkeyId = 1;

struct Session {
  Renderer renderer;
  IconCache icons;
  Scene scene;
  LauncherWindow window;

  ~Session() {
    window.Shutdown();
    icons.Shutdown();
  }

  bool Open(const AppSettings& settings, const AppOptions& options) {
    const auto theme = MakeTheme(ParseThemeMode(settings.theme), ParseAccent(settings.accent));
    if (!renderer.Init() || !icons.Init(&renderer) || !scene.Init(renderer, theme, &icons))
      return false;
    if (!window.Create(GetModuleHandleW(nullptr), &renderer, &scene, &icons, settings,
                       options.fileRoot)) return false;
    window.SetGlass(options.glass);
    window.SetQuery(options.query);
    window.RenderNow();
    return true;
  }
};

bool RegisterConfiguredHotkey(HWND hwnd, const AppSettings& settings, int id,
                              std::wstring* usedName) {
  HotkeyBinding desired;
  const bool parsed = ParseHotkey(settings.hotkey, &desired);
  if (parsed && RegisterHotkeyBinding(hwnd, id, desired, nullptr)) {
    if (usedName) *usedName = desired.name;
    return true;
  }
  for (size_t i = 0; i < HotkeyBindingCount(); ++i) {
    const HotkeyBinding* fallback = DefaultHotkeyBinding(i);
    if (parsed && fallback->modifiers == desired.modifiers &&
        fallback->virtualKey == desired.virtualKey) {
      continue;
    }
    if (RegisterHotkeyBinding(hwnd, id, *fallback, nullptr)) {
      if (usedName) *usedName = fallback->name;
      LogWarn(L"已回退到热键: %ls", fallback->name.c_str());
      return true;
    }
  }
  return false;
}

AppSettings RuntimeSettings(const AppOptions& options, AppSettings settings) {
  // 命令行 / 环境变量没有指定等级时，用设置里的（默认 info）。
  if (!options.logLevelSpecified) {
    const LogLevel configured = LogLevelFromText(settings.logLevel);
    if (configured != LogLevelCurrent()) {
      Log(L"日志等级: %ls -> %ls（来自设置）", LogLevelName(LogLevelCurrent()),
          LogLevelName(configured));
      LogSetLevel(configured);
    }
  }
  if (options.themeSpecified) settings.theme = ThemeModeName(options.themeMode);
  if (options.accentSpecified) settings.accent = options.accent;
  if (!options.hotkeyOverride.empty()) settings.hotkey = options.hotkeyOverride;
  if (options.indexSizeMB > 0) settings.indexSizeMB = static_cast<int>(options.indexSizeMB);
  if (options.noAnim) settings.showAnim = false;
  if (!options.indexDir.empty()) settings.indexDir = options.indexDir;
  if (options.fileSearchSpecified) {
    settings.fileSearch = (options.fileSearch == L"everything") ? L"everything" : L"local";
  }
  if (options.filterSpecified && !options.filterSpec.empty()) {
    bool enabled = settings.filters.enabled;
    int index = settings.filters.active;
    if (ParseFilterSpec(settings.filters, options.filterSpec, &enabled, &index)) {
      settings.filters.enabled = enabled;
      settings.filters.active = index;
    } else {
      LogWarn(L"--filter=%ls 无法识别，沿用设置值", options.filterSpec.c_str());
    }
  }
  ClampFilterActive(&settings.filters);
  Log(L"设置: theme=%ls accent=\"%ls\" hotkey=%ls autostart=%d roots=%zu indexDir=\"%ls\" "
      L"fileSearch=%ls filters=%ls active=%d groups=%zu",
      settings.theme.c_str(), settings.accent.c_str(), settings.hotkey.c_str(),
      settings.autostart ? 1 : 0, settings.fileRoots.size(), settings.indexDir.c_str(),
      settings.fileSearch.c_str(), settings.filters.enabled ? L"on" : L"off",
      settings.filters.active, settings.filters.groups.size());

  return settings;
}

// A filter or tray click should not permanently install temporary CLI overrides.
AppSettings PersistedSettings(const AppSettings& saved, const AppSettings& initial,
                              AppSettings updated, const AppOptions& options) {
  if (options.themeSpecified && updated.theme == initial.theme) updated.theme = saved.theme;
  if (options.accentSpecified && updated.accent == initial.accent) updated.accent = saved.accent;
  if (!options.hotkeyOverride.empty() && updated.hotkey == initial.hotkey) updated.hotkey = saved.hotkey;
  if (options.indexSizeMB && updated.indexSizeMB == initial.indexSizeMB)
    updated.indexSizeMB = saved.indexSizeMB;
  if (!options.indexDir.empty() && updated.indexDir == initial.indexDir)
    updated.indexDir = saved.indexDir;
  if (options.fileSearchSpecified && updated.fileSearch == initial.fileSearch)
    updated.fileSearch = saved.fileSearch;
  if (options.noAnim && !updated.showAnim) updated.showAnim = saved.showAnim;
  if (options.filterSpecified) {
    if (updated.filters.enabled == initial.filters.enabled) updated.filters.enabled = saved.filters.enabled;
    if (updated.filters.active == initial.filters.active) updated.filters.active = saved.filters.active;
    ClampFilterActive(&updated.filters);
  }
  return updated;
}

int RunSession(const AppOptions& options) {
  AppSettings saved;
  SettingsStore::Load(&saved);
  auto settings = RuntimeSettings(options, saved);
  Session session;
  if (!session.Open(settings, options)) {
    LogError(L"启动器初始化失败");
    return 2;
  }
  auto& window = session.window;
  auto bind = [&](const AppSettings& next) {
    if (options.noHotkey) return;
    std::wstring used;
    if (!RegisterConfiguredHotkey(window.hwnd(), next, kHotkeyId, &used))
      LogError(L"全局快捷键注册失败");
  };
  bind(settings);
  window.SetOnHotkey([&window] { window.Toggle(); });
  window.SetOnHotkeyRequest([&](const AppSettings& next) {
    if (options.noHotkey) return;
    UnregisterHotkey(window.hwnd(), kHotkeyId);
    bind(next);
  });
  window.SetOnSettingsChanged([&](const AppSettings& updated) {
    auto next = PersistedSettings(saved, settings, updated, options);
    if (SettingsStore::Save(next)) saved = std::move(next);
    settings = updated;
  });
  ApplyStartupActions(options, window, session.renderer);

  MSG message{};
  BOOL status;
  while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  if (!options.noHotkey && window.hwnd()) UnregisterHotkey(window.hwnd(), kHotkeyId);
  return status < 0 ? 2 : static_cast<int>(message.wParam);
}

}  // namespace

int RunLauncher(const AppOptions& options) {
  if (!IsSupportedOs()) {
    MessageBoxW(nullptr, L"Lume 需要 Windows 11 22H2（build 22621）或更高版本。", L"Lume",
                MB_ICONERROR | MB_OK);
    return 2;
  }
  const HANDLE instance = CreateMutexW(nullptr, FALSE, L"Local\\Lume.Launcher.SingleInstance");
  if (!instance) return 2;
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (HWND existing = FindWindowW(WindowClassName(), nullptr))
      PostMessageW(existing, kMsgToggle, 0, 0);
    CloseHandle(instance);
    return 0;
  }

  LogSetLevel(options.logLevel);
  LogInit(options.logPath);
  Log(L"Windows %ls", FormatOsVersion(QueryOsVersion()).c_str());
  const int code = RunSession(options);
  LogShutdown();
  CloseHandle(instance);
  return code;
}
