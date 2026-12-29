#pragma once

#include <string>

bool SetAutostart(bool enabled, std::wstring* error);
bool IsAutostartEnabled();

// Validate the same registry codec without rewriting the live Run entry.
bool CheckAutostartStorage();
