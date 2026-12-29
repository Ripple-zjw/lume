#include "cli/commands.h"
#include "app/version.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
void PrintUsage() {
  printf("%ls %ls\n", kAppName, kAppVersion);
  fputs(
      "\n"
      "Usage:\n"
      "  Lume.exe                       Run in resident mode (hotkey toggles)\n"
      "  Lume.exe --show                Start visible (auto-hide on focus loss)\n"
      "  Lume.exe --ms=1500             Auto exit after N milliseconds\n"
      "  Lume.exe --capture=out.png     Show, capture composited window, exit\n"
      "  Lume.exe --shot=out.png        Offscreen render with simulated wallpaper\n"
      "  Lume.exe --shot-matrix=dir     Render 3 DPIs x 2 themes baselines into dir\n"
      "\n"
      "Options:\n"
      "  --theme=dark|light|system        Theme (default: system)\n"
      "  --accent=system|#RRGGBB          Accent color (default: design blue #6EA8FF)\n"
      "  --log=<path>                     Write log to this file instead of <exe dir>\\Lume.log\n"
      "  --log-level=error|warn|info|debug  Log verbosity (default: info; debug = dev details)\n"
      "  --debug                          Shorthand for --log-level=debug\n"
      "  --query=<text>                   Prefill query text\n"
      "  --scale=<factor>                 Screenshot scale (default 1.0)\n"
      "  --glass                          Lower panel opacity for backdrop inspection\n"
      "  --type=<text>                    Inject characters after showing (input test)\n"
      "  --keys=up,down,enter             Inject key sequence after showing\n"
      "  --hover-row=<n>                  Inject a mouse move over row n (1-based)\n"
      "  --click-row=<n>                  Click row n with a synthetic mouse message\n"
      "  --tray-click                     Simulate a tray left-click (two v4 notifications)\n"
      "  --compose=<text>                 Inject IME composition string (render test)\n"
      "  --capture-ms=<n>                 Capture delay in ms (default 450, use 30 for fade)\n"
      "  --list-apps                      Print the collected app index and exit\n"
      "  --list-settings                  Print the ms-settings page catalog (title, uri, keywords)\n"
      "  --list-files                     Rebuild the file index, print stats and sample paths\n"
      "  --file-stats                     Rebuild the file index and print stats only\n"
      "  --index-size-mb=<n>              Override max index file size in MB (64–262144)\n"
      "  --index-dir=<dir>                Override the index snapshot directory\n"
      "  --search-files=<query>           Search the file index and print top results with scores\n"
      "  --search-rows=<query>            Print merged app/file rows with tier, quality, action\n"
      "  --file-search=local|everything   File search source (default: local index)\n"
      "  --filter=<name|index|all|off>    Select a filter group chip (1 = all)\n"
      "  --list-filters                   Print the filter groups and exit\n"
      "  --bench-search[=<n>]             Synthesize N in-memory entries and time real searches\n"
      "  --bench-iters=<n>                Iterations per bench case (default 5)\n"
      "  --everything-check[=<query>]     Probe Everything, run one query, print hits and merged rows\n"
      "  --search-live=<query>            Rebuild index now and search it (diagnostics)\n"
      "  --open=<path|uri>                Verify opening a file, path or protocol URI (ms-settings:...)\n"
      "  --set-autostart=1|0              Enable/disable autostart and print state\n"
      "  --hotkey=<combo>                 Override hotkey for this run (e.g. Ctrl+Alt+K)\n"
      "  --settings                       Open the settings window at startup\n"
      "  --settings-probe=id[,id...]      Open settings, post WM_COMMAND for each control id\n"
      "  --version                        Print version and exit\n"
      "  --clear-index                    Delete snapshots and rebuild at startup\n"
      "  --self-check                     Check hotkey/tray/autostart/file-open and print PASS/FAIL\n"
      "  --file-root=<dir>                Override file index roots (testing)\n"
      "  --no-hotkey                      Do not register global hotkey\n"
      "  --no-anim                        Disable the show animation for this run\n",
      stdout);
}

bool StartsWith(const std::wstring& text, const wchar_t* prefix) {
  return text.rfind(prefix, 0) == 0;
}

std::wstring ValueAfter(const std::wstring& arg, const wchar_t* prefix) {
  return arg.substr(wcslen(prefix));
}

}  // namespace

