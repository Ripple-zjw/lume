#pragma once
#include <string>

// Replace only after the complete UTF-8 payload is safely written.
bool ReplaceTextFile(const std::wstring& path, const std::string& data);
