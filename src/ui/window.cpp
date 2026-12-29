#include "ui/window.h"

#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "app/version.h"
#include "core/log.h"
#include "launch/launcher.h"
#include "platform/autostart.h"
#include "platform/hotkey.h"
#include "platform/system.h"
#include "search/merge.h"
#include "search/usage.h"
#include "ui/renderer.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
// 注意 DWMSBT_NONE 是 1 不是 0（0 = DWMSBT_AUTO，交给 DWM 自己挑，等于没关）。
// 2 = DWMSBT_MAINWINDOW（Mica），P6.5 起刻意不用，原因见 ApplyBackdrop()。
#ifndef DWMSBT_NONE
#define DWMSBT_NONE 1
#endif
#ifndef DWMWCP_DONOTROUND
#define DWMWCP_DONOTROUND 1
#endif
// 窗口描边颜色：DWMWA_COLOR_NONE 让 DWM 不画那圈 1px 边框。
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFE
#endif

#include "ui/launcher/time.h"

using namespace launcher_time;

namespace {

constexpr wchar_t kClassName[] = L"LumeLauncherWindow";
constexpr UINT_PTR kTimerCaret = 0x20;
constexpr UINT_PTR kTimerFileRefresh = 0x22;
constexpr UINT_PTR kTimerIcons = 0x23;
constexpr UINT_PTR kTimerTrayRetry = 0x24;
constexpr UINT kCaretBlinkMs = 530;
// 托盘左键去抖：一次点击 shell 会送来两条通知（NIN_SELECT + WM_LBUTTONUP），窗口只处理一次。
constexpr uint64_t kTrayClickDebounceMs = 400;
// 托盘点开的这一下，shell 收尾时会把前台抢回 taskbar；这段时间内由 shell 触发的失活不作数。
constexpr uint64_t kTrayDeactivateGraceMs = 600;
UINT TaskbarCreatedMessage() {
  static UINT message = RegisterWindowMessageW(L"TaskbarCreated");
  return message;
}

// 是不是 shell 自己的界面（任务栏 / 托盘溢出区 / XAML 托管的溢出面板）。
// 托盘左键处理过程中前台会短暂落到这些窗口上，用来区分「用户真的去点别处了」和「点击收尾」。
bool IsShellSurface(HWND window) {
  if (!window) return false;
  wchar_t name[64] = {};
  if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
  return wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0 ||
         wcscmp(name, L"NotifyIconOverflowWindow") == 0 ||
         wcscmp(name, L"TopLevelWindowForOverflowXamlIsland") == 0;
}

}  // namespace

const wchar_t* WindowClassName() { return kClassName; }

