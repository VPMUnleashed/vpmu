// license:BSD-3-Clause

// VPMU app: small helpers every part uses. Strings are UTF-8 everywhere; paths are std::filesystem::path and go
// to and from UTF-8 only through u8() and path_u8() (on Windows, path::string() would use the ANSI code page).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

#ifndef VPMU_VERSION
#define VPMU_VERSION "0.0.0"
#endif

std::string u8(const fs::path& p);
fs::path path_u8(std::string_view s);

std::string lower(std::string s);                       // ASCII only, as VPX and the installers compare
bool iequals(std::string_view a, std::string_view b);   // ASCII case-insensitive
std::string trim(std::string_view s);                   // drops characters up to ' ' at both ends (Pascal's Trim)
bool starts_with_i(std::string_view s, std::string_view prefix);
std::vector<std::string> split(std::string_view s, char sep);
// A command line's arguments: spaces separate them, double quotes keep spaces in one (and are dropped), as Windows'
// C runtime splits one (its rules for backslashes before a quote included); posix: a backslash in quotes keeps the
// next character, as a .desktop entry's Exec has it
std::vector<std::string> split_command_line(std::string_view line);

bool read_file(const fs::path& p, std::string& data);
bool write_file(const fs::path& p, std::string_view data);  // in place (the file keeps its owner and permissions)
bool exists(const fs::path& p);
bool is_dir(const fs::path& p);
bool is_file(const fs::path& p);

// The folder's entries (files or folders), sorted by name, letter case ignored: the order Windows lists them in,
// which VPX meets plugins in
std::vector<fs::path> list_dir(const fs::path& dir, bool folders);
// A file in a folder by name, letter case ignored as VPX looks; empty if none
fs::path find_ci(const fs::path& dir, std::string_view name);
// The same for a folder in it
fs::path find_ci_dir(const fs::path& dir, std::string_view name);

// "1.2.10" > "1.2.9"; non-numbers compare as 0
int compare_versions(std::string_view a, std::string_view b);

// A value from an INI-style file (plugin.cfg): section and key letter case ignored, quotes and spaces trimmed
std::string cfg_value(const fs::path& file, std::string_view section, std::string_view key);
