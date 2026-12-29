#include "diagnostics/startup.h"

#include <algorithm>
#include "app/app.h"
#include "core/log.h"
#include "ui/renderer.h"
#include "ui/window.h"

namespace {
constexpr UINT_PTR kTimerCapture = 0x10;
constexpr UINT_PTR kTimerExit = 0x11;

WPARAM KeyTokenToVk(const std::wstring& token) {
  if (token == L"up") return VK_UP;
  if (token == L"down") return VK_DOWN;
  if (token == L"left") return VK_LEFT;
  if (token == L"right") return VK_RIGHT;
  if (token == L"home") return VK_HOME;
  if (token == L"end") return VK_END;
  if (token == L"pgup") return VK_PRIOR;
  if (token == L"pgdn") return VK_NEXT;
  if (token == L"tab") return VK_TAB;
  if (token == L"enter") return VK_RETURN;
  if (token == L"esc") return VK_ESCAPE;
  if (token == L"back") return VK_BACK;
  if (token == L"delete") return VK_DELETE;
  return 0;
}

}  // namespace

void ApplyStartupActions(const AppOptions& options, LauncherWindow& window, Renderer& renderer) {
  if (options.openSettings) {
    window.OpenSettings();
    if (!options.testCapture.empty()) {
      window.TestHotkeyCapture(options.testCapture);
    }
    if (!options.settingsProbe.empty()) {
      window.ProbeSettingsCommands(options.settingsProbe);
    }
  }
  if (options.clearIndexOnStart) {
    // CLI 的 --clear-index 语义仍是「删快照并立即重建」。
    window.ClearFileIndex();
    window.RebuildFileIndex();
  }
  window.SetOnTimer([&options, &window, &renderer](UINT_PTR id) {
    if (id == kTimerCapture) {
      KillTimer(window.hwnd(), kTimerCapture);
      if (!options.capturePath.empty() && !renderer.CaptureWindowToPng(options.capturePath)) {
        LogError(L"截图失败");
      }
      PostQuitMessage(0);
    } else if (id == kTimerExit) {
      KillTimer(window.hwnd(), kTimerExit);
      PostQuitMessage(0);
    }
  });

  if (options.showAtStart) {
    window.ShowAndFocus();
  }
  if (!options.capturePath.empty()) {
    window.ShowAndFocus();
    SetTimer(window.hwnd(), kTimerCapture, static_cast<UINT>(std::max(10, options.captureDelayMs)),
             nullptr);
  } else if (options.autoExitMs > 0) {
    SetTimer(window.hwnd(), kTimerExit, static_cast<UINT>(options.autoExitMs), nullptr);
  }
  if (!options.compose.empty()) {
    window.SimulateComposition(options.compose, options.compose.size());
  }
  if (!options.type.empty() || !options.keys.empty()) {
    for (wchar_t ch : options.type) {
      PostMessageW(window.hwnd(), WM_CHAR, static_cast<WPARAM>(ch), 1);
    }
    size_t start = 0;
    while (start <= options.keys.size()) {
      const size_t comma = options.keys.find(L',', start);
      const std::wstring token =
          options.keys.substr(start, comma == std::wstring::npos ? std::wstring::npos
                                                                : comma - start);
      const WPARAM key = KeyTokenToVk(token);
      if (key != 0) PostMessageW(window.hwnd(), WM_KEYDOWN, key, 0);
      if (comma == std::wstring::npos) break;
      start = comma + 1;
    }
  }
  // 测试钩子：合成鼠标消息（先悬停再点，和真人操作顺序一致）。
  if (options.hoverRow > 0) window.InjectMouseRow(options.hoverRow - 1, false);
  if (options.clickRow > 0) window.InjectMouseRow(options.clickRow - 1, true);
  if (options.trayClickTest) window.InjectTrayClick();

}