LauncherWindow::~LauncherWindow() {
  if (hwnd_) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

bool LauncherWindow::Create(HINSTANCE instance, Renderer* renderer, Scene* scene,
                            IconCache* icons, const AppSettings& settings,
                            const std::wstring& fileRoot) {
  instance_ = instance;
  renderer_ = renderer;
  scene_ = scene;
  icons_ = icons;
  settings_ = settings;
  theme_ = MakeTheme(ParseThemeMode(settings_.theme), ParseAccent(settings_.accent));
  visibleRows_ = Scene::kMaxVisibleRows;
  input_.SetText(L"");
  search_.Initialize(settings, fileRoot);
  RefreshResults();  // Everything 模式此时还没有窗口可收回复，先只出应用结果
  PreloadIcons(true);  // 启动时同步预热首屏图标，避免第一次唤出看到字块

  // 按光标所在显示器创建，避免首次显示时因 DPI 变化重建交换链。
  POINT initialCursor{};
  GetCursorPos(&initialCursor);
  ApplyDpi(DpiForPoint(initialCursor));
  const auto initialWork = WorkAreaForPoint(initialCursor);
  const int initialX = initialWork.left + (initialWork.right - initialWork.left -
                                            static_cast<int>(widthPx_)) / 2;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = Thunk;
  wc.hInstance = instance;
  wc.lpszClassName = kClassName;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                          GetSystemMetrics(SM_CXICON),
                                          GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
  wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                            GetSystemMetrics(SM_CXSMICON),
                                            GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
  wc.style = CS_HREDRAW | CS_VREDRAW;
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    LogError(L"RegisterClassExW 失败: %lu", GetLastError());
    return false;
  }

  hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, kClassName, L"Lume", WS_POPUP,
      initialX, initialWork.top, static_cast<int>(widthPx_), static_cast<int>(heightPx_), nullptr, nullptr, instance,
      this);
  if (!hwnd_) {
    LogError(L"CreateWindowExW 失败: %lu", GetLastError());
    return false;
  }
  if (!renderer_->AttachWindow(hwnd_, widthPx_, heightPx_)) {
    LogError(L"渲染目标绑定失败");
    return false;
  }
  ApplyBackdrop();
  SetTimer(hwnd_, kTimerFileRefresh, 1000, nullptr);
  if (settings_.tray && !tray_.Create(hwnd_)) {
    LogWarn(L"托盘初始化失败（继续运行），2 秒后重试");
    trayRetries_ = 0;
    SetTimer(hwnd_, kTimerTrayRetry, 2000, nullptr);
  }
  search_.Attach(hwnd_);
  return true;
}

void LauncherWindow::Shutdown() {
  if (hwnd_) {
    KillTimer(hwnd_, kTimerCaret);
    StopAnimTimer();
    KillTimer(hwnd_, kTimerFileRefresh);
    KillTimer(hwnd_, kTimerIcons);
    KillTimer(hwnd_, kTimerTrayRetry);
  }
  settingsWindow_.reset();
  tray_.Destroy();
  search_.Stop();
}

