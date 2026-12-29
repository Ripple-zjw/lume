#pragma once
#include <cstdint>
#include <string>

struct IndexStatus {
  std::wstring fileSearch;      // local / everything（实际生效的来源）
  std::wstring directory;       // 生效的快照目录（空 = 默认）
  std::wstring defaultDirectory;// 默认快照目录（%LOCALAPPDATA%\Lume 或 exe 目录）
  std::wstring snapshotPath;    // <directory>\files.idx
  uint64_t snapshotBytes = 0;   // 0 = 尚未生成
  size_t entries = 0;
  uint64_t lastRebuildDurationMs = 0;
  int limitMB = 512;
  bool rebuilding = false;
  bool snapshotWritable = true;
  // fileSearch == everything 时的连接状态
  bool evAvailable = false;
  bool evDbLoaded = false;
  std::wstring evVersion;   // "1.4.1.1028"
  std::wstring evError;     // 不可用原因
};
