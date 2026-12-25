// license:BSD-3-Clause

#include "package.h"

#include "aes.h"
#include "sets.h"
#include "../sha256.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace rombuild
{

namespace
{

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return le32(p) | static_cast<uint64_t>(le32(p + 4)) << 32; }

// The zip inside a .pkg: each read decrypts the blocks it covers, the block before them (or the IV) read with them
class PkgStream : public Stream
{
public:
   PkgStream(const fs::path& p, const std::array<uint8_t, 32>& key, int64_t zip_length)
      : m_f(p), m_aes(key.data()), m_length(zip_length)
   {
   }
   size_t read(uint8_t* out, size_t n) override
   {
      if (m_at >= m_length)
         return 0;
      n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), m_length - m_at));
      size_t done = 0;
      while (done < n)
      {
         const int64_t block = m_at / 16;
         const size_t skip = static_cast<size_t>(m_at % 16);
         const size_t want = std::min(n - done, k_chunk - skip);
         const size_t blocks = (skip + want + 15) / 16;
         m_buf.resize((blocks + 1) * 16);
         m_f.seek(8 + block * 16);   // the block before: the IV (at 8) for the first
         for (size_t got = 0; got < m_buf.size();)
         {
            const size_t k = m_f.read(m_buf.data() + got, m_buf.size() - got);
            if (k == 0)
               throw EndOfStream("The package ends early.");
            got += k;
         }
         m_aes.cbc_decrypt(m_buf.data(), m_buf.data() + 16, m_buf.data() + 16, blocks * 16);
         std::memcpy(out + done, m_buf.data() + 16 + skip, want);
         done += want;
         m_at += static_cast<int64_t>(want);
      }
      return done;
   }
   bool seekable() const override { return true; }
   void seek(int64_t at) override { m_at = std::clamp<int64_t>(at, 0, m_length); }
   // the bytes after the zip, to the end of its last block (the padding)
   std::vector<uint8_t> padding()
   {
      const int64_t end = (m_length + 15) / 16 * 16;
      if (end == m_length)
         return {};
      std::vector<uint8_t> b(16);
      m_f.seek(8 + (end / 16 - 1) * 16);
      if (m_f.read(b.data(), 16) != 16)
         throw EndOfStream("The package ends early.");
      std::vector<uint8_t> c(16);
      if (m_f.read(c.data(), 16) != 16)
         throw EndOfStream("The package ends early.");
      m_aes.cbc_decrypt(b.data(), c.data(), c.data(), 16);
      return std::vector<uint8_t>(c.begin() + (16 - (end - m_length)), c.end());
   }

private:
   static constexpr size_t k_chunk = 1 << 20;
   File m_f;
   Aes256Decrypt m_aes;
   int64_t m_length, m_at = 0;
   std::vector<uint8_t> m_buf;
};

// The files of a zip one after another (open_zip_members)
class MembersStream : public Stream
{
public:
   MembersStream(std::function<std::unique_ptr<Stream>()> open, std::vector<ZipMember> members, std::string what, std::function<void()> check)
      : m_open(std::move(open)), m_members(std::move(members)), m_what(std::move(what)), m_check(std::move(check)), m_in(1 << 18)
   {
      std::memset(&m_z, 0, sizeof(m_z));
      if (inflateInit2(&m_z, -MAX_WBITS) != Z_OK)
         throw BuildError("zlib could not start.");
   }
   ~MembersStream() override { inflateEnd(&m_z); }

   size_t read(uint8_t* out, size_t n) override
   {
      size_t produced = 0;
      while (produced < n)
      {
         if (!m_current && !start_next())
            break;
         const ZipMember& m = m_members[m_next - 1];
         const size_t room = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n - produced), m_out_left));
         size_t got = 0;
         if (m.method == 0)
         {
            got = m_zip->read(out + produced, room);
            if (got == 0)
               throw InvalidData(m.name + " in " + m_what + " ends early.");
         }
         else
         {
            m_z.next_out = out + produced;
            m_z.avail_out = static_cast<uInt>(room);
            while (m_z.avail_out > 0)
            {
               if (m_z.avail_in == 0 && m_in_left > 0)
               {
                  const size_t k = m_zip->read(m_in.data(), static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(m_in.size()), m_in_left)));
                  if (k == 0)
                     throw InvalidData(m.name + " in " + m_what + " ends early.");
                  m_in_left -= static_cast<int64_t>(k);
                  m_z.next_in = m_in.data();
                  m_z.avail_in = static_cast<uInt>(k);
               }
               const uInt before = m_z.avail_out;
               const int r = inflate(&m_z, Z_NO_FLUSH);
               if (r == Z_STREAM_END)
                  break;
               if (r != Z_OK && r != Z_BUF_ERROR)
                  throw InvalidData(m.name + " in " + m_what + " is damaged (its compressed data does not inflate).");
               if (m_z.avail_out == before && m_z.avail_in == 0 && m_in_left == 0)
                  throw InvalidData(m.name + " in " + m_what + " ends early.");
            }
            got = room - m_z.avail_out;
            if (got == 0)
               throw InvalidData(m.name + " in " + m_what + " is shorter than its header says.");
         }
         m_crc = static_cast<uint32_t>(crc32(m_crc, out + produced, static_cast<uInt>(got)));
         produced += got;
         m_out_left -= static_cast<int64_t>(got);
         if (m_out_left == 0)
            finish();
      }
      return produced;
   }

