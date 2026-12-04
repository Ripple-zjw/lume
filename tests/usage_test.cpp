#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "core/log.h"
#include "search/usage.h"
#include "test_framework.h"

namespace {

constexpr uint64_t kDay = 24 * 60 * 60;

std::wstring AbsolutePath(const wchar_t* relative) {
  wchar_t buffer[MAX_PATH] = {};
  GetFullPathNameW(relative, ARRAYSIZE(buffer), buffer, nullptr);
  return buffer;
}

// 把 APPDATA 指到工作区内的临时目录，析构时恢复原值，避免影响其他测试。
class AppDataFixture {
 public:
  explicit AppDataFixture(const wchar_t* subdir) {
    wchar_t old[MAX_PATH * 2] = {};
    const DWORD length = GetEnvironmentVariableW(L"APPDATA", old, ARRAYSIZE(old));
    if (length > 0 && length < ARRAYSIZE(old)) old_ = old;
    dir_ = AbsolutePath(subdir);
    SetEnvironmentVariableW(L"APPDATA", dir_.c_str());
    EnsureDirectory(dir_ + L"\\Lume");
  }
  ~AppDataFixture() {
    SetEnvironmentVariableW(L"APPDATA", old_.empty() ? nullptr : old_.c_str());
  }
  std::wstring UsagePath() const { return dir_ + L"\\Lume\\usage.conf"; }

 private:
  std::wstring dir_;
  std::wstring old_;
};

struct UsageLine {
  uint32_t count;
  uint64_t last;
  std::wstring target;
};

void WriteUsage(const std::wstring& path, const std::vector<UsageLine>& lines) {
  FILE* file = _wfopen(path.c_str(), L"wb");
  if (!file) return;
  for (const UsageLine& line : lines) {
    wchar_t buffer[64];
    swprintf(buffer, ARRAYSIZE(buffer), L"%u\t%llu\t", line.count,
             static_cast<unsigned long long>(line.last));
    const std::string utf8 = WideToUtf8(buffer + line.target + L"\n");
    fputs(utf8.c_str(), file);
  }
  fclose(file);
}

uint64_t Now() { return static_cast<uint64_t>(std::time(nullptr)); }

}  // namespace

TEST(UsageEmptyStoreHasNoSuggestions) {
  UsageStore usage;
  CHECK_TRUE(usage.Top(10).empty());
  CHECK_EQ(usage.Bonus(L"C:\\Windows\\notepad.exe"), static_cast<size_t>(0));
}

// 回归：40 天前的高频条目不得压住刚打开的条目（旧公式频次封顶 120 + 固定近期加分）。
TEST(UsageRecentBeatsStaleFrequent) {
  AppDataFixture fixture(L"build\\usage-test-recent");
  const uint64_t now = Now();
  WriteUsage(fixture.UsagePath(), {
                                      {30, now - 40 * kDay, L"C:\\Windows\\notepad.exe"},
                                      {3, now - 3600, L"C:\\Windows\\explorer.exe"},
                                      {1, now - 60, L"C:\\Windows\\System32\\cmd.exe"},
                                  });
  UsageStore usage;
  CHECK_TRUE(usage.Load());
  const std::vector<UsageRecord> top = usage.Top(10);
  CHECK_EQ(top.size(), static_cast<size_t>(3));
  if (top.size() != 3) return;
  CHECK_EQ(top[0].target, std::wstring(L"C:\\Windows\\explorer.exe"));
  CHECK_EQ(top[1].target, std::wstring(L"C:\\Windows\\System32\\cmd.exe"));
  CHECK_EQ(top[2].target, std::wstring(L"C:\\Windows\\notepad.exe"));
  CHECK_TRUE(usage.Bonus(top[0].target) > usage.Bonus(top[1].target));
  CHECK_TRUE(usage.Bonus(top[1].target) > usage.Bonus(top[2].target));
}

TEST(UsageFrequencyBreaksTiesWithinSameRecency) {
  UsageStore usage;
  usage.Record(L"C:\\once.exe");
  for (int i = 0; i < 6; ++i) usage.Record(L"C:\\six.exe");
  const std::vector<UsageRecord> top = usage.Top(2);
  CHECK_EQ(top.size(), static_cast<size_t>(2));
  if (top.size() != 2) return;
  CHECK_EQ(top[0].target, std::wstring(L"C:\\six.exe"));
  CHECK_EQ(top[0].score, usage.Bonus(L"C:\\six.exe"));
  CHECK_TRUE(top[0].score > top[1].score);
}

TEST(UsageScoreDecaysWithAge) {
  AppDataFixture fixture(L"build\\usage-test-decay");
  const uint64_t now = Now();
  WriteUsage(fixture.UsagePath(), {
                                      {5, now - 3600, L"C:\\recent.exe"},
                                      {5, now - 10 * kDay, L"C:\\old.exe"},
                                  });
  UsageStore usage;
  CHECK_TRUE(usage.Load());
  CHECK_TRUE(usage.Bonus(L"C:\\recent.exe") > usage.Bonus(L"C:\\old.exe"));
}

TEST(UsageTieGoesToMoreRecent) {
  AppDataFixture fixture(L"build\\usage-test-tie");
  const uint64_t now = Now();
  WriteUsage(fixture.UsagePath(), {
                                      {5, now - 3601, L"C:\\older.exe"},
                                      {5, now - 3600, L"C:\\newer.exe"},
                                  });
  UsageStore usage;
  CHECK_TRUE(usage.Load());
  const std::vector<UsageRecord> top = usage.Top(2);
  CHECK_EQ(top.size(), static_cast<size_t>(2));
  if (top.size() != 2) return;
  CHECK_EQ(top[0].score, top[1].score);
  CHECK_EQ(top[0].target, std::wstring(L"C:\\newer.exe"));
}

TEST(UsageTopRespectsLimitAndScoreBound) {
  UsageStore usage;
  for (int i = 0; i < 5; ++i) usage.Record(L"C:\\app" + std::to_wstring(i) + L".exe");
  CHECK_EQ(usage.Top(3).size(), static_cast<size_t>(3));
  for (int i = 0; i < 25; ++i) usage.Record(L"C:\\hot.exe");
  const size_t score = usage.Bonus(L"C:\\hot.exe");
  CHECK_TRUE(score <= 220);
  CHECK_TRUE(score >= 200);
}
