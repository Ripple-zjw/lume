#include "ui/window.h"
#include <algorithm>
#include <cmath>
#include "core/log.h"
#include "ui/launcher/time.h"

using namespace launcher_time;

namespace {
// 动画帧间隔。实测 WM_TIMER 约 15ms 一帧（≈64fps），已经够用：
// 试过 timeBeginPeriod(1) 抬分辨率，帧数没有变化（瓶颈在出帧不在定时器），所以不引入 winmm。
constexpr UINT kAnimFrameMs = 8;
constexpr double kSelectionAnimMs = 120.0;
constexpr double kContentAnimMs = 80.0;

float EaseOut(double t) {
  const float clamped = static_cast<float>(t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t));
  const float inverse = 1.0f - clamped;
  return 1.0f - inverse * inverse;
}

}  // namespace

void LauncherWindow::EnsureAnimTimer() {
  if (animating_ || !hwnd_) return;
  animating_ = true;
  SetTimer(hwnd_, kTimerAnim, kAnimFrameMs, nullptr);
}

void LauncherWindow::StopAnimTimer() {
  if (hwnd_) KillTimer(hwnd_, kTimerAnim);
  animating_ = false;
}

void LauncherWindow::ResetShowAnimationState() {
  BOOL enabled = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
  motionEnabled_ = settings_.showAnim && enabled;
  reveal_ = motion::Reveal(0, motionEnabled_);
  showAnimating_ = false;
}

void LauncherWindow::StartShowAnimation() {
  if (!motionEnabled_) {
    LogDebug(L"唤出动画: 关闭，直接到位");
    return;
  }
  QueryPerformanceCounter(&showStart_);
  showAnimating_ = true;
  showFrames_ = 0;
  LogDebug(L"唤出动画: 开始 %.0fms，上浮 %.0f DIP", motion::kRevealMs, motion::kTravel);
  EnsureAnimTimer();
}

void LauncherWindow::StartContentFade() {
  QueryPerformanceCounter(&contentStart_);
  if (!motionEnabled_ || !visible_) {
    contentAlpha_ = 1;
    contentAnimating_ = false;
    return;
  }
  contentAlpha_ = 0.76f;
  contentAnimating_ = true;
  EnsureAnimTimer();
}

void LauncherWindow::TickAnimation() {
  if (showAnimating_) {
    const double elapsed = ElapsedMs(showStart_);
    ++showFrames_;
    reveal_ = motion::Reveal(elapsed, motionEnabled_);
    if (elapsed >= motion::kRevealMs) {
      showAnimating_ = false;
      LogDebug(L"唤出动画: 到位 (%d 帧 / %.0fms)", showFrames_, elapsed);
      if (pendingInjectRow_ >= 0) {
        const int row = pendingInjectRow_;
        const bool click = pendingInjectClick_;
        pendingInjectRow_ = -1;
        pendingInjectClick_ = false;
        UpdateSceneState();
        InjectMouseRow(row, click);
      }
    }
  }
  if (selectionAnimating_) {
    const double t = Progress(selectionStart_, kSelectionAnimMs);
    selectionRow_ = selectionFrom_ + (selectionTo_ - selectionFrom_) * EaseOut(t);
    if (t >= 1.0) {
      selectionRow_ = selectionTo_;
      selectionAnimating_ = false;
    }
  }
  if (contentAnimating_) {
    const double t = Progress(contentStart_, kContentAnimMs);
    contentAlpha_ = 0.76f + 0.24f * EaseOut(t);
    if (t >= 1.0) {
      contentAlpha_ = 1.0f;
      contentAnimating_ = false;
    }
  }
  sceneState_.selectionRow = selectionRow_;
  sceneState_.contentAlpha = contentAlpha_ * reveal_.results;
  sceneState_.offset = reveal_.offset;
  sceneState_.globalAlpha = reveal_.alpha;
  if (input_.composing()) UpdateImeWindow();
  if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
  if (!showAnimating_ && !selectionAnimating_ && !contentAnimating_) {
    StopAnimTimer();
  }
}
