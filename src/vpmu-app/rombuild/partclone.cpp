// license:BSD-3-Clause

// A partition's backup on an installer image: partclone's image format 0002, packed with Zstandard (partclone.h)
#include "partclone.h"

#include <zstd.h>

#include <algorithm>
#include <cstring>

namespace rombuild
{

namespace
{

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return le32(p) | static_cast<uint64_t>(le32(p + 4)) << 32; }

class RunsStream : public Stream
{
public:
   RunsStream(std::function<std::unique_ptr<ForwardReader>()> open, std::vector<std::array<int64_t, 3>> runs, int64_t length)
      : m_open(std::move(open)), m_runs(std::move(runs)), m_length(length)
   {
      std::sort(m_runs.begin(), m_runs.end(), [](const auto& a, const auto& b) { return a[0] < b[0]; });
   }

   size_t read(uint8_t* b, size_t n) override
   {
      if (m_pos >= m_length || n == 0)
         return 0;
      n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), m_length - m_pos));
      while (m_run < m_runs.size() && m_runs[m_run][0] + m_runs[m_run][2] <= m_pos)
         m_run++;
      if (m_run == m_runs.size() || m_runs[m_run][0] > m_pos)
      {
         // a hole, up to the next run
         const int64_t to = m_run == m_runs.size() ? m_length : m_runs[m_run][0];
         const size_t k = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), to - m_pos));
         std::memset(b, 0, k);
         m_pos += static_cast<int64_t>(k);
         return k;
      }
      const auto& r = m_runs[m_run];
      const int64_t at = r[1] + (m_pos - r[0]);
      const size_t k = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), r[0] + r[2] - m_pos));
      if (!m_reader || m_reader->position > at)
         m_reader = m_open();
      m_reader->skip_to(at);
      m_reader->read_exactly(b, k);
      m_pos += static_cast<int64_t>(k);
      return k;
   }

private:
   std::function<std::unique_ptr<ForwardReader>()> m_open;
   std::vector<std::array<int64_t, 3>> m_runs;
   int64_t m_length;
   int64_t m_pos = 0;
   size_t m_run = 0;
   std::unique_ptr<ForwardReader> m_reader;
};

class ZstdStream : public Stream
{
public:
   ZstdStream(std::unique_ptr<Stream> in, std::string what) : m_in(std::move(in)), m_what(std::move(what)), m_buf(1 << 20)
   {
      m_ds = ZSTD_createDStream();
      if (!m_ds || ZSTD_isError(ZSTD_initDStream(m_ds)))
         throw BuildError("Zstandard's decoder can not be set up (out of memory?)");
   }
   ~ZstdStream() override { ZSTD_freeDStream(m_ds); }

   size_t read(uint8_t* b, size_t n) override
   {
      ZSTD_outBuffer out { b, n, 0 };
      for (;;)
      {
         if (m_ib.pos == m_ib.size && !m_eof)
         {
            const size_t got = m_in->read(m_buf.data(), m_buf.size());
            if (got == 0)
               m_eof = true;
            m_ib = { m_buf.data(), got, 0 };
         }
         const size_t was = out.pos;
         const size_t r = ZSTD_decompressStream(m_ds, &out, &m_ib);
         if (ZSTD_isError(r))
            throw InvalidData(m_what + " is damaged: its Zstandard data does not decode (" + ZSTD_getErrorName(r) + ")");
         m_left = r;
         if (out.pos > 0 || n == 0)
            return out.pos;
         if (m_eof && m_ib.pos == m_ib.size && out.pos == was)
         {
            if (m_left != 0)
               throw EndOfStream(m_what + " ends in the middle of its Zstandard data: it is not all there");
            return 0;
         }
      }
   }

private:
   std::unique_ptr<Stream> m_in;
   std::string m_what;
   std::vector<uint8_t> m_buf;
   ZSTD_DStream* m_ds = nullptr;
   ZSTD_inBuffer m_ib { nullptr, 0, 0 };
   bool m_eof = false;
   size_t m_left = 0;   // 0: the last frame is done
};

} // namespace

std::unique_ptr<Stream> open_runs(std::function<std::unique_ptr<ForwardReader>()> open, std::vector<std::array<int64_t, 3>> runs,
   int64_t length)
{
   return std::make_unique<RunsStream>(std::move(open), std::move(runs), length);
}

std::unique_ptr<Stream> open_zstd(std::unique_ptr<Stream> in, const std::string& what)
{
   return std::make_unique<ZstdStream>(std::move(in), what);
}

