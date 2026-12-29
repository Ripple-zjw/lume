#include "ui/scene.h"
#include "ui/motion.h"

#include <algorithm>
#include <cmath>

#include "core/log.h"
#include "ui/icon_cache.h"
#include "ui/renderer.h"

namespace {

constexpr float kInputLeft = 64.0f;
constexpr float kInputTop = 20.0f;
constexpr float kInputMaxWidth = 578.0f;
constexpr float kCaretTop = 22.0f;
constexpr float kCaretHeight = 28.0f;
// 行高亮/命中区域左右内缩（与选中态圆角块一致）。
constexpr float kRowHitLeft = 12.0f;

D2D1_COLOR_F Rgba(UINT32 rgb, float alpha) {
  return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                      static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                      static_cast<float>(rgb & 0xFF) / 255.0f, alpha);
}

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F color, float alpha) {
  color.a = alpha;
  return color;
}

D2D1_COLOR_F ScaleAlpha(D2D1_COLOR_F color, float factor) {
  color.a *= factor;
  return color;
}

bool CreateFormat(IDWriteFactory* factory, const wchar_t* family, float size,
                  DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>* out) {
  HRESULT hr = factory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", out->Put());
  if (FAILED(hr)) {
    LogHr(L"CreateTextFormat", hr);
    return false;
  }
  (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  return true;
}

}  // namespace

bool Scene::Init(Renderer& renderer, const Theme& theme, IconCache* icons) {
  renderer_ = &renderer;
  icons_ = icons;
  theme_ = theme;
  IDWriteFactory* factory = renderer.dwrite();
  if (!CreateFormat(factory, theme.fontFamily, theme.queryFontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    &queryFormat_)) {
    return false;
  }
  if (!CreateFormat(factory, theme.fontFamily, theme.titleFontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    &titleFormat_)) {
    return false;
  }
  if (!CreateFormat(factory, theme.fontFamily, theme.subtitleFontSize, DWRITE_FONT_WEIGHT_NORMAL,
                    &subtitleFormat_)) {
    return false;
  }
  if (!CreateFormat(factory, theme.fontFamily, theme.glyphFontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    &glyphFormat_)) {
    return false;
  }
  // Preserve the filename at the end of a long path.
  for (auto* format : {titleFormat_.Get(), subtitleFormat_.Get()}) {
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(factory->CreateEllipsisTrimmingSign(format, ellipsis.Put()))) {
      const bool path = format == subtitleFormat_.Get();
      DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER,
                               path ? 92u : 0u, path ? 1u : 0u};
      format->SetTrimming(&trimming, ellipsis.Get());
    }
  }
  glyphFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  glyphFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  if (!CreateFormat(factory, theme.fontFamily, 21.0f, DWRITE_FONT_WEIGHT_NORMAL,
                    &placeholderFormat_)) {
    return false;
  }

  if (!CreateFormat(factory, theme.fontFamily, theme.chipFontSize, DWRITE_FONT_WEIGHT_NORMAL,
                    &chipFormat_)) {
    return false;
  }

  if (FAILED(factory->CreateTextLayout(L"Esc", 3, chipFormat_.Get(), 38, 24,
                                       escapeLayout_.Put()))) return false;
  escapeLayout_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  escapeLayout_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  HRESULT hr = renderer.context()->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), brush_.Put());
  if (FAILED(hr)) {
    LogHr(L"CreateSolidColorBrush", hr);
    return false;
  }

  if (FAILED(factory->CreateTextLayout(L"搜索应用、文件或系统设置", 11, placeholderFormat_.Get(), 560.0f,
                                       40.0f, placeholderLayout_.Put()))) {
    LogError(L"占位文本布局创建失败");
    return false;
  }
  return true;
}

void Scene::SetTheme(const Theme& theme) {
  theme_ = theme;
  queryKey_.clear();
  chipSignature_.clear();
}

