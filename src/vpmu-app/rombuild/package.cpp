// license:BSD-3-Clause

#include "package.h"

#include "aes.h"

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

} // namespace rombuild
