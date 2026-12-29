#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include <imm.h>
#include <windowsx.h>
#include "launch/action.h"

void LauncherWindow::UpdateImeWindow() {
  if (!hwnd_ || !scene_) return;
  HIMC context = ImmGetContext(hwnd_);
  if (!context) return;
  const float scale = static_cast<float>(dpi_) / 96.0f;
  const POINT caret = PanelDipToClient(scene_->CaretX(sceneState_), 20.0f);
  COMPOSITIONFORM form{};
  form.dwStyle = CFS_POINT;
  form.ptCurrentPos = caret;
  ImmSetCompositionWindow(context, &form);
  CANDIDATEFORM candidates{};
  candidates.dwStyle = CFS_CANDIDATEPOS;
  candidates.ptCurrentPos = PanelDipToClient(scene_->CaretX(sceneState_), 54.0f);
  ImmSetCandidateWindow(context, &candidates);

  LOGFONTW font{};
  font.lfHeight = -static_cast<LONG>(std::lround(theme_.queryFontSize * scale));
  font.lfWeight = FW_SEMIBOLD;
  lstrcpynW(font.lfFaceName, theme_.fontFamily, ARRAYSIZE(font.lfFaceName));
  ImmSetCompositionFontW(context, &font);
  ImmReleaseContext(hwnd_, context);
}

POINT LauncherWindow::PanelDipToClient(float xDip, float yDip) const {
  const float scale = dpi_ / 96.0f;
  return {std::lround((theme_.shadowMargin + xDip) * scale),
          std::lround((theme_.shadowMargin + yDip) * scale + motion::ShiftPixels(reveal_.offset, scale))};
}

void LauncherWindow::ToPanelDip(int x, int y, float* xDip, float* yDip) const {
  const float scale = dpi_ / 96.0f;
  if (xDip) *xDip = x / scale - theme_.shadowMargin;
  if (yDip) *yDip = (y - motion::ShiftPixels(reveal_.offset, scale)) / scale - theme_.shadowMargin;
}

int LauncherWindow::ChipAtPoint(int clientX, int clientY) {
  if (!scene_ || sceneState_.chips.empty()) return -1;
  float x = 0.0f;
  float y = 0.0f;
  ToPanelDip(clientX, clientY, &x, &y);
  return scene_->ChipAt(sceneState_, x, y);
}

int LauncherWindow::RowAtPoint(int clientX, int clientY) {
  if (!scene_ || sceneState_.rows.empty()) return -1;
  float x = 0.0f;
  float y = 0.0f;
  ToPanelDip(clientX, clientY, &x, &y);
  return scene_->RowAt(sceneState_, x, y);
}

bool LauncherWindow::RowIsActionable(int index) const {
  if (index < 0 || index >= static_cast<int>(rows_.size())) return false;
  return rows_[static_cast<size_t>(index)].action != RowAction::None;
}

void LauncherWindow::InjectMouseRow(int row, bool click) {
  if (!hwnd_ || row < 0) return;
  if (showAnimating_ || search_.localPending()) {
    pendingInjectRow_ = row;
    pendingInjectClick_ = click;
    return;
  }
  const float listTop = theme_.listTop + (sceneState_.chips.empty() ? 0.0f : theme_.filterRow);
  const float xDip = theme_.panelWidth * 0.5f;
  const float yDip =
      listTop + static_cast<float>(row) * (theme_.rowHeight + theme_.rowGap) + theme_.rowHeight * 0.5f;
  // 与真人点击同一条换算：面板相对 DIP → 客户端像素（含唤出位移）。
  const POINT target = PanelDipToClient(xDip, yDip);
  const int xPx = static_cast<int>(target.x);
  const int yPx = static_cast<int>(target.y);
  const LPARAM point = MAKELPARAM(xPx, yPx);
  LogDebug(L"注入鼠标: 行 %d -> 客户端 (%d, %d)%ls", row + 1, xPx, yPx, click ? L" + 单击" : L"");
  PostMessageW(hwnd_, WM_MOUSEMOVE, 0, point);
  if (click) {
    PostMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, point);
    PostMessageW(hwnd_, WM_LBUTTONUP, 0, point);
  }
}

