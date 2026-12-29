#pragma once

#include "app/settings.h"
#include "services/index_status.h"
#include "services/local_query.h"
#include "search/everything_index.h"
#include "search/merge.h"
#include "search/usage.h"

constexpr UINT kSearchReady = WM_APP + 2;
constexpr UINT kSearchRetry = WM_APP + 4;

// All public operations run on the window thread. Both providers return results
// for a single revision. A clear, filter change or source switch invalidates it.
class SearchService {
 public:
  void Initialize(const AppSettings& settings, std::wstring root);
  void Attach(HWND hwnd);
  void Configure(const AppSettings& settings);
  void Stop();
  void Begin(const std::wstring& text, const FilterGroup* group, bool composing);
  std::vector<ResultRow> Rows();
  bool OnReply(WPARAM sender, LPARAM payload);
  bool Complete(uint32_t revision);
  void Retry(uint32_t revision);
  void Record(const std::wstring& target) { usage_.Record(target); }
  bool PollIndex();
  bool ExpireRequest();
  void Clear();
  void Rebuild();
  bool localPending() const { return pending_ && !external_; }
  bool external() const { return external_; }
  EverythingStatus Connection() const { return everything_.Status(); }
  IndexStatus Status() const;
  std::wstring Directory() const { return files_.indexDirectory(); }

 private:
  void RetireSnapshot();
  void Invalidate();
  const FilterGroup* Filter() const { return group_ ? &*group_ : nullptr; }
  HWND hwnd_ = nullptr;
  UsageStore usage_;
  std::vector<AppEntry> apps_;
  FileIndex files_;
  LocalQuery worker_{files_};
  EverythingIndex everything_;
  std::wstring rootOverride_;
  std::wstring directory_;
  std::vector<std::wstring> roots_;
  int limitMB_ = 0;
  bool external_ = false;
  bool pendingDelete_ = false;
  uint64_t seen_ = 0;
  uint32_t revision_ = 0;
  std::wstring query_;
  std::optional<FilterGroup> group_;
  std::vector<FileHit> hits_;
  bool pending_ = false;
  bool retry_ = false;
  ULONGLONG sentAt_ = 0;
};
