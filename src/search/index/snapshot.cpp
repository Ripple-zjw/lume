#include "search/index/internal.h"

using namespace index_detail;

namespace {
bool ReadWholeFile(const std::wstring& path, std::string* data) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  const bool haveSize = GetFileSizeEx(file, &size) != 0;
  if (!haveSize || size.QuadPart <= 0 || size.QuadPart > 512ll * 1024 * 1024) {
    CloseHandle(file);
    return false;
  }
  data->resize(static_cast<size_t>(size.QuadPart));
  DWORD read = 0;
  const BOOL ok = ReadFile(file, data->data(), static_cast<DWORD>(data->size()), &read, nullptr);
  CloseHandle(file);
  return ok != 0 && static_cast<size_t>(read) == data->size();
}

template <typename T>
bool ReadPod(const std::string& data, size_t* offset, T* value) {
  if (*offset + sizeof(T) > data.size()) return false;
  std::memcpy(value, data.data() + *offset, sizeof(T));
  *offset += sizeof(T);
  return true;
}

bool ReadWide(const std::string& data, size_t* offset, std::wstring* value) {
  uint32_t length = 0;
  if (!ReadPod(data, offset, &length) || length > 32768) return false;
  if (*offset + static_cast<size_t>(length) * sizeof(wchar_t) > data.size()) return false;
  value->assign(reinterpret_cast<const wchar_t*>(data.data() + *offset), length);
  *offset += static_cast<size_t>(length) * sizeof(wchar_t);
  return true;
}

}  // namespace

void FileIndex::SetIndexDirectory(std::wstring directory) {
  directory = TrimDirectory(std::move(directory));
  indexDir_ = directory.empty() ? std::wstring() : ExpandEnv(directory);
}

std::wstring FileIndex::DefaultIndexDirectory() {
  const std::wstring base = GetEnv(L"LOCALAPPDATA");
  if (!base.empty()) {
    const std::wstring directory = base + L"\\Lume";
    if (EnsureDirectory(directory)) return directory;
  }
  return ExeDirectory();
}

std::wstring FileIndex::indexDirectory() const {
  return indexDir_.empty() ? DefaultIndexDirectory() : indexDir_;
}

std::wstring FileIndex::snapshotPath() const { return indexDirectory() + L"\\files.idx"; }

uint64_t FileIndex::snapshotBytes() const {
  uint64_t bytes = 0;
  ULARGE_INTEGER newest{};
  for (const std::wstring& path : SnapshotPaths()) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) continue;
    ULARGE_INTEGER modified{};
    modified.LowPart = data.ftLastWriteTime.dwLowDateTime;
    modified.HighPart = data.ftLastWriteTime.dwHighDateTime;
    if (modified.QuadPart < newest.QuadPart) continue;
    newest = modified;
    bytes = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  }
  return bytes;
}

bool FileIndex::snapshotWritable() const { return !SnapshotPaths().empty(); }

std::vector<std::wstring> FileIndex::SnapshotPaths() const {
  std::vector<std::wstring> paths;
  // 用户指定了快照目录时只认它：不静默回退到默认目录，避免读到旧快照造成误解。
  if (!indexDir_.empty()) {
    if (EnsureDirectory(indexDir_)) {
      paths.push_back(indexDir_ + L"\\files.idx");
    } else {
      LogError(L"文件索引: 索引目录不可用 %ls", indexDir_.c_str());
    }
    return paths;
  }
  const std::wstring base = GetEnv(L"LOCALAPPDATA");
  if (!base.empty()) {
    const std::wstring directory = base + L"\\Lume";
    if (EnsureDirectory(directory)) paths.push_back(directory + L"\\files.idx");
  }
  const std::wstring fallbackDir = ExeDirectory();
  if (EnsureDirectory(fallbackDir)) {
    const std::wstring fallback = fallbackDir + L"\\files.idx";
    if (std::find(paths.begin(), paths.end(), fallback) == paths.end()) {
      paths.push_back(fallback);
    }
  }
  // 旧 eTools 快照只用于首次迁移读取；写入仍优先 Lume。
  if (!base.empty()) paths.push_back(base + L"\\eTools\\files.idx");
  return paths;
}