private:
   bool start_next()
   {
      while (m_next < m_members.size())
      {
         if (m_check)
            m_check();
         const ZipMember& m = m_members[m_next++];
         if (!m_zip)
            m_zip = m_open();
         const std::vector<uint8_t> h = read_stream_at(*m_zip, m.header_at, 30);
         if (le32(h.data()) != 0x04034b50)
            throw InvalidData(m.name + " in " + m_what + ": its local header is not where the zip's directory says.");
         m_zip->seek(m.header_at + 30 + le16(&h[26]) + le16(&h[28]));
         m_in_left = m.packed;
         m_out_left = m.size;
         m_crc = 0;
         m_z.avail_in = 0;
         inflateReset(&m_z);
         m_current = true;
         if (m.size == 0)
         {
            finish();
            continue;
         }
         return true;
      }
      return false;
   }
   void finish()
   {
      const ZipMember& m = m_members[m_next - 1];
      if (m_crc != m.crc)
         throw InvalidData(m.name + " in " + m_what + " is damaged: its CRC does not match the zip's.");
      m_current = false;
   }

   std::function<std::unique_ptr<Stream>()> m_open;
   std::vector<ZipMember> m_members;
   std::string m_what;
   std::function<void()> m_check;
   std::unique_ptr<Stream> m_zip;
   size_t m_next = 0;
   bool m_current = false;
   int64_t m_in_left = 0, m_out_left = 0;
   uint32_t m_crc = 0;
   z_stream m_z;
   std::vector<uint8_t> m_in;
};

} // namespace

// ---------- Spooky Pinball's .pkg

int64_t spooky_pkg_zip_length(const fs::path& p)
{
   std::error_code ec;
   const auto length = fs::file_size(p, ec);
   if (ec || length < 24 + 16)
      return -1;
   File f(p);
   uint8_t h[8];
   if (f.read(h, 8) != 8)
      return -1;
   const uint64_t zip = le64(h);
   if (zip == 0 || zip > length)
      return -1;
   return 24 + (zip + 15) / 16 * 16 == length ? static_cast<int64_t>(zip) : -1;
}

bool spooky_pkg_is_gzip(const fs::path& p)
{
   try
   {
      File f(p);
      uint8_t h[3] {};
      return f.read(h, sizeof(h)) == sizeof(h) && h[0] == 0x1f && h[1] == 0x8b && h[2] == 8;
   }
   catch (const std::exception&)
   {
      return false;
   }
}

// What a copy from a page, a mail or a text file brings along around a key: spaces (a web page's too), a line's end, a
// text file's byte order mark; and one pair of quotes
static std::string bare_key(std::string t)
{
   const auto trim = [&t] {
      static const char* const around[] = { " ", "\t", "\r", "\n", "\xC2\xA0", "\xE2\x80\x8B", "\xEF\xBB\xBF" };
      for (bool again = true; again;)
      {
         again = false;
         for (const std::string s : around)
         {
            if (t.size() >= s.size() && t.compare(0, s.size(), s) == 0)
               t.erase(0, s.size()), again = true;
            if (t.size() >= s.size() && t.compare(t.size() - s.size(), s.size(), s) == 0)
               t.erase(t.size() - s.size()), again = true;
         }
      }
   };
   trim();
   if (t.size() >= 2 && t.front() == t.back() && (t.front() == '"' || t.front() == '\''))
   {
      t = t.substr(1, t.size() - 2);
      trim();
   }
   return t;
}

// The hex digits of a key written as such, whatever spaces, commas and 0x stand between them; empty when it holds
// anything else
static std::string hex_digits(const std::string& t)
{
   std::string digits;
   for (size_t i = 0; i < t.size(); i++)
   {
      const char c = t[i];
      if (c == '0' && i + 1 < t.size() && (t[i + 1] == 'x' || t[i + 1] == 'X') && digits.size() % 2 == 0)
         i++;
      else if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))
         digits += c;
      else if (c != ' ' && c != ',' && c != '\t')
         return {};
   }
   return digits;
}

const char* const spooky_pkg_key_format = "The key is 32 characters, or the same key as 64 hex digits (0-9, a-f).";
const char* const video_key_format = "The key is 32 hex digits (0-9, a-f).";

std::array<uint8_t, 32> spooky_pkg_key(const std::string& typed)
{
   std::string line = typed;
   while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
      line.pop_back();
   // 32 characters are the key as they are, whatever they are; else without what came along around them
   const std::string t = line.size() == 32 ? line : bare_key(line);
   std::array<uint8_t, 32> key {};
   if (t.size() == 32)
   {
      std::memcpy(key.data(), t.data(), 32);
      return key;
   }
   const std::string hex = hex_digits(t);
   if (hex.size() == 64)
   {
      for (size_t i = 0; i < 32; i++)
         key[i] = static_cast<uint8_t>(std::stoi(hex.substr(2 * i, 2), nullptr, 16));
      return key;
   }
   throw BuildError("What was typed is " + std::to_string(t.size()) + (t.size() == 1 ? " character" : " characters") + " long. " + spooky_pkg_key_format);
}

std::string video_key_digits(const std::string& typed)
{
   const std::string hex = hex_digits(bare_key(typed));
   return hex.size() == 32 ? hex : std::string();
}

std::unique_ptr<Stream> open_spooky_pkg(const fs::path& p, const std::array<uint8_t, 32>& key)
{
   const int64_t length = spooky_pkg_zip_length(p);
   if (length < 0)
      throw BuildError(name_of(p) + " is not a Spooky Pinball update package.");
   auto s = std::make_unique<PkgStream>(p, key, length);
   // A key that opens it gives a zip: its first file's header, and spaces after the zip
   uint8_t head[4];
   const size_t n = s->read(head, 4);
   const std::vector<uint8_t> pad = s->padding();
   if (n != 4 || le32(head) != 0x04034b50 || std::any_of(pad.begin(), pad.end(), [](uint8_t c) { return c != ' '; }))
      throw BuildError("That key does not open " + name_of(p) + ". Check the key and type it again.");
   s->seek(0);
   return s;
}