void Scene::EnsureQueryLayout(const SceneState& state) {
  wchar_t tail[64];
  swprintf(tail, ARRAYSIZE(tail), L"|%zu|%zu", state.compositionStart, state.compositionLength);
  const std::wstring key = state.displayText + tail;
  if (key == queryKey_ && queryLayout_) {
    const size_t caret = std::min(state.caretIndex, state.displayText.size());
    if (caret != queryCaret_) UpdateCaretMetrics(state);
    return;
  }
  queryKey_ = key;
  queryLayout_.Reset();
  caretDipX_ = 0.0f;
  scrollOffset_ = 0.0f;
  queryCaret_ = 0;
  if (state.displayText.empty()) return;

  const UINT32 length = static_cast<UINT32>(state.displayText.size());
  if (FAILED(renderer_->dwrite()->CreateTextLayout(state.displayText.c_str(), length,
                                                   queryFormat_.Get(), 2400.0f, 40.0f,
                                                   queryLayout_.Put()))) {
    LogError(L"查询文本布局创建失败");
    return;
  }
  if (state.compositionLength > 0) {
    queryLayout_->SetUnderline(TRUE, DWRITE_TEXT_RANGE{static_cast<UINT32>(state.compositionStart),
                                                      static_cast<UINT32>(state.compositionLength)});
  }
  UpdateCaretMetrics(state);
}

void Scene::UpdateCaretMetrics(const SceneState& state) {
  if (!queryLayout_ || state.displayText.empty()) {
    caretDipX_ = 0.0f;
    scrollOffset_ = 0.0f;
    queryCaret_ = 0;
    return;
  }
  const UINT32 caret = static_cast<UINT32>(std::min(state.caretIndex, state.displayText.size()));
  DWRITE_HIT_TEST_METRICS metrics{};
  FLOAT x = 0.0f;
  FLOAT y = 0.0f;
  if (SUCCEEDED(queryLayout_->HitTestTextPosition(caret, FALSE, &x, &y, &metrics))) {
    caretDipX_ = x;
  }
  const float maxVisible = kInputMaxWidth - 8.0f;
  if (caretDipX_ > scrollOffset_ + maxVisible) {
    scrollOffset_ = caretDipX_ - maxVisible;
  } else if (caretDipX_ < scrollOffset_) {
    scrollOffset_ = caretDipX_;
  }
  if (scrollOffset_ < 0.0f) scrollOffset_ = 0.0f;
  queryCaret_ = caret;
}

void Scene::EnsureRowLayouts(const SceneState& state) {
  // Only shape the visible slice. Scroll and row content, not animation
  // frames or the number of off-screen hits, determine cache invalidation.
  const size_t start = std::min(state.rows.size(), static_cast<size_t>(std::max(0, state.scroll)));
  const size_t end = std::min(state.rows.size(), start + kMaxVisibleRows);
  bool same = rowSignature_.size() == (end - start) * 3;
  for (size_t i = start; same && i < end; ++i) {
    const auto& row = state.rows[i];
    const size_t j = (i - start) * 3;
    same = rowSignature_[j] == row.title && rowSignature_[j + 1] == row.subtitle &&
           rowSignature_[j + 2] == row.glyph;
  }
  if (same) return;
  rowSignature_.clear();
  titleLayouts_.clear();
  subtitleLayouts_.clear();
  glyphLayouts_.clear();
  IDWriteFactory* factory = renderer_->dwrite();
  for (size_t i = start; i < end; ++i) {
    const auto& row = state.rows[i];
    rowSignature_.insert(rowSignature_.end(), {row.title, row.subtitle, row.glyph});
    ComPtr<IDWriteTextLayout> title;
    if (SUCCEEDED(factory->CreateTextLayout(row.title.c_str(),
                                            static_cast<UINT32>(row.title.size()),
                                            titleFormat_.Get(), 556.0f, 22.0f, title.Put()))) {
      titleLayouts_.push_back(std::move(title));
    } else {
      titleLayouts_.emplace_back();
    }
    ComPtr<IDWriteTextLayout> subtitle;
    if (SUCCEEDED(factory->CreateTextLayout(row.subtitle.c_str(),
                                            static_cast<UINT32>(row.subtitle.size()),
                                            subtitleFormat_.Get(), 556.0f, 18.0f,
                                            subtitle.Put()))) {
      subtitleLayouts_.push_back(std::move(subtitle));
    } else {
      subtitleLayouts_.emplace_back();
    }
    ComPtr<IDWriteTextLayout> glyph;
    if (SUCCEEDED(factory->CreateTextLayout(row.glyph.c_str(),
                                            static_cast<UINT32>(row.glyph.size()),
                                            glyphFormat_.Get(), 28.0f, 28.0f, glyph.Put()))) {
      glyphLayouts_.push_back(std::move(glyph));
    } else {
      glyphLayouts_.emplace_back();
    }
  }
}

