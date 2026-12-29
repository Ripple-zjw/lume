#pragma once

#include <algorithm>
#include <cmath>

namespace motion {
constexpr double kRevealMs = 165.0;
constexpr float kTravel = 10.0f;

struct Frame {
  float alpha = 1;
  float offset = 0;
  float results = 1;
};

inline float Ease(double progress) {
  const auto left = static_cast<float>(1.0 - std::clamp(progress, 0.0, 1.0));
  return 1.0f - left * left * left;
}

// The field is legible first. The list follows slightly later, without
// changing row spacing or rescaling glyphs. Snap translation to device pixels.
inline Frame Reveal(double elapsedMs, bool enabled) {
  if (!enabled || elapsedMs >= kRevealMs) return {};
  const auto rise = Ease(elapsedMs / kRevealMs);
  return {Ease(elapsedMs / 106.0), kTravel * (1.0f - rise), Ease((elapsedMs - 22.0) / 143.0)};
}

inline float ShiftPixels(float dip, float scale) { return std::round(dip * scale); }
}  // namespace motion
