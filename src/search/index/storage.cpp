#include "search/index/internal.h"

using namespace index_detail;

std::wstring FileIndex::FullPathOf(const Entry& entry) const {
  const std::wstring_view name = NameOf(entry);
  if (storage_.directories.empty()) return std::wstring(name);
  return storage_.directories[entry.directory].path + L"\\" + std::wstring(name);
}

std::wstring_view FileIndex::NameOf(const Entry& entry) const {
  if (entry.nameLength == 0) return {};
  return std::wstring_view(storage_.names.data() + entry.nameOffset, entry.nameLength);
}

std::wstring_view FileIndex::LowerNameOf(const Entry& entry) const {
  if (entry.lowerLength == 0) return {};
  return std::wstring_view(storage_.names.data() + entry.lowerOffset, entry.lowerLength);
}

uint32_t FileIndex::LookupDirectory(
    const std::unordered_multimap<uint64_t, uint32_t>& index,
    const std::vector<Directory>& directories, const std::wstring& lowerPath) {
  const uint64_t hash = Fnv1a(lowerPath);
  auto range = index.equal_range(hash);
  for (auto it = range.first; it != range.second; ++it) {
    if (directories[it->second].lowerPath == lowerPath) return it->second;
  }
  return 0xFFFFFFFFu;
}

uint32_t FileIndex::EnsureDirectoryLocked(const std::wstring& path) {
  const std::wstring lower = ToLower(path);
  const uint32_t existing =
      LookupDirectory(storage_.directoryIndex, storage_.directories, lower);
  if (existing != 0xFFFFFFFFu) return existing;

  const size_t slash = path.find_last_of(L'\\');
  if (slash != std::wstring::npos && slash > 0) {
    EnsureDirectoryLocked(path.substr(0, slash));
  }
  Directory directory;
  directory.path = path;
  directory.lowerPath = lower;
  const uint32_t index = static_cast<uint32_t>(storage_.directories.size());
  storage_.directories.push_back(std::move(directory));
  storage_.directoryIndex.emplace(Fnv1a(lower), index);
  return index;
}

void FileIndex::AddEntryLocked(const std::wstring& path, bool isDirectory) {
  const uint64_t entryBytes = SerializedEntryBytes(path);
  if (storage_.serializedBytes + entryBytes > maxIndexBytes_) return;
  const size_t slash = path.find_last_of(L'\\');
  if (slash == std::wstring::npos || slash + 1 >= path.size()) return;
  const std::wstring parentPath = path.substr(0, slash);
  const std::wstring name = path.substr(slash + 1);
  const std::wstring lowerName = ToLower(name);
  const std::wstring lowerFull = ToLower(parentPath) + L"\\" + lowerName;
  const uint32_t hash = static_cast<uint32_t>(Fnv1a(lowerFull));
  for (const Entry& existing : storage_.entries) {
    if (existing.pathHash == hash && FullPathOf(existing) == path) return;
  }
  const uint32_t directory = EnsureDirectoryLocked(parentPath);
  Entry entry;
  entry.directory = directory;
  entry.nameOffset = AppendChars(&storage_.names, name);
  entry.nameLength = static_cast<uint16_t>(name.size());
  if (name == lowerName) {
    entry.lowerOffset = entry.nameOffset;
    entry.lowerLength = entry.nameLength;
  } else {
    entry.lowerOffset = AppendChars(&storage_.names, lowerName);
    entry.lowerLength = static_cast<uint16_t>(lowerName.size());
  }
  entry.charMask = NameMask(lowerName);
  entry.pathHash = hash;
  entry.isDirectory = isDirectory;
  storage_.entries.push_back(std::move(entry));
  storage_.serializedBytes += entryBytes;
}

void FileIndex::RemoveEntryLocked(const std::wstring& path) {
  const std::wstring lowerFull = ToLower(path);
  const uint32_t hash = static_cast<uint32_t>(Fnv1a(lowerFull));
  for (size_t i = 0; i < storage_.entries.size(); ++i) {
    const Entry& entry = storage_.entries[i];
    if (entry.pathHash != hash) continue;
    if (_wcsicmp(FullPathOf(entry).c_str(), path.c_str()) != 0) continue;
    if (entry.isDirectory) {
      // 目录内容未知，交给后台重建。
      rebuildRequested_.store(true);
      return;
    }
    const uint64_t bytes = SerializedEntryBytes(path);
    storage_.entries.erase(storage_.entries.begin() + static_cast<std::ptrdiff_t>(i));
    storage_.serializedBytes =
        storage_.serializedBytes > bytes ? storage_.serializedBytes - bytes : 0;
    return;
  }
}

std::vector<std::wstring> FileIndex::SamplePaths(size_t limit) const {
  std::vector<std::wstring> paths;
  std::lock_guard<std::mutex> lock(entriesMutex_);
  for (const Entry& entry : storage_.entries) {
    if (paths.size() >= limit) break;
    paths.push_back(storage_.directories[entry.directory].path + L"\\" +
                    std::wstring(NameOf(entry)));
  }
  return paths;
}

void FileIndex::LoadPathsForTest(const std::vector<std::wstring>& paths) {
  std::lock_guard<std::mutex> lock(entriesMutex_);
  storage_ = Storage{};
  for (const std::wstring& raw : paths) {
    if (raw.empty()) continue;
    const bool isDirectory = raw.back() == L'\\' || raw.back() == L'/';
    std::wstring path = raw;
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash + 1 >= path.size()) continue;
    AddEntryLocked(path, isDirectory);
  }
  version_.fetch_add(1);
}

