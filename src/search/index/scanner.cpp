#include "search/index/internal.h"

using namespace index_detail;

void FileIndex::EnumerateRoot(const std::wstring& root, uint64_t byteQuota, RootData* data,
                              char* truncated) {
  if (byteQuota == 0) return;
  const std::wstring rootLower = ToLower(root);
  Directory rootDirectory;
  rootDirectory.path = root;
  rootDirectory.lowerPath = rootLower;
  const uint32_t rootIndex = static_cast<uint32_t>(data->directories.size());
  data->directories.push_back(std::move(rootDirectory));
  data->directoryIndex.emplace(Fnv1a(rootLower), rootIndex);

  std::vector<uint32_t> pending{rootIndex};
  while (!pending.empty()) {
    if (stop_.load()) return;
    if (data->serializedBytes >= byteQuota) {
      *truncated = 1;
      return;
    }
    const uint32_t directoryIndex = pending.back();
    pending.pop_back();
    // 目录表在枚举过程中会增长，先复制当前目录路径，避免引用失效。
    const std::wstring directoryPath = data->directories[directoryIndex].path;
    const std::wstring directoryLower = data->directories[directoryIndex].lowerPath;

    WIN32_FIND_DATAW findData{};
    const std::wstring pattern = directoryPath + L"\\*";
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &findData,
                                   FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) continue;
    do {
      if (stop_ || discardBuild_) {
        FindClose(find);
        return;
      }
      if (wcscmp(findData.cFileName, L".") == 0 || wcscmp(findData.cFileName, L"..") == 0) {
        continue;
      }
      if (findData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
      const bool isDirectory = (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      if (isDirectory && ShouldSkipDirectory(findData.cFileName)) continue;

      const std::wstring name = findData.cFileName;
      const std::wstring lowerName = ToLower(name);
      const std::wstring fullPath = directoryPath + L"\\" + name;
      const std::wstring fullLower = directoryLower + L"\\" + lowerName;
      const uint64_t entryBytes = SerializedEntryBytes(fullPath);
      if (data->serializedBytes + entryBytes > byteQuota) {
        *truncated = 1;
        break;
      }

      Entry entry;
      entry.directory = directoryIndex;
      entry.nameOffset = AppendChars(&data->names, name);
      entry.nameLength = static_cast<uint16_t>(name.size());
      if (name == lowerName) {
        entry.lowerOffset = entry.nameOffset;
        entry.lowerLength = entry.nameLength;
      } else {
        entry.lowerOffset = AppendChars(&data->names, lowerName);
        entry.lowerLength = static_cast<uint16_t>(lowerName.size());
      }
      entry.charMask = NameMask(lowerName);
      entry.pathHash = static_cast<uint32_t>(Fnv1a(fullLower));
      entry.isDirectory = isDirectory;
      data->entries.push_back(std::move(entry));
      data->serializedBytes += entryBytes;

      if (isDirectory) {
        const uint32_t existing =
            LookupDirectory(data->directoryIndex, data->directories, fullLower);
        if (existing == 0xFFFFFFFFu) {
          Directory child;
          child.path = fullPath;
          child.lowerPath = fullLower;
          const uint32_t childIndex = static_cast<uint32_t>(data->directories.size());
          data->directories.push_back(std::move(child));
          data->directoryIndex.emplace(Fnv1a(fullLower), childIndex);
          pending.push_back(childIndex);
        }
      }
    } while (FindNextFileW(find, &findData));
    FindClose(find);
  }
}

void FileIndex::RebuildAndSwap() {
  const size_t rootCount = roots_.size();
  const uint64_t perRootBytes = rootCount ? maxIndexBytes_ / rootCount : 0;
  Log(L"文件索引: 根目录 %zu 个, 每根预算 %.0f MB", rootCount,
      static_cast<double>(perRootBytes) / (1024.0 * 1024.0));

  std::vector<RootData> partial(roots_.size());
  std::vector<char> truncated(roots_.size(), 0);
  // Bound parallel disk walks even when the user adds many roots.
  std::atomic<size_t> next{0};
  auto scan = [&] {
    while (!stop_ && !discardBuild_) {
      const auto i = next.fetch_add(1);
      if (i >= rootCount) return;
      EnumerateRoot(roots_[i], perRootBytes, &partial[i], &truncated[i]);
    }
  };
  std::vector<std::thread> threads;
  for (size_t i = 1; i < std::min<size_t>(4, rootCount); ++i) threads.emplace_back(scan);
  scan();
  for (auto& thread : threads) thread.join();
  if (stop_ || discardBuild_) {
    LogWarn(L"文件索引: 重建已取消");
    return;
  }
  for (size_t i = 0; i < roots_.size(); ++i) {
    if (truncated[i]) {
      LogWarn(L"文件索引: %ls 达到预算 %.0f MB，已截断", roots_[i].c_str(),
              static_cast<double>(perRootBytes) / (1024.0 * 1024.0));
    }
  }

  Storage fresh;
  for (RootData& data : partial) {
    const uint32_t base = static_cast<uint32_t>(fresh.directories.size());
    for (Directory& directory : data.directories) {
      fresh.directories.push_back(std::move(directory));
    }
    const uint32_t nameBase = static_cast<uint32_t>(fresh.names.size());
    if (!data.names.empty()) {
      fresh.names.insert(fresh.names.end(), data.names.begin(), data.names.end());
    }
    for (Entry& entry : data.entries) {
      entry.directory += base;
      entry.nameOffset += nameBase;
      entry.lowerOffset += nameBase;
      fresh.entries.push_back(std::move(entry));
    }
    fresh.serializedBytes += data.serializedBytes;
    // 逐个根释放枚举缓冲，降低合并阶段峰值。
    std::vector<Directory>().swap(data.directories);
    std::vector<Entry>().swap(data.entries);
    std::vector<wchar_t>().swap(data.names);
    data.directoryIndex.clear();
    data.directoryIndex.rehash(0);
  }
  fresh.directoryIndex.reserve(fresh.directories.size());
  for (size_t i = 0; i < fresh.directories.size(); ++i) {
    fresh.directoryIndex.emplace(Fnv1a(fresh.directories[i].lowerPath),
                                 static_cast<uint32_t>(i));
  }
  // 清除索引时点下去的重建：结果丢弃，索引保持空，等用户显式重建。
  if (discardBuild_.load()) {
    LogWarn(L"文件索引: 重建结果已丢弃（清除索引）");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(entriesMutex_);
    if (discardBuild_ || stop_) return;
    storage_ = std::move(fresh);
    version_.fetch_add(1);
  }
  // 释放并行枚举留下的 RootData 容量，再统计常驻内存。
  partial.clear();
  partial.shrink_to_fit();
  if (persistSnapshot_ && saveSnapshotAfterRebuild_.exchange(false)) SaveSnapshot();

  PROCESS_MEMORY_COUNTERS memory{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) {
    LogDebug(L"文件索引内存: 当前 %.0f MB, 峰值 %.0f MB",
             static_cast<double>(memory.WorkingSetSize) / (1024.0 * 1024.0),
             static_cast<double>(memory.PeakWorkingSetSize) / (1024.0 * 1024.0));
  }
  if (LogLevelCurrent() == LogLevel::Debug) {
    std::lock_guard lock(entriesMutex_);
    size_t nameChars = 0;
    size_t lowerChars = 0;
    size_t sameNames = 0;
    size_t dirChars = 0;
    size_t dirLowerChars = 0;
    for (const Entry& entry : storage_.entries) {
      nameChars += entry.nameLength;
      lowerChars += entry.lowerLength;
      if (entry.nameOffset == entry.lowerOffset) ++sameNames;
    }
    for (const Directory& directory : storage_.directories) {
      dirChars += directory.path.size();
      dirLowerChars += directory.lowerPath.size();
    }
    LogDebug(L"索引统计: 条目 %zu, 目录 %zu, 名称字符 %zu, 小写名 %zu, 同形 %zu, "
             L"目录路径 %zu, 小写目录 %zu, 预算累计(按完整路径保守估算) %.1f MB, "
             L"sizeof(Entry)=%zu, sizeof(Dir)=%zu",
             storage_.entries.size(), storage_.directories.size(), nameChars, lowerChars, sameNames,
             dirChars, dirLowerChars,
             static_cast<double>(storage_.serializedBytes) / (1024.0 * 1024.0), sizeof(Entry),
             sizeof(Directory));
  }
  Log(L"文件索引: 重建完成 %zu 条", size());
}
