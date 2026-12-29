#include "cli/commands.h"
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <string>

#include "app/app.h"
#include "app/settings.h"
#include "app/version.h"
#include "core/log.h"
#include "launch/launcher.h"
#include "platform/autostart.h"
#include "platform/hotkey.h"
#include "platform/system.h"
#include "platform/tray.h"
#include "search/app_entry.h"
#include "search/everything_index.h"
#include "search/file_index.h"
#include "search/filter.h"
#include "search/merge.h"
#include "search/settings_pages.h"
#include "ui/theme.h"

#include <psapi.h>

double PeakWorkingSetMb() {
  PROCESS_MEMORY_COUNTERS counters{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
    return static_cast<double>(counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
  }
  return 0.0;
}

int RunSelfCheck() {
  LogInit(L"");
  int failures = 0;
  printf("Lume self-check\n");

  HWND hwnd = CreateWindowExW(0, L"STATIC", L"LumeSelfCheck", WS_POPUP, 0, 0, 0, 0, nullptr,
                              nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) {
    printf("window=FAIL\n");
    return 2;
  }

  AppSettings settings;
  SettingsStore::Load(&settings);

  HotkeyBinding binding;
  const bool parsed = ParseHotkey(settings.hotkey, &binding);
  const bool hotkeyOk = parsed && RegisterHotkeyBinding(hwnd, 0x51, binding, nullptr);
  printf("hotkey=%s (%ls)\n", hotkeyOk ? "PASS" : "FAIL", settings.hotkey.c_str());
  if (!hotkeyOk) ++failures;
  if (hotkeyOk) UnregisterHotkey(hwnd, 0x51);

  TrayIcon tray;
  const bool trayOk = tray.Create(hwnd);
  printf("tray=%s\n", trayOk ? "PASS" : "FAIL");
  if (!trayOk) ++failures;
  tray.Destroy();

  const bool autostartOk = CheckAutostartStorage();
  printf("autostart=%s (Run access and volatile key round trip)\n", autostartOk ? "PASS" : "FAIL");
  if (!autostartOk) ++failures;

  wchar_t tempDir[MAX_PATH] = {};
  GetTempPathW(ARRAYSIZE(tempDir), tempDir);
  const std::wstring samplePath = std::wstring(tempDir) + L"lume-selfcheck-" +
                                  std::to_wstring(GetCurrentProcessId()) + L".txt";
  HANDLE sample = CreateFileW(samplePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (sample != INVALID_HANDLE_VALUE) {
    const char content[] = "Lume self-check sample\n";
    DWORD written = 0;
    WriteFile(sample, content, sizeof(content) - 1, &written, nullptr);
    CloseHandle(sample);
  }
  std::wstring error;
  const bool openOk = sample != INVALID_HANDLE_VALUE && OpenPath(samplePath, &error);
  printf("open=%s (%ls)\n", openOk ? "PASS" : "FAIL", samplePath.c_str());
  if (!openOk) ++failures;

  std::wstring savedPath;
  const bool saveOk = SettingsStore::Save(settings, &savedPath);
  if (savedPath.empty()) savedPath = SettingsStore::Path();
  printf("settings_save=%s (%ls)\n", saveOk ? "PASS" : "FAIL", savedPath.c_str());
  if (!saveOk) ++failures;

  // 筛选组：默认组能过校验、编码/解码往返一致、扩展名匹配抽检（纯函数，不碰磁盘）。
  {
    bool filterOk = true;
    FilterSet defaults = DefaultFilterSet();
    std::wstring filterError;
    if (!SanitizeFilterSet(&defaults, &filterError)) filterOk = false;
    for (const FilterGroup& group : defaults.groups) {
      FilterGroup decoded;
      if (!DecodeFilterGroup(EncodeFilterGroup(group), &decoded)) {
        filterOk = false;
        continue;
      }
      if (decoded.name != group.name || decoded.extensions != group.extensions ||
          decoded.includeApps != group.includeApps ||
          decoded.includeFolders != group.includeFolders ||
          decoded.includeNoExtension != group.includeNoExtension) {
        filterOk = false;
      }
    }
    const FilterGroup* images = nullptr;
    const FilterGroup* apps = nullptr;
    for (const FilterGroup& group : defaults.groups) {
      if (group.name == L"图片") images = &group;
      if (group.name == L"应用程序") apps = &group;
    }
    if (!images || !apps) filterOk = false;
    if (images) {
      if (!FilterMatchesPath(*images, L"C:\\pics\\a.PNG", false)) filterOk = false;
      if (FilterMatchesPath(*images, L"C:\\pics\\a.txt", false)) filterOk = false;
      if (FilterMatchesPath(*images, L"C:\\pics\\readme", false)) filterOk = false;
      if (FilterMatchesPath(*images, L"C:\\pics\\folder", true)) filterOk = false;
      if (!FilterIsExtensionWhitelist(*images)) filterOk = false;
      if (FilterEverythingSpec(*images).empty()) filterOk = false;
    }
    if (apps && !FilterMatchesPath(*apps, L"C:\\tools\\x.exe", false)) filterOk = false;
    FilterGroup foldersOnly;
    foldersOnly.name = L"目录";
    foldersOnly.includeFolders = true;
    if (FilterIsExtensionWhitelist(foldersOnly)) filterOk = false;
    printf("filters=%s (groups=%zu)\n", filterOk ? "PASS" : "FAIL", defaults.groups.size());
    if (!filterOk) ++failures;
  }

  // Everything 是可选来源：没装/没运行算 SKIP（不算失败），装了但查询失败才算 FAIL。
  {
    EverythingIndex everything;
    const EverythingStatus status = everything.Status();
    if (!status.available) {
      printf("everything=SKIP (%s)\n", WideToUtf8(status.error).c_str());
    } else {
      std::vector<FileHit> hits;
      uint64_t elapsedMs = 0;
      const bool queryOk = everything.QueryBlocking(L"notepad", &hits, &elapsedMs);
      printf("everything=%s (version=%s db_loaded=%d hits=%zu ms=%llu)\n",
             queryOk ? "PASS" : "FAIL", WideToUtf8(status.version).c_str(),
             status.dbLoaded ? 1 : 0, hits.size(),
             static_cast<unsigned long long>(elapsedMs));
      if (!queryOk) ++failures;
    }
  }

  DestroyWindow(hwnd);
  printf("result=%s\n", failures == 0 ? "PASS" : "FAIL");
  LogShutdown();
  return failures == 0 ? 0 : 2;
}

// 合成数据压力测试：把 count 条假条目放进内存里的 FileIndex，再跑真实搜索。
// 不计入计时的是「造数据」这一步；计时包含扫描、字符位图预筛、打分、过滤、排序全流程。
int RunSearchBench(size_t entries, int iterations) {
  LogInit(L"");
  printf("Lume search bench (synthetic, in-memory)\n");

  LARGE_INTEGER frequency{};
  QueryPerformanceFrequency(&frequency);
  auto nowMicros = [&frequency]() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * 1000000.0 /
           static_cast<double>(frequency.QuadPart);
  };

  FileIndex index;
  const double buildStart = nowMicros();
  index.LoadSyntheticForBenchmark(entries, 20261101u);
  const double buildMs = (nowMicros() - buildStart) / 1000.0;
  const size_t total = index.size();
  printf("entries=%zu build_ms=%.0f mem_mb=%.1f iters=%d limit=%zu\n", total, buildMs,
         PeakWorkingSetMb(), iterations, kMaxFileHits);

  const FilterSet filters = DefaultFilterSet();
  const wchar_t* queries[] = {L"report", L"photo", L"setup", L"2024", L"a", L"文档"};
  const wchar_t* wanted[] = {L"应用程序", L"图片"};
  struct BenchCase {
    const wchar_t* query;
    const FilterGroup* group;
    const wchar_t* label;
  };
  std::vector<BenchCase> cases;
  for (const wchar_t* query : queries) {
    cases.push_back({query, nullptr, L"全部"});
    for (const wchar_t* name : wanted) {
      for (const FilterGroup& group : filters.groups) {
        if (group.name == name) cases.push_back({query, &group, name});
      }
    }
  }

  printf("%-10s %-8s %6s %9s %9s %9s %10s\n", "query", "filter", "hits", "min_ms", "med_ms",
         "p95_ms", "scan_M_per_s");
  bool filterOk = true;
  for (const BenchCase& item : cases) {
    (void)index.Search(item.query, kMaxFileHits, item.group);  // 预热（页面/分支预测）
    std::vector<double> times;
    std::vector<FileHit> hits;
    for (int i = 0; i < iterations; ++i) {
      const double start = nowMicros();
      hits = index.Search(item.query, kMaxFileHits, item.group);
      times.push_back((nowMicros() - start) / 1000.0);
    }
    if (item.group) {
      for (const FileHit& hit : hits) {
        if (!FilterMatchesPath(*item.group, hit.path, hit.isDirectory)) filterOk = false;
      }
    }
    std::sort(times.begin(), times.end());
    const double minMs = times.front();
    const double medMs = times[times.size() / 2];
    const double p95Ms = times[std::min(times.size() - 1, (times.size() * 95) / 100)];
    const double scanRate =
        medMs > 0.0 ? static_cast<double>(total) / (medMs / 1000.0) / 1000000.0 : 0.0;
    printf("%-10s %-8s %6zu %9.2f %9.2f %9.2f %10.1f\n", WideToUtf8(item.query).c_str(),
           WideToUtf8(item.label).c_str(), hits.size(), minMs, medMs, p95Ms, scanRate);
  }

  // 单条筛选判定的成本：与扫描解耦，直接按名字重复调用谓词。
  {
    std::vector<std::wstring> names;
    names.reserve(200000);
    const wchar_t* words[] = {L"report", L"photo", L"setup", L"draft", L"backup"};
    for (size_t i = 0; i < 200000; ++i) {
      std::wstring name = words[i % 5];
      name += L'_';
      name += std::to_wstring(i);
      if (i % 7 != 0) {
        name += L'.';
        name += (i % 3 == 0) ? L"png" : L"txt";
      }
      names.push_back(std::move(name));
    }
    for (const FilterGroup& group : filters.groups) {
      if (group.name != L"应用程序" && group.name != L"图片" && group.name != L"压缩包") continue;
      const size_t calls = 2000000;
      size_t matched = 0;
      const double start = nowMicros();
      for (size_t i = 0; i < calls; ++i) {
        if (FilterMatchesPath(group, names[i % names.size()], false)) ++matched;
      }
      const double ns = (nowMicros() - start) * 1000.0 / static_cast<double>(calls);
      printf("predicate group=%s ext=%zu ns_per_call=%.1f matched=%.1f%%\n",
             WideToUtf8(group.name).c_str(), group.extensions.size(), ns,
             100.0 * static_cast<double>(matched) / static_cast<double>(calls));
    }
  }

  printf("filter_check=%s\n", filterOk ? "ok" : "FAIL");
  fflush(stdout);
  LogShutdown();
  return filterOk ? 0 : 2;
}
