// license:BSD-3-Clause

#include "ini.h"

#include <chrono>
#include <ctime>

namespace
{

// Strict UTF-8 (no overlong forms, no surrogates, nothing past U+10FFFF): what decodes and encodes back unchanged
bool valid_utf8(std::string_view s)
{
   size_t i = 0;
   while (i < s.size())
   {
      const unsigned char c = static_cast<unsigned char>(s[i]);
      if (c < 0x80)
      {
         i++;
         continue;
      }
      int n;
      unsigned lo = 0x80, hi = 0xBF; // the allowed range of the second byte
      if (c >= 0xC2 && c <= 0xDF)
         n = 1;
      else if (c >= 0xE0 && c <= 0xEF)
      {
         n = 2;
         if (c == 0xE0)
            lo = 0xA0;
         else if (c == 0xED)
            hi = 0x9F;
      }
      else if (c >= 0xF0 && c <= 0xF4)
      {
         n = 3;
         if (c == 0xF0)
            lo = 0x90;
         else if (c == 0xF4)
            hi = 0x8F;
      }
      else
         return false;
      if (i + n >= s.size())
         return false;
      for (int k = 1; k <= n; k++)
      {
         const unsigned char b = static_cast<unsigned char>(s[i + k]);
         if (k == 1 ? (b < lo || b > hi) : (b < 0x80 || b > 0xBF))
            return false;
      }
      i += n + 1;
   }
   return true;
}

// Pascal's TStringList.Text: lines end with CR LF, LF or CR; a last line ending adds no empty line
std::vector<std::string> split_lines(std::string_view t)
{
   std::vector<std::string> out;
   size_t start = 0;
   for (size_t i = 0; i < t.size(); i++)
   {
      if (t[i] != '\r' && t[i] != '\n')
         continue;
      out.emplace_back(t.substr(start, i - start));
      if (t[i] == '\r' && i + 1 < t.size() && t[i + 1] == '\n')
         i++;
      start = i + 1;
   }
   if (start < t.size())
      out.emplace_back(t.substr(start));
   return out;
}

// [name] line: true and the name (trimmed); Pascal's IniSectionLine
bool section_line(const std::string& line, std::string& name)
{
   const std::string l = trim(line);
   if (l.size() < 2 || l[0] != '[')
      return false;
   const size_t p = l.find(']');
   name = (p != std::string::npos && p > 1) ? trim(l.substr(1, p - 1)) : std::string();
   return true;
}

// Index of a section's header, -1 if none; end: the next section's header (or the line count)
int find_section(const std::vector<std::string>& lines, std::string_view section, int& end)
{
   int found = -1;
   end = static_cast<int>(lines.size());
   for (int i = 0; i < static_cast<int>(lines.size()); i++)
   {
      std::string name;
      if (!section_line(lines[i], name))
         continue;
      if (found >= 0)
      {
         end = i;
         return found;
      }
      if (iequals(name, section))
         found = i;
   }
   return found;
}

int find_key(const std::vector<std::string>& lines, int start, int end, std::string_view key)
{
   for (int i = start + 1; i < end; i++)
   {
      const std::string l = trim(lines[i]);
      const size_t p = l.find('=');
      if (p != std::string::npos && p > 0 && l[0] != ';' && l[0] != '#' && iequals(trim(l.substr(0, p)), key))
         return i;
   }
   return -1;
}

std::string line_value(const std::string& line)
{
   const size_t p = line.find('=');
   return p == std::string::npos ? trim(line) : trim(line.substr(p + 1));
}

std::string stamp()
{
   const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
   std::tm tm {};
#ifdef _WIN32
   localtime_s(&tm, &t);
#else
   localtime_r(&t, &tm);
#endif
   char buf[32];
   std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tm);
   return buf;
}

} // namespace

