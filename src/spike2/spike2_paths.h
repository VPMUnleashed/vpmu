// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - files and folders on the host by UTF-8 paths, whatever letters are in their names

#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(_WIN32)
#include <filesystem>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace spike2_paths {

// fopen() with a UTF-8 path, on every host
inline std::FILE *open(const std::string &path, const char *mode)
{
#if defined(_WIN32)
	const std::wstring wide(mode, mode + std::strlen(mode));
	return _wfopen(std::filesystem::u8path(path).c_str(), wide.c_str());
#else
	return std::fopen(path.c_str(), mode);
#endif
}

// A path an environment variable names, as UTF-8 (on Windows getenv() has it in the process's code page); "" without one
inline std::string from_environment(const char *name)
{
#if defined(_WIN32)
	const std::wstring wide(name, name + std::strlen(name));
	std::wstring value(GetEnvironmentVariableW(wide.c_str(), nullptr, 0), L'\0'); // with its closing zero
	if (value.empty()) return {};
	value.resize(GetEnvironmentVariableW(wide.c_str(), value.data(), DWORD(value.size())));
	std::string utf8(value.size() * 3, '\0');
	utf8.resize(size_t(WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), utf8.data(), int(utf8.size()), nullptr, nullptr)));
	return utf8;
#else
	const char *value = std::getenv(name);
	return value ? value : "";
#endif
}

} // namespace spike2_paths
