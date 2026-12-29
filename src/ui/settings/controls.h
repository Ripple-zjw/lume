#pragma once

#include "ui/settings_window.h"

namespace settings_ui {
constexpr wchar_t kClassName[] = L"LumeSettingsWindow";
constexpr wchar_t kCaptureClass[] = L"LumeHotkeyCapture";
constexpr int kWindowWidth = 540;
constexpr int kWindowHeight = 578;

constexpr COLORREF kBackground = RGB(0x17, 0x1C, 0x27);
constexpr COLORREF kControl = RGB(0x25, 0x2C, 0x39);
constexpr COLORREF kText = RGB(0xF0, 0xF0, 0xF2);
constexpr COLORREF kAccent = RGB(0x6E, 0xA8, 0xFF);
constexpr COLORREF kBorder = RGB(0x3C, 0x47, 0x5B);
constexpr COLORREF kMuted = RGB(0xA6, 0xB4, 0xCA);

enum ControlId {
  kIdTheme = 100,
  kIdAccent = 101,
  kIdAutostart = 103,
  kIdRoots = 104,
  kIdAdd = 105,
  kIdRemove = 106,
  kIdSave = 107,
  kIdCancel = 108,
  kIdStatus = 109,
  kIdHotkeyCaptured = 110,
  kIdCap = 111,
  kIdClearIndex = 112,
  kIdTabGeneral = 120,
  kIdTabIndex = 121,
  kIdBrowseIndex = 122,
  kIdIndexDefault = 123,
  kIdRebuildIndex = 124,
  kIdOpenIndexDir = 125,
  kIdIndexPath = 126,
  kIdIndexInfo = 127,
  kIdGeneralHint = 128,
  kIdIndexRefresh = 129,
  kIdApply = 130,
  kIdFileSearch = 131,
  kIdTabAbout = 132,
  kIdCopyInfo = 133,
  // 筛选页
  kIdTabFilter = 134,
  kIdFilterEnable = 135,
  kIdFilterGroups = 136,
  kIdFilterName = 137,
  kIdFilterRules = 138,
  kIdFilterApps = 139,
  kIdFilterFolders = 140,
  kIdFilterNoExt = 141,
  kIdFilterAdd = 142,
  kIdFilterRemove = 143,
  kIdFilterUp = 144,
  kIdFilterDown = 145,
  kIdFilterReset = 146,
  kIdFilterHint = 147,
  kIdLogLevel = 148,
  kIdOpenLog = 149,
  kIdShowAnim = 150,
};


void RegisterCaptureClass(HINSTANCE instance);
std::wstring NormalizeDirectory(const std::wstring& value);
bool IsExistingDirectory(const std::wstring& path);
}  // namespace settings_ui
