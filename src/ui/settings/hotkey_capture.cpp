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
constexpr UINT kCaptureComboMessage = WM_APP + 20;

HHOOK g_keyboardHook = nullptr;
HWND g_captureHwnd = nullptr;
UINT g_swallowKeyUp = 0;

bool IsModifierVk(UINT virtualKey) {
  return virtualKey == VK_CONTROL || virtualKey == VK_LCONTROL || virtualKey == VK_RCONTROL ||
         virtualKey == VK_MENU || virtualKey == VK_LMENU || virtualKey == VK_RMENU ||
         virtualKey == VK_SHIFT || virtualKey == VK_LSHIFT || virtualKey == VK_RSHIFT ||
         virtualKey == VK_LWIN || virtualKey == VK_RWIN;
}

void ApplyCapturedCombo(HWND hwnd, UINT modifiers, UINT virtualKey) {
  if (modifiers == 0) {
    SetWindowTextW(hwnd, L"需要 Ctrl / Alt / Shift / Win");
    InvalidateRect(hwnd, nullptr, TRUE);
    return;
  }
  const std::wstring name = FormatHotkey(modifiers, virtualKey);
  if (name.empty()) {
    SetWindowTextW(hwnd, L"该按键不支持");
    InvalidateRect(hwnd, nullptr, TRUE);
    return;
  }
  SetWindowTextW(hwnd, name.c_str());
  InvalidateRect(hwnd, nullptr, TRUE);
  SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(kIdHotkeyCaptured, 1),
               reinterpret_cast<LPARAM>(hwnd));
}

void InstallKeyboardHook(HWND capture) {
  if (g_keyboardHook) return;
  g_captureHwnd = capture;
  g_swallowKeyUp = 0;
  g_keyboardHook =
      SetWindowsHookExW(WH_KEYBOARD_LL,
                        [](int code, WPARAM wParam, LPARAM lParam) -> LRESULT {
                          if (code == HC_ACTION && g_captureHwnd) {
                            const auto* info = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
                            const UINT virtualKey = info->vkCode;
                            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                              if (!IsModifierVk(virtualKey) && virtualKey != VK_PROCESSKEY) {
                                UINT modifiers = 0;
                                if (GetAsyncKeyState(VK_CONTROL) & 0x8000) modifiers |= MOD_CONTROL;
                                if (GetAsyncKeyState(VK_MENU) & 0x8000) modifiers |= MOD_ALT;
                                if (GetAsyncKeyState(VK_SHIFT) & 0x8000) modifiers |= MOD_SHIFT;
                                if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) &
                                    0x8000) {
                                  modifiers |= MOD_WIN;
                                }
                                // 放行系统组合键，避免捕获时把 Alt+Tab / Alt+F4 / Esc 吞掉。
                                const bool systemCombo =
                                    virtualKey == VK_TAB || virtualKey == VK_ESCAPE ||
                                    (virtualKey == VK_F4 && (modifiers & MOD_ALT) != 0);
                                if (modifiers != 0 && !systemCombo) {
                                  PostMessageW(g_captureHwnd, kCaptureComboMessage, modifiers,
                                               virtualKey);
                                  g_swallowKeyUp = virtualKey;
                                  return 1;  // 吞掉这次按键，避免触发输入法/系统组合
                                }
                              }
                            } else if ((wParam == WM_KEYUP || wParam == WM_SYSKEYUP) &&
                                       g_swallowKeyUp != 0 && virtualKey == g_swallowKeyUp) {
                              g_swallowKeyUp = 0;
                              return 1;
                            }
                          }
                          return CallNextHookEx(nullptr, code, wParam, lParam);
                        },
                        GetModuleHandleW(nullptr), 0);
  if (!g_keyboardHook) {
    LogWarn(L"热键捕获钩子安装失败: %lu（回退到普通按键消息）", GetLastError());
    g_captureHwnd = nullptr;
  }
}

void UninstallKeyboardHook() {
  if (g_keyboardHook) {
    UnhookWindowsHookEx(g_keyboardHook);
    g_keyboardHook = nullptr;
  }
  g_captureHwnd = nullptr;
  g_swallowKeyUp = 0;
}

LRESULT CALLBACK HotkeyCaptureProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case kCaptureComboMessage:
      ApplyCapturedCombo(hwnd, static_cast<UINT>(wParam), static_cast<UINT>(lParam));
      return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
      const UINT virtualKey = static_cast<UINT>(wParam);
      // 输入法处理按键时窗口只会收到 VK_PROCESSKEY，忽略以免拼出 "Ctrl" 这类残缺组合。
      if (IsModifierVk(virtualKey) || virtualKey == VK_PROCESSKEY || virtualKey == VK_ESCAPE) {
        return 0;
      }
      UINT modifiers = 0;
      if (GetKeyState(VK_CONTROL) & 0x8000) modifiers |= MOD_CONTROL;
      if (GetKeyState(VK_MENU) & 0x8000) modifiers |= MOD_ALT;
      if (GetKeyState(VK_SHIFT) & 0x8000) modifiers |= MOD_SHIFT;
      if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) modifiers |= MOD_WIN;
      ApplyCapturedCombo(hwnd, modifiers, virtualKey);
      return 0;
    }
    case WM_LBUTTONDOWN:
      SetFocus(hwnd);
      SetWindowTextW(hwnd, L"请按下组合键…");
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_SETFOCUS:
      SetWindowTextW(hwnd, L"请按下组合键…");
      InstallKeyboardHook(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_KILLFOCUS:
      UninstallKeyboardHook();
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_SETFONT:
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, static_cast<LONG_PTR>(wParam));
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    case WM_GETDLGCODE:
      return DLGC_WANTALLKEYS;
    case WM_NCDESTROY:
      UninstallKeyboardHook();
      break;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hwnd, &ps);
      RECT rect{};
      GetClientRect(hwnd, &rect);
      HBRUSH background = CreateSolidBrush(kControl);
      FillRect(dc, &rect, background);
      DeleteObject(background);
      const bool focused = GetFocus() == hwnd;
      HPEN pen = CreatePen(PS_SOLID, 1, focused ? kAccent : kBorder);
      HGDIOBJ oldPen = SelectObject(dc, pen);
      HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
      RoundRect(dc, rect.left, rect.top, rect.right - 1, rect.bottom - 1, 6, 6);
      SelectObject(dc, oldBrush);
      SelectObject(dc, oldPen);
      DeleteObject(pen);

      wchar_t text[128] = {};
      GetWindowTextW(hwnd, text, ARRAYSIZE(text));
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, kText);
      auto font = reinterpret_cast<HFONT>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
      HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
      DrawTextW(dc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      if (oldFont) SelectObject(dc, oldFont);
      EndPaint(hwnd, &ps);
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

void settings_ui::RegisterCaptureClass(HINSTANCE instance) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = HotkeyCaptureProc;
  wc.hInstance = instance;
  wc.lpszClassName = kCaptureClass;
  wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
  RegisterClassExW(&wc);
}
