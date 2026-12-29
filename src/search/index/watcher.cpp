#include "search/index/internal.h"

using namespace index_detail;

void FileIndex::WatchLoop(std::wstring root) {
  HANDLE directory = CreateFileW(root.c_str(), FILE_LIST_DIRECTORY,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
  if (directory == INVALID_HANDLE_VALUE) {
    LogError(L"文件监听打开失败: %ls (%lu)", root.c_str(), GetLastError());
    return;
  }
  OVERLAPPED io{};
  io.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  alignas(DWORD) char buffer[64 * 1024];
  while (io.hEvent && !stop_) {
    ResetEvent(io.hEvent);
    if (!ReadDirectoryChangesW(directory, buffer, sizeof(buffer), TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
            nullptr, &io, nullptr)) break;
    DWORD bytes = 0;
    // Check stop even if shutdown raced with arming the next watch.
    HANDLE events[] = {stopEvent_, io.hEvent};
    if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
      CancelIoEx(directory, &io);
      GetOverlappedResult(directory, &io, &bytes, TRUE);
      break;
    }
    if (!GetOverlappedResult(directory, &io, &bytes, FALSE) || stop_) break;
    if (discardBuild_) continue;
    if (!bytes || rebuilding_) rebuildRequested_ = true;
    if (bytes) HandleNotifications(root, buffer, bytes);
    workerCv_.notify_one();
  }
  if (io.hEvent) CloseHandle(io.hEvent);
  CloseHandle(directory);
}

void FileIndex::HandleNotifications(const std::wstring& root, const char* buffer, DWORD bytes) {
  size_t offset = 0;
  bool changed = false;
  while (offset + sizeof(FILE_NOTIFY_INFORMATION) <= bytes) {
    const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer + offset);
    const std::wstring relative(info->FileName, info->FileNameLength / sizeof(wchar_t));
    const std::wstring full = root + L"\\" + relative;
    if (ShouldIgnoreWatchPath(full)) {
      if (info->NextEntryOffset == 0) break;
      offset += info->NextEntryOffset;
      continue;
    }

    switch (info->Action) {
      case FILE_ACTION_RENAMED_NEW_NAME:
      case FILE_ACTION_ADDED: {
        const DWORD attributes = GetFileAttributesW(full.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) break;
        const bool isDirectory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        {
          std::lock_guard<std::mutex> lock(entriesMutex_);
          if (discardBuild_) return;
          AddEntryLocked(full, isDirectory);
          version_.fetch_add(1);
        }
        if (isDirectory) rebuildRequested_.store(true);
        changed = true;
        break;
      }
      case FILE_ACTION_RENAMED_OLD_NAME:
      case FILE_ACTION_REMOVED: {
        {
          std::lock_guard<std::mutex> lock(entriesMutex_);
          if (discardBuild_) return;
          RemoveEntryLocked(full);
          version_.fetch_add(1);
        }
        changed = true;
        break;
      }
      default:
        break;
    }
    if (info->NextEntryOffset == 0) break;
    offset += info->NextEntryOffset;
  }
  if (changed) LogDebug(L"文件索引: 增量更新");
}

bool FileIndex::ShouldIgnoreWatchPath(const std::wstring& fullPath) const {
  if (ShouldIgnoreSnapshotName(fullPath)) return true;
  // 自定义索引目录常见于监听根内部：该目录下的写入同样不能触发重建。
  return IsUnderDirectory(fullPath, indexDirectory());
}
