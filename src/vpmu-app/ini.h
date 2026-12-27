// license:BSD-3-Clause

// VPMU app: VPinballX.ini, read and changed as the installers change it (installer/windows/VPMU.iss, TurnOnVpmu):
// one key at a time, everything else in the file as it was, its bytes, line ends and text encoding (UTF-8, with a
// byte order mark or not).
#pragma once

#include "common.h"

struct IniFile
{
   std::string bom;                 // the UTF-8 byte order mark, if the file starts with one
   std::string nl;                  // "\r\n" if the file has one, else "\n"
   bool ends_with_nl = false;
   std::vector<std::string> lines;

   // false if the text is not UTF-8 (the installers leave such a file alone too)
   bool parse(const std::string& bytes);
   std::string text() const;

   // A key's value in a section (letter case ignored, spaces trimmed), empty if not there
   std::string get(std::string_view section, std::string_view key) const;
   bool has_section(std::string_view section) const;
   // Sets key = value in the section (made at the end if missing); only_if_empty leaves a value already set.
   // True if it changed anything
   bool set(std::string_view section, std::string_view key, std::string_view value, bool only_if_empty);
};

// Reads VPinballX.ini; false (and why) if it can not be read or is not UTF-8
bool read_ini(const fs::path& path, IniFile& ini, std::string& why);
// Writes it back, after keeping a copy of the file as it was (<ini>.before-vpmu-<date>-<time>, as the setup does)
bool write_ini(const fs::path& path, const IniFile& ini, std::string& why);

// The setup's change: [Plugin.VPMU] Enable = 1, and PinMAMEPath as VPX's PinMAME has it when VPMU has none.
// changed: whether the file needed it
bool turn_on_vpmu(const fs::path& path, bool& changed, std::string& why);
// [Plugin.VPMU] PinMAMEPath = a folder
bool set_pinmame_path(const fs::path& path, const std::string& folder, bool& changed, std::string& why);
// [Plugin.VPMU] PinMAMEPath = VPX's PinMAME's
bool copy_pinmame_path(const fs::path& path, bool& changed, std::string& why);