// ---------- zips

std::vector<uint8_t> read_stream_at(Stream& s, int64_t at, size_t n)
{
   s.seek(at);
   std::vector<uint8_t> b(n);
   for (size_t got = 0; got < n;)
   {
      const size_t k = s.read(b.data() + got, n - got);
      if (k == 0)
         throw EndOfStream("The zip ends early.");
      got += k;
   }
   return b;
}

std::vector<ZipMember> list_zip(Stream& zip, int64_t length, const std::string& what)
{
   const auto damaged = [&what](const std::string& why) { return InvalidData(what + " is not a zip VPMU can read: " + why + "."); };
   // the end record: the last one whose comment reaches the end
   const int64_t tail_at = std::max<int64_t>(0, length - (22 + 0xFFFF));
   const std::vector<uint8_t> tail = read_stream_at(zip, tail_at, static_cast<size_t>(length - tail_at));
   int64_t end = -1;
   for (int64_t i = static_cast<int64_t>(tail.size()) - 22; i >= 0; i--)
      if (le32(&tail[static_cast<size_t>(i)]) == 0x06054b50 && i + 22 + le16(&tail[static_cast<size_t>(i) + 20]) == static_cast<int64_t>(tail.size()))
      {
         end = i;
         break;
      }
   if (end < 0)
      throw damaged("it has no end record");
   const uint8_t* e = &tail[static_cast<size_t>(end)];
   uint64_t count = le16(e + 10), dir_size = le32(e + 12), dir_at = le32(e + 16);
   if (count == 0xFFFF || dir_size == 0xFFFFFFFF || dir_at == 0xFFFFFFFF)
   {
      const int64_t locator = tail_at + end - 20;
      if (locator < 0)
         throw damaged("its zip64 end record is missing");
      const std::vector<uint8_t> l = read_stream_at(zip, locator, 20);
      if (le32(l.data()) != 0x07064b50)
         throw damaged("its zip64 end record is missing");
      const std::vector<uint8_t> z = read_stream_at(zip, static_cast<int64_t>(le64(&l[8])), 56);
      if (le32(z.data()) != 0x06064b50)
         throw damaged("its zip64 end record is damaged");
      count = le64(&z[32]);
      dir_size = le64(&z[40]);
      dir_at = le64(&z[48]);
   }
   if (dir_at + dir_size > static_cast<uint64_t>(length) || dir_size > (1u << 30))
      throw damaged("its directory lies outside it");
   const std::vector<uint8_t> dir = read_stream_at(zip, static_cast<int64_t>(dir_at), static_cast<size_t>(dir_size));
   std::vector<ZipMember> out;
   size_t at = 0;
   for (uint64_t i = 0; i < count; i++)
   {
      if (at + 46 > dir.size() || le32(&dir[at]) != 0x02014b50)
         throw damaged("its directory is damaged");
      const uint8_t* c = &dir[at];
      const size_t name_len = le16(c + 28), extra_len = le16(c + 30), comment_len = le16(c + 32);
      if (at + 46 + name_len + extra_len + comment_len > dir.size())
         throw damaged("its directory is damaged");
      ZipMember m;
      m.name.assign(reinterpret_cast<const char*>(c + 46), name_len);
      const uint16_t flags = le16(c + 8);
      m.method = le16(c + 10);
      m.crc = le32(c + 16);
      uint64_t packed = le32(c + 20), size = le32(c + 24), header = le32(c + 42);
      // zip64: the fields the header marks 0xFFFFFFFF, in this order
      for (size_t x = at + 46 + name_len; x + 4 <= at + 46 + name_len + extra_len;)
      {
         const uint16_t id = le16(&dir[x]), len = le16(&dir[x + 2]);
         if (id == 0x0001)
         {
            size_t f = x + 4;
            const size_t stop = x + 4 + len;
            if (size == 0xFFFFFFFF && f + 8 <= stop)
               size = le64(&dir[f]), f += 8;
            if (packed == 0xFFFFFFFF && f + 8 <= stop)
               packed = le64(&dir[f]), f += 8;
            if (header == 0xFFFFFFFF && f + 8 <= stop)
               header = le64(&dir[f]);
         }
         x += 4 + len;
      }
      at += 46 + name_len + extra_len + comment_len;
      if (!m.name.empty() && m.name.back() == '/')
         continue;   // a folder
      if (flags & 1)
         throw BuildError(m.name + " in " + what + " is encrypted.");
      if (m.method != 0 && m.method != 8)
         throw BuildError(m.name + " in " + what + " is compressed with method " + std::to_string(m.method) + ", which VPMU does not read.");
      m.size = static_cast<int64_t>(size);
      m.packed = static_cast<int64_t>(packed);
      m.header_at = static_cast<int64_t>(header);
      if (m.header_at + 30 + m.packed > length || (m.method == 0 && m.packed != m.size))
         throw damaged(m.name + "'s entry is damaged");
      out.push_back(std::move(m));
   }
   return out;
}

std::unique_ptr<Stream> open_zip_members(std::function<std::unique_ptr<Stream>()> open, std::vector<ZipMember> members, const std::string& what,
   std::function<void()> check)
{
   return std::make_unique<MembersStream>(std::move(open), std::move(members), what, std::move(check));
}

std::vector<uint8_t> read_zip_member(std::function<std::unique_ptr<Stream>()> open, const ZipMember& member, const std::string& what)
{
   MembersStream s(std::move(open), { member }, what, nullptr);
   std::vector<uint8_t> b(static_cast<size_t>(member.size));
   for (size_t got = 0; got < b.size();)
   {
      const size_t k = s.read(b.data() + got, b.size() - got);
      if (k == 0)
         throw InvalidData(member.name + " in " + what + " ends early.");
      got += k;
   }
   return b;
}