float Scene::CaretX(const SceneState& state) {
  EnsureQueryLayout(state);
  if (state.displayText.empty()) return kInputLeft;
  return kInputLeft + caretDipX_ - scrollOffset_;
}

void Scene::EnsureChipLayouts(const SceneState& state) {
  std::vector<std::wstring> signature;
  signature.reserve(state.chips.size() * 2);
  for (const ChipState& chip : state.chips) {
    signature.push_back(chip.label);
    signature.push_back(chip.active ? L"1" : L"0");
  }
  if (signature == chipSignature_ && chipRects_.size() == state.chips.size()) return;
  chipSignature_ = std::move(signature);
  chipLayouts_.clear();
  chipRects_.clear();
  chipLayouts_.resize(state.chips.size());
  chipRects_.resize(state.chips.size());
  if (state.chips.empty()) return;

  IDWriteFactory* factory = renderer_->dwrite();
  std::vector<float> widths(state.chips.size(), 0.0f);
  std::vector<float> lefts(state.chips.size(), 0.0f);
  for (size_t i = 0; i < state.chips.size(); ++i) {
    const std::wstring& label = state.chips[i].label;
    const UINT32 length = static_cast<UINT32>(label.size());
    float textWidth = 0.0f;
    ComPtr<IDWriteTextLayout> probe;
    if (SUCCEEDED(factory->CreateTextLayout(label.c_str(), length, chipFormat_.Get(), 300.0f,
                                            20.0f, probe.Put()))) {
      DWRITE_TEXT_METRICS metrics{};
      if (SUCCEEDED(probe->GetMetrics(&metrics))) textWidth = metrics.width;
    }
    widths[i] = std::max(28.0f, textWidth + theme_.chipPaddingX * 2.0f);
    // 左对齐绘制：布局宽度按文字实际宽度收紧，再画在 chipPaddingX 偏移处。
    const float layoutWidth = std::max(8.0f, textWidth + 2.0f);
    if (FAILED(factory->CreateTextLayout(label.c_str(), length, chipFormat_.Get(), layoutWidth,
                                         20.0f, chipLayouts_[i].Put()))) {
      chipLayouts_[i].Reset();
    }
  }

  float x = kChipLeft;
  for (size_t i = 0; i < widths.size(); ++i) {
    lefts[i] = x;
    x += widths[i] + theme_.chipGap;
  }

  // 放不下时整体左移，保证当前组完整可见；但不会把当前组推到左边外面。
  float scroll = 0.0f;
  const float availableRight = theme_.panelWidth - kChipLeft;
  const float totalRight = lefts.back() + widths.back();
  if (totalRight > availableRight) {
    size_t active = 0;
    for (size_t i = 0; i < state.chips.size(); ++i) {
      if (state.chips[i].active) {
        active = i;
        break;
      }
    }
    if (lefts[active] + widths[active] > availableRight) {
      scroll = lefts[active] + widths[active] - availableRight;
    }
    scroll = std::min(scroll, std::max(0.0f, lefts[active] - kChipLeft));
  }

  for (size_t i = 0; i < widths.size(); ++i) {
    const float chipLeft = lefts[i] - scroll;
    chipRects_[i] =
        D2D1::RectF(chipLeft, kChipTop, chipLeft + widths[i], kChipTop + theme_.chipHeight);
  }
}

int Scene::ChipAt(const SceneState& state, float xDip, float yDip) {
  if (state.chips.empty()) return -1;
  EnsureChipLayouts(state);
  if (yDip < kChipTop || yDip > kChipTop + theme_.chipHeight) return -1;
  for (size_t i = 0; i < chipRects_.size(); ++i) {
    if (xDip >= chipRects_[i].left && xDip <= chipRects_[i].right) return static_cast<int>(i);
  }
  return -1;
}

