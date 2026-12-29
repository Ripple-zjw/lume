#pragma once

#include "app/app.h"

struct CliOptions {
  AppOptions app;
  std::wstring shot;
  std::wstring shotMatrix;
  float scale = 0.0f;
  bool listApps = false;
  bool listSettings = false;
  bool listFiles = false;
  bool fileStats = false;
  bool selfCheck = false;
  std::wstring openPath;
  std::wstring setAutostart;
  std::wstring searchFiles;
  std::wstring searchRows;
  std::wstring searchLive;
  size_t indexSizeMB = 0;
  bool everythingCheck = false;
  std::wstring everythingQuery = L"notepad";
  std::wstring filterSpec;
  bool listFilters = false;
  bool benchSearch = false;
  size_t benchEntries = 1000000;
  int benchIters = 5;
};


CliOptions ParseOptions(int argc, wchar_t** argv);
int RunMain(int argc, wchar_t** argv);
double PeakWorkingSetMb();
int RunSelfCheck();
int RunSearchBench(size_t entries, int iterations);
