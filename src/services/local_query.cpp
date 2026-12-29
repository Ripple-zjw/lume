#include "services/local_query.h"
#include <utility>
#include "search/merge.h"

void LocalQuery::Start(Notify notify) {
  Stop();
  stopping_ = false;
  thread_ = std::thread(&LocalQuery::Run, this, std::move(notify));
}

void LocalQuery::Stop() {
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    current_ = 0;
    next_.reset();
    ready_.reset();
  }
  wake_.notify_one();
  if (thread_.joinable()) thread_.join();
}

void LocalQuery::Cancel() {
  std::lock_guard lock(mutex_);
  current_ = 0;
  next_.reset();
  ready_.reset();
}

void LocalQuery::Submit(uint32_t id, std::wstring query, const FilterGroup* filter) {
  {
    std::lock_guard lock(mutex_);
    if (stopping_) return;
    current_ = id;
    ready_.reset();
    next_ = Request{id, std::move(query), filter ? std::optional(*filter) : std::nullopt};
  }
  wake_.notify_one();
}

std::optional<std::vector<FileHit>> LocalQuery::Take(uint32_t id) {
  std::lock_guard lock(mutex_);
  if (id != current_) return {};
  return std::exchange(ready_, std::nullopt);
}

void LocalQuery::Run(Notify notify) {
  for (;;) {
    std::unique_lock lock(mutex_);
    wake_.wait(lock, [&] { return stopping_ || next_; });
    if (stopping_) return;
    auto job = std::move(*next_);
    next_.reset();
    lock.unlock();

    auto hits = index_.Search(job.text, kMaxFileHits, job.filter ? &*job.filter : nullptr,
                              &current_, job.id);
    lock.lock();
    if (stopping_ || current_ != job.id) continue;
    ready_ = std::move(hits);
    lock.unlock();
    notify(job.id);
  }
}
