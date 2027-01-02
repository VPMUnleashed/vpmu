// license:BSD-3-Clause

// Custom sets: the file that says what one is, and its name (custom_set.h)

#include "custom_set.h"

#include "package.h"
#include "source.h"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace rombuild
{

namespace
{

// one line of the file holds it
std::string one_line(std::string s)
{
   std::replace_if(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
   return trim(s);
}

} // namespace

std::string custom_set_text(const CustomSet& c)
{
   std::string out = "VPMU custom 1\nbase=" + c.base + "\ntitle=" + one_line(c.title) + "\n";
   if (!c.version.empty())
      out += "version=" + one_line(c.version) + "\n";
   if (!c.date.empty())
      out += "date=" + c.date + "\n";
   for (const CustomSet::Rom& r : c.roms)
   {
      char t[40];
      std::snprintf(t, sizeof(t), "rom=%lld %08x ", static_cast<long long>(r.size), r.crc);
      out += t + r.path + "\n";
   }
   for (const auto& [number, name] : c.coils)
      out += "coil=" + std::to_string(number) + " " + name + "\n";
   return out;
}

CustomSet read_custom_set(const fs::path& zip)
{
   CustomSet c;
   std::string text;
   try
   {
      std::error_code ec;
      const auto length = fs::file_size(zip, ec);
      if (ec)
         return c;
      const auto open = [zip] { return open_file_stream(zip); };
      const auto stream = open();
      for (const ZipMember& m : list_zip(*stream, static_cast<int64_t>(length), u8(zip.filename())))
         if (m.name == custom_set_file && m.size <= (1 << 20))
         {
            const std::vector<uint8_t> data = read_zip_member(open, m, m.name);
            text.assign(data.begin(), data.end());
         }
   }
   catch (const std::exception&)
   {
      return c;
   }
   std::istringstream lines(text);
   std::string line;
   if (!std::getline(lines, line) || trim(line) != "VPMU custom 1")
      return c;
   while (std::getline(lines, line))
   {
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      const size_t eq = line.find('=');
      if (eq == std::string::npos)
         continue;
      const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
      if (key == "base")
         c.base = lower(value);
      else if (key == "title")
         c.title = value;
      else if (key == "version")
         c.version = value;
      else if (key == "date")
         c.date = value;
      else if (key == "coil")
      {
         int number = 0, used = 0;
         if (std::sscanf(value.c_str(), "%d %n", &number, &used) == 1 && used > 0 && static_cast<size_t>(used) < value.size())
            c.coils.push_back({ number, value.substr(static_cast<size_t>(used)) });
      }
      else if (key == "rom")
      {
         long long size = 0;
         unsigned crc = 0;
         int used = 0;
         if (std::sscanf(value.c_str(), "%lld %x %n", &size, &crc, &used) >= 2 && used > 0 && static_cast<size_t>(used) < value.size())
            c.roms.push_back({ size, crc, value.substr(static_cast<size_t>(used)) });
      }
   }
   return c;
}

std::string custom_set_name(const std::string& game, const std::string& typed, std::string& wrong)
{
   wrong.clear();
   std::string name = lower(trim(typed));
   std::replace(name.begin(), name.end(), ' ', '_');
   std::replace(name.begin(), name.end(), '-', '_');
   if (name.compare(0, game.size() + 1, game + "_") == 0)
      name.erase(0, game.size() + 1);
   if (name.empty())
      wrong = "Give it a name.";
   else if (std::any_of(name.begin(), name.end(), [](char c) { return !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'); }))
      wrong = "Its name can have the letters a to z, digits and _ only.";
   else if (name[0] < 'a' || name[0] > 'z')
      wrong = "Its name must start with a letter: VPMU's own sets have a digit there.";
   else if (name.size() < 2)
      wrong = "Its name needs two letters or more.";
   else if (game.size() + 1 + name.size() > 48)
      wrong = "Its name is too long: " + std::to_string(48 - game.size() - 1) + " letters at most.";
   return game + "_" + name;
}

} // namespace rombuild