int Scene::RowAt(const SceneState& state, float xDip, float yDip) {
  if (state.rows.empty()) return -1;
  const int visibleRows = std::clamp(state.visibleRows, 0, kMaxVisibleRows);
  if (visibleRows <= 0) return -1;
  if (xDip < kRowHitLeft || xDip > theme_.panelWidth - kRowHitLeft) return -1;
  const float listTop = theme_.listTop + (state.chips.empty() ? 0.0f : theme_.filterRow);
  const float stride = theme_.rowHeight + theme_.rowGap;
  const float offset = yDip - listTop;
  if (offset < 0.0f || offset >= static_cast<float>(visibleRows) * stride) return -1;
  const int line = static_cast<int>(offset / stride);
  // 行与行之间的 4 DIP 间隙不算命中，免得点在缝隙上也算点中。
  if (offset - static_cast<float>(line) * stride > theme_.rowHeight) return -1;
  const int index = state.scroll + line;
  if (index < 0 || index >= static_cast<int>(state.rows.size())) return -1;
  // 占位提示行不可点（没有动作），也不算悬停目标。
  if (state.rows[static_cast<size_t>(index)].action == RowAction::None) return -1;
  return index;
}

void Scene::Draw(const Theme& theme, const SceneState& state, bool fakeWallpaper, float scale) {
  ID2D1DeviceContext* ctx = renderer_->context();
  const int visibleRows = std::clamp(state.visibleRows, 0, kMaxVisibleRows);
  const bool withChips = !state.chips.empty();
  const float listTop = theme.listTop + (withChips ? theme.filterRow : 0.0f);
  const float panelHeight = PanelHeight(theme, visibleRows, withChips);
  const float canvasWidth = theme.panelWidth + theme.shadowMargin * 2.0f;
  const float canvasHeight = panelHeight + theme.shadowMargin * 2.0f;
  const D2D1_POINT_2F panel = D2D1::Point2F(theme.shadowMargin, theme.shadowMargin);
  const float contentAlpha = std::clamp(state.contentAlpha, 0.0f, 1.0f);
  const float globalAlpha = std::clamp(state.globalAlpha, 0.0f, 1.0f);
  const float bodyAlpha = contentAlpha * globalAlpha;

  EnsureQueryLayout(state);
  EnsureRowLayouts(state);
  if (withChips) EnsureChipLayouts(state);

  ctx->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
  ctx->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  ctx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

  if (fakeWallpaper) {
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, Rgba(0x2A3550, 1.0f)},
        {0.55f, Rgba(0x3A2B4E, 1.0f)},
        {1.0f, Rgba(0x1B2438, 1.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> collection;
    if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 3, collection.Put()))) {
      D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props{};
      props.startPoint = D2D1::Point2F(0.0f, 0.0f);
      props.endPoint = D2D1::Point2F(canvasWidth, canvasHeight);
      ComPtr<ID2D1LinearGradientBrush> gradient;
      if (SUCCEEDED(ctx->CreateLinearGradientBrush(props, collection.Get(), gradient.Put()))) {
        ctx->FillRectangle(D2D1::RectF(0, 0, canvasWidth, canvasHeight), gradient.Get());
      }
    }
    D2D1_GRADIENT_STOP glowStops[2] = {{0.0f, Rgba(0x7FB2FF, 0.45f)},
                                       {1.0f, Rgba(0x7FB2FF, 0.0f)}};
    ComPtr<ID2D1GradientStopCollection> glowCollection;
    if (SUCCEEDED(ctx->CreateGradientStopCollection(glowStops, 2, glowCollection.Put()))) {
      D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES glowProps{};
      glowProps.center = D2D1::Point2F(panel.x + 120.0f, panel.y + 20.0f);
      glowProps.radiusX = 260.0f;
      glowProps.radiusY = 200.0f;
      ComPtr<ID2D1RadialGradientBrush> glow;
      if (SUCCEEDED(ctx->CreateRadialGradientBrush(glowProps, glowCollection.Get(), glow.Put()))) {
        ctx->FillEllipse(D2D1::Ellipse(glowProps.center, 260.0f, 200.0f), glow.Get());
      }
    }
  }

  ctx->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                    D2D1::Matrix3x2F::Translation(0, motion::ShiftPixels(state.offset, scale)));
  const D2D1_ROUNDED_RECT panelRect{
      D2D1::RectF(panel.x, panel.y, panel.x + theme.panelWidth, panel.y + panelHeight),
      theme.corner, theme.corner};

  // A broad contact shadow with slightly more weight below the surface.
  for (int layer = 12; layer >= 1; --layer) {
    const float spread = static_cast<float>(layer);
    const float drop = spread * 0.38f;
    brush_->SetColor(ScaleAlpha(theme.shadow, (13 - spread) * 0.012f * globalAlpha));
    const auto& r = panelRect.rect;
    ctx->FillRoundedRectangle(D2D1::RoundedRect(
        D2D1::RectF(r.left - spread, r.top - spread + drop, r.right + spread,
                    r.bottom + spread + drop), theme.corner + spread, theme.corner + spread),
        brush_.Get());
  }

  D2D1_COLOR_F panelColor = theme.panel;
  if (state.glass) panelColor.a = 0.35f;
  panelColor.a *= globalAlpha;
  brush_->SetColor(panelColor);
  ctx->FillRoundedRectangle(panelRect, brush_.Get());
  brush_->SetColor(ScaleAlpha(theme.border, globalAlpha));
  ctx->DrawRoundedRectangle(panelRect, brush_.Get(), 1.0f);

  // 顶部柔光
  D2D1_COLOR_F glowColor = ScaleAlpha(theme.glow, globalAlpha);
  D2D1_GRADIENT_STOP topStops[3] = {{0.0f, glowColor},
                                    {96.0f / panelHeight, WithAlpha(glowColor, 0.0f)},
                                    {1.0f, WithAlpha(glowColor, 0.0f)}};
  ComPtr<ID2D1GradientStopCollection> topCollection;
  if (SUCCEEDED(ctx->CreateGradientStopCollection(topStops, 3, topCollection.Put()))) {
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES topProps{};
    topProps.startPoint = D2D1::Point2F(0.0f, panel.y);
    topProps.endPoint = D2D1::Point2F(0.0f, panel.y + panelHeight);
    ComPtr<ID2D1LinearGradientBrush> topBrush;
    if (SUCCEEDED(ctx->CreateLinearGradientBrush(topProps, topCollection.Get(), topBrush.Put()))) {
      ctx->FillRoundedRectangle(panelRect, topBrush.Get());
    }
  }

  const float hint = panel.x + theme.panelWidth - 60;
  const auto cap = D2D1::RoundedRect(D2D1::RectF(hint, panel.y + 24, hint + 38, panel.y + 48), 6, 6);
  brush_->SetColor(ScaleAlpha(theme.hoverFill, globalAlpha));
  ctx->FillRoundedRectangle(cap, brush_.Get());
  brush_->SetColor(ScaleAlpha(theme.border, globalAlpha));
  ctx->DrawRoundedRectangle(cap, brush_.Get());
  brush_->SetColor(ScaleAlpha(theme.textSecondary, globalAlpha));
  ctx->DrawTextLayout(D2D1::Point2F(hint, panel.y + 24), escapeLayout_.Get(), brush_.Get());

  brush_->SetColor(ScaleAlpha(theme.accent, globalAlpha));
  ctx->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(panel.x + 33, panel.y + 34), 8.8f, 8.8f),
                   brush_.Get(), 2.1f);
  ctx->DrawLine(D2D1::Point2F(panel.x + 39.5f, panel.y + 40.5f),
                D2D1::Point2F(panel.x + 46, panel.y + 47), brush_.Get(), 2.2f);
  ctx->PushAxisAlignedClip(D2D1::RectF(panel.x + kInputLeft - 1, panel.y + 6,
      panel.x + kInputLeft + kInputMaxWidth, panel.y + 66), D2D1_ANTIALIAS_MODE_ALIASED);
  // 输入文本（组字串已插入显示文本）
  if (state.displayText.empty()) {
    brush_->SetColor(ScaleAlpha(theme.textPlaceholder, globalAlpha));
    ctx->DrawTextLayout(D2D1::Point2F(panel.x + kInputLeft + 5.0f, panel.y + kInputTop),
                        placeholderLayout_.Get(), brush_.Get());
  } else if (queryLayout_) {
    brush_->SetColor(ScaleAlpha(theme.textPrimary, globalAlpha));
    ctx->DrawTextLayout(D2D1::Point2F(panel.x + kInputLeft - scrollOffset_,
                                      panel.y + kInputTop),
                        queryLayout_.Get(), brush_.Get());
  }

  // 光标
  if (state.caretVisible) {
    const float caretX = panel.x + kInputLeft + caretDipX_ - scrollOffset_;
    brush_->SetColor(ScaleAlpha(theme.accent, globalAlpha));
    ctx->FillRectangle(
        D2D1::RectF(caretX + 1.0f, panel.y + kCaretTop, caretX + 2.6f,
                    panel.y + kCaretTop + kCaretHeight),
        brush_.Get());
  }

  ctx->PopAxisAlignedClip();

  // 分隔线：没有推荐/结果、也没有筛选芯片时不画
  if (!state.rows.empty() || withChips) {
    brush_->SetColor(ScaleAlpha(theme.divider, bodyAlpha));
    ctx->FillRectangle(
        D2D1::RectF(panel.x + 20.0f, panel.y + 72.0f, panel.x + theme.panelWidth - 20.0f,
                    panel.y + 73.0f),
        brush_.Get());
  }

  // 筛选组芯片：横向一排，超出面板宽度时被裁剪（当前组始终滚动到可见）。
  if (withChips) {
    ctx->PushAxisAlignedClip(
        D2D1::RectF(panel.x + 12.0f, panel.y + kChipTop - 6.0f,
                    panel.x + theme.panelWidth - 12.0f,
                    panel.y + kChipTop + theme.chipHeight + 6.0f),
        D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < state.chips.size() && i < chipRects_.size(); ++i) {
      const bool active = state.chips[i].active;
      const bool hover = static_cast<int>(i) == state.hoverChip;
      const D2D1_RECT_F local = chipRects_[i];
      const D2D1_ROUNDED_RECT chipRect{
          D2D1::RectF(panel.x + local.left, panel.y + local.top, panel.x + local.right,
                      panel.y + local.bottom),
          8.0f, 8.0f};
      if (active) {
        brush_->SetColor(WithAlpha(theme.accent, 0.18f * globalAlpha));
        ctx->FillRoundedRectangle(chipRect, brush_.Get());

      } else {
        brush_->SetColor(ScaleAlpha(hover ? theme.hoverFill : WithAlpha(theme.textPrimary, 0.0f),
                                    globalAlpha));
        ctx->FillRoundedRectangle(chipRect, brush_.Get());
      }
      if (i < chipLayouts_.size() && chipLayouts_[i]) {
        brush_->SetColor(
            ScaleAlpha(active ? theme.textPrimary : theme.textSecondary, globalAlpha));
        ctx->DrawTextLayout(D2D1::Point2F(chipRect.rect.left + theme.chipPaddingX,
                                          chipRect.rect.top + (theme.chipHeight - 20.0f) * 0.5f),
                            chipLayouts_[i].Get(), brush_.Get());
      }
    }
    ctx->PopAxisAlignedClip();
  }

  // 鼠标悬停行：选中行不重复画（选中态更亮），只在可见窗口内画。
  const int hoverLine = state.hoverRow - state.scroll;
  if (state.hoverRow >= 0 && state.hoverRow != state.selected && hoverLine >= 0 &&
      hoverLine < visibleRows && state.hoverRow < static_cast<int>(state.rows.size())) {
    const float hoverY =
        panel.y + listTop + static_cast<float>(hoverLine) * (theme.rowHeight + theme.rowGap);
    brush_->SetColor(ScaleAlpha(theme.hoverFill, globalAlpha));
    ctx->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(panel.x + kRowHitLeft, hoverY,
                                      panel.x + theme.panelWidth - kRowHitLeft,
                                      hoverY + theme.rowHeight),
                          theme.rowCorner, theme.rowCorner),
        brush_.Get());
  }

  // 选中态（位置可动画）
  const float selectionOffset =
      (state.selectionRow - static_cast<float>(state.scroll)) * (theme.rowHeight + theme.rowGap);
  const bool selectionVisible = state.selectionRow >= state.scroll &&
                                state.selectionRow <= static_cast<float>(state.scroll + visibleRows) -
                                                           0.5f;
  if (selectionVisible && !state.rows.empty() && state.rows.front().action != RowAction::None) {
    const float y = panel.y + listTop + selectionOffset;
    brush_->SetColor(ScaleAlpha(theme.selectedFill, bodyAlpha));
    ctx->FillRoundedRectangle(D2D1::RoundedRect(
                                  D2D1::RectF(panel.x + kRowHitLeft, y,
                                              panel.x + theme.panelWidth - kRowHitLeft,
                                              y + theme.rowHeight),
                                  theme.rowCorner, theme.rowCorner),
                              brush_.Get());
    brush_->SetColor(ScaleAlpha(theme.accent, bodyAlpha));
    ctx->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(panel.x + 20.0f, y + 15.0f, panel.x + 23.0f, y + 37.0f),
                          1.5f, 1.5f),
        brush_.Get());
  }

  // 虚拟化行内容：只绘制可见窗口
  for (int v = 0; v < visibleRows; ++v) {
    const size_t index = static_cast<size_t>(state.scroll + v);
    if (index >= state.rows.size()) break;
    const size_t slot = static_cast<size_t>(v);
    const ResultRow& row = state.rows[index];
    const float y = panel.y + listTop +
                    static_cast<float>(v) * (theme.rowHeight + theme.rowGap);

    if (index == static_cast<size_t>(state.selected) && row.action != RowAction::None) {
      const float x = panel.x + theme.panelWidth - 42;
      brush_->SetColor(ScaleAlpha(theme.textSecondary, bodyAlpha));
      auto line = [&](float a, float b, float c, float d) {
        ctx->DrawLine({x + a, y + b}, {x + c, y + d}, brush_.Get(), 1.6f);
      };
      line(5, 20, 5, 28);
      line(5, 28, -8, 28);
      line(-8, 28, -4, 24);
      line(-8, 28, -4, 32);
    }
    ID2D1Bitmap1* icon = (icons_ && !row.iconKey.empty()) ? icons_->Get(row.iconKey) : nullptr;
    if (icon) {
      ctx->DrawBitmap(icon,
                      D2D1::RectF(panel.x + 36.0f, y + 12.0f, panel.x + 64.0f, y + 40.0f),
                      contentAlpha * globalAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
      brush_->SetColor(ScaleAlpha(Rgba(row.color, 0.95f), bodyAlpha));
      ctx->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(panel.x + 36.0f, y + 12.0f, panel.x + 64.0f, y + 40.0f),
                            theme.tileCorner, theme.tileCorner),
          brush_.Get());
    }

    if (!icon && slot < glyphLayouts_.size() && glyphLayouts_[slot]) {
      brush_->SetColor(ScaleAlpha(theme.tileText, bodyAlpha));
      ctx->DrawTextLayout(D2D1::Point2F(panel.x + 36.0f, y + 12.0f), glyphLayouts_[slot].Get(),
                          brush_.Get());
    }
    if (slot < titleLayouts_.size() && titleLayouts_[slot]) {
      brush_->SetColor(ScaleAlpha(theme.textPrimary, bodyAlpha));
      ctx->DrawTextLayout(D2D1::Point2F(panel.x + 76.0f, y + 5.0f), titleLayouts_[slot].Get(),
                          brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    if (slot < subtitleLayouts_.size() && subtitleLayouts_[slot]) {
      brush_->SetColor(ScaleAlpha(theme.textSecondary, bodyAlpha));
      ctx->DrawTextLayout(D2D1::Point2F(panel.x + 76.0f, y + 27.0f),
                          subtitleLayouts_[slot].Get(), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
  }

  ctx->SetTransform(D2D1::Matrix3x2F::Identity());
}
