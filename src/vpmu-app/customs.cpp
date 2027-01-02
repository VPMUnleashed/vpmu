// license:BSD-3-Clause

// VPMU app: custom sets beside the games' own (customs.h)

#include "customs.h"

#include "rombuild/sets.h"

#include <algorithm>

namespace
{

// A line's two names, as the library reads them (CheckGameAlias, libpinmame.cpp); false: no alias
bool alias_line(const std::string& line, std::string& asked, std::string& played)
{
   if (line.empty() || line[0] == '#')
      return false;
   const size_t a = line.find_first_not_of(", ");
   if (a == std::string::npos)
      return false;
   const size_t b = std::min(line.find_first_of(", ", a), line.size());
   const size_t c = line.find_first_not_of(" ,\r\n#;'", b);
   if (c == std::string::npos)
      return false;
   asked = lower(trim(line.substr(a, b - a)));
   played = lower(line.substr(c, std::min(line.find_first_of(" ,\r\n#;'", c), line.size()) - c));
   return !asked.empty() && !played.empty();
}

// alias.txt's lines, each with its end as it is in the file. false: it is there and can not be read
bool read_lines(const fs::path& pinmame, std::vector<std::string>& lines)
{
   const fs::path file = pinmame / "alias.txt";
   std::string text;
   lines.clear();
   std::error_code ec;
   const fs::file_status there = fs::status(file, ec);
   if (there.type() == fs::file_type::not_found)
      return true;
   if (!fs::is_regular_file(there) || !read_file(file, text))
      return false;
   for (size_t at = 0; at < text.size();)
   {
      const size_t end = std::min(text.find('\n', at), text.size() - 1) + 1;
      lines.push_back(text.substr(at, end - at));
      at = end;
   }
   return true;
}

std::string not_read(const fs::path& pinmame) { return u8(pinmame / "alias.txt") + " can not be read, so it stays as it is"; }

// What only a custom is called: a letter after the game's name, where VPMU's own sets have a digit (custom_set_name)
bool custom_name(const std::string& name)
{
   const size_t at = name.find('_');
   if (at == std::string::npos || at + 1 >= name.size() || name[at + 1] < 'a' || name[at + 1] > 'z')
      return false;
   for (size_t i = 0; i < rombuild::spike2_set_count; i++)
      if (name == rombuild::spike2_sets[i].set)
         return false;
   return true;
}

} // namespace

std::map<std::string, std::string> read_aliases(const fs::path& pinmame)
{
   std::map<std::string, std::string> out;
   std::string asked, played;
   std::vector<std::string> lines;
   read_lines(pinmame, lines);
   for (const std::string& line : lines)
      if (alias_line(line, asked, played))
         out.emplace(asked, played);   // the first one counts
   return out;
}

std::vector<std::string> sets_of_machine(const std::string& base)
{
   std::vector<std::string> out;
   const char* folder = nullptr;
   for (size_t i = 0; i < rombuild::spike2_set_count; i++)
      if (base == rombuild::spike2_sets[i].set)
         folder = rombuild::spike2_sets[i].folder;
   for (size_t i = 0; folder && i < rombuild::spike2_set_count; i++)
      if (std::string(folder) == rombuild::spike2_sets[i].folder)
         out.push_back(rombuild::spike2_sets[i].set);
   if (out.empty())
      out.push_back(base);
   return out;
}

std::string version_played(const fs::path& pinmame, const std::string& base)
{
   const auto aliases = read_aliases(pinmame);
   const auto it = aliases.find(lower(base));
   return it == aliases.end() || !custom_name(it->second) ? std::string() : it->second;
}

bool play_version(const fs::path& pinmame, const std::string& base, const std::string& custom, std::string& error)
{
   const std::vector<std::string> sets = sets_of_machine(lower(base));
   std::vector<std::string> lines;
   if (!read_lines(pinmame, lines))
   {
      error = not_read(pinmame);
      return false;
   }
   // the custom's lines come first, where they count before a line the user wrote for the same set. That one stays, and
   // counts again without the custom; only lines that lead to a custom go
   std::string before, text, asked, played;
   if (!custom.empty())
      for (const std::string& s : sets)
         text += s + "," + custom + "\r\n";
   for (const std::string& line : lines)
   {
      before += line;
      if (!alias_line(line, asked, played) || std::find(sets.begin(), sets.end(), asked) == sets.end() || !custom_name(played))
         text += line;
   }
   if (text == before)
      return true;
   const fs::path file = pinmame / "alias.txt";
   std::error_code ec;
   if (text.empty() ? fs::remove(file, ec) : write_file(file, text))
      return true;
   error = u8(file) + " can not be written";
   return false;
}

bool remove_custom(const GameRow& g, std::string& error)
{
   for (const SetPlace& p : g.places)
   {
      std::vector<std::string> lines;
      if (!read_lines(p.pinmame, lines))
      {
         error = not_read(p.pinmame);
         return false;
      }
      // the tables first: none is left asking for a set that is gone
      const bool is_played = version_played(p.pinmame, g.custom.base) == lower(g.name);
      if (is_played && !play_version(p.pinmame, g.custom.base, "", error))
         return false;
      const fs::path zip = find_ci(p.roms, g.name + ".zip");
      std::error_code ec;
      if (!zip.empty() && !fs::remove(zip, ec))
      {
         error = u8(zip) + " can not be deleted" + (ec ? " (" + ec.message() + ")" : "") + ": is the game running?";
         if (std::string not_back; is_played)
            play_version(p.pinmame, g.custom.base, g.name, not_back);
         return false;
      }
   }
   return true;
}
