#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

#include "search/file_index.h"

// Only the UI thread submits, cancels and consumes. The worker owns its input
// (including the filter) and publishes a value, never a pointer in a Win32 message.
class LocalQuery {
 public:
  using Notify = std::function<void(uint32_t)>;
  explicit LocalQuery(const FileIndex& index) : index_(index) {}
  ~LocalQuery() { Stop(); }
  void Start(Notify notify);
  void Stop();
  void Submit(uint32_t id, std::wstring query, const FilterGroup* filter);
  void Cancel();
  std::optional<std::vector<FileHit>> Take(uint32_t id);

 private:
  struct Request {
    uint32_t id;
    std::wstring text;
    std::optional<FilterGroup> filter;
  };
  void Run(Notify notify);
  const FileIndex& index_;
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::atomic<uint32_t> current_{0};
  bool stopping_ = true;
  std::optional<Request> next_;
  std::optional<std::vector<FileHit>> ready_;
};
