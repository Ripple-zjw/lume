#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include "ui/launcher/time.h"

using namespace launcher_time;

void LauncherWindow::RebuildRows() {
  const bool keep = selectionMoved_ && RowIsActionable(selected_);
  const auto target = keep ? rows_[selected_].target : std::wstring{};
  rows_ = search_.Rows();
  sceneState_.rows = rows_;
  selected_ = 0;
  if (keep) {
    auto match = std::find_if(rows_.begin(), rows_.end(),
                              [&](const auto& row) { return row.target == target; });
    if (match != rows_.end()) selected_ = static_cast<int>(match - rows_.begin());
  }
  if (!keep) scroll_ = 0;
  selectionAnimating_ = false;
  selectionRow_ = static_cast<float>(selected_);
  hoverRow_ = -1;  // 行集合换了，旧的悬停序号不再有效
  pressedRow_ = -1;
  UpdateLayoutForRows();
  EnsureSelectionVisible();
  PreloadIcons(false);
  UpdateSceneState();
}

const FilterGroup* LauncherWindow::CurrentFilterGroup() const {
  return ActiveFilterGroup(settings_.filters);
}

void LauncherWindow::SelectFilter(int index) {
  if (!settings_.filters.enabled) return;
  const int chips = static_cast<int>(settings_.filters.groups.size()) + 1;
  if (index < 0 || index >= chips) return;
  if (index == settings_.filters.active) return;
  settings_.filters.active = index;
  const std::wstring label = FilterChipLabels(settings_.filters)[static_cast<size_t>(index)];
  LARGE_INTEGER start{};
  QueryPerformanceCounter(&start);
  RefreshResults();
  StartContentFade();
  hoverChip_ = -1;
  hoverRow_ = -1;
  pressedRow_ = -1;
  UpdateSceneState();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  Log(L"筛选: %ls（第 %d 组）-> %zu 条 (%.1f ms)", label.c_str(), index + 1, rows_.size(),
      ElapsedMs(start));
  // 记住上次选中的组（settings.conf 的 filterActive=）；只有切组时才会写这一次盘。
  if (onSettingsChanged_) onSettingsChanged_(settings_);
}

void LauncherWindow::CycleFilter(int delta) {
  const int chips = static_cast<int>(settings_.filters.groups.size()) + 1;
  if (chips <= 1) return;
  const int current = std::clamp(settings_.filters.active, 0, chips - 1);
  SelectFilter(((current + delta) % chips + chips) % chips);
}

void LauncherWindow::RefreshResults() {
  selectionMoved_ = false;
  deferredEnter_ = false;
  search_.Begin(input_.text(), CurrentFilterGroup(), input_.composing());
  RebuildRows();
}

void LauncherWindow::Refilter() {
  LARGE_INTEGER start{};
  QueryPerformanceCounter(&start);
  RefreshResults();
  StartContentFade();
  UpdateSceneState();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  LogDebug(L"过滤: \"%ls\" -> %zu 条 (%.1f ms)", input_.text().c_str(), rows_.size(),
           ElapsedMs(start));
}

void LauncherWindow::UpdateSceneState() {
  sceneState_.displayText = input_.DisplayText();
  sceneState_.caretIndex = input_.DisplayCaret();
  sceneState_.compositionStart = input_.composing() ? input_.compositionStart() : 0;
  sceneState_.compositionLength = input_.composing() ? input_.composition().size() : 0;
  sceneState_.caretVisible = caretVisible_;
  sceneState_.chips.clear();
  if (settings_.filters.enabled) {
    const std::vector<std::wstring> labels = FilterChipLabels(settings_.filters);
    const int active = std::clamp(settings_.filters.active, 0, static_cast<int>(labels.size()) - 1);
    for (size_t i = 0; i < labels.size(); ++i) {
      ChipState chip;
      chip.label = labels[i];
      chip.active = static_cast<int>(i) == active;
      sceneState_.chips.push_back(std::move(chip));
    }
  }
  sceneState_.hoverChip = hoverChip_;
  sceneState_.hoverRow = hoverRow_;
  sceneState_.selected = selected_;
  sceneState_.scroll = scroll_;
  sceneState_.visibleRows = visibleRows_;
  sceneState_.selectionRow = selectionRow_;
  sceneState_.contentAlpha = contentAlpha_ * reveal_.results;
  sceneState_.globalAlpha = reveal_.alpha;
  sceneState_.offset = reveal_.offset;
  sceneState_.glass = glass_;
}

void LauncherWindow::EnsureSelectionVisible() {
  if (selected_ < scroll_) scroll_ = selected_;
  if (selected_ >= scroll_ + visibleRows_) scroll_ = selected_ - visibleRows_ + 1;
  const int maxScroll = std::max(0, static_cast<int>(rows_.size()) - visibleRows_);
  scroll_ = std::clamp(scroll_, 0, maxScroll);
}

void LauncherWindow::MoveSelection(int delta) {
  if (rows_.empty()) return;
  const int next =
      std::clamp(selected_ + delta, 0, static_cast<int>(rows_.size()) - 1);
  if (next == selected_) return;
  selectionMoved_ = true;
  selected_ = next;
  EnsureSelectionVisible();
  selectionFrom_ = selectionRow_;
  selectionTo_ = static_cast<float>(selected_);
  QueryPerformanceCounter(&selectionStart_);
  selectionAnimating_ = motionEnabled_ && std::abs(selectionTo_ - selectionFrom_) <= 2;
  if (!selectionAnimating_) selectionRow_ = selectionTo_;
  LogDebug(L"选中: [%d] %ls", selected_, rows_[static_cast<size_t>(selected_)].title.c_str());
  UpdateSceneState();
  if (selectionAnimating_) EnsureAnimTimer();
  else InvalidateRect(hwnd_, nullptr, FALSE);
}

void LauncherWindow::ScrollBy(int delta) {
  if (rows_.empty()) return;
  const int maxScroll = std::max(0, static_cast<int>(rows_.size()) - visibleRows_);
  const int next = std::clamp(scroll_ + delta, 0, maxScroll);
  if (next == scroll_) return;
  scroll_ = next;
  UpdateSceneState();
  InvalidateRect(hwnd_, nullptr, FALSE);
}
