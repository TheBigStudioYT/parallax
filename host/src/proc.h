// Small Windows helpers shared by the parts of Parallax that run Android's tools.
#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

namespace sys {

std::wstring widen(const std::string& s);
std::wstring quote(const std::wstring& s);
std::wstring trim(const std::wstring& s);
std::vector<std::wstring> lines(const std::wstring& s);  // non-empty, trimmed
bool startsWith(const std::wstring& s, const std::wstring& prefix);

// Runs a command line without a console window and collects what it prints (stdout and
// stderr). `tick` (optional) is called about 5 times a second while it runs. Returns
// false if it couldn't start or ran past the timeout (it is then killed).
bool run(const std::wstring& cmdline, std::wstring& output, DWORD timeoutMs = 60000,
         const std::function<void()>& tick = nullptr, DWORD* exitCode = nullptr);

std::wstring env(const wchar_t* name);
bool fileExists(const std::wstring& path);
unsigned long long fileSize(const std::wstring& path);
unsigned long long folderSize(const std::wstring& path);

} // namespace sys