bool FileIndex::LoadSnapshot() {
  std::vector<std::wstring> candidates = SnapshotPaths();
  auto modifiedTime = [](const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return ULARGE_INTEGER{};
    ULARGE_INTEGER value{};
    value.LowPart = data.ftLastWriteTime.dwLowDateTime;
    value.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return value;
  };
  std::sort(candidates.begin(), candidates.end(),
            [&](const std::wstring& a, const std::wstring& b) {
              return modifiedTime(a).QuadPart > modifiedTime(b).QuadPart;
            });

  for (const std::wstring& path : candidates) {
    std::string data;
    if (!ReadWholeFile(path, &data)) continue;
    if (data.size() < sizeof(kMagic) || std::memcmp(data.data(), kMagic, sizeof(kMagic)) != 0) {
      continue;
    }
    size_t offset = sizeof(kMagic);
    uint32_t version = 0;
    if (!ReadPod(data, &offset, &version) || version != kSnapshotVersion) continue;
    uint32_t rootCount = 0;
    if (!ReadPod(data, &offset, &rootCount) || rootCount != roots_.size()) continue;
    bool rootsMatch = true;
    for (uint32_t i = 0; i < rootCount; ++i) {
      std::wstring snapshotRoot;
      if (!ReadWide(data, &offset, &snapshotRoot)) {
        rootsMatch = false;
        break;
      }
      if (ToLower(snapshotRoot) != ToLower(roots_[i])) rootsMatch = false;
    }
    if (!rootsMatch) continue;

    uint32_t dirCount = 0;
    if (!ReadPod(data, &offset, &dirCount) || dirCount > 5000000) continue;
    struct DirRecord {
      uint32_t parent = 0xFFFFFFFFu;
      std::wstring component;
    };
    std::vector<DirRecord> dirRecords(dirCount);
    bool valid = true;
    for (uint32_t i = 0; i < dirCount; ++i) {
      if (!ReadPod(data, &offset, &dirRecords[i].parent) ||
          !ReadWide(data, &offset, &dirRecords[i].component)) {
        valid = false;
        break;
      }
    }
    if (!valid) continue;

    uint32_t nameCount = 0;
    if (!ReadPod(data, &offset, &nameCount) || nameCount > 200000000) continue;
    const size_t nameBytes = static_cast<size_t>(nameCount) * sizeof(wchar_t);
    if (offset + nameBytes > data.size()) continue;
    std::vector<wchar_t> names(nameCount);
    if (nameBytes > 0) std::memcpy(names.data(), data.data() + offset, nameBytes);
    offset += nameBytes;

    uint32_t count = 0;
    if (!ReadPod(data, &offset, &count) || count > kHardMaxEntries) continue;
    Storage fresh;
    fresh.names = std::move(names);
    for (uint32_t i = 0; i < count; ++i) {
      Entry entry;
      uint8_t isDirectory = 0;
      if (!ReadPod(data, &offset, &entry.directory) ||
          !ReadPod(data, &offset, &entry.nameOffset) ||
          !ReadPod(data, &offset, &entry.lowerOffset) ||
          !ReadPod(data, &offset, &entry.nameLength) ||
          !ReadPod(data, &offset, &entry.lowerLength) ||
          !ReadPod(data, &offset, &entry.charMask) ||
          !ReadPod(data, &offset, &entry.pathHash) ||
          !ReadPod(data, &offset, &isDirectory)) {
        valid = false;
        break;
      }
      if (entry.directory >= dirCount ||
          static_cast<size_t>(entry.nameOffset) + entry.nameLength > fresh.names.size() ||
          static_cast<size_t>(entry.lowerOffset) + entry.lowerLength > fresh.names.size()) {
        valid = false;
        break;
      }
      entry.isDirectory = isDirectory != 0;
      fresh.entries.push_back(std::move(entry));
    }
    if (!valid || fresh.entries.empty()) continue;

    std::vector<Directory> directories(dirCount);
    std::vector<uint8_t> state(dirCount, 0);
    std::function<bool(uint32_t)> build = [&](uint32_t id) -> bool {
      if (id >= dirCount) return false;
      if (state[id] == 2) return true;
      if (state[id] == 1) return false;
      state[id] = 1;
      const DirRecord& record = dirRecords[id];
      if (record.parent == 0xFFFFFFFFu || record.parent >= dirCount) {
        directories[id].path = record.component;
      } else {
        if (!build(record.parent)) return false;
        directories[id].path = directories[record.parent].path + L"\\" + record.component;
      }
      directories[id].lowerPath = ToLower(directories[id].path);
      state[id] = 2;
      return true;
    };
    for (uint32_t i = 0; i < dirCount; ++i) {
      if (!build(i)) {
        valid = false;
        break;
      }
    }
    if (!valid) continue;

    fresh.directories = std::move(directories);
    fresh.directoryIndex.reserve(fresh.directories.size());
    for (size_t i = 0; i < fresh.directories.size(); ++i) {
      fresh.directoryIndex.emplace(Fnv1a(fresh.directories[i].lowerPath),
                                   static_cast<uint32_t>(i));
    }
    for (const Entry& entry : fresh.entries) {
      const std::wstring fullPath =
          fresh.directories[entry.directory].path + L"\\" +
          std::wstring(fresh.names.data() + entry.nameOffset, entry.nameLength);
      fresh.serializedBytes += SerializedEntryBytes(fullPath);
    }

    std::lock_guard<std::mutex> lock(entriesMutex_);
    storage_ = std::move(fresh);
    version_.fetch_add(1);
    Log(L"文件索引: 快照加载 %zu 条", storage_.entries.size());
    return true;
  }
  return false;
}