// ---------- Godot

static constexpr uint32_t k_gdpc = 0x43504447;   // "GDPC", as Godot writes it (little-endian)

GodotPack godot_pack_at_end(const ReadAt& read, int64_t length)
{
   GodotPack p;
   if (length < 12 + 24)
      return p;
   const std::vector<uint8_t> t = read(length - 12, 12);
   if (t.size() < 12)
      return p;
   const uint64_t size = le64(t.data());
   if (le32(&t[8]) != k_gdpc || size < 24 || size > static_cast<uint64_t>(length - 12))
      return p;
   const int64_t at = length - 12 - static_cast<int64_t>(size);
   const std::vector<uint8_t> h = read(at, 24);
   if (h.size() < 24 || le32(h.data()) != k_gdpc)
      return p;
   p.at = at;
   p.format = le32(&h[4]);
   p.version = std::to_string(le32(&h[8])) + "." + std::to_string(le32(&h[12])) + "." + std::to_string(le32(&h[16]));
   p.flags = p.format >= 2 ? le32(&h[20]) : 0;
   return p;
}

std::string godot_pack_problem(const GodotPack& pack, const std::string& version)
{
   if (pack.at < 0)
      return "it ends with no Godot pack";
   if (pack.format < 2 || pack.format > 3)
      return "its Godot pack is of format " + std::to_string(pack.format) + ", which VPMU does not read";
   if (pack.version != version)
      return "its Godot pack is Godot " + pack.version + "'s, not " + version + "'s";
   if (pack.flags & 1)
      return "its Godot pack's directory is encrypted";
   if (!(pack.flags & 2))
      return "its Godot pack counts its files' places from the program's start: it opens nowhere else";
   return "";
}

std::vector<uint8_t> godot_pack_trailer(int64_t pack_at, int64_t trailer_at)
{
   const uint64_t size = static_cast<uint64_t>(trailer_at - pack_at);
   std::vector<uint8_t> t(12);
   for (int i = 0; i < 8; i++)
      t[static_cast<size_t>(i)] = static_cast<uint8_t>(size >> (8 * i));
   for (int i = 0; i < 4; i++)
      t[static_cast<size_t>(8 + i)] = static_cast<uint8_t>(k_gdpc >> (8 * i));
   return t;
}

std::string godot_pack_copy_problem(const GodotPack& pack, const std::string& version)
{
   if (pack.at < 0)
      return "it ends with no Godot pack";
   if (pack.format != 2)
      return "its Godot pack is of format " + std::to_string(pack.format) + ", whose directory VPMU does not copy";
   if (pack.version != version)
      return "its Godot pack is Godot " + pack.version + "'s, not " + version + "'s";
   if (pack.flags & 1)
      return "its Godot pack's directory is encrypted";
   return "";
}

// Format 2's header: "GDPC", the format, the version's three numbers, the flags, the files' base (8 bytes), 16 words
// kept for later, the count of files; then each file's entry: its path's length (padded to 4), the path, its place
// from the base and its size (8 bytes each), its MD5, its flags
std::vector<uint8_t> godot_pack_directory_moved(const ReadAt& read, const GodotPack& pack, int64_t length, int64_t move)
{
   constexpr size_t k_header = 100, k_most = size_t(64) << 20;   // a directory of more than 64 MB: not Godot's
   if (pack.at < 0 || pack.format != 2 || (pack.flags & 1))
      throw InvalidData("not a pack VPMU copies the directory of");
   std::vector<uint8_t> d = read(pack.at, k_header);
   if (d.size() < k_header || le32(d.data()) != k_gdpc)
      throw InvalidData("the pack's header ends early");
   const uint64_t base = le64(&d[24]);
   const uint32_t count = le32(&d[96]);
   const bool from_pack = (pack.flags & 2) != 0;   // the files' places count from the pack's start (Godot 4.2 on)
   const int64_t first = (from_pack ? pack.at : 0) + static_cast<int64_t>(base);
   if (base > static_cast<uint64_t>(length) || first < pack.at + static_cast<int64_t>(k_header) || first > length || count > 1000000)
      throw InvalidData("the pack's header is not Godot's");
   // the entries, read in parts
   int64_t at = pack.at + static_cast<int64_t>(k_header);
   std::vector<uint8_t> part;
   size_t used = 0;
   auto take = [&](size_t n) -> const uint8_t* {
      if (part.size() - used < n)
      {
         part.erase(part.begin(), part.begin() + static_cast<std::ptrdiff_t>(used));
         used = 0;
         const size_t want = std::max<size_t>(n - part.size(), size_t(1) << 16);
         const std::vector<uint8_t> more = read(at, static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(want), length - at)));
         at += static_cast<int64_t>(more.size());
         part.insert(part.end(), more.begin(), more.end());
         if (part.size() < n)
            throw InvalidData("the pack's directory ends early");
      }
      const uint8_t* p = part.data() + used;
      used += n;
      d.insert(d.end(), p, p + n);
      if (d.size() > k_most)
         throw InvalidData("the pack's directory is too large");
      return d.data() + d.size() - n;
   };
   for (uint32_t i = 0; i < count; i++)
   {
      const uint32_t path = le32(take(4));
      if (path == 0 || path > 4096)
         throw InvalidData("a path in the pack's directory is not Godot's");
      take(path);
      const uint8_t* e = take(8 + 8 + 16 + 4);
      const uint64_t ofs = le64(e), size = le64(e + 8);
      if (ofs > static_cast<uint64_t>(length) || size > static_cast<uint64_t>(length) || first + static_cast<int64_t>(ofs) + static_cast<int64_t>(size) > length)
         throw InvalidData("a file of the pack lies past the end of the program");
   }
   if (pack.at + static_cast<int64_t>(d.size()) > first)
      throw InvalidData("the pack's directory runs into its files");
   // the files' base, moved: a pack that counts from its own start is read where it lies, with no copy, and is not moved
   if (!from_pack)
   {
      const uint64_t moved = base + static_cast<uint64_t>(move);
      for (int i = 0; i < 8; i++)
         d[24 + static_cast<size_t>(i)] = static_cast<uint8_t>(moved >> (8 * i));
   }
   return d;
}