// The header (110 bytes): "partclone-image", partclone's version, the format's ("0002"), 0xC0DE (little-endian),
// the file system's name, the device's size, its blocks, those in use (twice), the block size, the feature
// fields' size, the image's version, the CPU's bits, the checksum's kind (0 none, 0x20 CRC32), its size, the blocks
// it covers, whether it starts anew for each run, the bitmap's kind (1 a bit per block, 8 a byte), then its own CRC32.
// The bitmap and its CRC32 follow, then the used blocks, a CRC32 after each run of them (and after the last, short
// one). partclone's CRC32 is zlib's without its last inversion
IsoExtent iso_find(const fs::path& iso, const std::string& path)
{
   constexpr int64_t sector = 2048;
   try
   {
      File f(iso);
      auto read = [&f](int64_t at, size_t n) {
         std::vector<uint8_t> b(n);
         f.seek(at);
         if (f.read(b.data(), n) != n)
            b.clear();
         return b;
      };
      // the volume descriptors from sector 16: Joliet's is a supplementary one (type 2) whose escapes say UCS-2
      int64_t dir = -1, dir_length = 0;
      for (int64_t s = 16; s < 64 && dir < 0; s++)
      {
         const auto d = read(s * sector, sector);
         if (d.size() != sector || std::memcmp(&d[1], "CD001", 5) != 0 || d[0] == 255)
            break;
         if (d[0] == 2 && d[88] == '%' && d[89] == '/' && (d[90] == '@' || d[90] == 'C' || d[90] == 'E'))
         {
            dir = le32(&d[156 + 2]) * sector;
            dir_length = le32(&d[156 + 10]);
         }
      }
      if (dir < 0)
         return {};
      // each name of the path in its directory: a record's length, its data's sector and length, its flags (2: a
      // directory, 0x80: more extents follow) and its name, UCS-2 big-endian, ";1" after a file's
      size_t from = path.find_first_not_of('/');
      while (from != std::string::npos)
      {
         const size_t end = path.find('/', from);
         const std::string want = path.substr(from, end == std::string::npos ? std::string::npos : end - from);
         from = end == std::string::npos ? end : path.find_first_not_of('/', end);
         if (dir_length <= 0 || dir_length > (64 << 20))
            return {};
         const auto d = read(dir, static_cast<size_t>(dir_length));
         if (d.empty())
            return {};
         bool found = false;
         for (size_t at = 0; at + 33 < d.size() && !found;)
         {
            const size_t len = d[at];
            if (len == 0)   // a record never crosses a sector: the rest of this one is padding
            {
               at = (at / sector + 1) * sector;
               continue;
            }
            if (at + len > d.size() || len < 34 || 33 + static_cast<size_t>(d[at + 32]) > len)
               return {};
            std::string name;
            for (size_t i = 0; i + 1 < d[at + 32]; i += 2)
            {
               const unsigned c = d[at + 33 + i] << 8 | d[at + 34 + i];
               name += c < 0x80 ? static_cast<char>(c) : '?';
            }
            if (const size_t semi = name.find(';'); semi != std::string::npos)
               name.resize(semi);
            const bool is_dir = (d[at + 25] & 2) != 0;
            if (iequals(name, want) && is_dir == (from != std::string::npos))
            {
               if (d[at + 25] & 0x80)
                  return {};
               dir = le32(&d[at + 2]) * sector;
               dir_length = le32(&d[at + 10]);
               found = true;
            }
            at += len;
         }
         if (!found)
            return {};
      }
      if (dir + dir_length > f.length())
         return {};
      return { dir, dir_length };
   }
   catch (const std::exception&)
   {
      return {};
   }
}

int64_t ext_length(const uint8_t* head, size_t n)
{
   if (n < 2048)
      return 0;
   const uint8_t* sb = head + 1024;
   if (le16(sb + 0x38) != 0xEF53 || le32(sb + 0x18) > 6)
      return 0;
   uint64_t blocks = le32(sb + 4);
   if (le32(sb + 0x60) & 0x80)   // INCOMPAT_64BIT: the count's high half
      blocks |= static_cast<uint64_t>(le32(sb + 0x150)) << 32;
   return static_cast<int64_t>(blocks << (10 + le32(sb + 0x18)));
}