bool FileIndex::SaveSnapshot() const {
  std::lock_guard<std::mutex> lock(entriesMutex_);
  if (discardBuild_) return false;
  for (const std::wstring& path : SnapshotPaths()) {
    const std::wstring temp = path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) continue;

    std::string buffer;
    buffer.reserve(1 << 20);
    size_t writtenTotal = 0;
    bool ok = true;
    auto flush = [&]() {
      if (buffer.empty()) return true;
      const DWORD size = static_cast<DWORD>(buffer.size());
      DWORD written = 0;
      const BOOL result = WriteFile(file, buffer.data(), size, &written, nullptr);
      buffer.clear();
      writtenTotal += written;
      return result != 0 && written == size;
    };
    auto pod = [&](auto value) {
      buffer.append(reinterpret_cast<const char*>(&value), sizeof(value));
      if (buffer.size() >= (1 << 20)) ok = ok && flush();
    };
    auto wide = [&](const std::wstring& value) {
      pod(static_cast<uint32_t>(value.size()));
      buffer.append(reinterpret_cast<const char*>(value.data()), value.size() * sizeof(wchar_t));
      if (buffer.size() >= (1 << 20)) ok = ok && flush();
    };
    auto raw = [&](const void* data, size_t bytes) {
      const char* cursor = static_cast<const char*>(data);
      size_t remaining = bytes;
      while (remaining > 0) {
        const size_t chunk = std::min<size_t>(remaining, 1 << 20);
        buffer.append(cursor, chunk);
        cursor += chunk;
        remaining -= chunk;
        if (buffer.size() >= (1 << 20)) ok = ok && flush();
      }
    };

    buffer.append(kMagic, sizeof(kMagic));
    pod(kSnapshotVersion);
    pod(static_cast<uint32_t>(roots_.size()));
    for (const std::wstring& root : roots_) wide(root);

    pod(static_cast<uint32_t>(storage_.directories.size()));
    for (const Directory& directory : storage_.directories) {
      bool isRoot = false;
      for (const std::wstring& root : roots_) {
        if (_wcsicmp(directory.path.c_str(), root.c_str()) == 0) {
          isRoot = true;
          break;
        }
      }
      uint32_t parent = 0xFFFFFFFFu;
      std::wstring component = directory.path;
      if (!isRoot) {
        const size_t slash = directory.path.find_last_of(L'\\');
        if (slash != std::wstring::npos && slash > 0) {
          const std::wstring parentPath = directory.path.substr(0, slash);
          parent = LookupDirectory(storage_.directoryIndex, storage_.directories,
                                   ToLower(parentPath));
          if (parent != 0xFFFFFFFFu) component = directory.path.substr(slash + 1);
        }
      }
      pod(parent);
      wide(component);
      if (!ok) break;
    }
    if (!ok) {
      CloseHandle(file);
      DeleteFileW(temp.c_str());
      return false;
    }

    pod(static_cast<uint32_t>(storage_.names.size()));
    raw(storage_.names.data(), storage_.names.size() * sizeof(wchar_t));
    pod(static_cast<uint32_t>(storage_.entries.size()));
    size_t index = 0;
    for (const Entry& entry : storage_.entries) {
      if ((++index & 4095) == 0 && stop_.load()) {
        ok = false;
        break;
      }
      pod(entry.directory);
      pod(entry.nameOffset);
      pod(entry.lowerOffset);
      pod(entry.nameLength);
      pod(entry.lowerLength);
      pod(entry.charMask);
      pod(entry.pathHash);
      pod(static_cast<uint8_t>(entry.isDirectory ? 1 : 0));
    }
    ok = ok && flush();
    CloseHandle(file);
    if (!ok) {
      DeleteFileW(temp.c_str());
      LogError(L"文件索引快照写入中断: %ls", temp.c_str());
      return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      DeleteFileW(temp.c_str());
      LogError(L"文件索引快照替换失败: %lu", GetLastError());
      continue;
    }
    Log(L"文件索引快照已写入: %ls (%zu 条, %.1f MB)", path.c_str(), storage_.entries.size(),
        static_cast<double>(writtenTotal) / (1024.0 * 1024.0));
    return true;
  }
  LogError(L"文件索引快照写入失败: %lu", GetLastError());
  return false;
}

bool FileIndex::LoadCachedSnapshot() {
  EnsureRoots();
  if (roots_.empty()) return false;
  return LoadSnapshot();
}
