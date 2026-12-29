#include "core/text_store.h"

#include <windows.h>

bool ReplaceTextFile(const std::wstring& path, const std::string& data) {
  if (data.size() > MAXDWORD) return false;
  const auto temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                    std::to_wstring(GetCurrentThreadId()) + L".tmp";
  HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr)
                  && written == data.size() && FlushFileBuffers(file);
  CloseHandle(file);
  if (ok && MoveFileExW(temp.c_str(), path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
  const auto error = GetLastError();
  DeleteFileW(temp.c_str());
  SetLastError(error);
  return false;
}