PartcloneStream::PartcloneStream(std::unique_ptr<Stream> in, const std::string& what) : m_in(std::move(in)), m_what(what)
{
   uint8_t h[110];
   take(h, sizeof(h));
   if (std::memcmp(h, "partclone-image", 15) != 0)
      throw InvalidData(m_what + " is not a partclone image");
   if (std::memcmp(h + 30, "0002", 4) != 0 || le16(h + 34) != 0xC0DE)
      throw InvalidData(m_what + " is a partclone image of a format this builder does not read (" + std::string(reinterpret_cast<char*>(h + 30), 4)
         + "; it reads 0002, little-endian)");
   if ((crc32_update(0, h, 106) ^ 0xFFFFFFFFu) != le32(h + 106))
      throw InvalidData(m_what + " is damaged: its header does not match its CRC");
   const char* const fs_name = reinterpret_cast<const char*>(h + 36);
   m_fs.assign(fs_name, std::find(fs_name, fs_name + 16, '\0'));
   m_device = static_cast<int64_t>(le64(h + 52));
   m_total = static_cast<int64_t>(le64(h + 60));
   m_used = static_cast<int64_t>(le64(h + 68));
   m_bs = static_cast<int>(le32(h + 84));
   const uint16_t checksum = le16(h + 96), checksum_size = le16(h + 98);
   m_per = le32(h + 100);
   m_reseed = h[104] != 0;
   const uint8_t bitmap_kind = h[105];
   if (m_bs < 512 || m_bs > (1 << 20) || m_total <= 0 || m_used < 0 || m_used > m_total || m_device < m_total * m_bs
      || m_total > (int64_t(1) << 40) / m_bs)
      throw InvalidData(m_what + " is damaged: its header's sizes do not agree");
   if (checksum == 0x20 && checksum_size == 4 && m_per > 0)
      m_crc = true;
   else if (checksum != 0)
      throw InvalidData(m_what + " checks its blocks in a way this builder does not read (checksum " + std::to_string(checksum) + ")");
   // the bitmap, as a bit per block
   m_bitmap.assign(static_cast<size_t>((m_total + 7) / 8), 0);
   std::vector<uint8_t> raw;
   if (bitmap_kind == 1)
   {
      raw.resize(m_bitmap.size());
      take(raw.data(), raw.size());
      m_bitmap = raw;
      if ((m_total & 7) != 0)
         m_bitmap.back() &= static_cast<uint8_t>((1u << (m_total & 7)) - 1);
   }
   else if (bitmap_kind == 8)
   {
      raw.resize(static_cast<size_t>(m_total));
      take(raw.data(), raw.size());
      for (int64_t i = 0; i < m_total; i++)
         if (raw[static_cast<size_t>(i)] != 0)
            m_bitmap[static_cast<size_t>(i >> 3)] |= static_cast<uint8_t>(1u << (i & 7));
   }
   else
      throw InvalidData(m_what + " keeps its bitmap in a way this builder does not read (" + std::to_string(bitmap_kind) + ")");
   uint8_t c[4];
   take(c, sizeof(c));
   if ((crc32_update(0, raw.data(), raw.size()) ^ 0xFFFFFFFFu) != le32(c))
      throw InvalidData(m_what + " is damaged: its bitmap does not match its CRC");
   int64_t count = 0;
   for (uint8_t v : m_bitmap)
      for (; v; v &= static_cast<uint8_t>(v - 1))
         count++;
   if (count != m_used)
      throw InvalidData(m_what + " is damaged: its bitmap marks " + std::to_string(count) + " blocks used, its header " + std::to_string(m_used));
   m_block.resize(static_cast<size_t>(m_bs));
   m_state = 0xFFFFFFFFu;
}

void PartcloneStream::take(uint8_t* b, size_t n)
{
   while (n > 0)
   {
      const size_t got = m_in->read(b, n);
      if (got == 0)
         throw EndOfStream(m_what + " ends early: it is not all there");
      b += got;
      n -= got;
   }
}

void PartcloneStream::blocks_read(const uint8_t* b, int64_t count)
{
   m_taken += count;
   if (!m_crc)
      return;
   m_state = crc32_update(m_state ^ 0xFFFFFFFFu, b, static_cast<size_t>(count) * static_cast<size_t>(m_bs)) ^ 0xFFFFFFFFu;
   m_in_run += static_cast<uint32_t>(count);
   if (m_in_run == m_per || m_taken == m_used)
      check_run();
}

void PartcloneStream::check_run()
{
   uint8_t c[4];
   take(c, sizeof(c));
   if (m_state != le32(c))
      throw InvalidData(m_what + " is damaged: its blocks " + std::to_string(m_taken - m_in_run) + " to " + std::to_string(m_taken - 1)
         + " (of those in use) do not match their CRC");
   m_in_run = 0;
   if (m_reseed)
      m_state = 0xFFFFFFFFu;
}

size_t PartcloneStream::read(uint8_t* b, size_t n)
{
   if (m_pos >= m_device || n == 0)
      return 0;
   n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), m_device - m_pos));
   size_t done = 0;
   while (done < n)
   {
      const int64_t block = m_pos / m_bs;
      const size_t in = static_cast<size_t>(m_pos % m_bs);
      size_t k = std::min(n - done, static_cast<size_t>(m_bs) - in);
      if (block >= m_total || !used(block))
         std::memset(b + done, 0, k);
      else if (block == m_held)
         std::memcpy(b + done, m_block.data() + in, k);
      else if (in == 0 && k == static_cast<size_t>(m_bs))
      {
         // whole used blocks, one after another, up to the run's CRC: straight into the caller's buffer
         int64_t count = 1;
         const int64_t most = static_cast<int64_t>((n - done) / static_cast<size_t>(m_bs));
         const int64_t run_left = m_crc ? static_cast<int64_t>(m_per - m_in_run) : most;
         while (count < most && count < run_left && block + count < m_total && used(block + count))
            count++;
         k = static_cast<size_t>(count) * static_cast<size_t>(m_bs);
         take(b + done, k);
         blocks_read(b + done, count);
      }
      else
      {
         take(m_block.data(), m_block.size());
         blocks_read(m_block.data(), 1);
         m_held = block;
         std::memcpy(b + done, m_block.data() + in, k);
      }
      done += k;
      m_pos += static_cast<int64_t>(k);
   }
   return done;
}

} // namespace rombuild