bool IniFile::parse(const std::string& bytes)
{
   std::string_view t = bytes;
   if (!valid_utf8(t))
      return false;
   bom.clear();
   if (t.size() >= 3 && t.substr(0, 3) == "\xEF\xBB\xBF")
   {
      bom = "\xEF\xBB\xBF";
      t.remove_prefix(3);
   }
   nl = t.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
   ends_with_nl = !t.empty() && t.back() == '\n';
   lines = split_lines(t);
   return true;
}

std::string IniFile::text() const
{
   std::string t = bom;
   for (size_t i = 0; i < lines.size(); i++)
   {
      if (i > 0)
         t += nl;
      t += lines[i];
   }
   if (ends_with_nl)
      t += nl;
   return t;
}

std::string IniFile::get(std::string_view section, std::string_view key) const
{
   int end = 0;
   const int s = find_section(lines, section, end);
   if (s < 0)
      return {};
   const int k = find_key(lines, s, end, key);
   return k < 0 ? std::string() : line_value(lines[k]);
}

bool IniFile::has_section(std::string_view section) const
{
   int end = 0;
   return find_section(lines, section, end) >= 0;
}

bool IniFile::set(std::string_view section, std::string_view key, std::string_view value, bool only_if_empty)
{
   int end = 0;
   const int s = find_section(lines, section, end);
   const std::string entry = std::string(key) + " = " + std::string(value);
   if (s < 0)
   {
      if (!lines.empty() && !trim(lines.back()).empty())
         lines.emplace_back();
      lines.push_back("[" + std::string(section) + "]");
      lines.push_back(entry);
      return true;
   }
   const int k = find_key(lines, s, end, key);
   if (k >= 0)
   {
      const std::string current = line_value(lines[k]);
      if ((only_if_empty && !current.empty()) || current == value)
         return false;
      lines[k] = entry;
      return true;
   }
   int last = s;
   for (int i = s + 1; i < end; i++)
      if (!trim(lines[i]).empty())
         last = i;
   lines.insert(lines.begin() + last + 1, entry);
   return true;
}

bool read_ini(const fs::path& path, IniFile& ini, std::string& why)
{
   std::string bytes;
   if (!read_file(path, bytes))
   {
      why = "it can not be read";
      return false;
   }
   if (!ini.parse(bytes))
   {
      why = "it is not UTF-8 text";
      return false;
   }
   return true;
}

bool write_ini(const fs::path& path, const IniFile& ini, std::string& why)
{
   std::error_code ec;
   fs::path copy = path;
   copy += ".before-vpmu-" + stamp();
   if (!fs::copy_file(path, copy, fs::copy_options::overwrite_existing, ec))
   {
      why = "its copy " + u8(copy) + " could not be made";
      return false;
   }
   if (!write_file(path, ini.text()))
   {
      why = "it can not be written";
      return false;
   }
   return true;
}

bool turn_on_vpmu(const fs::path& path, bool& changed, std::string& why)
{
   IniFile ini;
   if (!read_ini(path, ini, why))
      return false;
   changed = ini.set("Plugin.VPMU", "Enable", "1", false);
   const std::string pm = ini.get("Plugin.PinMAME", "PinMAMEPath");
   if (!pm.empty() && ini.set("Plugin.VPMU", "PinMAMEPath", pm, true))
      changed = true;
   return !changed || write_ini(path, ini, why);
}

bool set_pinmame_path(const fs::path& path, const std::string& folder, bool& changed, std::string& why)
{
   IniFile ini;
   if (!read_ini(path, ini, why))
      return false;
   changed = ini.set("Plugin.VPMU", "PinMAMEPath", folder, false);
   return !changed || write_ini(path, ini, why);
}

bool copy_pinmame_path(const fs::path& path, bool& changed, std::string& why)
{
   IniFile ini;
   if (!read_ini(path, ini, why))
      return false;
   const std::string pm = ini.get("Plugin.PinMAME", "PinMAMEPath");
   changed = !pm.empty() && ini.set("Plugin.VPMU", "PinMAMEPath", pm, false);
   return !changed || write_ini(path, ini, why);
}
