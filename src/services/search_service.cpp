#include "services/search_service.h"

#include <algorithm>
#include "core/log.h"

void SearchService::Initialize(const AppSettings& settings, std::wstring root) {
  rootOverride_ = std::move(root);
  usage_.Load();
  apps_ = CollectAllEntries();
  Configure(settings);
}

void SearchService::Attach(HWND hwnd) {
  hwnd_ = hwnd;
  if (external_) {
    everything_.Attach(hwnd_);
    RetireSnapshot();
  }
}

void SearchService::Configure(const AppSettings& settings) {
  const bool external = _wcsicmp(settings.fileSearch.c_str(), L"everything") == 0;
  const auto roots = rootOverride_.empty() ? settings.fileRoots
                                           : std::vector<std::wstring>{rootOverride_};
  const int limit = std::clamp(settings.indexSizeMB, 64, 262144);
  // A theme/hotkey change must not restart watchers or re-read a large snapshot.
  if (external == external_ && limit == limitMB_ && directory_ == settings.indexDir &&
      roots_ == roots) return;
  Invalidate();
  if (limitMB_) {
    worker_.Stop();
    files_.Stop();
    files_.ReleaseStorage();
    if (external_) everything_.Detach();
  }
  roots_ = roots;
  directory_ = settings.indexDir;
  limitMB_ = limit;
  external_ = external;
  pendingDelete_ = false;
  files_.SetIndexDirectory(directory_);
  files_.SetMaxIndexBytes(static_cast<size_t>(limitMB_) * 1024 * 1024);
  files_.SetRoots(roots_);
  Log(L"文件搜索来源: %ls", external_ ? L"everything" : L"local");
  Log(L"索引目录: %ls", files_.indexDirectory().c_str());
  if (external_) {
    if (hwnd_) Attach(hwnd_);
    return;
  }
  files_.Start();
  seen_ = files_.version();
  worker_.Start([this](uint32_t id) { PostMessageW(hwnd_, kSearchReady, id, 0); });
}

void SearchService::Stop() {
  Invalidate();
  worker_.Stop();
  everything_.Detach();
  files_.Stop();
  usage_.Save();
  hwnd_ = nullptr;
}

void SearchService::Invalidate() {
  if (++revision_ == 0) ++revision_;
  worker_.Cancel();
  hits_.clear();
  retry_ = pending_ = false;
}

void SearchService::Begin(const std::wstring& text, const FilterGroup* group, bool composing) {
  Invalidate();
  query_ = text;
  group_ = group ? std::optional(*group) : std::nullopt;
  if (!hwnd_ || query_.empty() || composing) return;
  if (external_) {
    sentAt_ = GetTickCount64();
    pending_ = everything_.Request(query_, revision_, Filter());
    if (pending_ && pendingDelete_) RetireSnapshot();
  } else {
    pending_ = true;
    worker_.Submit(revision_, query_, Filter());
  }
}

std::vector<ResultRow> SearchService::Rows() {
  auto rows = BuildMergedRows(apps_, hits_, &usage_, query_, 200, !pending_, Filter());
  if (pending_ && rows.empty()) {
    ResultRow status;
    status.title = L"正在搜索…";
    status.glyph = L"…";
    rows.push_back(std::move(status));
  }
  return rows;
}

// Only copy the SDK reply here. Sending another request from WM_COPYDATA
// would block both processes until Everything's SendMessage times out.
bool SearchService::OnReply(WPARAM sender, LPARAM payload) {
  if (!external_ || !pending_) return false;
  uint32_t id = 0;
  std::vector<FileHit> result;
  if (!everything_.HandleReply(WM_COPYDATA, sender, payload, &id, &result)) return false;
  if (id != revision_) return true;
  hits_ = std::move(result);
  retry_ = hits_.empty() && everything_.lastRequestHadFilter();
  PostMessageW(hwnd_, retry_ ? kSearchRetry : kSearchReady, id, 0);
  return true;
}

void SearchService::Retry(uint32_t id) {
  if (id != revision_ || !retry_ || !pending_) return;
  retry_ = false;
  if (!everything_.Request(query_, id, Filter(), false)) {
    PostMessageW(hwnd_, kSearchReady, id, 0);
  }
}

bool SearchService::Complete(uint32_t id) {
  if (id != revision_ || !pending_) return false;
  if (!external_) {
    auto result = worker_.Take(id);
    if (!result) return false;
    hits_ = std::move(*result);
  }
  pending_ = false;
  LogDebug(L"搜索完成: %ls #%u 文件 %zu 条", external_ ? L"Everything" : L"local", id, hits_.size());
  return true;
}

bool SearchService::ExpireRequest() {
  if (!external_ || !pending_ || GetTickCount64() - sentAt_ < 3000) return false;
  LogWarn(L"Everything 查询超时");
  Invalidate();
  return true;
}

bool SearchService::PollIndex() {
  const auto version = files_.version();
  if (external_ || version == seen_) return false;
  seen_ = version;
  return true;
}

void SearchService::Clear() {
  if (external_) return;
  Invalidate();
  files_.ClearIndex();
  seen_ = files_.version();
}

void SearchService::Rebuild() {
  if (!external_) files_.RebuildIndex();
}

IndexStatus SearchService::Status() const {
  IndexStatus status;
  status.fileSearch = external_ ? L"everything" : L"local";
  status.directory = files_.indexDirectory();
  status.defaultDirectory = FileIndex::DefaultIndexDirectory();
  status.snapshotPath = files_.snapshotPath();
  status.snapshotBytes = files_.snapshotBytes();
  status.entries = files_.size();
  status.lastRebuildDurationMs = files_.lastRebuildDurationMs();
  status.limitMB = limitMB_;
  status.rebuilding = files_.rebuilding();
  status.snapshotWritable = files_.snapshotWritable();
  if (external_) {
    const EverythingStatus everything = everything_.Status();
    status.evAvailable = everything.available;
    status.evDbLoaded = everything.dbLoaded;
    status.evVersion = everything.version;
    status.evError = everything.error;
  }
  return status;
}

void SearchService::RetireSnapshot() {
  if (!external_) return;
  if (files_.snapshotBytes() == 0) {
    pendingDelete_ = false;  // 本来就没有快照
    return;
  }
  const EverythingStatus status = everything_.Status();
  if (!status.available || !status.dbLoaded) {
    pendingDelete_ = true;
    LogWarn(L"文件搜索来源: Everything 不可用（%ls）；本地快照暂留", status.error.c_str());
    return;
  }
  const uint64_t bytes = files_.snapshotBytes();
  files_.ClearIndex();
  pendingDelete_ = false;
  Log(L"文件搜索来源: 已切到 Everything，删除本地快照 %.1f MB",
      static_cast<double>(bytes) / (1024.0 * 1024.0));
}
