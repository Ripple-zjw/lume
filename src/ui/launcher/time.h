#pragma once
#include <windows.h>

namespace launcher_time {
constexpr UINT_PTR kTimerAnim = 0x21;
inline double ElapsedMs(const LARGE_INTEGER& start) {
  LARGE_INTEGER now{};
  LARGE_INTEGER frequency{};
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart - start.QuadPart) * 1000.0 /
         static_cast<double>(frequency.QuadPart);
}

inline double Progress(const LARGE_INTEGER& start, double durationMs) {
  const double t = ElapsedMs(start) / durationMs;
  return t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
}

}  // namespace launcher_time