std::vector<uint8_t> godot_release_build(const ReadAt& read, const GodotEngine& e)
{
   const std::string what = e.templates;
   if (e.size <= 0 || !*e.sha256)
      throw BuildError(std::string("VPMU does not know yet where Godot ") + e.version + "'s release build for Windows is in " + what + ".");
   const std::string other = what + " is not Godot's export templates of " + e.version + " as Godot published them: ";
   const std::vector<uint8_t> h = read(e.header_at, 30);
   if (h.size() < 30)
      throw BuildError(other + "it ends early.");
   const size_t name_len = le16(&h[26]), extra_len = le16(&h[28]);
   if (le32(h.data()) != 0x04034b50 || name_len != std::strlen(e.member))
      throw BuildError(other + e.member + " is not where they have it.");
   // the header and the data, in parts of 8 MB
   auto all = std::make_shared<std::vector<uint8_t>>();
   const size_t total = 30 + name_len + extra_len + static_cast<size_t>(e.packed);
   all->reserve(total);
   while (all->size() < total)
   {
      const std::vector<uint8_t> part = read(e.header_at + static_cast<int64_t>(all->size()), std::min<size_t>(total - all->size(), 8 << 20));
      if (part.empty())
         throw BuildError(other + "it ends early.");
      all->insert(all->end(), part.begin(), part.end());
   }
   if (std::memcmp(all->data() + 30, e.member, name_len) != 0)
      throw BuildError(other + e.member + " is not where they have it.");
   ZipMember m;
   m.name = e.member;
   m.size = e.size;
   m.packed = e.packed;
   m.method = e.method;
   m.crc = e.crc;
   std::vector<uint8_t> b;
   try
   {
      b = read_zip_member([all] { return std::make_unique<MemoryStream>(all); }, m, what);
   }
   catch (const InvalidData& x)
   {
      throw BuildError(other + x.what());
   }
   if (sha256_hex(std::string_view(reinterpret_cast<const char*>(b.data()), b.size())) != e.sha256)
      throw BuildError(other + "its " + e.member + " is not the one VPMU takes (its SHA-256 differs).");
   return b;
}

// ---------- OpenPGP

