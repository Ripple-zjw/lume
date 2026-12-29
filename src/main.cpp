#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <string>
#include "cli/commands.h"
#include "platform/system.h"

// 正式版是 GUI 子系统：双击不出现黑色控制台窗口；
// 从命令行/重定向运行时复用继承的 stdout，或附加父控制台，保证 CLI 输出可见。
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return 1;
  bool attached = false;
  bool configured = false;
  HANDLE inherited = GetStdHandle(STD_OUTPUT_HANDLE);
  if (inherited && inherited != INVALID_HANDLE_VALUE) {
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(inherited), _O_WRONLY | _O_TEXT);
    if (fd != -1) {
      _dup2(fd, _fileno(stdout));
      _close(fd);
      configured = true;
    }
  }
  if (!configured && AttachConsole(ATTACH_PARENT_PROCESS)) {
    attached = true;
    freopen("CONOUT$", "w", stdout);
    freopen("CONOUT$", "w", stderr);
    SetConsoleOutputCP(CP_UTF8);
  }
  EnablePerMonitorDpi();
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const int code = RunMain(argc, argv);
  if (SUCCEEDED(com)) CoUninitialize();
  LocalFree(argv);
  if (attached) FreeConsole();
  return code;
}
