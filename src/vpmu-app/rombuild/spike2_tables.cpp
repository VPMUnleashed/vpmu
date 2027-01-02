// license:BSD-3-Clause

// A Stern Spike 2 game's devices out of its program (spike2_tables.h)

#include "spike2_tables.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>

// spike2_devices.txt (embed.cmake)
extern const unsigned char spike2_devices_txt[];
extern const size_t spike2_devices_txt_size;

namespace rombuild
{

namespace
{

// The program's segments where they lie in the machine's memory. What the file does not hold reads as zeros, as there
class Program
{
public:
   uint32_t data_lo = 0, data_hi = 0;   // its first writable segment: the tables are in it

   explicit Program(const std::vector<uint8_t>& elf)
      : m_elf(elf)
   {
      if (elf.size() < 52 || std::memcmp(elf.data(), "\x7f" "ELF", 4) != 0 || elf[4] != 1 || elf[5] != 1 || u16(18) != 40)
         return;
      const uint64_t at = u32(28);
      const uint32_t size = u16(42), count = u16(44);
      for (uint32_t i = 0; i < count; i++)
      {
         const uint64_t o = at + uint64_t(i) * size;
         if (o + 32 > elf.size())
            return;
         const size_t h = static_cast<size_t>(o);
         if (u32(h) != 1)
            continue;
         const Segment s { u32(h + 8), u32(h + 20), u32(h + 4), u32(h + 16) };
         if (uint64_t(s.offset) + s.in_file > elf.size() || s.in_file > s.size || uint64_t(s.address) + s.size > 0xFFFFFFFFull)
            return;
         m_segments.push_back(s);
         if ((u32(h + 24) & 2) && !data_hi)
         {
            data_lo = s.address;
            data_hi = s.address + s.size;
         }
      }
   }