CliOptions ParseOptions(int argc, wchar_t** argv) {
  CliOptions cli;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (StartsWith(arg, L"--shot=")) {
      cli.shot = ValueAfter(arg, L"--shot=");
    } else if (StartsWith(arg, L"--shot-matrix=")) {
      cli.shotMatrix = ValueAfter(arg, L"--shot-matrix=");
    } else if (StartsWith(arg, L"--capture=")) {
      cli.app.capturePath = ValueAfter(arg, L"--capture=");
    } else if (StartsWith(arg, L"--query=")) {
      cli.app.query = ValueAfter(arg, L"--query=");
    } else if (StartsWith(arg, L"--theme=")) {
      cli.app.themeMode = ParseThemeMode(ValueAfter(arg, L"--theme="));
      cli.app.themeSpecified = true;
    } else if (StartsWith(arg, L"--accent=")) {
      cli.app.accent = ValueAfter(arg, L"--accent=");
      cli.app.accentSpecified = true;
    } else if (StartsWith(arg, L"--hotkey=")) {
      cli.app.hotkeyOverride = ValueAfter(arg, L"--hotkey=");
    } else if (arg == L"--autostart") {
      cli.app.autostartLaunch = true;
    } else if (StartsWith(arg, L"--log=")) {
      cli.app.logPath = ValueAfter(arg, L"--log=");
    } else if (StartsWith(arg, L"--log-level=")) {
      LogLevel level = LogLevel::Info;
      const std::wstring value = ValueAfter(arg, L"--log-level=");
      if (ParseLogLevel(value, &level)) {
        cli.app.logLevel = level;
        cli.app.logLevelSpecified = true;
      } else {
        wprintf(L"--log-level=%ls 无法识别（可选 error/warn/info/debug），沿用 info\n", value.c_str());
      }
    } else if (arg == L"--debug") {
      cli.app.logLevel = LogLevel::Debug;
      cli.app.logLevelSpecified = true;
    } else if (StartsWith(arg, L"--file-root=")) {
      cli.app.fileRoot = ValueAfter(arg, L"--file-root=");
    } else if (StartsWith(arg, L"--open=")) {
      cli.openPath = ValueAfter(arg, L"--open=");
    } else if (StartsWith(arg, L"--set-autostart=")) {
      cli.setAutostart = ValueAfter(arg, L"--set-autostart=");
    } else if (arg == L"--settings") {
      cli.app.openSettings = true;
    } else if (arg == L"--clear-index") {
      cli.app.clearIndexOnStart = true;
    } else if (StartsWith(arg, L"--test-capture=")) {
      cli.app.testCapture = ValueAfter(arg, L"--test-capture=");
      cli.app.openSettings = true;
    } else if (StartsWith(arg, L"--settings-probe=")) {
      cli.app.settingsProbe = ValueAfter(arg, L"--settings-probe=");
      cli.app.openSettings = true;
    } else if (StartsWith(arg, L"--search-files=")) {
      cli.searchFiles = ValueAfter(arg, L"--search-files=");
    } else if (StartsWith(arg, L"--search-rows=")) {
      cli.searchRows = ValueAfter(arg, L"--search-rows=");
    } else if (arg == L"--everything-check") {
      cli.everythingCheck = true;
    } else if (StartsWith(arg, L"--everything-check=")) {
      cli.everythingCheck = true;
      cli.everythingQuery = ValueAfter(arg, L"--everything-check=");
    } else if (StartsWith(arg, L"--file-search=")) {
      cli.app.fileSearch = ValueAfter(arg, L"--file-search=");
      cli.app.fileSearchSpecified = true;
    } else if (StartsWith(arg, L"--filter=")) {
      cli.filterSpec = ValueAfter(arg, L"--filter=");
      cli.app.filterSpec = cli.filterSpec;
      cli.app.filterSpecified = true;
    } else if (arg == L"--list-filters") {
      cli.listFilters = true;
    } else if (arg == L"--bench-search") {
      cli.benchSearch = true;
    } else if (StartsWith(arg, L"--bench-search=")) {
      cli.benchSearch = true;
      cli.benchEntries = static_cast<size_t>(
          _wcstoui64(ValueAfter(arg, L"--bench-search=").c_str(), nullptr, 10));
    } else if (StartsWith(arg, L"--bench-iters=")) {
      cli.benchIters = static_cast<int>(
          wcstol(ValueAfter(arg, L"--bench-iters=").c_str(), nullptr, 10));
    } else if (StartsWith(arg, L"--search-live=")) {
      cli.searchLive = ValueAfter(arg, L"--search-live=");
    } else if (StartsWith(arg, L"--index-size-mb=")) {
      cli.indexSizeMB = static_cast<size_t>(_wcstoui64(
          ValueAfter(arg, L"--index-size-mb=").c_str(), nullptr, 10));
      cli.app.indexSizeMB = cli.indexSizeMB;
    } else if (StartsWith(arg, L"--index-dir=")) {
      cli.app.indexDir = ValueAfter(arg, L"--index-dir=");
    } else if (arg == L"--self-check") {
      cli.selfCheck = true;
    } else if (StartsWith(arg, L"--scale=")) {
      cli.scale = static_cast<float>(wcstod(ValueAfter(arg, L"--scale=").c_str(), nullptr));
      if (cli.scale < 0.5f || cli.scale > 4.0f) cli.scale = 0.0f;
    } else if (StartsWith(arg, L"--ms=")) {
      cli.app.autoExitMs = static_cast<int>(wcstol(ValueAfter(arg, L"--ms=").c_str(), nullptr, 10));
    } else if (arg == L"--show") {
      cli.app.showAtStart = true;
    } else if (arg == L"--glass") {
      cli.app.glass = true;
    } else if (StartsWith(arg, L"--type=")) {
      cli.app.type = ValueAfter(arg, L"--type=");
    } else if (StartsWith(arg, L"--keys=")) {
      cli.app.keys = ValueAfter(arg, L"--keys=");
    } else if (StartsWith(arg, L"--compose=")) {
      cli.app.compose = ValueAfter(arg, L"--compose=");
    } else if (StartsWith(arg, L"--capture-ms=")) {
      cli.app.captureDelayMs = static_cast<int>(wcstol(ValueAfter(arg, L"--capture-ms=").c_str(),
                                                       nullptr, 10));
    } else if (StartsWith(arg, L"--selected=")) {
      cli.app.selected =
          static_cast<int>(wcstol(ValueAfter(arg, L"--selected=").c_str(), nullptr, 10));
    } else if (StartsWith(arg, L"--hover-row=")) {
      cli.app.hoverRow =
          static_cast<int>(wcstol(ValueAfter(arg, L"--hover-row=").c_str(), nullptr, 10));
    } else if (StartsWith(arg, L"--click-row=")) {
      cli.app.clickRow =
          static_cast<int>(wcstol(ValueAfter(arg, L"--click-row=").c_str(), nullptr, 10));
    } else if (arg == L"--tray-click") {
      cli.app.trayClickTest = true;
    } else if (arg == L"--no-hotkey") {
      cli.app.noHotkey = true;
    } else if (arg == L"--no-anim") {
      cli.app.noAnim = true;
    } else if (arg == L"--list-apps") {
      cli.listApps = true;
    } else if (arg == L"--list-settings") {
      cli.listSettings = true;
    } else if (arg == L"--list-files") {
      cli.listFiles = true;
    } else if (arg == L"--file-stats") {
      cli.fileStats = true;
    } else if (arg == L"--help" || arg == L"-h") {
      PrintUsage();
      exit(0);
    } else if (arg == L"--version" || arg == L"-v") {
      printf("%ls %ls\n", kAppName, kAppVersion);
      exit(0);
    } else {
      wprintf(L"未知参数: %ls\n", arg.c_str());
      PrintUsage();
      exit(2);
    }
  }
  // 命令行没指定时看环境变量：LUME_LOG_LEVEL=debug Lume.exe ...
  if (!cli.app.logLevelSpecified) {
    wchar_t buffer[64] = {};
    const DWORD length = GetEnvironmentVariableW(L"LUME_LOG_LEVEL", buffer, ARRAYSIZE(buffer));
    LogLevel level = LogLevel::Info;
    if (length > 0 && length < ARRAYSIZE(buffer) && ParseLogLevel(buffer, &level)) {
      cli.app.logLevel = level;
      cli.app.logLevelSpecified = true;
    }
  }
  return cli;
}
