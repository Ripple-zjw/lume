#pragma once

#include <string>

#include "core/log.h"
#include "ui/theme.h"

struct AppOptions {
  ThemeMode themeMode = ThemeMode::System;
  bool themeSpecified = false;
  std::wstring hotkeyOverride;
  std::wstring accent;  // 空 = 设计默认蓝；system = 跟随系统；RRGGBB = 指定
  bool accentSpecified = false;
  bool autostartLaunch = false;
  std::wstring query;
  std::wstring logPath;
  // 日志等级：--log-level=<error|warn|info|debug> / --debug / 环境变量 LUME_LOG_LEVEL 覆盖；
  // 都没有时用 settings.conf 里的 logLevel=（默认 info）。
  LogLevel logLevel = LogLevel::Info;
  bool logLevelSpecified = false;
  std::wstring fileRoot;  // 测试用：覆盖文件索引根目录
  bool showAtStart = false;
  int autoExitMs = 0;
  std::wstring capturePath;
  std::wstring keys;  // 逗号分隔的按键序列（up/down/enter/...），用于自动化验证
  std::wstring type;  // 依次投递的字符，用于验证输入
  std::wstring compose;  // 测试钩子：注入组字串，验证 IME 渲染
  int captureDelayMs = 450;
  int selected = 0;  // 截图用：预选中行
  // 测试钩子（1 起，0 = 关闭）：把鼠标消息投到某一行，验证悬停高亮与点击启动。
  int hoverRow = 0;
  int clickRow = 0;
  // 测试钩子：模拟一次托盘左键（两条 v4 通知），验证「只打开、不闪烁」。
  bool trayClickTest = false;
  bool noHotkey = false;
  bool noAnim = false;  // --no-anim：本次运行关掉唤出动画（回归截图 / 首帧性能测量）
  bool glass = false;
  bool openSettings = false;
  // 测试钩子：打开设置窗后按逗号分隔的控件 id 逐个投 WM_COMMAND（验证勾选框/应用按钮）。
  std::wstring settingsProbe;
  bool clearIndexOnStart = false;
  size_t indexSizeMB = 0;  // 0 = 使用设置里的索引大小上限
  std::wstring indexDir;   // 覆盖索引快照目录（测试用）
  // 覆盖文件搜索来源：local / everything（只影响本次运行，不写盘）
  std::wstring fileSearch;
  bool fileSearchSpecified = false;
  // 覆盖筛选组：--filter=<名称|序号|all|off>（只影响本次运行）
  std::wstring filterSpec;
  bool filterSpecified = false;
  std::wstring testCapture;
};

// 常驻启动器：单实例、热键、显示/隐藏、截图模式。返回进程退出码。
int RunLauncher(const AppOptions& options);
int RunScreenshot(const AppOptions& options, const std::wstring& path, float scale);
int RunScreenshotMatrix(const AppOptions& options, const std::wstring& directory);