   bool read(uint32_t address, uint32_t* words, uint32_t count) const
   {
      const uint32_t length = count * 4;
      for (const Segment& s : m_segments)
      {
         if (address < s.address || uint64_t(address) + length > uint64_t(s.address) + s.size)
            continue;
         const uint32_t from = address - s.address, there = from < s.in_file ? std::min(length, s.in_file - from) : 0;
         std::memset(words, 0, length);
         if (there)
            std::memcpy(words, &m_elf[size_t(s.offset) + from], there);
         return true;
      }
      return false;
   }
   uint32_t word(uint32_t address) const
   {
      uint32_t w = 0;
      read(address, &w, 1);
      return w;
   }
   // a name: a list with a pointer for each language, the first one's text
   std::string name(uint32_t list) const
   {
      std::string s;
      const uint32_t p = list ? word(list) : 0;
      if (!p)
         return s;
      for (const Segment& g : m_segments)
      {
         if (p < g.address || p >= uint64_t(g.address) + g.size)
            continue;
         for (uint32_t at = p - g.address; at < g.in_file && s.size() < 64; at++)
         {
            const uint8_t c = m_elf[size_t(g.offset) + at];
            if (!c)
               break;
            if (c < 0x20 || c > 0x7e)
               return std::string();
            s += static_cast<char>(c);
         }
         break;
      }
      while (!s.empty() && s.back() == ' ')
         s.pop_back();
      return s;
   }

private:
   struct Segment
   {
      uint32_t address, size, offset, in_file;
   };
   const std::vector<uint8_t>& m_elf;
   std::vector<Segment> m_segments;
   uint32_t u16(size_t o) const { return m_elf[o] | m_elf[o + 1] << 8; }
   uint32_t u32(size_t o) const { return u16(o) | u16(o + 2) << 16; }
};

struct Table
{
   uint32_t at = 0, count = 0, size = 0;
};

std::string upper(std::string s)
{
   for (char& c : s)
      if (c >= 'a' && c <= 'z')
         c -= 'a' - 'A';
   return s;
}

const char* kind_name(char kind) { return kind == 's' ? "switch" : kind == 'c' ? "coil" : kind == 'm' ? "motor" : "lamp"; }

// "switch 45 (Left Outlane, board 8, place 17)"
std::string in_words(const Spike2Device& d)
{
   return std::string(kind_name(d.kind)) + (d.number ? " " + std::to_string(d.number) : "") + " (" + (d.name.empty() ? "" : d.name + ", ")
      + "board " + std::to_string(d.board) + ", place " + std::to_string(d.position) + ")";
}

bool in_order(const Spike2Device& a, const Spike2Device& b)
{
   return std::tie(a.kind, a.board, a.position, a.number, a.name) < std::tie(b.kind, b.board, b.position, b.number, b.name);
}

} // namespace

std::vector<Spike2Device> spike2_devices_of(const std::vector<uint8_t>& elf)
{
   const Program game(elf);
   const uint32_t lo = game.data_lo, hi = game.data_hi;
   if (!lo || hi <= lo || hi < lo + 12)
      return {};
   std::vector<Table> all;
   for (uint32_t a = lo; a + 12 <= hi; a += 4)
   {
      uint32_t w[3];
      if (game.read(a, w, 3) && w[0] >= lo && w[0] < hi && w[1] >= 1 && w[1] <= 4096 && w[2] >= 8 && w[2] <= 256 && !(w[2] & 3)
          && uint64_t(w[0]) + uint64_t(w[1]) * w[2] <= hi)
         all.push_back({ w[0], w[1], w[2] });
   }
   auto entry = [&game](const Table& t, uint32_t i, uint32_t* w, uint32_t words) { return game.read(t.at + i * t.size, w, words); };

   // the devices: the biggest table that fits one of the SDKs' layouts (the word of its name list, of its board and
   // place, of its kind; what each kind is)
   struct Layout
   {
      uint32_t size, name, where, kind;
      char kinds[9];
   };
   static const Layout layouts[] = { { 24, 3, 4, 5, "  c l ms" }, { 48, 4, 7, 8, " scl    " } };
   const Table* devices = nullptr;
   const Layout* layout = nullptr;
   for (const Layout& l : layouts)
      for (const Table& t : all)
      {
         if (t.size != l.size || t.count < 16 || (devices && t.count <= devices->count))
            continue;
         uint32_t fit = 0;
         for (uint32_t i = 1; i < t.count; i++)
         {
            uint32_t w[12];
            if (entry(t, i, w, l.size / 4) && (w[l.kind] & 0xFFFF) >= 1 && (w[l.kind] & 0xFFFF) < 16 && (w[l.where] & 0xFFFF) < 64
                && !game.name(w[l.name]).empty())
               fit++;
         }
         if (fit * 10 >= (t.count - 1) * 9)
         {
            devices = &t;
            layout = &l;
         }
      }
   if (!devices)
      return {};
   struct Found
   {
      Spike2Device d;
      uint32_t own = 0;   // the device table's own number
   };
   std::vector<Found> found;
   uint32_t last_board = 0;
   for (uint32_t i = 0; i < devices->count; i++)
   {
      uint32_t w[12] = {};
      entry(*devices, i, w, layout->size / 4);
      Found f;
      const uint32_t kind = w[layout->kind] & 0xFFFF;
      f.d.kind = kind < 8 && layout->kinds[kind] != ' ' ? layout->kinds[kind] : 0;
      f.d.board = static_cast<int>(w[layout->where] & 0xFFFF);
      f.d.position = static_cast<int>(w[layout->where] >> 16);
      f.d.name = game.name(w[layout->name]);
      f.own = w[2];
      last_board = std::max(last_board, w[layout->where] & 0xFFFF);
      found.push_back(f);
   }

   // the boards: the first is INVALID; each one's node number and name
   std::vector<std::pair<int, std::string>> boards;
   for (const Table& t : all)
   {
      if (t.size != 16 || t.count < 2 || t.count > 32 || t.count <= last_board)
         continue;
      uint32_t w[4];
      if (!entry(t, 0, w, 4) || game.name(w[2]) != "INVALID")
         continue;
      bool ok = true;
      for (uint32_t i = 1; i < t.count && ok; i++)
         ok = entry(t, i, w, 4) && !game.name(w[2]).empty() && ((w[3] >> 16) & 0xFF) < 64 && (w[3] & 0xFFFF) < 256;
      if (!ok)
         continue;
      for (uint32_t i = 0; i < t.count; i++)
      {
         entry(t, i, w, 4);
         boards.push_back({ static_cast<int>((w[3] >> 16) & 0xFF), upper(game.name(w[2])) });
      }
      break;
   }
   if (boards.empty())
      return {};

   // the manual's numbers: for each kind the table whose entries name the most different devices of it
   auto best = [&](uint32_t smallest, uint32_t biggest, auto index_of, char kind) {
      Table of;
      uint32_t most = 0;
      for (const Table& t : all)
      {
         if (t.size < smallest || t.size > biggest || t.count < 2 || t.at == devices->at)
            continue;
         uint32_t fit = 0;
         std::set<uint32_t> named;
         for (uint32_t i = 1; i < t.count; i++)
         {
            const uint32_t index = index_of(t.at + i * t.size, t.size);
            if (index < found.size() && found[index].d.kind == kind)
            {
               fit++;
               named.insert(index);
            }
         }
         if (named.size() > most && fit * 10 >= (t.count - 1) * 8)
         {
            most = static_cast<uint32_t>(named.size());
            of = t;
         }
      }
      return of;
   };
   auto coils_named = [&](const Table& t, auto index_of) {
      uint32_t n = 0;
      for (uint32_t i = 1; i < t.count; i++)
      {
         const uint32_t index = index_of(t.at + i * t.size, t.size);
         n += index < found.size() && found[index].d.kind == 'c';
      }
      return n;
   };
   const auto coil_apart = [&game](uint32_t e, uint32_t) { return game.word(e + 32); };
   const auto coil_packed = [&game](uint32_t e, uint32_t) { return game.word(e + 28) >> 16; };
   const auto lamp_index = [&game](uint32_t e, uint32_t) { return game.word(e + 12) >> 16; };
   const auto switch_index = [&game](uint32_t e, uint32_t size) { return game.word(e + size - 20) >> 16; };
   const Table coils_apart = best(52, 64, coil_apart, 'c'), coils_packed = best(52, 64, coil_packed, 'c');
   const bool packed = coils_packed.at && coils_named(coils_packed, coil_packed) > coils_named(coils_apart, coil_apart);
   const Table coils = packed ? coils_packed : coils_apart, lamps = best(24, 24, lamp_index, 'l'), switches = best(36, 256, switch_index, 's');
   for (Found& f : found)
      if (f.d.kind == 'l' || f.d.kind == 's')
         f.d.number = static_cast<int>(f.own & 0xFFFF);
   for (uint32_t i = 1; i < coils.count; i++)
   {
      const uint32_t e = coils.at + i * coils.size, index = packed ? coil_packed(e, coils.size) : coil_apart(e, coils.size);
      if (index < found.size() && found[index].d.kind == 'c')
         found[index].d.number = static_cast<int>(packed ? game.word(e + 28) & 0xFF : game.word(e + 48) >> 16 & 0xFF);
   }
   for (uint32_t i = 1; i < lamps.count; i++)
   {
      const uint32_t w = game.word(lamps.at + i * lamps.size + 12);
      if (w >> 16 < found.size() && found[w >> 16].d.kind == 'l')
         found[w >> 16].d.number = static_cast<int>(w & 0xFFFF);
   }
   auto board_of = [&boards](const Spike2Device& d) { return static_cast<size_t>(d.board) < boards.size() ? boards[static_cast<size_t>(d.board)] : std::make_pair(0, std::string()); };
   for (uint32_t i = 1; i < switches.count; i++)
   {
      const uint32_t w = game.word(switches.at + (i + 1) * switches.size - 20);
      if (w >> 16 >= found.size() || found[w >> 16].d.kind != 's')
         continue;
      Spike2Device& d = found[w >> 16].d;
      const auto b = board_of(d);
      // the CPU board's are numbered apart, from 101 in every table of the library's; a topper's from 121
      d.number = static_cast<int>(b.first == 0 ? (w & 0xFFFF) % 1000 + 100 : (w & 0xFFFF) + (b.second.find("TOPPER") != std::string::npos ? 120 : 0));
   }

   std::vector<Spike2Device> out;
   for (const Found& f : found)
      if (f.d.kind)
      {
         out.push_back(f.d);
         out.back().board = board_of(f.d).first;
      }
   std::sort(out.begin(), out.end(), in_order);
   return out;
}

std::string_view known_spike2_devices()
{
   return { reinterpret_cast<const char*>(spike2_devices_txt), spike2_devices_txt_size };
}

std::string spike2_devices_text(const std::vector<Spike2Device>& devices)
{
   std::string out;
   for (const Spike2Device& d : devices)
      out += std::string(1, d.kind) + " " + std::to_string(d.board) + " " + std::to_string(d.position) + " " + std::to_string(d.number)
         + (d.kind == 'l' || d.name.empty() ? "" : " " + d.name) + "\n";
   return out;
}

std::map<std::string, std::vector<Spike2Device>> read_spike2_devices(std::string_view text)
{
   std::map<std::string, std::vector<Spike2Device>> out;
   std::vector<std::string> sets;
   std::vector<Spike2Device> devices;
   auto done = [&] {
      for (const std::string& s : sets)
         out[s] = devices;
      sets.clear();
      devices.clear();
   };
   while (!text.empty())
   {
      const size_t end = std::min(text.find('\n'), text.size());
      std::string line(text.substr(0, end));
      text.remove_prefix(std::min(end + 1, text.size()));
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      if (line.compare(0, 4, "set ") == 0)
      {
         done();
         for (size_t at = 4; at < line.size();)
         {
            const size_t to = std::min(line.find(' ', at), line.size());
            sets.push_back(line.substr(at, to - at));
            at = to + 1;
         }
         continue;
      }
      Spike2Device d;
      int used = 0;
      if (std::sscanf(line.c_str(), "%c %d %d %d %n", &d.kind, &d.board, &d.position, &d.number, &used) < 4)
         continue;
      d.name = line.substr(std::min(static_cast<size_t>(used), line.size()));
      devices.push_back(d);
   }
   done();
   return out;
}

std::vector<std::string> spike2_devices_differ(const std::vector<Spike2Device>& base, const std::vector<Spike2Device>& other)
{
   using Place = std::tuple<char, int, int>;
   auto by_place = [](const std::vector<Spike2Device>& list) {
      std::map<Place, std::vector<const Spike2Device*>> m;
      for (const Spike2Device& d : list)
         m[{ d.kind, d.board, d.position }].push_back(&d);
      return m;
   };
   const auto a = by_place(base), b = by_place(other);
   std::vector<std::string> out;
   for (const auto& [place, here] : a)
   {
      const auto it = b.find(place);
      if (it == b.end())
      {
         out.push_back(in_words(*here.front()) + " is missing");
         continue;
      }
      // the numbers of that place; what one of the two has no number for says nothing
      std::set<int> of_base, of_other;
      for (const Spike2Device* d : here)
         of_base.insert(d->number);
      for (const Spike2Device* d : it->second)
         of_other.insert(d->number);
      if (!of_base.count(0) && !of_other.count(0) && of_base != of_other)
         out.push_back(in_words(*here.front()) + " is " + kind_name(std::get<0>(place)) + " " + std::to_string(*of_other.begin()) + " in the custom");
   }
   for (const auto& [place, there] : b)
      if (!a.count(place))
         out.push_back(in_words(*there.front()) + " is new");
   return out;
}

} // namespace rombuild