void LauncherWindow::ClickRow(int index, bool shift, bool ctrl) {
  if (!RowIsActionable(index)) return;
  Log(L"点击: [%d] %ls", index, rows_[static_cast<size_t>(index)].title.c_str());
  if (index != selected_) {
    // 点击直接把选中挪过去：不滑动，指针已经在目标行上了。
    selected_ = index;
    EnsureSelectionVisible();
    selectionRow_ = static_cast<float>(selected_);
    selectionFrom_ = selectionRow_;
    selectionTo_ = selectionRow_;
    selectionAnimating_ = false;
    hoverRow_ = index;
    UpdateSceneState();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  ActivateRow(index, shift, ctrl);
}

void LauncherWindow::ActivateRow(int index, bool shift, bool ctrl) {
  if (index < 0 || index >= static_cast<int>(rows_.size())) {
    Log(L"激活: 当前没有可启动项");
    return;
  }
  const ResultRow row = rows_[static_cast<size_t>(index)];
  Log(L"激活: [%d] %ls action=%d target=%ls", index, row.title.c_str(),
      static_cast<int>(row.action), row.target.c_str());
  if (row.action == RowAction::None) {
    Log(L"激活: 当前行为占位提示");
    return;
  }
  if (ExecuteAction(row, shift, ctrl)) {
    search_.Record(row.target);
    Hide();
  }
}

bool LauncherWindow::HandleKeyDown(WPARAM key) {
  const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  // 筛选组：Tab / Shift+Tab 循环，Ctrl+1..9 直达（「全部」= 第 1 个）。
  if (key == VK_TAB) {
    if (!settings_.filters.enabled || input_.composing()) return false;
    const bool shiftTab = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    CycleFilter(shiftTab ? -1 : 1);
    return true;
  }
  if (input_.composing() && key != VK_ESCAPE) return false;
  if (ctrl && key >= '1' && key <= '9') {
    if (!settings_.filters.enabled) return false;
    const int index = static_cast<int>(key - '1');
    if (index >= static_cast<int>(settings_.filters.groups.size()) + 1) return true;  // 吞掉，不动
    SelectFilter(index);
    return true;
  }
  switch (key) {
    case VK_ESCAPE:
      if (input_.composing()) {
        input_.CancelComposition();
        UpdateSceneState();
        UpdateImeWindow();
        InvalidateRect(hwnd_, nullptr, FALSE);
      } else {
        Hide();
      }
      return true;
    case VK_RETURN: {
      const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
      if (input_.composing()) return false;
      if (search_.localPending() && !RowIsActionable(selected_)) {
        deferredEnter_ = true;
        deferredShift_ = shift;
        deferredCtrl_ = ctrl;
      } else {
        ActivateRow(selected_, shift, ctrl);
      }
      return true;
    }
    case VK_BACK:
      if (input_.Backspace()) {
        Refilter();
        UpdateImeWindow();
        LogDebug(L"查询: \"%ls\"", input_.text().c_str());
      }
      return true;
    case VK_DELETE:
      if (input_.DeleteForward()) {
        Refilter();
        UpdateImeWindow();
      }
      return true;
    case VK_LEFT:
      input_.MoveLeft();
      UpdateSceneState();
      UpdateImeWindow();
      InvalidateRect(hwnd_, nullptr, FALSE);
      return true;
    case VK_RIGHT:
      input_.MoveRight();
      UpdateSceneState();
      UpdateImeWindow();
      InvalidateRect(hwnd_, nullptr, FALSE);
      return true;
    case VK_HOME:
      input_.MoveHome();
      UpdateSceneState();
      UpdateImeWindow();
      InvalidateRect(hwnd_, nullptr, FALSE);
      return true;
    case VK_END:
      input_.MoveEnd();
      UpdateSceneState();
      UpdateImeWindow();
      InvalidateRect(hwnd_, nullptr, FALSE);
      return true;
    case VK_UP:
      MoveSelection(-1);
      return true;
    case VK_DOWN:
      MoveSelection(1);
      return true;
    case VK_PRIOR:
      MoveSelection(-visibleRows_);
      return true;
    case VK_NEXT:
      MoveSelection(visibleRows_);
      return true;
    default:
      if (ctrl && (key == 'V' || key == 'v')) {
        if (input_.PasteFromClipboard(hwnd_)) {
          Refilter();
          UpdateImeWindow();
          LogDebug(L"粘贴: \"%ls\"", input_.text().c_str());
        }
        return true;
      }
      return false;
  }
}

bool LauncherWindow::HandleChar(wchar_t ch) {
  if (ch < 0x20 || ch == 0x7F) return false;
  if (input_.composing()) return false;
  if (!input_.InsertChar(ch)) return false;
  Refilter();
  UpdateImeWindow();
  LogDebug(L"查询: \"%ls\" (caret=%zu)", input_.text().c_str(), input_.caret());
  return true;
}

bool LauncherWindow::HandleIme(UINT message, WPARAM wParam, LPARAM lParam) {
  (void)wParam;
  if (message == WM_IME_STARTCOMPOSITION) {
    input_.BeginComposition();
    UpdateSceneState();
    UpdateImeWindow();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
  }
  if (message == WM_IME_ENDCOMPOSITION) {
    input_.CancelComposition();
    UpdateSceneState();
    InvalidateRect(hwnd_, nullptr, FALSE);
    return true;
  }
  if (message != WM_IME_COMPOSITION) return false;

  HIMC context = ImmGetContext(hwnd_);
  if (!context) return false;
  bool committed = false;
  bool composing = false;
  if (lParam & GCS_RESULTSTR) {
    const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
    if (bytes > 0) {
      std::wstring result(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
      ImmGetCompositionStringW(context, GCS_RESULTSTR, result.data(), bytes);
      input_.CommitComposition(std::move(result));
      committed = true;
      LogDebug(L"IME 上屏: \"%ls\"", input_.text().c_str());
    }
  } else if (lParam & GCS_COMPSTR) {
    const LONG bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
    std::wstring composition;
    if (bytes > 0) {
      composition.resize(static_cast<size_t>(bytes) / sizeof(wchar_t));
      ImmGetCompositionStringW(context, GCS_COMPSTR, composition.data(), bytes);
    }
    const LONG caret = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
    input_.SetComposition(std::move(composition), caret >= 0 ? static_cast<size_t>(caret) : 0);
    composing = true;
  }
  ImmReleaseContext(hwnd_, context);
  if (committed) {
    Refilter();
    UpdateImeWindow();
  } else if (composing) {
    UpdateSceneState();
    UpdateImeWindow();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  return true;
}