void LauncherWindow::SetTheme(const Theme& theme) {
  theme_ = theme;
  if (scene_) scene_->SetTheme(theme);
  ApplyBackdrop();
  UpdateSceneState();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::SetQuery(const std::wstring& query) {
  input_.SetText(query);
  contentAlpha_ = 1.0f;
  RefreshResults();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::SetGlass(bool glass) {
  glass_ = glass;
  UpdateSceneState();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::SimulateComposition(const std::wstring& composition, size_t caretInComposition) {
  input_.SetComposition(composition, caretInComposition);
  UpdateSceneState();
  UpdateImeWindow();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::SetOnHotkey(std::function<void()> callback) {
  onHotkey_ = std::move(callback);
}

void LauncherWindow::SetOnTimer(std::function<void(UINT_PTR)> callback) {
  onTimer_ = std::move(callback);
}

void LauncherWindow::ApplyDpi(UINT dpi) {
  dpi_ = dpi < 48 ? 96 : dpi;
  const float scale = static_cast<float>(dpi_) / 96.0f;
  const float panelHeight = PanelHeight(theme_, visibleRows_, settings_.filters.enabled);
  widthPx_ = static_cast<UINT>(std::lround((theme_.panelWidth + theme_.shadowMargin * 2.0f) * scale));
  heightPx_ =
      static_cast<UINT>(std::lround((panelHeight + theme_.shadowMargin * 2.0f) * scale));
}

void LauncherWindow::ApplyBackdrop() {
  if (!hwnd_) return;
  const BOOL noTransitions = TRUE;
  DwmSetWindowAttribute(hwnd_, DWMWA_TRANSITIONS_FORCEDISABLED, &noTransitions, sizeof(noTransitions));
  const BOOL dark = theme_.dark ? TRUE : FALSE;
  const HRESULT darkHr = DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                                               sizeof(dark));
  if (FAILED(darkHr)) LogHr(L"DwmSetWindowAttribute(dark)", darkHr, LogLevel::Warn);
  // 不能开系统背景（Mica）。它填满的是**整个窗口矩形**（暗色下是 #202020），而我们的窗口比面板
  // 大整整一圈 shadowMargin：于是面板外面那圈透明区域被 Mica 涂成一个不透明的方框，
  // 看上去就是「搜索框外面又套了一个框」。实测（窗口背后垫一块纯品红）：带 Mica 时窗口边缘那一圈
  // 是 (32,32,32) 的死色（品红完全透不出来），关掉后同一圈变成品红被自绘阴影压暗的渐变。
  const int backdrop = DWMSBT_NONE;
  const HRESULT backdropHr =
      DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
  if (FAILED(backdropHr)) LogHr(L"DwmSetWindowAttribute(backdrop)", backdropHr, LogLevel::Warn);
  // 也不要 DWM 给窗口裁圆角（DWMWCP_ROUND）。它的半径是系统定的（约 8–10px），比面板的
  // theme.corner（16 DIP）小得多；裁剪会沿窗口矩形切掉自绘阴影的四角，看起来就像外框的圆角
  // 「比面板方」。窗口本身没有填充，形状全靠自绘的面板 + 阴影，所以不裁圆角没有任何副作用。
  const int corner = DWMWCP_DONOTROUND;
  DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
  // 系统背景还会沿窗口矩形画一圈 1px 描边，同样多余（阴影是我们自己画的）。
  const COLORREF borderNone = static_cast<COLORREF>(DWMWA_COLOR_NONE);
  const HRESULT borderHr =
      DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &borderNone, sizeof(borderNone));
  if (FAILED(borderHr)) LogHr(L"DwmSetWindowAttribute(border)", borderHr, LogLevel::Warn);
}

void LauncherWindow::PositionOnCursorMonitor() {
  POINT cursor{};
  GetCursorPos(&cursor);
  const RECT work = WorkAreaForPoint(cursor);
  const UINT dpi = DpiForPoint(cursor);
  if (dpi != dpi_) {
    ApplyDpi(dpi);
    if (!renderer_->Resize(widthPx_, heightPx_)) {
      LogError(L"窗口尺寸切换失败 (dpi=%u)", dpi);
    }
  }
  const int workWidth = work.right - work.left;
  const int workHeight = work.bottom - work.top;
  const float scale = static_cast<float>(dpi_) / 96.0f;
  const int marginPx = static_cast<int>(std::lround(theme_.shadowMargin * scale));
  const int x = work.left + (workWidth - static_cast<int>(widthPx_)) / 2;
  int y = work.top + static_cast<int>(std::lround(workHeight * 0.18f)) - marginPx;
  const int minY = work.top - marginPx + 8;
  const int maxY = work.bottom - static_cast<int>(heightPx_) + marginPx - 8;
  if (y < minY) y = minY;
  if (y > maxY) y = maxY;
  SetWindowPos(hwnd_, HWND_TOPMOST, x, y, static_cast<int>(widthPx_), static_cast<int>(heightPx_),
               SWP_NOACTIVATE);
}

void LauncherWindow::PreloadIcons(bool warm) {
  if (!icons_) return;
  const size_t count = std::min(rows_.size(), static_cast<size_t>(visibleRows_));
  for (size_t i = 0; i < count; ++i) {
    if (rows_[i].iconKey.empty()) continue;
    if (warm) {
      icons_->Warm(rows_[i].iconKey);
    } else {
      icons_->Get(rows_[i].iconKey);
    }
  }
}

void LauncherWindow::UpdateLayoutForRows() {
  const int wanted = std::clamp(static_cast<int>(rows_.size()), 0, Scene::kMaxVisibleRows);
  const auto previous = heightPx_;
  visibleRows_ = wanted;
  const float scale = static_cast<float>(dpi_) / 96.0f;
  heightPx_ = static_cast<UINT>(
      std::lround((PanelHeight(theme_, visibleRows_, settings_.filters.enabled) +
                   theme_.shadowMargin * 2.0f) *
                  scale));
  if (heightPx_ == previous) return;
  if (renderer_ && renderer_->kind() != RenderTargetKind::None) {
    renderer_->Resize(widthPx_, heightPx_);
  }
  if (hwnd_) {
    RECT rect{};
    GetWindowRect(hwnd_, &rect);
    SetWindowPos(hwnd_, HWND_TOPMOST, rect.left, rect.top, static_cast<int>(widthPx_),
                 static_cast<int>(heightPx_), SWP_NOACTIVATE);
  }
}

void LauncherWindow::ResetQuery() {
  input_.SetText(L"");
  contentAlpha_ = 1.0f;
  caretVisible_ = true;
  RefreshResults();
}

void LauncherWindow::RenderNow() {
  if (!renderer_ || !scene_ || !renderer_->BeginFrame()) return;
  scene_->Draw(theme_, sceneState_, false, static_cast<float>(dpi_) / 96.0f);
  renderer_->EndFrame();
}

void LauncherWindow::ShowFromTray() {
  // 托盘左键只负责「打开」，不做切换：一次点击 shell 会先后送来 NIN_SELECT 与 WM_LBUTTONUP 两条
  // 通知，任何「切换」语义都会变成「显示 → 隐藏」，用户看到的就是搜索框闪一下消失。
  const uint64_t now = GetTickCount64();
  if (lastTrayClickAt_ != 0 && now - lastTrayClickAt_ < kTrayClickDebounceMs) {
    LogDebug(L"托盘左键: 忽略重复通知（距上次 %llu ms）", now - lastTrayClickAt_);
    return;
  }
  lastTrayClickAt_ = now;
  Log(L"托盘左键: 显示窗口");
  ShowAndFocus();
}

void LauncherWindow::InjectTrayClick() {
  if (!hwnd_) return;
  // v4 的真实顺序：先 NIN_SELECT，再 WM_LBUTTONUP（都是 kTrayMessage，通知码在 lParam 低字）。
  Log(L"注入托盘左键: NIN_SELECT + WM_LBUTTONUP");
  PostMessageW(hwnd_, kTrayMessage, 0, MAKELPARAM(NIN_SELECT, 1));
  PostMessageW(hwnd_, kTrayMessage, 0, MAKELPARAM(WM_LBUTTONUP, 1));
}

void LauncherWindow::ProbeSettingsCommands(const std::wstring& spec) {
  if (!settingsWindow_ || !settingsWindow_->hwnd() || spec.empty()) return;
  HWND target = settingsWindow_->hwnd();
  size_t start = 0;
  std::wstring sent;
  while (start <= spec.size()) {
    size_t comma = spec.find(L',', start);
    if (comma == std::wstring::npos) comma = spec.size();
    const std::wstring token = spec.substr(start, comma - start);
    start = comma + 1;
    if (token.empty()) continue;
    const int id = static_cast<int>(wcstol(token.c_str(), nullptr, 10));
    if (id <= 0) continue;
    PostMessageW(target, WM_COMMAND, MAKEWPARAM(static_cast<WORD>(id), BN_CLICKED), 0);
    sent += (sent.empty() ? L"" : L",") + std::to_wstring(id);
  }
  Log(L"设置窗探针: 发送控件命令 %ls", sent.c_str());
}

void LauncherWindow::Toggle() {
  if (visible_) {
    Hide();
  } else {
    ShowAndFocus();
  }
}

void LauncherWindow::ShowAndFocus() {
  if (visible_) return;
  // 空查询的推荐来自使用记录，每次唤出前重建，保证是最近用过的顺序。
  if (input_.text().empty()) RefreshResults();
  LARGE_INTEGER positionStart{};
  QueryPerformanceCounter(&positionStart);
  PositionOnCursorMonitor();
  const double positionMs = ElapsedMs(positionStart);
  QueryPerformanceCounter(&showRequestedAt_);
  measureFirstFrame_ = true;
  // Replace the last composited surface before making it visible again.
  ResetShowAnimationState();
  UpdateSceneState();
  RenderNow();
  LogDebug(L"唤出起始帧: offset=%.0f alpha=%.2f", reveal_.offset, reveal_.alpha);
  ShowWindow(hwnd_, SW_SHOW);
  const double showMs = ElapsedMs(showRequestedAt_);
  bool foregroundOk = SetForegroundWindow(hwnd_) != FALSE;
  if (!foregroundOk) {
    // 前台锁定：临时附加输入线程后重试
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread = GetWindowThreadProcessId(foreground, nullptr);
    const DWORD thisThread = GetCurrentThreadId();
    if (foregroundThread && foregroundThread != thisThread &&
        AttachThreadInput(thisThread, foregroundThread, TRUE)) {
      foregroundOk = SetForegroundWindow(hwnd_) != FALSE;
      AttachThreadInput(thisThread, foregroundThread, FALSE);
    }
  }
  Log(L"显示窗口 (dpi=%u, 前台=%ls, 定位 %.1fms, Show %.1fms, 激活后 %.1fms)", dpi_,
      foregroundOk ? L"是" : L"否", positionMs, showMs, ElapsedMs(showRequestedAt_));
  visible_ = true;
  caretVisible_ = true;
  StartShowAnimation();
  SetTimer(hwnd_, kTimerCaret, kCaretBlinkMs, nullptr);
  SetTimer(hwnd_, kTimerIcons, 120, nullptr);
  InvalidateRect(hwnd_, nullptr, FALSE);
  UpdateWindow(hwnd_);
  UpdateImeWindow();
}

void LauncherWindow::Hide() {
  if (!hwnd_) return;
  ShowWindow(hwnd_, SW_HIDE);
  if (visible_) Log(L"隐藏窗口");
  visible_ = false;
  hoverChip_ = -1;
  hoverRow_ = -1;
  pressedRow_ = -1;
  mouseTracking_ = false;
  KillTimer(hwnd_, kTimerCaret);
  StopAnimTimer();
  KillTimer(hwnd_, kTimerIcons);
  showAnimating_ = false;
  selectionAnimating_ = false;
  contentAnimating_ = false;
  pendingInjectRow_ = -1;
  pendingInjectClick_ = false;
  reveal_ = {};
  ResetQuery();
}

LRESULT CALLBACK LauncherWindow::Thunk(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
    auto* self = static_cast<LauncherWindow*>(create->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  auto* self = reinterpret_cast<LauncherWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (self && self->hwnd_ == hwnd) {
    return self->Handle(message, wParam, lParam);
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT LauncherWindow::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == TaskbarCreatedMessage() && message != 0) {
    if (tray_.added()) {
      tray_.ReAdd();
    } else if (settings_.tray) {
      tray_.Create(hwnd_);
    }
    return 0;
  }
  if (message == WM_COPYDATA && search_.OnReply(wParam, lParam)) return TRUE;
  switch (message) {
    case WM_ERASEBKGND:
      return 1;
    case kTrayMessage: {
      // NOTIFYICON_VERSION_4 的布局：lParam 低字是通知码（NIN_SELECT / WM_LBUTTONUP / WM_CONTEXTMENU
      // 等），高字是图标 id。一次左键点击 shell 会**先后**送来两条（NIN_SELECT + WM_LBUTTONUP），
      // 因此这里绝不能直接 Toggle()：那会「显示 → 隐藏」，用户看到的就是搜索框闪一下没了。
      const UINT event = LOWORD(lParam);
      LogDebug(L"托盘通知: event=%u wParam=%llu", event, static_cast<unsigned long long>(wParam));
      if (event == WM_LBUTTONUP || event == NIN_SELECT || event == NIN_KEYSELECT) {
        ShowFromTray();
      } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
        const UINT command = tray_.ShowMenu(settings_.autostart);
        if (command) HandleTrayCommand(command);
      }
      return 0;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(hwnd_, &ps);
      const bool wasFirstFrame = measureFirstFrame_;
      if (wasFirstFrame) LogDebug(L"WM_PAINT 到达: %.1f ms", ElapsedMs(showRequestedAt_));
      RenderNow();
      if (wasFirstFrame) {
        Log(L"首帧耗时: %.1f ms", ElapsedMs(showRequestedAt_));
        measureFirstFrame_ = false;
      }
      EndPaint(hwnd_, &ps);
      return 0;
    }
    case WM_CHAR:
      if (static_cast<wchar_t>(wParam) == 0x1B) return 0;
      HandleChar(static_cast<wchar_t>(wParam));
      return 0;
    case WM_KEYDOWN:
      if (HandleKeyDown(wParam)) return 0;
      break;
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_ENDCOMPOSITION:
      if (HandleIme(message, wParam, lParam)) return 0;
      break;
    case WM_LBUTTONDOWN: {
      // 芯片切组，结果行直接启动；面板其它区域（含空白处）仍然什么都不做。
      if (!scene_) break;
      const int x = GET_X_LPARAM(lParam);
      const int y = GET_Y_LPARAM(lParam);
      const int chip = ChipAtPoint(x, y);
      if (chip >= 0) {
        SelectFilter(chip);
        return 0;
      }
      const int row = RowAtPoint(x, y);
      if (row >= 0) {
        // 按下只记住按下的是哪一行，真正的启动放到抬起：启动后鼠标抬起才不会落进新打开的窗口。
        pressedRow_ = row;
        return 0;
      }
      break;
    }
    case WM_LBUTTONUP: {
      const int pressed = pressedRow_;
      pressedRow_ = -1;
      if (pressed < 0) break;
      if (RowAtPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)) != pressed) break;
      const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
      const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
      ClickRow(pressed, shift, ctrl);
      return 0;
    }
    case WM_MOUSEMOVE: {
      if (!scene_) break;
      if (!mouseTracking_) {
        TRACKMOUSEEVENT track{};
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = hwnd_;
        TrackMouseEvent(&track);
        mouseTracking_ = true;
      }
      const int chip = ChipAtPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      const int row = RowAtPoint(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      if (chip != hoverChip_ || row != hoverRow_) {
        if (row != hoverRow_ && row >= 0 && row < static_cast<int>(rows_.size())) {
          LogDebug(L"悬停: 行 %d %ls", row + 1, rows_[static_cast<size_t>(row)].title.c_str());
        }
        hoverChip_ = chip;
        hoverRow_ = row;
        // 只改 hover 字段：不重抄 rows_（200 行带字符串的副本），悬停要跟手。
        sceneState_.hoverChip = hoverChip_;
        sceneState_.hoverRow = hoverRow_;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }
    case WM_SETCURSOR: {
      // 指针落在芯片 / 可启动的行上时给手型，其它地方保持箭头。
      if (LOWORD(lParam) != HTCLIENT || !scene_) break;
      POINT cursor{};
      if (!GetCursorPos(&cursor)) break;
      ScreenToClient(hwnd_, &cursor);
      if (ChipAtPoint(cursor.x, cursor.y) >= 0 || RowAtPoint(cursor.x, cursor.y) >= 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;
    }
    case WM_MOUSELEAVE:
      mouseTracking_ = false;
      pressedRow_ = -1;
      if (hoverChip_ != -1 || hoverRow_ != -1) {
        hoverChip_ = -1;
        hoverRow_ = -1;
        sceneState_.hoverChip = hoverChip_;
        sceneState_.hoverRow = hoverRow_;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    case WM_MOUSEWHEEL: {
      const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
      ScrollBy(delta > 0 ? -1 : 1);
      return 0;
    }
    case WM_ACTIVATE:
      if (LOWORD(wParam) == WA_INACTIVE && visible_) {
        // 托盘点开的那一下，shell 收尾时会把前台抢回任务栏，紧跟的失活会把刚显示的窗口立刻藏起来
        // ——同样表现为「闪一下就没了」。只在「刚处理过托盘左键」且新前台是 shell 自己的界面时放行它。
        const uint64_t now = GetTickCount64();
        if (lastTrayClickAt_ != 0 && now - lastTrayClickAt_ < kTrayDeactivateGraceMs &&
            IsShellSurface(GetForegroundWindow())) {
          LogDebug(L"托盘左键: 忽略 shell 抢前台导致的失活（%llu ms）", now - lastTrayClickAt_);
          return 0;
        }
        Hide();
      }
      return 0;
    case WM_TIMER:
      if (wParam == kTimerTrayRetry) {
        if (tray_.Create(hwnd_)) {
          KillTimer(hwnd_, kTimerTrayRetry);
          trayRetries_ = 0;
        } else if (++trayRetries_ >= 5) {
          KillTimer(hwnd_, kTimerTrayRetry);
          LogWarn(L"托盘初始化放弃（已重试 5 次）");
        }
        return 0;
      }
      if (wParam == kTimerCaret) {
        caretVisible_ = !caretVisible_;
        UpdateSceneState();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
      }
      if (wParam == kTimerAnim) {
        TickAnimation();
        return 0;
      }
      if (wParam == kTimerFileRefresh) {
        if (search_.ExpireRequest()) {
          RebuildRows();
          InvalidateRect(hwnd_, nullptr, FALSE);
        }
        if (!input_.composing() && search_.PollIndex() && visible_ && !input_.text().empty()) {
          search_.Begin(input_.text(), CurrentFilterGroup(), false);
          LogDebug(L"文件索引已更新，重新查询");
        }
        return 0;
      }
      if (wParam == kTimerIcons) {
        if (icons_ && icons_->version() != iconVersionSeen_) {
          icons_->DrainCompleted();
          iconVersionSeen_ = icons_->version();
          InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
      }
      if (onTimer_) onTimer_(wParam);
      return 0;
    case WM_DPICHANGED: {
      const auto* suggested = reinterpret_cast<const RECT*>(lParam);
      if (suggested) {
        // This popup has no non-client frame. The suggested rectangle
        // scales the previous monitor's size, which may already be in target DIP.
        ApplyDpi(HIWORD(wParam));
        if (renderer_ && renderer_->kind() == RenderTargetKind::Window)
          renderer_->Resize(widthPx_, heightPx_);
        SetWindowPos(hwnd_, HWND_TOP, suggested->left, suggested->top,
                     static_cast<int>(widthPx_), static_cast<int>(heightPx_), SWP_NOACTIVATE);
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    }
    case WM_HOTKEY:
      if (onHotkey_) onHotkey_();
      return 0;
    case kMsgToggle:
      ShowAndFocus();
      return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
      if (settings_.theme == L"system" || settings_.accent == L"system")
        SetTheme(MakeTheme(ParseThemeMode(settings_.theme), ParseAccent(settings_.accent)));
      break;
    case kSearchRetry:
      search_.Retry(static_cast<uint32_t>(wParam));
      return 0;
    case kSearchReady:
      if (search_.Complete(static_cast<uint32_t>(wParam))) {
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (!showAnimating_ && pendingInjectRow_ >= 0) {
          const auto row = std::exchange(pendingInjectRow_, -1);
          InjectMouseRow(row, std::exchange(pendingInjectClick_, false));
        }
        if (std::exchange(deferredEnter_, false) && visible_ && !input_.composing())
          ActivateRow(selected_, deferredShift_, deferredCtrl_);
      }
      return 0;
    case WM_CLOSE:
      DestroyWindow(hwnd_);
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    case WM_NCDESTROY: {
      const auto handle = std::exchange(hwnd_, nullptr);
      SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
      return DefWindowProcW(handle, message, wParam, lParam);
    }
    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wParam, lParam);
}
