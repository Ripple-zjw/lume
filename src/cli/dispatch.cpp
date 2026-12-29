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

namespace {
// 诊断命令的 file_search 口径：CLI 覆盖优先，否则看设置；这些命令本身始终用本地索引。
std::wstring EffectiveFileSearch(const CliOptions& cli, const AppSettings& settings) {
  if (cli.app.fileSearchSpecified) {
    return cli.app.fileSearch == L"everything" ? L"everything" : L"local";
  }
  return settings.fileSearch == L"everything" ? L"everything" : L"local";
}


// 诊断命令共用的筛选口径：设置里的组 + --filter 覆盖。
struct CliFilter {
  FilterSet set;
  int active = 0;
};

CliFilter ResolveCliFilter(const CliOptions& cli, const AppSettings& settings) {
  CliFilter filter;
  filter.set = settings.filters;
  if (!cli.filterSpec.empty()) {
    bool enabled = filter.set.enabled;
    int index = filter.set.active;
    if (ParseFilterSpec(filter.set, cli.filterSpec, &enabled, &index)) {
      filter.set.enabled = enabled;
      filter.set.active = index;
    } else {
      printf("filter=%s (无法识别，沿用设置值)\n", WideToUtf8(cli.filterSpec).c_str());
    }
  }
  ClampFilterActive(&filter.set);
  filter.active = filter.set.active;
  return filter;
}

// 当前生效的组名（off = 筛选已关闭，全部 = 不过滤）。
std::wstring FilterLabel(const FilterSet& set) {
  if (!set.enabled) return L"off";
  const std::vector<std::wstring> labels = FilterChipLabels(set);
  const int active = std::clamp(set.active, 0, static_cast<int>(labels.size()) - 1);
  return labels[static_cast<size_t>(active)];
}

}  // namespace
int RunMain(int argc, wchar_t** argv) {
  const CliOptions cli = ParseOptions(argc, argv);
  LogSetLevel(cli.app.logLevel);
  int exitCode = 0;
  if (cli.listApps) {
    for (const AppEntry& entry : CollectAppEntries()) {
      const std::string line = WideToUtf8(entry.title) + "\n";
      fputs(line.c_str(), stdout);
    }
    fflush(stdout);
    return 0;
  }
  if (cli.listSettings) {
    LogInit(cli.app.logPath);
    const std::vector<AppEntry> pages = CollectSettingsPages();
    printf("available=%d pages=%zu\n", SettingsProtocolAvailable() ? 1 : 0, pages.size());
    for (const AppEntry& entry : pages) {
      std::string line = WideToUtf8(entry.title) + "\t" + WideToUtf8(entry.launchTarget) + "\t";
      for (size_t i = 0; i < entry.keywords.size(); ++i) {
        if (i > 0) line += " ";
        line += WideToUtf8(entry.keywords[i]);
      }
      line += "\n";
      fputs(line.c_str(), stdout);
    }
    fflush(stdout);
    LogShutdown();
    return pages.empty() ? 2 : 0;
  }
  if (cli.listFiles || cli.fileStats) {
    FileIndex files;
    if (cli.indexSizeMB > 0) files.SetMaxIndexBytes(cli.indexSizeMB * 1024ull * 1024ull);
    files.SetIndexDirectory(cli.app.indexDir);
    if (!cli.app.fileRoot.empty()) files.SetRoots({cli.app.fileRoot});
    const ULONGLONG start = GetTickCount64();
    const size_t count = files.RebuildSynchronously();
    const ULONGLONG elapsed = GetTickCount64() - start;
    for (const std::wstring& root : files.roots()) {
      const std::string line = "root: " + WideToUtf8(root) + "\n";
      fputs(line.c_str(), stdout);
    }
    const std::string indexLine = "index: " + WideToUtf8(files.snapshotPath()) + "\n";
    fputs(indexLine.c_str(), stdout);
    char summary[192];
    snprintf(summary, sizeof(summary), "files: %zu, rebuild: %llu ms, peak_ws: %.0f MB\n", count,
             static_cast<unsigned long long>(elapsed), PeakWorkingSetMb());
    fputs(summary, stdout);
    if (cli.listFiles) {
      for (const std::wstring& path : files.SamplePaths(20)) {
        const std::string line = WideToUtf8(path) + "\n";
        fputs(line.c_str(), stdout);
      }
    }
    fflush(stdout);
    return 0;
  }
  if (!cli.searchLive.empty()) {
    LogInit(cli.app.logPath);
    AppSettings settings;
    SettingsStore::Load(&settings);
    const CliFilter filter = ResolveCliFilter(cli, settings);
    printf("file_search=%s filter=%s (诊断命令始终使用本地索引)\n",
           WideToUtf8(EffectiveFileSearch(cli, settings)).c_str(),
           WideToUtf8(FilterLabel(filter.set)).c_str());
    const size_t sizeMB = cli.indexSizeMB > 0 ? cli.indexSizeMB
                                               : static_cast<size_t>(settings.indexSizeMB);
    FileIndex index;
    index.SetMaxIndexBytes(sizeMB * 1024ull * 1024ull);
    index.SetPersistSnapshot(false);
    index.SetIndexDirectory(cli.app.indexDir);
    std::vector<std::wstring> roots = settings.fileRoots;
    if (!cli.app.fileRoot.empty()) roots = {cli.app.fileRoot};
    if (!roots.empty()) index.SetRoots(roots);
    const ULONGLONG start = GetTickCount64();
    const size_t count = index.RebuildSynchronously();
    printf("roots=%zu files=%zu size=%zu MB rebuild=%llu ms index=%ls\n", index.roots().size(),
           count, sizeMB, static_cast<unsigned long long>(GetTickCount64() - start),
           index.snapshotPath().c_str());
    LARGE_INTEGER frequency{};
    LARGE_INTEGER searchStart{};
    LARGE_INTEGER searchEnd{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&searchStart);
    const std::vector<FileHit> hits =
        index.Search(cli.searchLive, 2000, ActiveFilterGroup(filter.set));
    QueryPerformanceCounter(&searchEnd);
    const double searchMs = static_cast<double>(searchEnd.QuadPart - searchStart.QuadPart) *
                            1000.0 / static_cast<double>(frequency.QuadPart);
    printf("search_ms=%.2f hits=%zu\n", searchMs, hits.size());
    size_t exactly = 0;
    const std::wstring needle = cli.searchLive;
    for (const FileHit& hit : hits) {
      const std::wstring& path = hit.path;
      const size_t slash = path.find_last_of(L"\\/");
      const std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
      if (_wcsicmp(name.c_str(), needle.c_str()) == 0) ++exactly;
    }
    printf("exact_name=%zu\n", exactly);
    for (size_t i = 0; i < hits.size() && i < 30; ++i) {
      const FileHit& hit = hits[i];
      wchar_t line[1024];
      swprintf(line, ARRAYSIZE(line), L"q=%u %zu%s%s %ls\n", hit.quality, hit.score,
               hit.pathOnly ? L" [path]" : L"", hit.isDirectory ? L" [dir]" : L"",
               hit.path.c_str());
      fputs(WideToUtf8(line).c_str(), stdout);
    }
    fflush(stdout);
    LogShutdown();
    return 0;
  }
  if (cli.listFilters) {
    LogInit(cli.app.logPath);
    AppSettings settings;
    SettingsStore::Load(&settings);
    const CliFilter filter = ResolveCliFilter(cli, settings);
    const std::vector<std::wstring> labels = FilterChipLabels(filter.set);
    printf("enabled=%d active=%d groups=%zu\n", filter.set.enabled ? 1 : 0, filter.active,
           filter.set.groups.size());
    printf("[0] %s (built-in)\n", WideToUtf8(labels[0]).c_str());
    for (size_t i = 0; i < filter.set.groups.size(); ++i) {
      const FilterGroup& group = filter.set.groups[i];
      printf("[%zu] %s apps=%d folders=%d noext=%d ext=%s\n", i + 1,
             WideToUtf8(group.name).c_str(), group.includeApps ? 1 : 0,
             group.includeFolders ? 1 : 0, group.includeNoExtension ? 1 : 0,
             WideToUtf8(FilterEverythingSpec(group)).c_str());
    }
    printf("selected=%s\n", WideToUtf8(FilterLabel(filter.set)).c_str());
    // 设置里的组必须能通过校验（默认组也是），否则算失败。
    FilterSet validated = settings.filters;
    std::wstring error;
    const bool ok = SanitizeFilterSet(&validated, &error);
    if (!ok) printf("error=%s\n", WideToUtf8(error).c_str());
    fflush(stdout);
    LogShutdown();
    return ok ? 0 : 2;
  }
  if (cli.everythingCheck) {
    LogInit(cli.app.logPath);
    AppSettings settings;
    SettingsStore::Load(&settings);
    const CliFilter filter = ResolveCliFilter(cli, settings);
    printf("filter=%s\n", WideToUtf8(FilterLabel(filter.set)).c_str());
    EverythingIndex everything;
    const EverythingStatus status = everything.Status();
    printf("available=%d db_loaded=%d version=%ls\n", status.available ? 1 : 0,
           status.dbLoaded ? 1 : 0, status.version.c_str());
    if (!status.available) {
      printf("error=%s\n", WideToUtf8(status.error).c_str());
    }
    std::vector<FileHit> hits;
    uint64_t elapsedMs = 0;
    const bool ok = everything.QueryBlocking(cli.everythingQuery, &hits, &elapsedMs,
                                            ActiveFilterGroup(filter.set));
    printf("query=\"%s\" sanitized=\"%s\" search=\"%s\" ok=%d hits=%zu elapsed_ms=%llu\n",
           WideToUtf8(cli.everythingQuery).c_str(),
           WideToUtf8(EverythingIndex::SanitizeQuery(cli.everythingQuery)).c_str(),
           WideToUtf8(everything.lastSearch()).c_str(), ok ? 1 : 0, hits.size(),
           static_cast<unsigned long long>(elapsedMs));
    for (size_t i = 0; i < hits.size() && i < 10; ++i) {
      wchar_t line[1024];
      swprintf(line, ARRAYSIZE(line), L"  q=%u score=%zu%s %ls\n", hits[i].quality, hits[i].score,
               hits[i].isDirectory ? L" [dir]" : L"", hits[i].path.c_str());
      fputs(WideToUtf8(line).c_str(), stdout);
    }
    // 同一批 hits 过一遍合并层：验证换来源后 tier/quality/score 口径一致。
    const std::vector<AppEntry> apps = CollectAllEntries();
    const std::vector<ResultRow> rows = BuildMergedRows(apps, hits, nullptr, cli.everythingQuery,
                                                        20, false, ActiveFilterGroup(filter.set));
    printf("apps=%zu merged_rows=%zu\n", apps.size(), rows.size());
    for (const ResultRow& row : rows) {
      wchar_t line[1024];
      swprintf(line, ARRAYSIZE(line), L"tier=%u quality=%u score=%zu action=%ls %ls | %ls\n",
               row.tier, row.quality, row.score, RowActionName(row.action), row.title.c_str(),
               row.subtitle.c_str());
      fputs(WideToUtf8(line).c_str(), stdout);
    }
    fflush(stdout);
    LogShutdown();
    return status.available ? 0 : 2;
  }
  if (!cli.searchRows.empty()) {
    LogInit(cli.app.logPath);
    AppSettings settings;
    SettingsStore::Load(&settings);
    const CliFilter filter = ResolveCliFilter(cli, settings);
    printf("file_search=%s filter=%s (诊断命令始终使用本地索引)\n",
           WideToUtf8(EffectiveFileSearch(cli, settings)).c_str(),
           WideToUtf8(FilterLabel(filter.set)).c_str());
    FileIndex index;
    if (cli.indexSizeMB > 0) index.SetMaxIndexBytes(cli.indexSizeMB * 1024ull * 1024ull);
    index.SetIndexDirectory(cli.app.indexDir);
    std::vector<std::wstring> roots = settings.fileRoots;
    if (!cli.app.fileRoot.empty()) roots = {cli.app.fileRoot};
    if (!roots.empty()) index.SetRoots(roots);
    index.LoadCachedSnapshot();
    const std::vector<AppEntry> apps = CollectAllEntries();
    const FilterGroup* group = ActiveFilterGroup(filter.set);
    const std::vector<FileHit> fileHits = index.Search(cli.searchRows, kMaxFileHits, group);
    const std::vector<ResultRow> rows =
        BuildMergedRows(apps, fileHits, nullptr, cli.searchRows, 40, false, group);
    printf("roots=%zu files=%zu apps=%zu rows=%zu index=%ls\n", index.roots().size(),
           index.size(), apps.size(), rows.size(), index.snapshotPath().c_str());
    for (const ResultRow& row : rows) {
      wchar_t line[1024];
      swprintf(line, ARRAYSIZE(line), L"tier=%u quality=%u score=%zu action=%ls %ls | %ls\n",
               row.tier, row.quality, row.score, RowActionName(row.action), row.title.c_str(),
               row.subtitle.c_str());
      fputs(WideToUtf8(line).c_str(), stdout);
    }
    fflush(stdout);
    LogShutdown();
    return 0;
  }
  if (!cli.searchFiles.empty()) {
    LogInit(cli.app.logPath);
    FileIndex index;
    if (cli.indexSizeMB > 0) index.SetMaxIndexBytes(cli.indexSizeMB * 1024ull * 1024ull);
    index.SetIndexDirectory(cli.app.indexDir);
    AppSettings settings;
    SettingsStore::Load(&settings);
    const CliFilter filter = ResolveCliFilter(cli, settings);
    printf("file_search=%s filter=%s (诊断命令始终使用本地索引)\n",
           WideToUtf8(EffectiveFileSearch(cli, settings)).c_str(),
           WideToUtf8(FilterLabel(filter.set)).c_str());
    std::vector<std::wstring> roots = settings.fileRoots;
    if (!cli.app.fileRoot.empty()) roots = {cli.app.fileRoot};
    if (!roots.empty()) index.SetRoots(roots);
    const bool loaded = index.LoadCachedSnapshot();
    printf("roots=%zu files=%zu snapshot=%d bytes=%llu index=%ls\n", index.roots().size(),
           index.size(), loaded ? 1 : 0, static_cast<unsigned long long>(index.snapshotBytes()),
           index.snapshotPath().c_str());
    LARGE_INTEGER frequency{};
    LARGE_INTEGER started{};
    LARGE_INTEGER finished{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&started);
    const std::vector<FileHit> hits =
        index.Search(cli.searchFiles, 20, ActiveFilterGroup(filter.set));
    QueryPerformanceCounter(&finished);
    const double elapsedMs = static_cast<double>(finished.QuadPart - started.QuadPart) * 1000.0 /
                             static_cast<double>(frequency.QuadPart);
    printf("search_ms=%.2f hits=%zu\n", elapsedMs, hits.size());
    for (const FileHit& hit : hits) {
      const std::string line = "q=" + std::to_string(hit.quality) + " " +
                               std::to_string(hit.score) + "  " + WideToUtf8(hit.path) + "\n";
      fputs(line.c_str(), stdout);
    }
    fflush(stdout);
    LogShutdown();
    return 0;
  }
  if (cli.benchSearch) {
    const size_t entries = std::clamp<size_t>(cli.benchEntries, 1000, 50000000);
    const int iterations = std::clamp(cli.benchIters, 1, 100);
    const int code = RunSearchBench(entries, iterations);
    return code;
  }
  if (cli.selfCheck) {
    const int code = RunSelfCheck();
    return code;
  }
  if (!cli.setAutostart.empty()) {
    const bool enabled = cli.setAutostart == L"1" || cli.setAutostart == L"on" ||
                         cli.setAutostart == L"true";
    std::wstring error;
    const bool ok = SetAutostart(enabled, &error);
    printf("autostart=%d ok=%d%s%s\n", IsAutostartEnabled() ? 1 : 0, ok ? 1 : 0,
           ok ? "" : " error=", ok ? "" : WideToUtf8(error).c_str());
    return ok ? 0 : 2;
  }
  if (!cli.openPath.empty()) {
    LogInit(cli.app.logPath);
    std::wstring error;
    const bool ok = OpenPath(cli.openPath, &error);
    const std::string line = std::string("open ") + (ok ? "ok" : "failed: ") +
                             (ok ? WideToUtf8(cli.openPath) : WideToUtf8(error)) + "\n";
    fputs(line.c_str(), stdout);
    LogShutdown();
    return ok ? 0 : 2;
  }

  if (!cli.shot.empty()) {
    exitCode = RunScreenshot(cli.app, cli.shot, cli.scale > 0.0f ? cli.scale : 1.0f);
  } else if (!cli.shotMatrix.empty()) {
    exitCode = RunScreenshotMatrix(cli.app, cli.shotMatrix);
  } else {
    exitCode = RunLauncher(cli.app);
  }
  return exitCode;
}
