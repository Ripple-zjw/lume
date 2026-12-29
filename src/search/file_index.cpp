#include "search/index/internal.h"

using namespace index_detail;

namespace {
std::wstring KnownFolder(int csidl) {
  wchar_t path[MAX_PATH] = {};
  if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, path))) {
    return path;
  }
  return std::wstring();
}

std::wstring DownloadsFolder() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                    0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
    return std::wstring();
  }
  const wchar_t* name = L"{374DE290-123F-4565-9164-39C4925E467B}";
  wchar_t buffer[MAX_PATH * 2] = {};
  DWORD bytes = sizeof(buffer);
  DWORD type = 0;
  std::wstring result;
  if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &bytes) ==
          ERROR_SUCCESS &&
      type == REG_EXPAND_SZ) {
    result = ExpandEnv(buffer);
  }
  RegCloseKey(key);
  return result;
}

std::vector<std::wstring> DefaultRoots() {
  std::vector<std::wstring> roots;
  auto add = [&roots](std::wstring path) {
    if (path.empty()) return;
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    if (!FileExists(path)) return;
    const std::wstring lower = ToLower(path);
    for (const std::wstring& existing : roots) {
      if (ToLower(existing) == lower) return;
    }
    roots.push_back(std::move(path));
  };
  add(KnownFolder(CSIDL_DESKTOPDIRECTORY));
  add(KnownFolder(CSIDL_PERSONAL));
  add(DownloadsFolder());
  return roots;
}

}  // namespace

FileIndex::~FileIndex() { Stop(); }

void FileIndex::SetRoots(std::vector<std::wstring> roots) {
  roots_.clear();
  for (std::wstring& root : roots) {
    if (root.empty()) continue;
    while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) root.pop_back();
    if (FileExists(root)) roots_.push_back(std::move(root));
  }
}

void FileIndex::SetMaxIndexBytes(size_t value) {
  maxIndexBytes_ = std::clamp<size_t>(value, 64ull * 1024 * 1024,
                                      256ull * 1024 * 1024 * 1024);
}

std::vector<std::wstring> FileIndex::roots() const { return roots_; }

size_t FileIndex::size() const {
  std::lock_guard<std::mutex> lock(entriesMutex_);
  return storage_.entries.size();
}

void FileIndex::EnsureRoots() {
  if (roots_.empty()) roots_ = DefaultRoots();
}

bool FileIndex::Start() {
  if (worker_.joinable()) return true;
  EnsureRoots();
  if (roots_.empty()) {
    LogWarn(L"文件索引: 没有可用根目录");
    return false;
  }

  const ULONGLONG loadStart = GetTickCount64();
  const bool loadedSnapshot = LoadSnapshot();
  saveSnapshotAfterRebuild_.store(!loadedSnapshot);
  if (loadedSnapshot) {
    Log(L"文件索引: 快照加载完成 (%llu ms)", GetTickCount64() - loadStart);
  }

  stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!stopEvent_) return false;
  discardBuild_ = false;
  lastRebuildMs_ = 0;
  stop_.store(false);
  rebuildRequested_.store(true);
  for (const std::wstring& root : roots_) {
    Log(L"文件索引根: %ls", root.c_str());
  }
  worker_ = std::thread([this]() { WorkerLoop(); });
  for (const std::wstring& root : roots_) {
    watchers_.emplace_back([this, root]() { WatchLoop(root); });
  }
  Log(L"文件索引: 根目录 %zu 个, 监听已启动（后台重建中）", roots_.size());
  return true;
}


void FileIndex::ReleaseStorage() {
  std::lock_guard lock(entriesMutex_);
  storage_ = {};
  ++version_;
}

void FileIndex::ClearIndex() {
  discardBuild_ = true;
  rebuildRequested_ = false;
  // SaveSnapshot holds entriesMutex_ through the atomic rename. Wait for
  // any prior writer before removing the snapshot and reject late commits.
  ReleaseStorage();
  for (const auto& path : SnapshotPaths()) {
    if (DeleteFileW(path.c_str())) Log(L"文件索引: 已删除快照 %ls", path.c_str());
  }
  saveSnapshotAfterRebuild_ = true;
  workerCv_.notify_one();
}

void FileIndex::RebuildIndex() {
  std::lock_guard lock(workerMutex_);
  discardBuild_ = false;
  lastRebuildMs_ = 0;
  saveSnapshotAfterRebuild_ = true;
  rebuildRequested_ = true;
  workerCv_.notify_one();
}

void FileIndex::Stop() {
  {
    std::lock_guard lock(workerMutex_);
    stop_ = true;
  }
  if (stopEvent_) SetEvent(stopEvent_);
  workerCv_.notify_all();
  if (worker_.joinable()) worker_.join();
  for (auto& thread : watchers_) thread.join();
  watchers_.clear();
  if (stopEvent_) CloseHandle(stopEvent_);
  stopEvent_ = nullptr;
}

void FileIndex::WorkerLoop() {
  using namespace std::chrono_literals;
  std::unique_lock lock(workerMutex_);
  while (!stop_) {
    workerCv_.wait_for(lock, 600ms, [this] { return stop_ || rebuildRequested_; });
    if (stop_) break;
    if (!rebuildRequested_.exchange(false) || discardBuild_) continue;
    const auto last = lastRebuildMs_.load();
    const auto start = GetTickCount64();
    if (last && start - last < 60000) {
      rebuildRequested_ = true;
      workerCv_.wait_for(lock, std::chrono::milliseconds(60000 - (start - last)),
                         [this] { return stop_ || discardBuild_ || !lastRebuildMs_; });
      continue;
    }
    rebuilding_ = true;
    lastRebuildMs_ = start;
    lock.unlock();
    RebuildAndSwap();
    lock.lock();
    rebuilding_ = false;
    lastRebuildDurationMs_ = GetTickCount64() - start;
    if (lastRebuildMs_) lastRebuildMs_ = GetTickCount64();
    Log(L"文件索引重建耗时: %llu ms", lastRebuildDurationMs_.load());
  }
}

size_t FileIndex::RebuildSynchronously() {
  EnsureRoots();
  if (roots_.empty()) return 0;
  stop_ = false;
  discardBuild_ = false;
  RebuildAndSwap();
  return size();
}