namespace
{

// A packet's header, as read from `next` (a byte at a time): its tag, and its body's length - one part of it when
// more follow (partial), to the end of the data when it says none (indeterminate)
struct PgpHeader
{
   int tag = -1;
   int64_t length = 0;
   bool partial = false, indeterminate = false;
};

template <class Next> int64_t pgp_new_length(uint8_t first, bool& partial, Next next)
{
   partial = false;
   if (first < 192)
      return first;
   if (first < 224)
      return ((first - 192) << 8) + next() + 192;
   if (first == 255)
   {
      int64_t v = 0;
      for (int i = 0; i < 4; i++)
         v = v << 8 | next();
      return v;
   }
   partial = true;
   return int64_t(1) << (first & 0x1f);
}

template <class Next> PgpHeader pgp_header(Next next)
{
   PgpHeader h;
   const uint8_t b = next();
   if (!(b & 0x80))
      return h;
   if (b & 0x40)
   {
      h.tag = b & 0x3f;
      h.length = pgp_new_length(next(), h.partial, next);
      return h;
   }
   h.tag = (b >> 2) & 0x0f;
   const int kind = b & 3;
   if (kind == 3)
      h.indeterminate = true;
   else
      for (int i = 0; i < (1 << kind); i++)
         h.length = h.length << 8 | next();
   return h;
}

constexpr int k_pgp_skesk = 3, k_pgp_literal = 11, k_pgp_marker = 10, k_pgp_compressed = 8, k_pgp_sed = 9, k_pgp_seipd = 18;
constexpr uint8_t k_pgp_aes256 = 9, k_pgp_sha1 = 2, k_pgp_sha256 = 8;

// SHA-1 (FIPS 180-4), only to make a key of a passphrase as OpenPGP files do with it (S2K): nothing here needs it to
// resist collisions
struct Sha1
{
   uint32_t h[5] { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
   uint8_t block[64] {};
   size_t used = 0;
   uint64_t total = 0;

   static uint32_t rotl(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

   void compress()
   {
      uint32_t w[80];
      for (int i = 0; i < 16; i++)
         w[i] = static_cast<uint32_t>(block[4 * i]) << 24 | static_cast<uint32_t>(block[4 * i + 1]) << 16
              | static_cast<uint32_t>(block[4 * i + 2]) << 8 | block[4 * i + 3];
      for (int i = 16; i < 80; i++)
         w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
      uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
      for (int i = 0; i < 80; i++)
      {
         const uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
         const uint32_t k = i < 20 ? 0x5A827999 : i < 40 ? 0x6ED9EBA1 : i < 60 ? 0x8F1BBCDC : 0xCA62C1D6;
         const uint32_t t = rotl(a, 5) + f + e + k + w[i];
         e = d;
         d = c;
         c = rotl(b, 30);
         b = a;
         a = t;
      }
      h[0] += a;
      h[1] += b;
      h[2] += c;
      h[3] += d;
      h[4] += e;
      std::memset(w, 0, sizeof(w));
   }

   void update(const uint8_t* p, size_t n)
   {
      total += n;
      while (n > 0)
      {
         const size_t take = std::min(n, sizeof(block) - used);
         std::memcpy(block + used, p, take);
         used += take;
         p += take;
         n -= take;
         if (used == sizeof(block))
         {
            compress();
            used = 0;
         }
      }
   }

   std::array<uint8_t, 20> digest()
   {
      const uint64_t bits = total * 8;
      const uint8_t one = 0x80, zero = 0;
      update(&one, 1);
      while (used != 56)
         update(&zero, 1);
      uint8_t length[8];
      for (int i = 0; i < 8; i++)
         length[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
      update(length, 8);
      std::array<uint8_t, 20> out;
      for (size_t i = 0; i < out.size(); i++)
         out[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
      std::memset(block, 0, sizeof(block));
      std::memset(h, 0, sizeof(h));
      return out;
   }
};

// The message's passphrase packet: how the key is made of the passphrase (S2K: 0 simple, 1 salted, 3 iterated and
// salted; with SHA-256 or SHA-1), and where the encrypted data's packet starts
struct PgpMessage
{
   uint8_t s2k = 0, hash = 0, salt[8] {}, count = 0;
   int64_t data_at = 0;
};

PgpMessage pgp_parse(File& f, const std::string& file)
{
   const int64_t length = f.length();
   int64_t at = 0;
   const auto next = [&f, &at, length, &file]() -> uint8_t {
      uint8_t b;
      if (at >= length || f.read(&b, 1) != 1)
         throw BuildError(file + " ends early. Is the file complete?");
      at++;
      return b;
   };
   const std::string other = file + " is not a file VPMU can open: ";
   PgpHeader h;
   for (;;)
   {
      f.seek(at);
      h = pgp_header(next);
      if (h.tag != k_pgp_marker)
         break;
      at += h.length;
   }
   if (h.tag != k_pgp_skesk || h.partial || h.indeterminate || h.length < 4 || h.length > 64)
      throw BuildError(other + "it is not encrypted with a passphrase alone (OpenPGP).");
   uint8_t body[64];
   for (int64_t i = 0; i < h.length; i++)
      body[i] = next();
   if (body[0] != 4 || body[1] != k_pgp_aes256)
      throw BuildError(other + "its cipher is not AES-256.");
   PgpMessage m;
   m.s2k = body[2];
   m.hash = body[3];
   const size_t s2k_size = m.s2k == 0 ? 2 : m.s2k == 1 ? 10 : m.s2k == 3 ? 11 : 0;
   if (!s2k_size || (body[3] != k_pgp_sha256 && body[3] != k_pgp_sha1))
      throw BuildError(other + "its key is not made of the passphrase with SHA-256 or SHA-1.");
   if (static_cast<size_t>(h.length) != 2 + s2k_size)
      throw BuildError(other + "its key is a session key of its own, not the passphrase's.");
   if (m.s2k >= 1)
      std::memcpy(m.salt, body + 4, 8);
   if (m.s2k == 3)
      m.count = body[12];
   m.data_at = at;
   return m;
}

// S2K: the passphrase, after the salt, hashed - repeated to the count's bytes when iterated. SHA-1's 20 bytes are too
// few for AES-256's key: the rest is the first 12 of a second hash of the same after one zero byte (RFC 4880 3.7.1.1)
std::array<uint8_t, 32> pgp_key(const PgpMessage& m, const std::string& passphrase)
{
   std::string data;
   if (m.s2k >= 1)
      data.assign(reinterpret_cast<const char*>(m.salt), 8);
   data += passphrase;
   size_t count = data.size();
   if (m.s2k == 3)
      count = std::max(count, static_cast<size_t>(16 + (m.count & 15)) << ((m.count >> 4) + 6));
   std::string hashed;
   hashed.reserve(count);
   while (hashed.size() < count)
      hashed.append(data, 0, std::min(data.size(), count - hashed.size()));
   std::array<uint8_t, 32> key {};
   if (m.hash == k_pgp_sha1)
   {
      for (size_t zeros = 0, at = 0; at < key.size(); zeros++)
      {
         Sha1 sha;
         const uint8_t zero = 0;
         for (size_t i = 0; i < zeros; i++)
            sha.update(&zero, 1);
         sha.update(reinterpret_cast<const uint8_t*>(hashed.data()), hashed.size());
         std::array<uint8_t, 20> d = sha.digest();
         const size_t n = std::min(d.size(), key.size() - at);
         std::memcpy(key.data() + at, d.data(), n);
         d.fill(0);
         at += n;
      }
   }
   else
   {
      std::string hex = sha256_hex(hashed);
      const auto nibble = [](char c) { return static_cast<uint8_t>(c <= '9' ? c - '0' : c - 'a' + 10); };
      for (size_t i = 0; i < 32; i++)
         key[i] = static_cast<uint8_t>(nibble(hex[2 * i]) << 4 | nibble(hex[2 * i + 1]));
      std::fill(hex.begin(), hex.end(), '\0');
   }
   std::fill(hashed.begin(), hashed.end(), '\0');
   std::fill(data.begin(), data.end(), '\0');
   return key;
}

// The encrypted data's packet: SEIPD version 1 (with its integrity packet), not the old kind without one
const char* pgp_data_problem(int tag, int version)
{
   if (tag == k_pgp_sed)
      return "its data has no integrity check (an old OpenPGP kind).";
   if (tag != k_pgp_seipd)
      return "no encrypted data follows its passphrase's packet.";
   if (version != 1)
      return "its encrypted data is of a later kind.";
   return nullptr;
}

// The file the message holds: the encrypted data's packet's body (its parts one after another), decrypted (CFB, the
// IV zeros), its 18 bytes of prefix checked, then the literal packet's data (its parts one after another). The SHA-1
// at the end is not read: the gzip's own check covers the file
class PgpStream : public Stream
{
public:
   PgpStream(const fs::path& p, const std::string& passphrase) : m_f(p), m_file(name_of(p))
   {
      const PgpMessage m = pgp_parse(m_f, m_file);
      std::array<uint8_t, 32> key = pgp_key(m, passphrase);
      m_aes = std::make_unique<Aes256Encrypt>(key.data());
      std::fill(key.begin(), key.end(), uint8_t(0));
      m_f.seek(m.data_at);
      m_left = m_f.length() - m.data_at;
      const PgpHeader h = pgp_header([this] { return file_byte(); });
      m_body = h.indeterminate ? m_left : h.length;
      m_body_partial = h.partial;
      if (const char* why = pgp_data_problem(h.tag, h.tag == k_pgp_seipd ? body_byte() : -1))
         throw BuildError(m_file + " is not a file VPMU can open: " + why);
      m_aes->encrypt_block(m_prev, m_ks);
      uint8_t prefix[18];
      for (uint8_t& b : prefix)
         b = plain_byte();
      if (prefix[14] != prefix[16] || prefix[15] != prefix[17])
         throw WrongKey("That passphrase does not open " + m_file + ". Check it and type it again.");
      const PgpHeader lit = pgp_header([this] { return plain_byte(); });
      if (lit.tag == k_pgp_compressed)
         throw BuildError(m_file + " is not a file VPMU can open: the file in it is compressed.");
      if (lit.tag != k_pgp_literal)
         throw BuildError(m_file + " is not a file VPMU can open: it holds no file.");
      m_lit = lit.indeterminate ? INT64_MAX : lit.length;
      m_lit_partial = lit.partial;
      // the literal data's own header: its format, its name, its date
      lit_byte();
      const int name = lit_byte();
      for (int i = 0; i < name + 4; i++)
         lit_byte();
   }
   size_t read(uint8_t* out, size_t n) override
   {
      size_t done = 0;
      while (done < n)
      {
         if (m_lit == 0 && !next_lit_part())
            break;
         const size_t k = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n - done), m_lit));
         const size_t got = plain(out + done, k);
         if (got == 0)
            break;
         done += got;
         m_lit -= static_cast<int64_t>(got);
      }
      return done;
   }

private:
   uint8_t file_byte()
   {
      uint8_t b;
      if (m_left <= 0 || m_f.read(&b, 1) != 1)
         throw EndOfStream(m_file + " ends early. Is the file complete?");
      m_left--;
      return b;
   }
   bool next_body_part()
   {
      if (!m_body_partial)
         return false;
      m_body = pgp_new_length(file_byte(), m_body_partial, [this] { return file_byte(); });
      return true;
   }
   uint8_t body_byte()
   {
      while (m_body == 0)
         if (!next_body_part())
            throw EndOfStream(m_file + " ends early. Is the file complete?");
      m_body--;
      return file_byte();
   }
   // up to n bytes of the body, decrypted
   size_t plain(uint8_t* out, size_t n)
   {
      size_t done = 0;
      while (done < n)
      {
         while (m_body == 0)
            if (!next_body_part())
               return done;
         const size_t k = static_cast<size_t>(std::min<int64_t>({ static_cast<int64_t>(n - done), m_body, m_left }));
         if (k == 0)
            throw EndOfStream(m_file + " ends early. Is the file complete?");
         const size_t got = m_f.read(out + done, k);
         if (got == 0)
            throw EndOfStream(m_file + " ends early. Is the file complete?");
         m_body -= static_cast<int64_t>(got);
         m_left -= static_cast<int64_t>(got);
         for (size_t i = 0; i < got; i++)
         {
            if (m_at == 16)
            {
               m_aes->encrypt_block(m_prev, m_ks);
               m_at = 0;
            }
            const uint8_t c = out[done + i];
            out[done + i] = static_cast<uint8_t>(c ^ m_ks[m_at]);
            m_prev[m_at++] = c;
         }
         done += got;
      }
      return done;
   }
   uint8_t plain_byte()
   {
      uint8_t b;
      if (plain(&b, 1) != 1)
         throw EndOfStream(m_file + " ends early. Is the file complete?");
      return b;
   }
   bool next_lit_part()
   {
      if (!m_lit_partial)
         return false;
      m_lit = pgp_new_length(plain_byte(), m_lit_partial, [this] { return plain_byte(); });
      return true;
   }
   uint8_t lit_byte()
   {
      while (m_lit == 0)
         if (!next_lit_part())
            throw EndOfStream(m_file + " ends early. Is the file complete?");
      m_lit--;
      return plain_byte();
   }

   File m_f;
   std::string m_file;
   std::unique_ptr<Aes256Encrypt> m_aes;
   int64_t m_left = 0;                 // the file's bytes still to read
   int64_t m_body = 0, m_lit = 0;      // the bytes left of the packets' current parts
   bool m_body_partial = false, m_lit_partial = false;
   uint8_t m_prev[16] {}, m_ks[16] {};  // CFB: the last block of ciphertext (the IV at first), and the cipher of it
   int m_at = 0;                       // the place in the block
};

} // namespace

const char* const openpgp_passphrase_format = "The passphrase is typed as it is: every letter, digit and sign counts, and capitals too.";

bool openpgp_is_passphrase_file(const fs::path& p)
{
   try
   {
      File f(p);
      uint8_t h[3] {};
      if (f.read(h, sizeof(h)) != sizeof(h))
         return false;
      // a session key packet (tag 3), old or new form, of the version that takes a passphrase alone (4)
      return (h[0] == 0x8c && h[2] == 4) || (h[0] == 0xc3 && h[1] < 192 && h[2] == 4);
   }
   catch (const std::exception&)
   {
      return false;
   }
}

std::string openpgp_unreadable(const fs::path& p)
{
   const std::string file = name_of(p);
   try
   {
      File f(p);
      const PgpMessage m = pgp_parse(f, file);
      const int64_t length = f.length();
      int64_t at = m.data_at;
      f.seek(at);
      const auto next = [&f, &at, length, &file]() -> uint8_t {
         uint8_t b;
         if (at >= length || f.read(&b, 1) != 1)
            throw BuildError(file + " ends early. Is the file complete?");
         at++;
         return b;
      };
      const PgpHeader h = pgp_header(next);
      // the version is the body's first byte, in every form of its length
      if (const char* why = pgp_data_problem(h.tag, h.tag == k_pgp_seipd ? next() : -1))
         return file + " is not a file VPMU can open: " + why;
      return "";
   }
   catch (const BuildError& x)
   {
      return x.what();
   }
}

std::unique_ptr<Stream> open_openpgp(const fs::path& p, const std::string& passphrase)
{
   return std::make_unique<PgpStream>(p, passphrase);
}

// ---------- Files signed with a key and not encrypted (OpenPGP)

namespace
{

constexpr int k_pgp_signature = 2, k_pgp_one_pass = 4;

// The literal packet's data: where it starts, its first part's length, and whether more parts follow
struct PgpSigned
{
   int64_t data_at = 0, length = 0;
   bool partial = false;
};

// The message's signature packets (a one-pass one before the file, or the signature itself), its literal packet, and
// in that its own header (its format, its name, its date)
PgpSigned pgp_signed(File& f, const std::string& file)
{
   const int64_t length = f.length();
   int64_t at = 0;
   f.seek(0);
   const auto next = [&f, &at, length, &file]() -> uint8_t {
      uint8_t b;
      if (at >= length || f.read(&b, 1) != 1)
         throw BuildError(file + " ends early. Is the file complete?");
      at++;
      return b;
   };
   for (bool signature = false;;)
   {
      const PgpHeader h = pgp_header(next);
      if ((h.tag == k_pgp_one_pass || h.tag == k_pgp_signature || h.tag == k_pgp_marker) && !h.partial && !h.indeterminate)
      {
         signature = signature || h.tag != k_pgp_marker;
         if (h.length > length - at)
            throw BuildError(file + " ends early. Is the file complete?");
         at += h.length;
         f.seek(at);
         continue;
      }
      if (!signature)
         throw BuildError(file + " is not a file VPMU can open: it is not a signed file.");
      if (h.tag == k_pgp_compressed)
         throw BuildError(file + " is not a file VPMU can open: the file in it is compressed.");
      if (h.tag != k_pgp_literal)
         throw BuildError(file + " is not a file VPMU can open: it holds no file.");
      PgpSigned s;
      s.partial = h.partial;
      int64_t part = h.indeterminate ? length - at : h.length;
      if (part < 6)   // the literal data's own header in its first part: a part is 512 bytes at least
         throw BuildError(file + " is not a file VPMU can open: its file's header is cut.");
      next();
      const int name = next();
      if (part < 6 + name)
         throw BuildError(file + " is not a file VPMU can open: its file's header is cut.");
      at += name + 4;
      f.seek(at);
      s.data_at = at;
      s.length = part - 6 - name;
      return s;
   }
}

class PgpSignedStream : public Stream
{
public:
   explicit PgpSignedStream(const fs::path& p) : m_f(p), m_file(name_of(p))
   {
      const PgpSigned s = pgp_signed(m_f, m_file);
      m_f.seek(s.data_at);
      m_left = m_f.length() - s.data_at;
      m_part = s.length;
      m_partial = s.partial;
   }
   size_t read(uint8_t* out, size_t n) override
   {
      size_t done = 0;
      while (done < n)
      {
         if (m_part == 0)
         {
            if (!m_partial)
               break;
            m_part = pgp_new_length(byte(), m_partial, [this] { return byte(); });
            continue;
         }
         const size_t k = static_cast<size_t>(std::min<int64_t>({ static_cast<int64_t>(n - done), m_part, m_left }));
         if (k == 0)
            throw EndOfStream(m_file + " ends early. Is the file complete?");
         const size_t got = m_f.read(out + done, k);
         if (got == 0)
            throw EndOfStream(m_file + " ends early. Is the file complete?");
         done += got;
         m_part -= static_cast<int64_t>(got);
         m_left -= static_cast<int64_t>(got);
      }
      return done;
   }

private:
   uint8_t byte()
   {
      uint8_t b;
      if (m_left <= 0 || m_f.read(&b, 1) != 1)
         throw EndOfStream(m_file + " ends early. Is the file complete?");
      m_left--;
      return b;
   }

   File m_f;
   std::string m_file;
   int64_t m_left = 0, m_part = 0;   // the file's bytes still to read; the bytes left of the literal data's current part
   bool m_partial = false;
};

} // namespace

bool openpgp_is_signed_file(const fs::path& p)
{
   try
   {
      File f(p);
      uint8_t b = 0;
      if (f.read(&b, 1) != 1 || !(b & 0x80))   // not a packet: a plain gzip's 1F, a zip's 'P'
         return false;
      pgp_signed(f, name_of(p));
      return true;
   }
   catch (const std::exception&)
   {
      return false;
   }
}

std::unique_ptr<Stream> open_openpgp_signed(const fs::path& p)
{
   return std::make_unique<PgpSignedStream>(p);
}

} // namespace rombuild