void FileIndex::LoadSyntheticForBenchmark(size_t count, uint32_t seed) {
  // 名字按真实文件名的分布造：1–3 个词 + 可选数字、约 6% 无扩展名、少量中文，
  // 扩展名分布让默认筛选组（应用程序/图片/文档/音频/视频/压缩包）都既有命中也有落空。
  static const wchar_t* kWords[] = {
      L"report",  L"photo",    L"setup",   L"backup",  L"project", L"notes",   L"invoice",
      L"draft",   L"final",    L"config",  L"install", L"driver",  L"update",  L"sample",
      L"index",   L"cache",    L"avatar",  L"banner",  L"screen",  L"clip",    L"record",
      L"export",  L"import",   L"result",  L"summary", L"manual",  L"guide",   L"readme",
      L"license", L"changelog", L"patch", L"debug",   L"trace",   L"data",    L"asset",
      L"theme",   L"icon",     L"video",   L"music",   L"podcast", L"ticket",  L"todo",
      L"报告",    L"照片",      L"文档",    L"设置",    L"备份",    L"项目",
  };
  static const wchar_t* kExtensions[] = {
      L"exe",  L"lnk",  L"bat",  L"cmd",  L"msi",  L"appref-ms", L"ps1",  L"png",  L"jpg",
      L"jpeg", L"gif",  L"bmp",  L"webp", L"svg",  L"ico",       L"tif",  L"tiff", L"heic",
      L"pdf",  L"docx", L"xlsx", L"pptx", L"txt",  L"md",        L"rtf",  L"csv",  L"mp3",
      L"flac", L"wav",  L"m4a",  L"mp4",  L"mkv",  L"avi",       L"mov",  L"webm", L"zip",
      L"7z",   L"rar",  L"tar",  L"iso",  L"log",  L"json",      L"dll",  L"sys",  L"ttf",
  };
  constexpr size_t kWordCount = ARRAYSIZE(kWords);
  constexpr size_t kExtensionCount = ARRAYSIZE(kExtensions);

  std::lock_guard<std::mutex> lock(entriesMutex_);
  storage_ = Storage{};
  if (count == 0) return;

  uint32_t state = seed ? seed : 1u;
  auto next = [&state]() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  };
  auto pick = [&next](size_t range) { return static_cast<size_t>(next() % range); };

  // 目录表：根 + 一层（每个目录放 ~24 个条目，接近真实目录的平均文件数）。
  std::vector<uint32_t> directories;
  const size_t dirCount = std::clamp<size_t>(count / 24 + 1, 1, 40000);
  directories.reserve(dirCount);
  for (size_t i = 0; i < dirCount; ++i) {
    wchar_t path[96] = {};
    swprintf(path, ARRAYSIZE(path), L"D:\\bench\\area%02zu\\project%05zu", i % 32, i);
    Directory directory;
    directory.path = path;
    directory.lowerPath = ToLower(directory.path);
    const uint32_t index = static_cast<uint32_t>(storage_.directories.size());
    storage_.directoryIndex.emplace(Fnv1a(directory.lowerPath), index);
    storage_.directories.push_back(std::move(directory));
    directories.push_back(index);
  }

  storage_.entries.reserve(count);
  // 名字 arena 先按平均 ~30 字符预留，避免反复扩容影响生成耗时（不计入搜索计时）。
  storage_.names.reserve(count * 34);
  uint64_t serializedBytes = 0;
  for (size_t i = 0; i < count; ++i) {
    std::wstring name;
    const size_t shape = pick(100);
    const wchar_t* first = kWords[pick(kWordCount)];
    name += first;
    if (shape < 28) {
      name += L'_';
      name += kWords[pick(kWordCount)];
    } else if (shape < 50) {
      name += L'-';
      name += kWords[pick(kWordCount)];
    } else if (shape < 68) {
      wchar_t digits[16] = {};
      swprintf(digits, ARRAYSIZE(digits), L"%u", static_cast<unsigned>(next() % 10000));
      name += digits;
    } else if (shape < 76) {
      wchar_t digits[16] = {};
      swprintf(digits, ARRAYSIZE(digits), L"%u", static_cast<unsigned>(2020 + (next() % 7)));
      name += L'_';
      name += digits;
    }
    const bool isDirectory = pick(100) < 4;
    if (!isDirectory && pick(100) >= 6) {
      name += L'.';
      name += kExtensions[pick(kExtensionCount)];
    }
    if (name.size() > 240) name.resize(240);

    const std::wstring lower = ToLower(name);
    Entry entry;
    entry.directory = directories[pick(dirCount)];
    entry.nameOffset = AppendChars(&storage_.names, name);
    entry.nameLength = static_cast<uint16_t>(name.size());
    if (name == lower) {
      entry.lowerOffset = entry.nameOffset;  // 全小写时与原名共用 arena 内容
      entry.lowerLength = entry.nameLength;
    } else {
      entry.lowerOffset = AppendChars(&storage_.names, lower);
      entry.lowerLength = static_cast<uint16_t>(lower.size());
    }
    entry.charMask = NameMask(lower);
    entry.pathHash = static_cast<uint32_t>(Fnv1a(lower));
    entry.isDirectory = isDirectory;
    storage_.entries.push_back(entry);

    serializedBytes +=
        SerializedEntryBytes(storage_.directories[entry.directory].path + L"\\" + name);
  }
  storage_.serializedBytes = serializedBytes;
}
