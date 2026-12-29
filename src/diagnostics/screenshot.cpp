#include "app/app.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "app/settings.h"
#include "core/com_ptr.h"
#include "core/log.h"
#include "platform/hotkey.h"
#include "platform/system.h"
#include "search/app_entry.h"
#include "search/file_index.h"
#include "search/merge.h"
#include "ui/icon_cache.h"
#include "ui/renderer.h"
#include "ui/scene.h"
#include "ui/window.h"

namespace {
// 先定等级再开文件，保证最早那几行也按目标等级过滤。
void StartLogging(const AppOptions& options) {
  LogSetLevel(options.logLevel);
  LogInit(options.logPath);
}

UINT PanelCanvasWidth(const Theme& theme, float scale) {
  return static_cast<UINT>(std::lround((theme.panelWidth + theme.shadowMargin * 2.0f) * scale));
}

UINT PanelCanvasHeight(const Theme& theme, int visibleRows, float scale, bool withChips = false) {
  return static_cast<UINT>(
      std::lround((PanelHeight(theme, visibleRows, withChips) + theme.shadowMargin * 2.0f) *
                  scale));
}

}  // namespace

int RunScreenshot(const AppOptions& options, const std::wstring& path, float scale) {
  StartLogging(options);
  Renderer renderer;
  if (!renderer.Init()) {
    LogError(L"渲染器初始化失败");
    return 2;
  }
  Theme theme = MakeTheme(options.themeMode, ParseAccent(options.accent));
  IconCache icons;
  icons.Init(&renderer);
  Scene scene;
  if (!scene.Init(renderer, theme, &icons)) {
    LogError(L"场景初始化失败");
    return 2;
  }
  const std::vector<AppEntry> apps = CollectAllEntries();
  // 截图/基线用默认筛选组；--filter 只影响本次运行（不写盘）。
  FilterSet filters = DefaultFilterSet();
  if (options.filterSpecified && !options.filterSpec.empty()) {
    bool enabled = filters.enabled;
    int index = filters.active;
    if (ParseFilterSpec(filters, options.filterSpec, &enabled, &index)) {
      filters.enabled = enabled;
      filters.active = index;
    } else {
      LogWarn(L"--filter=%ls 无法识别，截图沿用「全部」", options.filterSpec.c_str());
    }
  }
  ClampFilterActive(&filters);
  const FilterGroup* filter = ActiveFilterGroup(filters);
  FileIndex files;
  if (!options.fileRoot.empty()) files.SetRoots({options.fileRoot});
  files.SetIndexDirectory(options.indexDir);
  files.LoadCachedSnapshot();
  const std::vector<FileHit> fileHits = files.Search(options.query, kMaxFileHits, filter);
  std::vector<ResultRow> rows =
      BuildMergedRows(apps, fileHits, nullptr, options.query, 200, true, filter);
  const int visibleRows = std::clamp(static_cast<int>(rows.size()), 0, Scene::kMaxVisibleRows);
  if (!renderer.AttachOffscreen(PanelCanvasWidth(theme, scale),
                                PanelCanvasHeight(theme, visibleRows, scale, filters.enabled))) {
    LogError(L"离屏目标创建失败");
    return 2;
  }
  if (!renderer.BeginFrame()) return 2;
  SceneState state;
  state.displayText = options.query;
  state.caretIndex = options.query.size();
  if (filters.enabled) {
    const std::vector<std::wstring> labels = FilterChipLabels(filters);
    const int active = std::clamp(filters.active, 0, static_cast<int>(labels.size()) - 1);
    for (size_t i = 0; i < labels.size(); ++i) {
      ChipState chip;
      chip.label = labels[i];
      chip.active = static_cast<int>(i) == active;
      state.chips.push_back(std::move(chip));
    }
  }
  for (int i = 0; i < visibleRows; ++i) {
    if (!rows[i].iconKey.empty()) icons.Warm(rows[i].iconKey);
  }
  state.rows = std::move(rows);
  state.visibleRows = visibleRows;
  state.selected = options.selected;
  state.selectionRow = static_cast<float>(options.selected);
  // 测试钩子：--hover-row=<n> 让离屏截图也能画出鼠标悬停高亮。
  if (options.hoverRow > 0) state.hoverRow = options.hoverRow - 1;
  state.contentAlpha = 1.0f;
  state.glass = options.glass;
  scene.Draw(theme, state, true, scale);
  renderer.EndFrame();
  return renderer.SaveFrameToPng(path) ? 0 : 2;
}

int RunScreenshotMatrix(const AppOptions& options, const std::wstring& directory) {
  if (!EnsureDirectory(directory)) {
    LogError(L"无法创建目录: %ls", directory.c_str());
    return 2;
  }
  const float scales[] = {1.0f, 1.5f, 2.0f};
  const ThemeMode modes[] = {ThemeMode::Dark, ThemeMode::Light};
  int failures = 0;
  for (ThemeMode mode : modes) {
    for (float scale : scales) {
      AppOptions single = options;
      single.themeMode = mode;
      const int dpi = static_cast<int>(std::lround(scale * 100.0f));
      wchar_t name[96];
      swprintf(name, ARRAYSIZE(name), L"%ls\\baseline-%ls-%d.png", directory.c_str(),
               ThemeModeName(mode), dpi);
      if (RunScreenshot(single, name, scale) != 0) {
        LogError(L"生成失败: %ls", name);
        ++failures;
      }
    }
  }
  Log(L"基线矩阵完成: %d 张, 失败 %d", 6 - failures, failures);
  return failures == 0 ? 0 : 2;
}
