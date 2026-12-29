#pragma once
#include "search/file_index.h"

#include <psapi.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <iterator>
#include <string_view>
#include <tuple>

#include "core/log.h"
#include "search/app_entry.h"
#include "search/file_score.h"

namespace index_detail {
constexpr size_t kHardMaxEntries = 50000000;
constexpr char kMagic[4] = {'E', 'T', 'F', '4'};
constexpr uint32_t kSnapshotVersion = 4;

inline std::wstring ToLower(std::wstring text) {
  for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch)));
  return text;
}

inline uint64_t Fnv1a(std::wstring_view text) {
  uint64_t hash = 1469598103934665603ull;
  for (wchar_t ch : text) {
    hash ^= static_cast<uint64_t>(ch);
    hash *= 1099511628211ull;
  }
  return hash;
}

inline std::wstring GetEnv(const wchar_t* name) {
  wchar_t buffer[MAX_PATH * 2] = {};
  const DWORD length = GetEnvironmentVariableW(name, buffer, ARRAYSIZE(buffer));
  return (length > 0 && length < ARRAYSIZE(buffer)) ? std::wstring(buffer, length) : std::wstring();
}

inline std::wstring ExpandEnv(const std::wstring& value) {
  wchar_t buffer[MAX_PATH * 4] = {};
  const DWORD length = ExpandEnvironmentStringsW(value.c_str(), buffer, ARRAYSIZE(buffer));
  return (length > 0 && length < ARRAYSIZE(buffer)) ? std::wstring(buffer, length - 1) : value;
}

inline bool FileExists(const std::wstring& path) {
  return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

inline std::wstring ExeDirectory() {
  wchar_t path[MAX_PATH] = {};
  if (GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)) == 0) return L".";
  std::wstring dir(path);
  const size_t slash = dir.find_last_of(L"\\/");
  if (slash != std::wstring::npos) dir.resize(slash);
  return dir;
}

inline bool ShouldSkipDirectory(const std::wstring& name) {
  static const wchar_t* kSkip[] = {L"$RECYCLE.BIN", L"System Volume Information", L".git",
                                   L".svn",        L".hg",                      L"node_modules"};
  for (const wchar_t* skip : kSkip) {
    if (_wcsicmp(name.c_str(), skip) == 0) return true;
  }
  return false;
}

inline bool EndsWith(const std::wstring& text, const wchar_t* suffix) {
  const size_t length = wcslen(suffix);
  return text.size() >= length && text.compare(text.size() - length, length, suffix) == 0;
}

// 快照/日志/图标本身在索引根内时，避免写文件触发 watcher 再触发重建的死循环。
inline bool ShouldIgnoreSnapshotName(const std::wstring& fullPath) {
  const std::wstring lower = ToLower(fullPath);
  if (EndsWith(lower, L"\\files.idx") || EndsWith(lower, L"\\files.idx.tmp") ||
      EndsWith(lower, L"\\apps.idx") || EndsWith(lower, L"\\usage.conf") ||
      EndsWith(lower, L"\\settings.conf")) {
    return true;
  }
  // 日志默认落在 exe 同目录（常驻进程每写一行都会改 mtime），轮转出的 .1 也一并忽略。
  if (EndsWith(lower, L"\\lume.log") || EndsWith(lower, L"\\lume.log.1") ||
      EndsWith(lower, L"\\etools.log")) {
    return true;
  }
  if (lower.find(L"\\lume\\logs\\") != std::wstring::npos ||
      lower.find(L"\\lume\\icons\\") != std::wstring::npos ||
      lower.find(L"\\etools\\logs\\") != std::wstring::npos ||
      lower.find(L"\\etools\\icons\\") != std::wstring::npos ||
      lower.find(L"\\build\\icons\\") != std::wstring::npos) {
    return true;
  }
  return false;
}

// path 是否位于 directory 之下（大小写不敏感，要求分隔符边界）。
inline bool IsUnderDirectory(const std::wstring& path, const std::wstring& directory) {
  if (path.empty() || directory.empty() || path.size() <= directory.size()) return false;
  if (_wcsnicmp(path.c_str(), directory.c_str(), directory.size()) != 0) return false;
  const wchar_t next = path[directory.size()];
  return next == L'\\' || next == L'/';
}

// 去掉首尾空白与末尾路径分隔符，方便比较/拼接。
inline std::wstring TrimDirectory(std::wstring value) {
  const size_t first = value.find_first_not_of(L" \t\r\n");
  if (first == std::wstring::npos) return {};
  const size_t last = value.find_last_not_of(L" \t\r\n");
  value = value.substr(first, last - first + 1);
  while (value.size() > 1 && (value.back() == L'\\' || value.back() == L'/')) value.pop_back();
  return value;
}

inline uint64_t NameMask(std::wstring_view name) {
  uint64_t mask = 0;
  for (wchar_t ch : name) {
    if (ch >= L'a' && ch <= L'z') {
      mask |= 1ull << (ch - L'a');
    } else if (ch >= L'0' && ch <= L'9') {
      mask |= 1ull << (26 + (ch - L'0'));
    }
  }
  return mask;
}

inline uint32_t AppendChars(std::vector<wchar_t>* arena, std::wstring_view text) {
  const uint32_t offset = static_cast<uint32_t>(arena->size());
  arena->insert(arena->end(), text.begin(), text.end());
  return offset;
}

// 与快照序列化一致：4 字节长度 + UTF-16 路径 + 1 字节 isDirectory。
inline uint64_t SerializedEntryBytes(const std::wstring& path) {
  return 4 + static_cast<uint64_t>(path.size()) * sizeof(wchar_t) + 1;
}

}  // namespace index_detail
