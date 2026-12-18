// license:BSD-3-Clause

#include "common.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <system_error>

std::string u8(const fs::path& p)
{
   const std::u8string s = p.u8string();
   return std::string(s.begin(), s.end());
}

fs::path path_u8(std::string_view s)
{
   return fs::path(std::u8string(s.begin(), s.end()));
}

std::string lower(std::string s)
{
   for (char& c : s)
      if (c >= 'A' && c <= 'Z')
         c = static_cast<char>(c - 'A' + 'a');
   return s;
}

bool iequals(std::string_view a, std::string_view b)
{
   if (a.size() != b.size())
      return false;
   for (size_t i = 0; i < a.size(); i++)
   {
      char x = a[i], y = b[i];
      if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
      if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
      if (x != y)
         return false;
   }
   return true;
}

std::string trim(std::string_view s)
{
   size_t a = 0, b = s.size();
   while (a < b && static_cast<unsigned char>(s[a]) <= ' ')
      a++;
   while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ')
      b--;
   return std::string(s.substr(a, b - a));
}

bool starts_with_i(std::string_view s, std::string_view prefix)
{
   return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

std::vector<std::string> split(std::string_view s, char sep)
{
   std::vector<std::string> out;
   size_t start = 0;
   for (;;)
   {
      const size_t p = s.find(sep, start);
      out.emplace_back(s.substr(start, p == std::string_view::npos ? std::string_view::npos : p - start));
      if (p == std::string_view::npos)
         return out;
      start = p + 1;
   }
}

std::vector<std::string> split_command_line(std::string_view line)
{
   std::vector<std::string> out;
   std::string arg;
   bool in_arg = false, quoted = false;
   for (size_t i = 0; i < line.size(); i++)
   {
      const char c = line[i];
      if ((c == ' ' || c == '\t' || c == '\r' || c == '\n') && !quoted)
      {
         if (in_arg)
            out.push_back(arg);
         arg.clear();
         in_arg = false;
         continue;
      }
      in_arg = true;
#ifdef _WIN32
      if (c == '\\')
      {
         // backslashes before a quote: each pair is one, and an odd one makes the quote a character
         size_t n = 0;
         while (i < line.size() && line[i] == '\\')
         {
            n++;
            i++;
         }
         if (i < line.size() && line[i] == '"')
         {
            arg.append(n / 2, '\\');
            if (n % 2)
               arg += '"';
            else
               quoted = !quoted;
         }
         else
         {
            arg.append(n, '\\');
            i--;
         }
         continue;
      }
      if (c == '"')
      {
         if (quoted && i + 1 < line.size() && line[i + 1] == '"')   // "" in quotes: a quote character
         {
            arg += '"';
            i++;
         }
         else
            quoted = !quoted;
         continue;
      }
#else
      if (c == '\\' && quoted && i + 1 < line.size())
      {
         arg += line[++i];
         continue;
      }
      if (c == '"')
      {
         quoted = !quoted;
         continue;
      }
#endif
      arg += c;
   }
   if (in_arg)
      out.push_back(arg);
   return out;
}

bool read_file(const fs::path& p, std::string& data)
{
   std::ifstream f(p, std::ios::binary);
   if (!f)
      return false;
   data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
   return !f.bad();
}

bool write_file(const fs::path& p, std::string_view data)
{
   std::ofstream f(p, std::ios::binary | std::ios::trunc);
   if (!f)
      return false;
   f.write(data.data(), static_cast<std::streamsize>(data.size()));
   f.close();
   return !f.fail();
}

bool exists(const fs::path& p)
{
   std::error_code ec;
   return !p.empty() && fs::exists(p, ec);
}

bool is_dir(const fs::path& p)
{
   std::error_code ec;
   return !p.empty() && fs::is_directory(p, ec);
}

bool is_file(const fs::path& p)
{
   std::error_code ec;
   return !p.empty() && fs::is_regular_file(p, ec);
}

std::vector<fs::path> list_dir(const fs::path& dir, bool folders)
{
   std::vector<fs::path> out;
   std::error_code ec;
   if (dir.empty() || !fs::is_directory(dir, ec))
      return out;
   for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
   {
      std::error_code ec2;
      const bool d = it->is_directory(ec2);
      if (d == folders && (folders || it->is_regular_file(ec2)))
         out.push_back(it->path());
   }
   std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) {
      return lower(u8(a.filename())) < lower(u8(b.filename()));
   });
   return out;
}

fs::path find_ci(const fs::path& dir, std::string_view name)
{
   for (const fs::path& f : list_dir(dir, false))
      if (iequals(u8(f.filename()), name))
         return f;
   return {};
}

fs::path find_ci_dir(const fs::path& dir, std::string_view name)
{
   for (const fs::path& f : list_dir(dir, true))
      if (iequals(u8(f.filename()), name))
         return f;
   return {};
}

int compare_versions(std::string_view a, std::string_view b)
{
   const std::vector<std::string> x = split(a, '.'), y = split(b, '.');
   for (size_t i = 0; i < std::max(x.size(), y.size()); i++)
   {
      const long u = i < x.size() ? std::strtol(x[i].c_str(), nullptr, 10) : 0;
      const long v = i < y.size() ? std::strtol(y[i].c_str(), nullptr, 10) : 0;
      if (u != v)
         return u < v ? -1 : 1;
   }
   return 0;
}

std::string cfg_value(const fs::path& file, std::string_view section, std::string_view key)
{
   std::string text;
   if (!read_file(file, text))
      return {};
   std::string current;
   for (const std::string& raw : split(text, '\n'))
   {
      const std::string line = trim(raw);
      if (!line.empty() && line[0] == '[')
      {
         const size_t close = line.find(']');
         current = trim(line.substr(1, close == std::string::npos ? std::string::npos : close - 1));
         continue;
      }
      if (line.empty() || line[0] == ';' || line[0] == '#' || !iequals(current, section))
         continue;
      const size_t eq = line.find('=');
      if (eq == std::string::npos || eq == 0 || !iequals(trim(line.substr(0, eq)), key))
         continue;
      std::string v = trim(line.substr(eq + 1));
      if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
         v = v.substr(1, v.size() - 2);
      return v;
   }
   return {};
}
