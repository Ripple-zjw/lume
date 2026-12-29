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

void SettingsWindow::DrawButton(const DRAWITEMSTRUCT* item) {
  if (!item) return;
  const int id = static_cast<int>(item->CtlID);
  HDC dc = item->hDC;
  RECT rect = item->rcItem;
  const bool pressed = (item->itemState & ODS_SELECTED) != 0;
  const bool disabled = (item->itemState & ODS_DISABLED) != 0;

  HBRUSH background = CreateSolidBrush(kBackground);
  FillRect(dc, &rect, background);
  DeleteObject(background);

  if (id == kIdAutostart || id == kIdLogLevel || id == kIdShowAnim || id == kIdFilterEnable ||
      id == kIdFilterApps || id == kIdFilterFolders || id == kIdFilterNoExt) {
    // 自绘勾选框：勾选状态来自设置/工作副本，未勾选时按下也立即用强调色描边，
    // 让点击有明确反馈（BS_OWNERDRAW 控件不会自己切换状态）。
    bool checked = false;
    if (id == kIdAutostart) {
      checked = settings_.autostart;
    } else if (id == kIdLogLevel) {
      checked = _wcsicmp(settings_.logLevel.c_str(), L"debug") == 0;
    } else if (id == kIdShowAnim) {
      checked = settings_.showAnim;
    } else if (id == kIdFilterEnable) {
      checked = filters_.enabled;
    } else if (FilterGroup* group = SelectedFilterGroup()) {
      checked = (id == kIdFilterApps)     ? group->includeApps
                : (id == kIdFilterFolders) ? group->includeFolders
                                           : group->includeNoExtension;
    }
    RECT box = rect;
    box.right = box.left + Scale(18);
    box.top = rect.top + (rect.bottom - rect.top - Scale(18)) / 2;
    box.bottom = box.top + Scale(18);

    HBRUSH boxFill = CreateSolidBrush(checked ? (pressed ? RGB(0x4C, 0x86, 0xDD) : kAccent)
                                              : kControl);
    HGDIOBJ oldBrush = SelectObject(dc, boxFill);
    HPEN pen = CreatePen(PS_SOLID, 1, (checked || pressed) ? kAccent : kBorder);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, box.left, box.top, box.right, box.bottom, 4, 4);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(boxFill);

    if (checked) {
      HPEN checkPen = CreatePen(PS_SOLID, 2, RGB(0x10, 0x18, 0x28));
      oldPen = SelectObject(dc, checkPen);
      MoveToEx(dc, box.left + 4, box.top + 9, nullptr);
      LineTo(dc, box.left + 8, box.top + 13);
      LineTo(dc, box.left + 14, box.top + 5);
      SelectObject(dc, oldPen);
      DeleteObject(checkPen);
    }
    RECT text = rect;
    text.left = box.right + Scale(10);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? RGB(0x80, 0x80, 0x88) : kText);
    HGDIOBJ oldFont = SelectObject(dc, font_);
    wchar_t label[64] = {};
    GetWindowTextW(item->hwndItem, label, ARRAYSIZE(label));
    DrawTextW(dc, label, -1, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (item->itemState & ODS_FOCUS) {
      RECT focus = text;
      DrawTextW(dc, label, -1, &focus, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_CALCRECT);
      InflateRect(&focus, Scale(2), Scale(1));
      DrawFocusRect(dc, &focus);
    }
    SelectObject(dc, oldFont);
    return;
  }

  if (id == kIdTabGeneral || id == kIdTabIndex || id == kIdTabFilter || id == kIdTabAbout) {
    // 页签：选中项文字高亮 + 底部强调色指示条，未选中为暗灰，自绘以保持深色一致。
    int tab = 1;
    if (id == kIdTabGeneral) tab = 0;
    else if (id == kIdTabFilter) tab = 2;
    else if (id == kIdTabAbout) tab = 3;
    const bool active = currentPage_ == tab;
    wchar_t label[32] = {};
    GetWindowTextW(item->hwndItem, label, ARRAYSIZE(label));
    RECT text = rect;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, active ? kText : kMuted);
    HGDIOBJ oldFont = SelectObject(dc, font_);
    DrawTextW(dc, label, -1, &text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldFont);
    if (active) {
      RECT bar = rect;
      bar.top = rect.bottom - Scale(2);
      HBRUSH fill = CreateSolidBrush(kAccent);
      FillRect(dc, &bar, fill);
      DeleteObject(fill);
    }
    return;
  }

  const bool primary = (id == kIdSave) && !disabled;
  HBRUSH fill = CreateSolidBrush(disabled ? kBackground
                                          : (primary ? (pressed ? RGB(0x4C, 0x86, 0xDD) : kAccent)
                                                     : (pressed ? RGB(0x22, 0x22, 0x28) : kControl)));
  HGDIOBJ oldBrush = SelectObject(dc, fill);
  HPEN pen = CreatePen(PS_SOLID, 1, primary ? kAccent : kBorder);
  HGDIOBJ oldPen = SelectObject(dc, pen);
  RoundRect(dc, rect.left, rect.top, rect.right - 1, rect.bottom - 1, 6, 6);
  SelectObject(dc, oldPen);
  SelectObject(dc, oldBrush);
  DeleteObject(pen);
  DeleteObject(fill);

  wchar_t text[64] = {};
  GetWindowTextW(item->hwndItem, text, ARRAYSIZE(text));
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, disabled ? kMuted : (primary ? RGB(0x10, 0x18, 0x28) : kText));
  HGDIOBJ oldFont = SelectObject(dc, font_);
  DrawTextW(dc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  SelectObject(dc, oldFont);
}

void SettingsWindow::DrawComboItem(const DRAWITEMSTRUCT* item) {
  if (!item) return;
  HDC dc = item->hDC;
  RECT rect = item->rcItem;
  const bool selected = (item->itemState & ODS_SELECTED) != 0;
  const bool disabled = (item->itemState & ODS_DISABLED) != 0;

  HBRUSH fill = CreateSolidBrush(disabled ? kBackground
                                          : (selected ? RGB(0x35, 0x3A, 0x46) : kControl));
  FillRect(dc, &rect, fill);
  DeleteObject(fill);

  wchar_t text[MAX_PATH * 2] = {};
  if (item->itemID != static_cast<UINT>(-1)) {
    SendMessageW(indexDirCombo_, CB_GETLBTEXT, static_cast<WPARAM>(item->itemID),
                 reinterpret_cast<LPARAM>(text));
  }
  RECT textRect = rect;
  textRect.left += Scale(6);
  textRect.right -= Scale(4);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, disabled ? kMuted : kText);
  HGDIOBJ oldFont = SelectObject(dc, font_);
  DrawTextW(dc, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  SelectObject(dc, oldFont);
}
