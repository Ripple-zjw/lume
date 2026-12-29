#include "search/index/internal.h"

using namespace index_detail;

std::vector<FileHit> FileIndex::Search(const std::wstring& query, size_t limit,
                                       const FilterGroup* filter,
                                       const std::atomic<uint32_t>* current, uint32_t id) const {
  auto cancelled = [=](size_t index) {
    return (index & 2047) == 0 && current && current->load(std::memory_order_relaxed) != id;
  };
  std::vector<FileHit> results;
  if (query.empty() || !limit || cancelled(0)) return results;
  const std::wstring needle = ToLower(query);
  const std::vector<std::wstring> words = SplitQueryWords(needle);
  const bool multiWord = words.size() > 1;
  uint64_t required = 0;
  if (multiWord) {
    for (const auto& word : words) required |= QueryMask(word);
  } else {
    required = QueryMask(needle);
  }
  std::lock_guard<std::mutex> lock(entriesMutex_);

  struct Scored {
    size_t score;
    size_t index;
    bool pathOnly;
    uint8_t quality;
  };
  auto pathOf = [this](const Entry& entry) {
    return storage_.directories[entry.directory].path + L"\\" + std::wstring(NameOf(entry));
  };
  auto better = [this](const Scored& a, const Scored& b) {
    if (a.quality != b.quality) return a.quality > b.quality;
    if (a.score != b.score) return a.score > b.score;
    const Entry& ea = storage_.entries[a.index];
    const Entry& eb = storage_.entries[b.index];
    if (ea.lowerLength != eb.lowerLength) return ea.lowerLength < eb.lowerLength;
    if (ea.isDirectory != eb.isDirectory) return !ea.isDirectory;
    const size_t pathA = storage_.directories[ea.directory].lowerPath.size() + 1 +
                         ea.lowerLength;
    const size_t pathB = storage_.directories[eb.directory].lowerPath.size() + 1 +
                         eb.lowerLength;
    if (pathA != pathB) return pathA < pathB;
    const std::wstring_view nameA = LowerNameOf(ea);
    const std::wstring_view nameB = LowerNameOf(eb);
    return std::tie(storage_.directories[ea.directory].lowerPath, nameA) <
           std::tie(storage_.directories[eb.directory].lowerPath, nameB);
  };

  std::vector<Scored> scored;
  // Keep at least five candidates until we know whether path fallback
  // is needed. The worst retained item sits at the front of the heap.
  constexpr size_t kPathFallbackBelow = 5;
  const auto capacity = std::max(limit, kPathFallbackBelow);
  scored.reserve(std::min(capacity, storage_.entries.size()));
  auto offer = [&](Scored item) {
    if (scored.size() < capacity) {
      scored.push_back(item);
      if (scored.size() == capacity) std::make_heap(scored.begin(), scored.end(), better);
    } else if (better(item, scored.front())) {
      std::pop_heap(scored.begin(), scored.end(), better);
      scored.back() = item;
      std::push_heap(scored.begin(), scored.end(), better);
    }
  };
  for (size_t i = 0; i < storage_.entries.size(); ++i) {
    if (cancelled(i)) return {};
    const Entry& entry = storage_.entries[i];
    if ((entry.charMask & required) != required) continue;
    const std::wstring_view name = LowerNameOf(entry);
    size_t nameScoreValue = 0;
    uint8_t nameQuality = 0;
    if (multiWord) {
      const FileNameScore nameScore = ScoreNameForQuery(name, needle);
      nameScoreValue = nameScore.score;
      nameQuality = nameScore.quality;
    } else if (needle.size() == 1) {
      // Skip the multi-character substring search for the highest-volume case.
      // The first hit must start a word, as in ScoreLowerText.
      const size_t pos = name.find(needle.front());
      if (pos == std::wstring_view::npos || (pos && !IsPathBoundary(name[pos - 1]))) continue;
      nameScoreValue = ScoreLowerText(name, needle);
      nameQuality = pos ? 1 : NameQuality(name, needle);
    } else {
      // 单词查询是热路径：不分配分词数组，直接打分 + 判定质量。
      nameScoreValue = ScoreLowerText(name, needle);
      if (nameScoreValue > 0) nameQuality = NameQuality(name, needle);
    }
    if (nameScoreValue == 0) continue;
    // 筛选只在命中后判断：不影响全表扫描的字符位图预筛与打分开销。
    if (filter && !FilterMatchesPath(*filter, name, entry.isDirectory)) continue;
    offer({nameScoreValue + 40, i, false, nameQuality});
  }

  // 文件名命中很少时补路径命中（优先级最低）。路径扫描开销明显，只在候选不足时做，
  // 这样常见的文件名查询不会多付一次全表路径扫描。
  constexpr size_t kMaxPathHits = 500;
  if (needle.size() >= 3 && scored.size() < kPathFallbackBelow) {
    // Fewer than five name hits, already ordered by scan index.
    const auto names = scored;
    size_t next = 0;
    size_t pathHits = 0;
    for (size_t i = 0; i < storage_.entries.size() && pathHits < kMaxPathHits; ++i) {
      if (cancelled(i)) return {};
      if (next < names.size() && names[next].index == i) {
        ++next;
        continue;
      }
      const Entry& entry = storage_.entries[i];
      const size_t score = ScorePathOnly(storage_.directories[entry.directory].lowerPath, needle);
      if (score == 0) continue;
      if (filter && !FilterMatchesPath(*filter, LowerNameOf(entry), entry.isDirectory)) continue;
      offer({score, i, true, 0});
      ++pathHits;
    }
  }

  if (cancelled(0)) return {};
  std::sort(scored.begin(), scored.end(), better);
  if (scored.size() > limit) scored.resize(limit);
  results.reserve(scored.size());
  for (const Scored& item : scored) {
    const Entry& entry = storage_.entries[item.index];
    FileHit hit;
    hit.path = pathOf(entry);
    hit.isDirectory = entry.isDirectory;
    hit.score = item.score;
    hit.pathOnly = item.pathOnly;
    hit.quality = item.quality;
    results.push_back(std::move(hit));
  }
  return results;
}
