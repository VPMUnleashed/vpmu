// license:BSD-3-Clause

#include "msi.h"

#include <zlib.h>

#include <algorithm>
#include <cstring>

namespace rombuild
{

namespace
{

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

constexpr uint32_t k_end = 0xFFFFFFFE, k_free = 0xFFFFFFFF;

// A database stream's name, as Windows Installer packs it: two characters of 0-9A-Za-z._ in one UTF-16 unit
// (0x3800-0x47FF), one in 0x4800-0x483F, and 0x4840 before a table's name ("!" here)
std::string decode_name(const std::u16string& w)
{
   static const char alpha[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._";
   std::string s;
   for (const char16_t c : w)
   {
      if (c >= 0x3800 && c < 0x4800)
      {
         s += alpha[(c - 0x3800) & 0x3F];
         s += alpha[((c - 0x3800) >> 6) & 0x3F];
      }
      else if (c >= 0x4800 && c < 0x4840)
         s += alpha[c - 0x4800];
      else if (c == 0x4840)
         s += '!';
      else if (c < 0x80)
         s += static_cast<char>(c);
      else
         s += '?';
   }
   return s;
}

// ---------- LZX, as cabinets use it (Microsoft's LZX data compression format)
//
// A folder's data blocks are one stream: 16-bit little-endian words, each read from its top bit; the output comes
// in frames of 32 KB, after each of which the stream starts on a word again. The window is the folder's output so
// far (here all of it is kept). Blocks: verbatim (1), aligned offset (2), uncompressed (3); the Huffman trees' code
// lengths are sent as changes to the previous block's, through a pretree. A match is a length (2 and up) and an
// offset: one of the last three (R0, R1, R2) or a new one from its position slot and extra bits. Calls (E8) were
// made relative before compression when the stream's first bit says so; they are made absolute again per frame.

class Bits
{
public:
   Bits(const uint8_t* p, size_t n) : m_p(p), m_n(n) { }
   uint32_t peek(int k)
   {
      while (m_left < k)
      {
         const uint32_t w = (m_at < m_n ? m_p[m_at] : 0u) | (m_at + 1 < m_n ? m_p[m_at + 1] : 0u) << 8;
         m_at += 2;
         m_buf |= static_cast<uint64_t>(w) << (48 - m_left);
         m_left += 16;
      }
      return static_cast<uint32_t>(m_buf >> (64 - k));
   }
   void drop(int k)
   {
      m_buf <<= k;
      m_left -= k;
   }
   uint32_t read(int k)
   {
      if (k == 0)
         return 0;
      const uint32_t v = peek(k);
      drop(k);
      return v;
   }
   // to the next word: after a frame
   void align() { drop(m_left & 15); }
   // an uncompressed block's start: 1 to 16 bits of padding, then bytes
   size_t to_bytes()
   {
      if (m_left & 15)
         drop(m_left & 15);
      else if (m_left == 0)
         m_at += 2;
      else
         drop(16);
      const size_t at = m_at - static_cast<size_t>(m_left / 8);
      m_buf = 0;
      m_left = 0;
      m_at = at;
      return at;
   }
   void from_bytes(size_t at) { m_at = at; }
   bool overrun() const { return m_at > m_n + 4; }

private:
   const uint8_t* m_p;
   size_t m_n, m_at = 0;
   uint64_t m_buf = 0;
   int m_left = 0;
};

// A canonical Huffman code from its lengths (up to 16 bits)
class Huffman
{
public:
   bool build(const uint8_t* lens, int n)
   {
      std::fill(std::begin(m_count), std::end(m_count), 0);
      for (int i = 0; i < n; i++)
         m_count[lens[i]]++;
      m_count[0] = 0;
      int left = 1;
      for (int len = 1; len <= 16; len++)
      {
         left = 2 * left - m_count[len];
         if (left < 0)
            return false;   // more codes than lengths allow
      }
      m_sym.clear();
      for (int len = 1; len <= 16; len++)
         for (int i = 0; i < n; i++)
            if (lens[i] == len)
               m_sym.push_back(static_cast<uint16_t>(i));
      return true;
   }
   int decode(Bits& b) const
   {
      const uint32_t v = b.peek(16);
      uint32_t first = 0;
      size_t index = 0;
      for (int len = 1; len <= 16; len++)
      {
         const uint32_t code = v >> (16 - len), count = static_cast<uint32_t>(m_count[len]);
         if (code - first < count)
         {
            b.drop(len);
            return m_sym[index + code - first];
         }
         index += count;
         first = (first + count) << 1;
      }
      return -1;
   }

private:
   int m_count[17] {};
   std::vector<uint16_t> m_sym;
};

void lzx_decode(int window_bits, const uint8_t* in, size_t in_n, std::vector<uint8_t>& out, size_t size, size_t need, const std::string& what,
   const std::function<void()>& check)
{
   const auto bad = [&what](const char* why) { return InvalidData(what + " is damaged: " + why + "."); };
   const int slots = window_bits == 21 ? 50 : window_bits == 20 ? 42 : window_bits * 2;
   uint32_t base[51], extra[51];
   for (int i = 0, b = 0; i <= 50; i++)
   {
      extra[i] = i < 4 ? 0u : std::min<uint32_t>(static_cast<uint32_t>(i - 2) / 2, 17);
      base[i] = static_cast<uint32_t>(b);
      b += 1 << extra[i];
   }
   const int main_n = 256 + slots * 8;
   std::vector<uint8_t> main_len(static_cast<size_t>(main_n), 0), length_len(249, 0);
   uint8_t aligned_len[8] {};
   Huffman main_tree, length_tree, aligned_tree;
   uint32_t r0 = 1, r1 = 1, r2 = 1;
   Bits bits(in, in_n);

   // one tree's lengths, from `first` to `last`, as changes through a pretree
   const auto read_lengths = [&](uint8_t* lens, int first, int last) {
      uint8_t pre_len[20];
      for (uint8_t& l : pre_len)
         l = static_cast<uint8_t>(bits.read(4));
      Huffman pre;
      if (!pre.build(pre_len, 20))
         throw bad("a pretree is not a code");
      for (int x = first; x < last;)
      {
         int z = pre.decode(bits);
         int run = 1, value;
         if (z == 17 || z == 18)
         {
            run = z == 17 ? 4 + static_cast<int>(bits.read(4)) : 20 + static_cast<int>(bits.read(5));
            value = 0;
         }
         else if (z == 19)
         {
            run = 4 + static_cast<int>(bits.read(1));
            z = pre.decode(bits);
            if (z < 0 || z > 16)
               throw bad("a tree's lengths do not decode");
            value = (lens[x] - z + 17) % 17;
         }
         else if (z >= 0)
            value = (lens[x] - z + 17) % 17;
         else
            throw bad("a tree's lengths do not decode");
         if (x + run > last)
            throw bad("a tree's lengths run past it");
         for (int i = 0; i < run; i++)
            lens[x++] = static_cast<uint8_t>(value);
      }
   };

   out.clear();
   out.reserve(need);
   int32_t e8_size = 0;
   if (bits.read(1))
   {
      const uint32_t high = bits.read(16);
      e8_size = static_cast<int32_t>(high << 16 | bits.read(16));
   }
   int type = 0;
   uint32_t remaining = 0, block_size = 0;
   size_t raw_at = 0;   // an uncompressed block's next byte
   while (out.size() < need)
   {
      if (check)
         check();
      const size_t frame_end = std::min(out.size() + 32768, size);
      while (out.size() < frame_end)
      {
         if (remaining == 0)
         {
            if (type == 3)
               bits.from_bytes(raw_at + (block_size & 1));   // an odd uncompressed block has a byte of padding
            type = static_cast<int>(bits.read(3));
            const uint32_t high = bits.read(16);
            block_size = remaining = high << 8 | bits.read(8);
            if (type == 2)
            {
               for (uint8_t& l : aligned_len)
                  l = static_cast<uint8_t>(bits.read(3));
               if (!aligned_tree.build(aligned_len, 8))
                  throw bad("an aligned offset tree is not a code");
            }
            if (type == 1 || type == 2)
            {
               read_lengths(main_len.data(), 0, 256);
               read_lengths(main_len.data(), 256, main_n);
               read_lengths(length_len.data(), 0, 249);
               if (!main_tree.build(main_len.data(), main_n) || !length_tree.build(length_len.data(), 249))
                  throw bad("a block's tree is not a code");
            }
            else if (type == 3)
            {
               raw_at = bits.to_bytes();
               if (raw_at + 12 > in_n)
                  throw bad("an uncompressed block lies outside it");
               r0 = le32(in + raw_at);
               r1 = le32(in + raw_at + 4);
               r2 = le32(in + raw_at + 8);
               raw_at += 12;
            }
            else
               throw bad("a block's type is not one of LZX's");
            if (remaining == 0)
               throw bad("a block is empty");
         }
         const size_t run = std::min<size_t>(remaining, frame_end - out.size());
         const size_t end = out.size() + run;
         if (type == 3)
         {
            if (raw_at + run > in_n)
               throw bad("an uncompressed block lies outside it");
            out.insert(out.end(), in + raw_at, in + raw_at + run);
            raw_at += run;
         }
         else
            while (out.size() < end)
            {
               const int m = main_tree.decode(bits);
               if (m < 0)
                  throw bad("a symbol does not decode");
               if (m < 256)
               {
                  out.push_back(static_cast<uint8_t>(m));
                  continue;
               }
               uint32_t length = static_cast<uint32_t>(m - 256) & 7;
               const uint32_t slot = static_cast<uint32_t>(m - 256) >> 3;
               if (length == 7)
               {
                  const int footer = length_tree.decode(bits);
                  if (footer < 0)
                     throw bad("a match's length does not decode");
                  length += static_cast<uint32_t>(footer);
               }
               length += 2;
               uint32_t offset;
               if (slot == 0)
                  offset = r0;
               else if (slot == 1)
               {
                  offset = r1;
                  r1 = r0;
                  r0 = offset;
               }
               else if (slot == 2)
               {
                  offset = r2;
                  r2 = r0;
                  r0 = offset;
               }
               else
               {
                  const uint32_t e = extra[slot];
                  offset = base[slot] - 2;
                  if (type == 2 && e >= 3)
                  {
                     offset += bits.read(static_cast<int>(e) - 3) << 3;
                     const int a = aligned_tree.decode(bits);
                     if (a < 0)
                        throw bad("an aligned offset does not decode");
                     offset += static_cast<uint32_t>(a);
                  }
                  else
                     offset += bits.read(static_cast<int>(e));
                  r2 = r1;
                  r1 = r0;
                  r0 = offset;
               }
               if (offset == 0 || offset > out.size() || out.size() + length > end)
                  throw bad("a match lies outside its window or its block");
               const size_t from = out.size() - offset;
               for (uint32_t i = 0; i < length; i++)
                  out.push_back(out[from + i]);
            }
         remaining -= static_cast<uint32_t>(run);
         if (bits.overrun())
            throw bad("its data ends early");
      }
      if (type != 3)
         bits.align();
   }
   // the calls made absolute again: in each frame, but its last 10 bytes, of the first 1 GB
   if (e8_size != 0)
      for (size_t frame = 0; frame * 32768 < out.size() && frame < 32768; frame++)
      {
         const size_t start = frame * 32768, n = std::min<size_t>(32768, out.size() - start);
         if (n <= 10)
            continue;
         for (size_t i = start; i < start + n - 10; i++)
         {
            if (out[i] != 0xE8)
               continue;
            const int32_t at = static_cast<int32_t>(i), abs_off = static_cast<int32_t>(le32(&out[i + 1]));
            if (abs_off >= -at && abs_off < e8_size)
            {
               const uint32_t rel = static_cast<uint32_t>(abs_off >= 0 ? abs_off - at : abs_off + e8_size);
               for (int k = 0; k < 4; k++)
                  out[i + 1 + static_cast<size_t>(k)] = static_cast<uint8_t>(rel >> (8 * k));
            }
            i += 4;
         }
      }
}

// A path's parts from DefaultDir: "[short|]long", or "target:source" (the target's)
std::string long_name(std::string v)
{
   const size_t colon = v.find(':');
   if (colon != std::string::npos)
      v = v.substr(0, colon);
   const size_t bar = v.find('|');
   return bar == std::string::npos ? v : v.substr(bar + 1);
}

} // namespace

MsiPackage::MsiPackage(std::vector<uint8_t> bytes, std::string what) : m_b(std::move(bytes)), m_what(std::move(what))
{
   const auto bad = [this](const std::string& why) { return InvalidData(m_what + " is not a Windows Installer package VPMU can read: " + why + "."); };
   static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
   if (m_b.size() < 512 || std::memcmp(m_b.data(), sig, 8) != 0)
      throw bad("it is no compound file");
   const uint8_t* h = m_b.data();
   const int shift = le16(h + 0x1E), mini_shift = le16(h + 0x20);
   if ((shift != 9 && shift != 12) || mini_shift != 6)
      throw bad("its sector size is not one of the standard's");
   m_sector = 1u << shift;
   m_mini_sector = 1u << mini_shift;
   m_mini_cutoff = le32(h + 0x38);
   const auto sector_at = [this](uint32_t n) -> const uint8_t* {
      const uint64_t at = (static_cast<uint64_t>(n) + 1) * m_sector;
      if (n >= 0xFFFFFFFA || at + m_sector > m_b.size())
         throw InvalidData(m_what + " is damaged: a sector lies outside it.");
      return m_b.data() + at;
   };
   // the FAT, from the header's 109 DIFAT entries and the DIFAT sectors after them
   std::vector<uint32_t> difat;
   for (int i = 0; i < 109; i++)
      difat.push_back(le32(h + 0x4C + 4 * i));
   uint32_t next = le32(h + 0x44);
   for (uint32_t k = le32(h + 0x48); k > 0 && next < 0xFFFFFFFA; k--)
   {
      const uint8_t* d = sector_at(next);
      for (uint32_t i = 0; i + 1 < m_sector / 4; i++)
         difat.push_back(le32(d + 4 * i));
      next = le32(d + m_sector - 4);
   }
   const uint32_t fat_sectors = le32(h + 0x2C);
   for (uint32_t i = 0; i < fat_sectors && i < difat.size(); i++)
   {
      const uint8_t* d = sector_at(difat[i]);
      for (uint32_t j = 0; j < m_sector / 4; j++)
         m_fat.push_back(le32(d + 4 * j));
   }
   // the directory
   std::vector<Entry> dir;
   for (uint32_t s : chain(m_fat, le32(h + 0x30)))
   {
      const uint8_t* d = sector_at(s);
      for (uint32_t i = 0; i < m_sector / 128; i++)
      {
         const uint8_t* e = d + 128 * i;
         Entry x;
         const int name_bytes = std::min<int>(le16(e + 0x40), 64);
         std::u16string w;
         for (int k = 0; k + 1 < name_bytes - 1; k += 2)
            w += static_cast<char16_t>(le16(e + k));
         x.name = decode_name(w);
         x.type = e[0x42];
         x.left = le32(e + 0x44);
         x.right = le32(e + 0x48);
         x.child = le32(e + 0x4C);
         x.start = le32(e + 0x74);
         x.size = le32(e + 0x78) | (shift == 12 ? static_cast<uint64_t>(le32(e + 0x7C)) << 32 : 0);
         dir.push_back(std::move(x));
      }
   }
   if (dir.empty() || dir[0].type != 5)
      throw bad("it has no root entry");
   // the mini stream (the root's) and its FAT
   for (uint32_t s : chain(m_fat, dir[0].start))
   {
      const uint8_t* d = sector_at(s);
      m_ministream.insert(m_ministream.end(), d, d + m_sector);
   }
   m_ministream.resize(std::min<size_t>(m_ministream.size(), static_cast<size_t>(dir[0].size)));
   for (uint32_t s : chain(m_fat, le32(h + 0x3C)))
   {
      const uint8_t* d = sector_at(s);
      for (uint32_t j = 0; j < m_sector / 4; j++)
         m_minifat.push_back(le32(d + 4 * j));
   }
   // the root storage's streams, through its red-black tree (the database's streams are all at the root)
   std::vector<uint32_t> todo { dir[0].child };
   size_t visited = 0;
   while (!todo.empty() && visited++ < dir.size() * 2)
   {
      const uint32_t n = todo.back();
      todo.pop_back();
      if (n >= dir.size())
         continue;
      const Entry& e = dir[n];
      if (e.type == 2)
         m_streams[e.name] = e;
      todo.push_back(e.left);
      todo.push_back(e.right);
   }

   // the string pool
   const std::vector<uint8_t> pool = stream("!_StringPool"), data = stream("!_StringData");
   if (pool.size() < 4)
      throw bad("it has no string pool");
   m_strref = (le16(&pool[2]) & 0x8000) ? 3 : 2;
   m_strings.push_back(std::string());   // 0: null
   size_t offset = 0;
   for (size_t i = 4; i + 4 <= pool.size(); i += 4)
   {
      uint32_t len = le16(&pool[i]);
      const uint16_t refs = le16(&pool[i + 2]);
      if (len == 0 && refs != 0 && i + 8 <= pool.size())   // a long string: its length in the next entry
      {
         i += 4;
         len = le16(&pool[i]) | static_cast<uint32_t>(le16(&pool[i + 2])) << 16;
      }
      if (offset + len > data.size())
         throw bad("its string pool is damaged");
      m_strings.emplace_back(reinterpret_cast<const char*>(data.data() + offset), len);
      offset += len;
   }

   // where each file goes: its component's folder, up to the install folder
   std::map<std::string, std::pair<std::string, std::string>> dirs;   // key: parent, name
   for (const Row& r : table("Directory"))
      if (r.size() >= 3)
         dirs[r[0]] = { r[1], long_name(r[2]) };
   std::map<std::string, std::string> dir_path;
   const std::function<std::string(const std::string&, int)> path_of = [&](const std::string& key, int depth) -> std::string {
      if (const auto it = dir_path.find(key); it != dir_path.end())
         return it->second;
      const auto d = dirs.find(key);
      if (d == dirs.end() || depth > 64)
         return std::string();
      std::string p;
      if (!d->second.first.empty() && d->second.first != key)   // the root (TARGETDIR) has no parent
      {
         p = path_of(d->second.first, depth + 1);
         if (d->second.second != "." && !d->second.second.empty())
            p += (p.empty() ? "" : "/") + d->second.second;
      }
      dir_path[key] = p;
      return p;
   };
   std::map<std::string, std::string> component_dir;
   for (const Row& r : table("Component"))
      if (r.size() >= 3)
         component_dir[r[0]] = r[2];
   std::vector<std::string> cols;
   const std::vector<Row> files = table("File", &cols);
   const auto col = [&cols](const char* name) {
      const auto it = std::find(cols.begin(), cols.end(), name);
      return it == cols.end() ? -1 : static_cast<int>(it - cols.begin());
   };
   const int c_file = col("File"), c_comp = col("Component_"), c_name = col("FileName"), c_size = col("FileSize"), c_seq = col("Sequence");
   if (c_file < 0 || c_comp < 0 || c_name < 0 || c_size < 0 || c_seq < 0)
      throw bad("its File table lacks a column");
   for (const Row& r : files)
   {
      MsiFile f;
      f.key = r[static_cast<size_t>(c_file)];
      f.component = r[static_cast<size_t>(c_comp)];
      const std::string d = path_of(component_dir[f.component], 0);
      f.path = (d.empty() ? "" : d + "/") + long_name(r[static_cast<size_t>(c_name)]);
      f.size = std::atoll(r[static_cast<size_t>(c_size)].c_str());
      f.sequence = std::atoi(r[static_cast<size_t>(c_seq)].c_str());
      m_files.push_back(std::move(f));
   }
   std::vector<std::string> mcols;
   for (const Row& r : table("Media", &mcols))
   {
      const auto mc = [&mcols, &r](const char* name) {
         const auto it = std::find(mcols.begin(), mcols.end(), name);
         return it == mcols.end() ? std::string() : r[static_cast<size_t>(it - mcols.begin())];
      };
      m_media.emplace_back(std::atoi(mc("LastSequence").c_str()), mc("Cabinet"));
   }
   std::sort(m_media.begin(), m_media.end());
}

std::vector<uint32_t> MsiPackage::chain(const std::vector<uint32_t>& fat, uint32_t start) const
{
   std::vector<uint32_t> out;
   for (uint32_t s = start; s != k_end && s != k_free && s < 0xFFFFFFFA; s = fat[s])
   {
      if (s >= fat.size() || out.size() > fat.size())
         throw InvalidData(m_what + " is damaged: a sector chain is broken.");
      out.push_back(s);
   }
   return out;
}

std::vector<uint8_t> MsiPackage::stream(const std::string& name) const
{
   const auto it = m_streams.find(name);
   if (it == m_streams.end())
      return {};
   const Entry& e = it->second;
   std::vector<uint8_t> out;
   if (e.size < m_mini_cutoff)
   {
      for (uint32_t s : chain(m_minifat, e.start))
      {
         const size_t at = static_cast<size_t>(s) * m_mini_sector;
         if (at + m_mini_sector > m_ministream.size())
            throw InvalidData(m_what + " is damaged: a stream lies outside its mini stream.");
         out.insert(out.end(), m_ministream.begin() + static_cast<std::ptrdiff_t>(at), m_ministream.begin() + static_cast<std::ptrdiff_t>(at + m_mini_sector));
      }
   }
   else
      for (uint32_t s : chain(m_fat, e.start))
      {
         const uint64_t at = (static_cast<uint64_t>(s) + 1) * m_sector;
         if (at + m_sector > m_b.size())
            throw InvalidData(m_what + " is damaged: a stream lies outside it.");
         out.insert(out.end(), m_b.begin() + static_cast<std::ptrdiff_t>(at), m_b.begin() + static_cast<std::ptrdiff_t>(at + m_sector));
      }
   if (out.size() < e.size)
      throw InvalidData(m_what + " is damaged: " + name + " is shorter than its entry says.");
   out.resize(static_cast<size_t>(e.size));
   return out;
}

// A table, column by column as the database stores it, from _Columns' definitions: strings as references into the
// pool (2 or 3 bytes), binary columns 2, integers 2 or 4 bytes with their sign bit flipped (0: null)
std::vector<MsiPackage::Row> MsiPackage::table(const std::string& name, std::vector<std::string>* columns) const
{
   struct Col
   {
      int number, type;
      std::string name;
   };
   std::vector<Col> defs;
   {
      const std::vector<uint8_t> c = stream("!_Columns");
      const size_t row = 2 * static_cast<size_t>(m_strref) + 4, n = c.size() / row;
      const auto str = [this, &c](size_t at) {
         uint32_t v = le16(&c[at]);
         if (m_strref == 3)
            v |= static_cast<uint32_t>(c[at + 2]) << 16;
         return v < m_strings.size() ? m_strings[v] : std::string();
      };
      const size_t col_table = 0, col_number = n * m_strref, col_name = col_number + n * 2, col_type = col_name + n * m_strref;
      for (size_t i = 0; i < n; i++)
         if (str(col_table + i * m_strref) == name)
            defs.push_back({ le16(&c[col_number + 2 * i]) - 0x8000, le16(&c[col_type + 2 * i]) - 0x8000, str(col_name + i * m_strref) });
   }
   std::sort(defs.begin(), defs.end(), [](const Col& a, const Col& b) { return a.number < b.number; });
   if (defs.empty())
      throw InvalidData(m_what + " has no " + name + " table.");
   if (columns)
      for (const Col& d : defs)
         columns->push_back(d.name);
   std::vector<int> width;
   size_t row = 0;
   for (const Col& d : defs)
   {
      const int t = d.type & ~0x1000;   // nullable or not
      int w;
      if (t == (0x0800 | 0x0100))
         w = 2;   // binary: a stream's name
      else if (d.type & 0x0800)
         w = m_strref;
      else
         w = (d.type & 0xFF) == 4 ? 4 : 2;
      width.push_back(w);
      row += static_cast<size_t>(w);
   }
   const std::vector<uint8_t> s = stream("!" + name);
   const size_t n = s.size() / row;
   std::vector<Row> out(n, Row(defs.size()));
   size_t at = 0;
   for (size_t c = 0; c < defs.size(); c++)
   {
      const bool is_string = (defs[c].type & 0x0800) != 0;
      for (size_t i = 0; i < n; i++, at += static_cast<size_t>(width[c]))
      {
         const uint8_t* p = &s[at];
         if (is_string)
         {
            uint32_t v = le16(p);
            if (width[c] == 3)
               v |= static_cast<uint32_t>(p[2]) << 16;
            out[i][c] = v < m_strings.size() ? m_strings[v] : std::string();
         }
         else if (width[c] == 4)
         {
            const uint32_t v = le32(p);
            out[i][c] = v ? std::to_string(static_cast<int64_t>(v ^ 0x80000000u) - (static_cast<int64_t>((v ^ 0x80000000u) & 0x80000000u) << 1)) : std::string();
         }
         else
         {
            const uint16_t v = le16(p);
            out[i][c] = v ? std::to_string(static_cast<int>(v) - 0x8000) : std::string();
         }
      }
   }
   return out;
}

// The cabinets (MS-CAB) that hold the files asked for: each folder that holds one is inflated front to back (MSZIP:
// a "CK" and a Deflate block per data block, each with the folder's last 32 KB as its dictionary)
void MsiPackage::extract(const std::vector<std::string>& keys, const std::function<void(const MsiFile&, std::vector<uint8_t>&)>& take,
   const std::function<void()>& check) const
{
   std::map<std::string, const MsiFile*> wanted;
   for (const std::string& k : keys)
      for (const MsiFile& f : m_files)
         if (f.key == k)
            wanted[k] = &f;
   std::map<std::string, std::vector<const MsiFile*>> by_cabinet;
   for (const auto& [k, f] : wanted)
   {
      const auto m = std::find_if(m_media.begin(), m_media.end(), [f](const auto& x) { return f->sequence <= x.first; });
      if (m == m_media.end() || m->second.empty() || m->second[0] != '#')
         throw BuildError(f->path + " is not in a cabinet inside " + m_what + ".");
      by_cabinet[m->second.substr(1)].push_back(f);
   }
   for (const auto& [cab_name, files] : by_cabinet)
   {
      const std::vector<uint8_t> cab = stream(cab_name);
      const std::string what = m_what + "'s cabinet " + cab_name;
      const auto bad = [&what](const std::string& why) { return InvalidData(what + " is damaged: " + why + "."); };
      if (cab.size() < 36 || std::memcmp(cab.data(), "MSCF", 4) != 0)
         throw bad("it is no cabinet");
      const uint32_t files_at = le32(&cab[16]);
      const uint16_t folders = le16(&cab[26]), count = le16(&cab[28]), flags = le16(&cab[30]);
      size_t at = 36;
      uint8_t folder_reserve = 0, data_reserve = 0;
      if (flags & 4)
      {
         const uint16_t header_reserve = le16(&cab[36]);
         folder_reserve = cab[38];
         data_reserve = cab[39];
         at = 40 + header_reserve;
      }
      if (flags & 3)
         throw BuildError(what + " is part of a set of cabinets, which VPMU does not read.");
      struct Folder
      {
         uint32_t data_at;
         uint16_t blocks, method;
      };
      std::vector<Folder> fs;
      for (uint16_t i = 0; i < folders; i++, at += 8 + folder_reserve)
      {
         if (at + 8 > cab.size())
            throw bad("its folder list");
         fs.push_back({ le32(&cab[at]), le16(&cab[at + 4]), le16(&cab[at + 6]) });
      }
      struct CabFile
      {
         uint32_t size, offset;
         uint16_t folder;
         std::string name;
      };
      std::map<std::string, CabFile> in_cab;
      at = files_at;
      for (uint16_t i = 0; i < count; i++)
      {
         if (at + 16 > cab.size())
            throw bad("its file list");
         CabFile f { le32(&cab[at]), le32(&cab[at + 4]), le16(&cab[at + 8]), {} };
         size_t end = at + 16;
         while (end < cab.size() && cab[end])
            end++;
         f.name.assign(reinterpret_cast<const char*>(&cab[at + 16]), end - at - 16);
         at = end + 1;
         in_cab[f.name] = f;
      }
      std::map<uint16_t, std::vector<std::pair<const MsiFile*, CabFile>>> by_folder;
      for (const MsiFile* f : files)
      {
         const auto it = in_cab.find(f->key);
         if (it == in_cab.end() || it->second.folder >= fs.size())
            throw bad(f->key + " is not in it");
         by_folder[it->second.folder].emplace_back(f, it->second);
      }
      for (auto& [index, members] : by_folder)
      {
         const Folder& folder = fs[index];
         const int method = folder.method & 0x0F, window_bits = (folder.method >> 8) & 0x1F;
         if (method == 2 || method > 3 || (method == 3 && (window_bits < 15 || window_bits > 21)))
            throw BuildError(what + " is compressed in a way VPMU does not read (Quantum, or not one of the cabinet format's).");
         uint32_t need = 0;
         for (const auto& m : members)
            need = std::max(need, m.second.offset + m.second.size);
         std::vector<uint8_t> out;
         size_t d = folder.data_at;
         if (method == 3)
         {
            // LZX: the data blocks' bytes as one stream
            std::vector<uint8_t> packed_all;
            size_t size_all = 0;
            for (uint16_t b = 0; b < folder.blocks; b++)
            {
               if (d + 8 + data_reserve > cab.size())
                  throw bad("a data block lies outside it");
               const uint16_t packed = le16(&cab[d + 4]), size = le16(&cab[d + 6]);
               const size_t p = d + 8 + data_reserve;
               if (p + packed > cab.size())
                  throw bad("a data block lies outside it");
               packed_all.insert(packed_all.end(), cab.begin() + static_cast<std::ptrdiff_t>(p), cab.begin() + static_cast<std::ptrdiff_t>(p + packed));
               size_all += size;
               d = p + packed;
            }
            if (need > size_all)
               throw bad("a folder is shorter than its files");
            lzx_decode(window_bits, packed_all.data(), packed_all.size(), out, size_all, need, what, check);
         }
         out.reserve(need);
         z_stream z {};
         if (method != 3 && inflateInit2(&z, -MAX_WBITS) != Z_OK)
            throw BuildError("zlib could not start.");
         for (uint16_t b = 0; method != 3 && b < folder.blocks && out.size() < need; b++)
         {
            if (check)
               check();
            if (d + 8 + data_reserve > cab.size())
            {
               inflateEnd(&z);
               throw bad("a data block lies outside it");
            }
            const uint16_t packed = le16(&cab[d + 4]), size = le16(&cab[d + 6]);
            const size_t p = d + 8 + data_reserve;
            if (p + packed > cab.size())
            {
               inflateEnd(&z);
               throw bad("a data block lies outside it");
            }
            if (method == 0)
               out.insert(out.end(), cab.begin() + static_cast<std::ptrdiff_t>(p), cab.begin() + static_cast<std::ptrdiff_t>(p + packed));
            else
            {
               if (packed < 2 || cab[p] != 'C' || cab[p + 1] != 'K')
               {
                  inflateEnd(&z);
                  throw bad("an MSZIP block has no CK");
               }
               inflateReset(&z);
               const size_t dict = std::min<size_t>(out.size(), 32768);
               if (dict)
                  inflateSetDictionary(&z, out.data() + out.size() - dict, static_cast<uInt>(dict));
               const size_t was = out.size();
               out.resize(was + size);
               z.next_in = const_cast<Bytef*>(&cab[p + 2]);
               z.avail_in = packed - 2u;
               z.next_out = out.data() + was;
               z.avail_out = size;
               const int r = inflate(&z, Z_FINISH);
               if ((r != Z_STREAM_END && r != Z_OK && r != Z_BUF_ERROR) || z.avail_out != 0)
               {
                  inflateEnd(&z);
                  throw bad("an MSZIP block does not inflate");
               }
            }
            d = p + packed;
         }
         if (method != 3)
            inflateEnd(&z);
         if (out.size() < need)
            throw bad("a folder is shorter than its files");
         for (auto& [f, c] : members)
         {
            if (static_cast<int64_t>(c.size) != f->size)
               throw bad(f->key + "'s size is not the File table's");
            std::vector<uint8_t> bytes(out.begin() + c.offset, out.begin() + c.offset + c.size);
            take(*f, bytes);
         }
      }
   }
}

} // namespace rombuild
