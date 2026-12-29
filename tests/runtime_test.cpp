#include "test_framework.h"
#include "core/text_store.h"
#include "services/local_query.h"
#include "ui/input.h"
#include "ui/motion.h"

#include <chrono>
#include <filesystem>
#include <future>

using namespace std::chrono_literals;

TEST(RevealStartsTransparentAndStopsAtRest) {
  const auto start = motion::Reveal(0, true);
  CHECK_EQ(start.offset, 10.0f);
  CHECK_EQ(start.alpha, 0.0f);
  auto last = start;
  for (int ms = 1; ms <= 185; ++ms) {
    const auto frame = motion::Reveal(ms, true);
    CHECK_TRUE(frame.offset <= last.offset && frame.offset >= 0);
    CHECK_TRUE(frame.alpha >= last.alpha && frame.alpha <= 1);
    CHECK_TRUE(frame.results >= last.results && frame.results <= frame.alpha);
    last = frame;
  }
  CHECK_EQ(last.offset, 0.0f);
  CHECK_EQ(last.results, 1.0f);
  CHECK_EQ(motion::Reveal(0, false).offset, 0.0f);
  CHECK_EQ(motion::Reveal(0, false).alpha, 1.0f);
  CHECK_EQ(motion::ShiftPixels(3.0f, 1.5f), 5.0f);
}

TEST(CompositionDoesNotChangeQueryBeforeCommit) {
  TextInput input;
  input.SetText(L"ab");
  input.MoveLeft();
  input.BeginComposition();
  input.SetComposition(L"zhong", 5);
  CHECK_EQ(input.text(), L"ab");
  CHECK_EQ(input.DisplayText(), L"azhongb");
  CHECK_EQ(input.DisplayCaret(), 6u);
  CHECK_FALSE(input.Backspace());
  input.CommitComposition(L"中");
  CHECK_EQ(input.text(), L"a中b");
  input.SetText(L"中\U0001F30Db");
  input.MoveLeft();
  input.Backspace();
  CHECK_EQ(input.text(), L"中b");
}

TEST(LocalQueryPublishesOnlyLatestAndOwnsItsFilter) {
  FileIndex index;
  index.LoadPathsForTest({L"C:\\data\\sample.png", L"C:\\data\\sample.txt"});
  std::promise<void> ready;
  auto wait = ready.get_future();
  LocalQuery worker(index);
  worker.Start([&](uint32_t id) { if (id == 52) ready.set_value(); });
  for (unsigned i = 1; i <= 50; ++i) worker.Submit(i, L"old", nullptr);
  worker.Cancel();
  CHECK_FALSE(worker.Take(50).has_value());
  FilterGroup images;
  images.extensions = {L"png"};
  worker.Submit(52, L"sample", &images);
  images.extensions.clear();
  CHECK_TRUE(wait.wait_for(5s) == std::future_status::ready);
  CHECK_FALSE(worker.Take(49).has_value());
  const auto hits = worker.Take(52);
  CHECK_TRUE(hits && hits->size() == 1 && hits->front().path == L"C:\\data\\sample.png");
  CHECK_FALSE(worker.Take(52).has_value());
  worker.Stop();
  worker.Start([](uint32_t) {});
  worker.Submit(53, L"sample", nullptr);
  worker.Stop();
  CHECK_FALSE(worker.Take(53).has_value());
}

TEST(StaleScanDoesNotReturnMatches) {
  FileIndex index;
  index.LoadPathsForTest({L"C:\\data\\sample.png"});
  std::atomic<uint32_t> revision{5};
  CHECK_TRUE(index.Search(L"sample", 20, nullptr, &revision, 4).empty());
  CHECK_EQ(index.Search(L"sample", 20, nullptr, &revision, 5).size(), 1u);
  CHECK_TRUE(index.Search(L"sample", 0).empty());
}

TEST(IndexSnapshotWatcherAndRestart) {
  namespace fs = std::filesystem;
  const auto base = fs::absolute("build") / ("index-fixture-" + std::to_string(GetCurrentProcessId())
                                              + "-" + std::to_string(GetTickCount64()));
  if (!fs::create_directory(base)) {
    CHECK_TRUE(false);
    return;
  }
  const auto root = base / "root";
  const auto cache = base / "cache";
  fs::create_directory(root);
  fs::create_directory(cache);
  const auto path = root / "first.txt";
  CHECK_TRUE(ReplaceTextFile(path.wstring(), "hello"));
  CHECK_TRUE(ReplaceTextFile(path.wstring(), "world!"));
  CHECK_EQ(fs::file_size(path), 6u);
  FileIndex index;
  index.SetIndexDirectory(cache.wstring());
  index.SetRoots({root.wstring()});
  CHECK_EQ(index.RebuildSynchronously(), 1u);
  CHECK_TRUE(index.snapshotBytes() > 0);
  index.ReleaseStorage();
  CHECK_EQ(index.size(), 0u);
  CHECK_TRUE(index.LoadCachedSnapshot());
  CHECK_EQ(index.Search(L"first", 3).size(), 1u);

  auto until = [](auto ready) {
    for (int i = 0; i < 250; ++i) {
      if (ready()) return true;
      std::this_thread::sleep_for(20ms);
    }
    return false;
  };
  const auto version = index.version();
  CHECK_TRUE(index.Start());
  CHECK_TRUE(until([&] { return index.version() >= version + 2 && !index.rebuilding(); }));
  std::this_thread::sleep_for(100ms);
  fs::rename(path, root / "second.txt");
  CHECK_TRUE(until([&] { return index.Search(L"second", 2).size() == 1; }));
  CHECK_TRUE(index.Search(L"first", 2).empty());
  index.ClearIndex();
  CHECK_EQ(index.size(), 0u);
  CHECK_EQ(index.snapshotBytes(), 0u);
  index.RebuildIndex();
  CHECK_TRUE(until([&] { return index.size() == 1 && index.snapshotBytes() > 0; }));
  index.Stop();
  CHECK_TRUE(index.Start());
  index.Stop();
  fs::remove(root / "second.txt");
  fs::remove(cache / "files.idx");
  fs::remove(cache);
  fs::remove(root);
  fs::remove(base);
}

TEST(BoundedSearchMatchesFullRanking) {
  FileIndex index;
  index.LoadSyntheticForBenchmark(40000, 1234);
  for (const auto* query : {L"a", L"photo", L"report", L"文档"}) {
    auto all = index.Search(query, 40000);
    for (auto limit : {1u, 4u, 5u, 80u}) {
      const auto top = index.Search(query, limit);
      CHECK_EQ(top.size(), std::min<size_t>(all.size(), limit));
      for (size_t i = 0; i < top.size() && i < all.size(); ++i)
        CHECK_EQ(top[i].path, all[i].path);
    }
  }
}
