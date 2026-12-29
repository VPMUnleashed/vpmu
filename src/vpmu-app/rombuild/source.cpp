// license:BSD-3-Clause

// The ROM builder's inputs (source.h)

#include "source.h"

#include "7z.h"
#include "7zCrc.h"
#include "Alloc.h"
#include "Lzma2Dec.h"
#include "LzmaDec.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#include <io.h>
#endif

namespace rombuild
{

std::string name_of(const fs::path& p)
{
   return u8(p.filename());
}

uint32_t crc32_update(uint32_t crc, const uint8_t* b, size_t n)
{
   while (n > 0)
   {
      const uInt step = static_cast<uInt>(std::min<size_t>(n, 1u << 30));
      crc = static_cast<uint32_t>(crc32(crc, b, step));
      b += step;
      n -= step;
   }
   return crc;
}

// ---------- a file

File::File(const fs::path& p)
{
#ifdef _WIN32
   FILE* f = _wfopen(p.c_str(), L"rb");
#else
   FILE* f = std::fopen(p.c_str(), "rb");
#endif
   if (!f)
      throw BuildError(name_of(p) + " can not be opened: " + std::strerror(errno));
   m_f = f;
   std::error_code ec;
   const auto n = fs::file_size(p, ec);
   m_length = ec ? 0 : static_cast<int64_t>(n);
}

File::~File()
{
   if (m_f)
      std::fclose(static_cast<FILE*>(m_f));
}

size_t File::read(void* b, size_t n)
{
   return std::fread(b, 1, n, static_cast<FILE*>(m_f));
}

void File::seek(int64_t at)
{
#ifdef _WIN32
   const int r = _fseeki64(static_cast<FILE*>(m_f), at, SEEK_SET);
#else
   const int r = fseeko(static_cast<FILE*>(m_f), static_cast<off_t>(at), SEEK_SET);
#endif
   if (r != 0)
      throw BuildError("A file can not be read at " + std::to_string(at) + ".");
}

namespace
{

// A part of a file (from base, length bytes or to the end), read where it lies
class FileStream final : public Stream
{
public:
   FileStream(const fs::path& p, int64_t base, int64_t length) : m_file(p), m_base(base), m_end(length < 0 ? -1 : base + length)
   {
      m_file.seek(base);
      m_at = base;
   }
   size_t read(uint8_t* b, size_t n) override
   {
      if (m_end >= 0)
         n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), std::max<int64_t>(0, m_end - m_at)));
      if (n == 0)
         return 0;
      const size_t got = m_file.read(b, n);
      m_at += static_cast<int64_t>(got);
      return got;
   }
   bool seekable() const override { return true; }
   void seek(int64_t at) override
   {
      m_file.seek(m_base + at);
      m_at = m_base + at;
   }

private:
   File m_file;
   int64_t m_base, m_end, m_at = 0;
};

// zlib: raw Deflate (zip method 8), or gzip: one member, as the .NET Framework's GZipStream reads it
class InflateStream final : public Stream
{
public:
   InflateStream(std::unique_ptr<File> f, bool gzip) : InflateStream(gzip) { m_file = std::move(f); }
   InflateStream(std::unique_ptr<Stream> s, bool gzip) : InflateStream(gzip) { m_stream = std::move(s); }
   explicit InflateStream(bool gzip) : m_in(1 << 20)
   {
      std::memset(&m_z, 0, sizeof(m_z));
      if (inflateInit2(&m_z, gzip ? 15 + 16 : -15) != Z_OK)
         throw BuildError("zlib could not start.");
   }
   ~InflateStream() override { inflateEnd(&m_z); }
   size_t read(uint8_t* b, size_t n) override
   {
      if (m_done || n == 0)
         return 0;
      m_z.next_out = b;
      m_z.avail_out = static_cast<uInt>(std::min<size_t>(n, 1u << 30));
      while (m_z.avail_out > 0)
      {
         if (m_z.avail_in == 0)
         {
            const size_t got = m_file ? m_file->read(m_in.data(), m_in.size()) : m_stream->read(m_in.data(), m_in.size());
            if (got == 0)
               break;   // the data ends before the stream does: what is here is all (a read past it says so)
            m_z.next_in = m_in.data();
            m_z.avail_in = static_cast<uInt>(got);
         }
         const int r = inflate(&m_z, Z_NO_FLUSH);
         if (r == Z_STREAM_END)
         {
            m_done = true;
            break;
         }
         if (r != Z_OK && r != Z_BUF_ERROR)
            throw InvalidData("The compressed data is damaged" + std::string(m_z.msg ? std::string(" (") + m_z.msg + ")" : std::string()) + ".");
      }
      return static_cast<size_t>(m_z.next_out - b);
   }

private:
   std::unique_ptr<File> m_file;
   std::unique_ptr<Stream> m_stream;
   std::vector<uint8_t> m_in;
   z_stream m_z;
   bool m_done = false;
};

// ---------- 7z, through the LZMA SDK

struct SeekIn
{
   ISeekInStream vt;
   File* file;
   int64_t pos;
};

SRes seek_in_read(ISeekInStreamPtr p, void* buf, size_t* size)
{
   SeekIn* s = const_cast<SeekIn*>(reinterpret_cast<const SeekIn*>(p));
   *size = s->file->read(buf, *size);
   s->pos += static_cast<int64_t>(*size);
   return SZ_OK;
}

SRes seek_in_seek(ISeekInStreamPtr p, Int64* pos, ESzSeek origin)
{
   SeekIn* s = const_cast<SeekIn*>(reinterpret_cast<const SeekIn*>(p));
   int64_t to = *pos;
   if (origin == SZ_SEEK_CUR)
      to += s->pos;
   else if (origin == SZ_SEEK_END)
      to += s->file->length();
   if (to < 0)
      return SZ_ERROR_PARAM;
   try
   {
      s->file->seek(to);
   }
   catch (const std::exception&)
   {
      return SZ_ERROR_READ;
   }
   s->pos = to;
   *pos = to;
   return SZ_OK;
}

void crc_table()
{
   static std::once_flag once;
   std::call_once(once, [] { CrcGenerateTable(); });
}

std::string utf16_to_utf8(const std::vector<UInt16>& w)
{
   std::string s;
   for (size_t i = 0; i < w.size() && w[i] != 0; i++)
   {
      uint32_t c = w[i];
      if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size() && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000)
         c = 0x10000 + ((c - 0xD800) << 10) + (w[++i] - 0xDC00);
      if (c < 0x80)
         s += static_cast<char>(c);
      else if (c < 0x800)
         s += { static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F)) };
      else if (c < 0x10000)
         s += { static_cast<char>(0xE0 | (c >> 12)), static_cast<char>(0x80 | ((c >> 6) & 0x3F)), static_cast<char>(0x80 | (c & 0x3F)) };
      else
         s += { static_cast<char>(0xF0 | (c >> 18)), static_cast<char>(0x80 | ((c >> 12) & 0x3F)), static_cast<char>(0x80 | ((c >> 6) & 0x3F)),
            static_cast<char>(0x80 | (c & 0x3F)) };
   }
   return s;
}

std::string method_name(uint32_t id)
{
   switch (id)
   {
   case 0: return "Copy";
   case 0x21: return "LZMA2";
   case 0x030101: return "LZMA";
   case 0x0303011B: return "BCJ2";
   case 0x03030103: return "BCJ";
   case 0x030401: return "PPMd";
   case 0x06F10701: return "AES";
   case 0x040108: return "Deflate";
   case 0x040202: return "BZip2";
   default:
   {
      char t[16];
      std::snprintf(t, sizeof(t), "%X", id);
      return "method " + std::string(t);
   }
   }
}

// The archive's largest file, as 7-Zip lists it (the first of the largest, directories passed over)
SevenZipEntry seven_zip_largest(const fs::path& path)
{
   crc_table();
   File file(path);
   SeekIn in;
   in.vt.Read = seek_in_read;
   in.vt.Seek = seek_in_seek;
   in.file = &file;
   in.pos = 0;
   CLookToRead2 look;
   LookToRead2_CreateVTable(&look, False);
   std::vector<Byte> buf(1 << 16);
   look.buf = buf.data();
   look.bufSize = buf.size();
   look.realStream = &in.vt;
   LookToRead2_INIT(&look);

   CSzArEx db;
   SzArEx_Init(&db);
   struct Free
   {
      CSzArEx* db;
      ~Free() { SzArEx_Free(db, &g_Alloc); }
   } free_db { &db };
   const SRes res = SzArEx_Open(&db, &look.vt, &g_Alloc, &g_Alloc);
   if (res != SZ_OK)
      throw BuildError(name_of(path) + (res == SZ_ERROR_NO_ARCHIVE ? " is not a .7z archive." : " can not be read as a .7z (error " + std::to_string(res) + ")."));

   SevenZipEntry e;
   UInt32 best = 0;
   for (UInt32 i = 0; i < db.NumFiles; i++)
   {
      if (SzArEx_IsDir(&db, i))
         continue;
      const int64_t size = static_cast<int64_t>(SzArEx_GetFileSize(&db, i));
      if (size > e.size)
      {
         e.size = size;
         best = i;
      }
   }
   if (e.size < 0)
      throw BuildError(name_of(path) + " holds no file.");
   std::vector<UInt16> name(SzArEx_GetFileNameUtf16(&db, best, nullptr));
   SzArEx_GetFileNameUtf16(&db, best, name.data());
   e.name = utf16_to_utf8(name);

   const UInt32 folder = db.FileToFolder[best];
   if (folder == static_cast<UInt32>(-1))
   {
      e.unsupported = "it has no data";
      return e;
   }
   e.offset = static_cast<int64_t>(db.UnpackPositions[best] - db.UnpackPositions[db.FolderToFile[folder]]);
   const UInt32 pack = db.db.FoStartPackStreamIndex[folder];
   e.pack_pos = static_cast<int64_t>(db.dataPos + db.db.PackPositions[pack]);   // 7z.h names SzArEx_GetFolderStreamPos; 23.01 has none
   e.pack_size = static_cast<int64_t>(db.db.PackPositions[pack + 1] - db.db.PackPositions[pack]);

   CSzFolder f;
   CSzData sd;
   const Byte* data = db.db.CodersData + db.db.FoCodersOffsets[folder];
   sd.Data = data;
   sd.Size = db.db.FoCodersOffsets[static_cast<size_t>(folder) + 1] - db.db.FoCodersOffsets[folder];
   if (SzGetNextFolderItem(&f, &sd) != SZ_OK)
   {
      e.unsupported = "its folder can not be read";
      return e;
   }
   if (f.NumCoders != 1 || f.NumPackStreams != 1)
   {
      std::string chain;
      for (UInt32 c = 0; c < f.NumCoders; c++)
         chain += (c ? " + " : "") + method_name(f.Coders[c].MethodID);
      e.unsupported = chain;
      return e;
   }
   e.method = f.Coders[0].MethodID;
   e.props.assign(data + f.Coders[0].PropsOffset, data + f.Coders[0].PropsOffset + f.Coders[0].PropsSize);
   if (e.method != 0 && e.method != 0x21 && e.method != 0x030101)
      e.unsupported = method_name(e.method);
   else if ((e.method == 0x21 && e.props.size() != 1) || (e.method == 0x030101 && e.props.size() != LZMA_PROPS_SIZE))
      e.unsupported = method_name(e.method) + " with properties it does not have";
   return e;
}

// A .7z folder's LZMA or LZMA2 data unpacked as it is read; the file's own bytes start at the entry's offset
class SevenZipStream final : public Stream
{
public:
   SevenZipStream(const fs::path& path, const SevenZipEntry& e) : m_file(path), m_in(1 << 20), m_lzma2(e.method == 0x21)
   {
      m_file.seek(e.pack_pos);
      m_pack_left = e.pack_size;
      m_left = e.offset + e.size;
      SRes r;
      if (m_lzma2)
      {
         Lzma2Dec_CONSTRUCT(&m_dec2);
         r = Lzma2Dec_Allocate(&m_dec2, e.props[0], &g_Alloc);
         if (r == SZ_OK)
            Lzma2Dec_Init(&m_dec2);
      }
      else
      {
         LzmaDec_CONSTRUCT(&m_dec);
         r = LzmaDec_Allocate(&m_dec, e.props.data(), static_cast<unsigned>(e.props.size()), &g_Alloc);
         if (r == SZ_OK)
            LzmaDec_Init(&m_dec);
      }
      if (r != SZ_OK)
         throw BuildError("The .7z's decoder could not start (error " + std::to_string(r) + ").");
      m_allocated = true;
      // the files before this one in its folder
      std::vector<uint8_t> skip(1 << 20);
      for (int64_t left = e.offset; left > 0;)
      {
         const size_t n = read(skip.data(), static_cast<size_t>(std::min<int64_t>(left, static_cast<int64_t>(skip.size()))));
         if (n == 0)
            throw EndOfStream("The image ends early");
         left -= static_cast<int64_t>(n);
      }
   }
   ~SevenZipStream() override
   {
      if (!m_allocated)
         return;
      if (m_lzma2)
         Lzma2Dec_Free(&m_dec2, &g_Alloc);
      else
         LzmaDec_Free(&m_dec, &g_Alloc);
   }
   size_t read(uint8_t* b, size_t n) override
   {
      n = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n), m_left));
      size_t produced = 0;
      while (produced < n && !m_finished)
      {
         if (m_in_pos == m_in_size && m_pack_left > 0)
         {
            const size_t want = static_cast<size_t>(std::min<int64_t>(m_pack_left, static_cast<int64_t>(m_in.size())));
            m_in_size = m_file.read(m_in.data(), want);
            m_in_pos = 0;
            m_pack_left -= static_cast<int64_t>(m_in_size);
            if (m_in_size == 0)
               m_pack_left = 0;   // the archive ends early
         }
         SizeT out = n - produced, in = m_in_size - m_in_pos;
         ELzmaStatus status;
         const SRes r = m_lzma2 ? Lzma2Dec_DecodeToBuf(&m_dec2, b + produced, &out, m_in.data() + m_in_pos, &in, LZMA_FINISH_ANY, &status)
                                : LzmaDec_DecodeToBuf(&m_dec, b + produced, &out, m_in.data() + m_in_pos, &in, LZMA_FINISH_ANY, &status);
         m_in_pos += in;
         produced += out;
         if (r != SZ_OK)
            throw InvalidData("The .7z's data is damaged (error " + std::to_string(r) + ").");
         if (status == LZMA_STATUS_FINISHED_WITH_MARK)
            m_finished = true;
         if (out == 0 && in == 0 && !(m_in_pos == m_in_size && m_pack_left > 0))
            break;   // nothing more in the archive, or the decoder takes no more
      }
      m_left -= static_cast<int64_t>(produced);
      return produced;
   }

private:
   File m_file;
   std::vector<uint8_t> m_in;
   size_t m_in_pos = 0, m_in_size = 0;
   int64_t m_pack_left = 0, m_left = 0;
   bool m_lzma2, m_allocated = false, m_finished = false;
   CLzmaDec m_dec;
   CLzma2Dec m_dec2;
};

uint32_t le32(const uint8_t* d) { return d[0] | d[1] << 8 | d[2] << 16 | static_cast<uint32_t>(d[3]) << 24; }
uint16_t le16(const uint8_t* d) { return static_cast<uint16_t>(d[0] | d[1] << 8); }
uint64_t le64(const uint8_t* d) { return le32(d) | static_cast<uint64_t>(le32(d + 4)) << 32; }

std::vector<uint8_t> read_at(File& f, int64_t at, size_t count)
{
   std::vector<uint8_t> b(count);
   f.seek(at);
   if (f.read(b.data(), count) != count)
      throw EndOfStream("The zip ends early.");
   return b;
}


// ---------- a Clonezilla image's partition: partclone's image format 0002, which Clonezilla packs with gzip. A head
// (110 bytes: its CRC last), the block list (a bit a block, the lowest bit first; its CRC), then each block the list
// marks, in order, and after every so many of them (and after the last) the CRC-32 of those since the last one, or of
// all so far. partclone's CRC-32 is zlib's without its last inversion

void read_whole(Stream& s, uint8_t* b, size_t n, const char* what)
{
   while (n > 0)
   {
      const size_t got = s.read(b, n);
      if (got == 0)
         throw InvalidData(std::string("The partition's image ends early (") + what + ").");
      b += got;
      n -= got;
   }
}

std::string printable(const uint8_t* b, size_t n)
{
   std::string s;
   for (size_t i = 0; i < n && b[i] != 0; i++)
      s += b[i] >= 0x20 && b[i] < 0x7F ? static_cast<char>(b[i]) : '?';
   return s;
}

PartcloneHead read_partclone_head(Stream& s)
{
   uint8_t h[110];
   read_whole(s, h, sizeof h, "its head");
   if (std::memcmp(h, "partclone-image", 16) != 0)
      throw InvalidData("This is not a partition image partclone made.");
   if (std::memcmp(h + 30, "0002", 4) != 0)
      throw InvalidData("The partition's image is in partclone's format " + printable(h + 30, 4)
         + ", which this builder does not read (format 0002 only: partclone 0.3 and later).");
   if (le16(h + 34) != 0xC0DE)
      throw InvalidData("The partition's image was made on a machine of another byte order, which this builder does not read.");
   if (~crc32_update(0, h, 106) != le32(h + 106))
      throw InvalidData("The partition's image is damaged (the checksum of its head).");
   PartcloneHead p;
   p.fs = printable(h + 36, 16);
   p.blocks = static_cast<int64_t>(le64(h + 60) & 0x7FFFFFFFFFFFFFFFull);
   p.used = static_cast<int64_t>(le64(h + 68) & 0x7FFFFFFFFFFFFFFFull);
   p.block_size = static_cast<int>(le32(h + 84) & 0x7FFFFFFF);
   const uint16_t mode = le16(h + 96);
   p.checksum_size = le16(h + 98);
   p.per_checksum = le32(h + 100);
   p.reseed = h[104] != 0;
   if (p.block_size < 512 || p.block_size > (1 << 20) || (p.block_size & (p.block_size - 1)) != 0 || p.blocks <= 0
       || p.blocks > (int64_t(1) << 33) || p.used > p.blocks)
      throw InvalidData("The partition's image is damaged (its head's sizes).");
   if (mode == 0)
      p.checksum_size = 0;   // none
   else if (mode != 0x20 || p.checksum_size != 4 || p.per_checksum == 0)
      throw InvalidData("The partition's image has checksums of a kind this builder does not read.");
   if (h[105] != 1)
      throw InvalidData("The partition's image keeps its block list in a way this builder does not read.");
   return p;
}

int bit_count(uint8_t b)
{
   int n = 0;
   for (; b != 0; b &= static_cast<uint8_t>(b - 1))
      n++;
   return n;
}

class PartcloneStream final : public Stream
{
public:
   explicit PartcloneStream(std::unique_ptr<Stream> s) : m_s(std::move(s))
   {
      m_head = read_partclone_head(*m_s);
      m_list.resize(static_cast<size_t>((m_head.blocks + 7) / 8));
      read_whole(*m_s, m_list.data(), m_list.size(), "its block list");
      uint8_t c[4];
      read_whole(*m_s, c, 4, "its block list");
      if (~crc32_update(0, m_list.data(), m_list.size()) != le32(c))
         throw InvalidData("The partition's image is damaged (the checksum of its block list).");
      if (m_head.blocks % 8 != 0)
         m_list.back() &= static_cast<uint8_t>((1u << (m_head.blocks % 8)) - 1);
      int64_t kept = 0;
      for (uint8_t b : m_list)
         kept += bit_count(b);
      if (kept != m_head.used)
         throw InvalidData("The partition's image is damaged (its block list does not hold the blocks its head counts).");
      m_block.resize(static_cast<size_t>(m_head.block_size));
   }
   size_t read(uint8_t* b, size_t n) override
   {
      const int64_t bs = m_head.block_size, end = m_head.length();
      size_t done = 0;
      while (done < n && m_at < end)
      {
         const int64_t block = m_at / bs, off = m_at % bs;
         const size_t k = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(n - done), bs - off));
         if (kept(block))
         {
            load(block);
            std::memcpy(b + done, m_block.data() + off, k);
         }
         else
            std::memset(b + done, 0, k);
         done += k;
         m_at += static_cast<int64_t>(k);
      }
      return done;
   }
   // forward only (ForwardReader); the blocks passed over are read when a block after them is
   bool seekable() const override { return true; }
   void seek(int64_t at) override
   {
      if (at < m_at)
         throw std::logic_error("PartcloneStream cannot go back");
      m_at = at;
   }

private:
   bool kept(int64_t block) const { return (m_list[static_cast<size_t>(block >> 3)] >> (block & 7) & 1) != 0; }
   int64_t next_kept(int64_t after) const
   {
      for (int64_t i = after + 1; i < m_head.blocks;)
      {
         if ((i & 7) == 0 && m_list[static_cast<size_t>(i >> 3)] == 0)
         {
            i += 8;
            continue;
         }
         if (kept(i))
            return i;
         i++;
      }
      return -1;
   }
   // the image's data up to the block, which the list marks: those before it are read, checked and passed over
   void load(int64_t block)
   {
      while (m_loaded < block)
      {
         const int64_t next = next_kept(m_loaded);
         if (next < 0 || next > block)
            throw std::logic_error("PartcloneStream: a block the list does not mark");
         take();
         m_loaded = next;
      }
   }
   void take()
   {
      read_whole(*m_s, m_block.data(), m_block.size(), "its data");
      m_taken++;
      if (m_head.checksum_size != 0)
      {
         m_crc = crc32_update(m_crc, m_block.data(), m_block.size());
         if (++m_since == m_head.per_checksum || m_taken == m_head.used)
         {
            uint8_t c[4];
            read_whole(*m_s, c, 4, "its data");
            if (~m_crc != le32(c))
               throw InvalidData("The partition's image is damaged (a checksum of its data does not match).");
            m_since = 0;
            if (m_head.reseed)
               m_crc = 0;
         }
      }
      if (m_taken == m_head.used)
      {
         uint8_t more;
         if (m_s->read(&more, 1) != 0)
            throw InvalidData("The partition's image holds more data than its head says.");
      }
   }

   std::unique_ptr<Stream> m_s;
   PartcloneHead m_head;
   std::vector<uint8_t> m_list, m_block;
   int64_t m_at = 0, m_loaded = -1, m_taken = 0;
   uint32_t m_crc = 0, m_since = 0;
};

// ---------- ISO 9660: a directory's records, and the Clonezilla images under home/partimag/

struct IsoEntry
{
   std::string name;   // as the image has it, its version (";1") and a last dot cut off
   int64_t extent = 0, size = 0;   // size -1: in extents that do not follow each other, which this does not read
   bool dir = false, more = false;   // more: another extent of the file follows
};

bool begins_i(const std::string& s, const std::string& start) { return s.size() >= start.size() && iequals(s.substr(0, start.size()), start); }
bool ends_i(const std::string& s, const std::string& end) { return s.size() >= end.size() && iequals(s.substr(s.size() - end.size()), end); }

std::vector<uint8_t> iso_read(File& f, int64_t at, size_t count)
{
   std::vector<uint8_t> b(count);
   f.seek(at);
   if (f.read(b.data(), count) != count)
      throw EndOfStream("The ISO image ends early.");
   return b;
}

std::vector<IsoEntry> iso_list(File& f, int block, int64_t extent, int64_t size)
{
   std::vector<IsoEntry> out;
   if (size <= 0 || size > (16 << 20))
      return out;
   const std::vector<uint8_t> d = iso_read(f, extent * block, static_cast<size_t>(size));
   for (size_t o = 0; o < d.size();)
   {
      const size_t len = d[o];
      if (len == 0)
      {
         o = (o / static_cast<size_t>(block) + 1) * static_cast<size_t>(block);   // the rest of this block is unused
         continue;
      }
      if (len < 34 || o + len > d.size() || 33 + static_cast<size_t>(d[o + 32]) > len)
         break;   // damaged: what was read is all
      const uint8_t flags = d[o + 25];
      std::string name(reinterpret_cast<const char*>(&d[o + 33]), d[o + 32]);
      const int64_t at = le32(&d[o + 2]), n = le32(&d[o + 10]);
      o += len;
      if (name.size() == 1 && (name[0] == 0 || name[0] == 1))
         continue;   // the directory itself, its parent
      if (const size_t semi = name.find(';'); semi != std::string::npos)
         name.resize(semi);
      if (!name.empty() && name.back() == '.')
         name.pop_back();
      if (!out.empty() && out.back().more && out.back().name == name)
      {
         // the next extent of a file in several: read only where it follows the one before
         IsoEntry& e = out.back();
         if (e.size >= 0 && e.size % block == 0 && (e.extent * block + e.size) == at * block)
            e.size += n;
         else
            e.size = -1;
         e.more = (flags & 0x80) != 0;
         continue;
      }
      out.push_back({ name, at, n, (flags & 0x02) != 0, (flags & 0x80) != 0 });
   }
   for (IsoEntry& e : out)
      if (e.more)
         e.size = -1;   // its last extent missing
   return out;
}

const IsoEntry* iso_find(const std::vector<IsoEntry>& list, const std::string& name)
{
   for (const IsoEntry& e : list)
      if (iequals(e.name, name))
         return &e;
   return nullptr;
}

} // namespace

PartcloneHead partclone_head(Stream& s)
{
   return read_partclone_head(s);
}

std::unique_ptr<Stream> open_partclone(std::unique_ptr<Stream> s)
{
   return std::make_unique<PartcloneStream>(std::move(s));
}

// The images a Clonezilla Live medium holds under home/partimag/: each folder there with a "parts" file (the
// partitions Clonezilla saved, by name), and for each of those partitions its file: "<name>.<file system>-ptcl-img.gz.aa"
// (in an image of ISO 9660's own short names, "<NAME>_<FS>.AA"). A partition saved in more pieces than one, or not by
// partclone (dd), has none
std::vector<ClonezillaImage> clonezilla_images(const fs::path& iso)
{
   std::vector<ClonezillaImage> images;
   File f(iso);
   if (f.length() < 18 * 2048)
      return images;
   // the primary volume descriptor, from sector 16 on
   std::vector<uint8_t> pvd;
   for (int64_t s = 16; s < 48 && pvd.empty(); s++)
   {
      const std::vector<uint8_t> d = iso_read(f, s * 2048, 2048);
      if (std::memcmp(&d[1], "CD001", 5) != 0 || d[0] == 255)
         break;
      if (d[0] == 1)
         pvd = d;
   }
   if (pvd.empty())
      return images;
   const int block = le16(&pvd[128]);
   if (block < 512 || block > 2048 || (block & (block - 1)) != 0)
      return images;
   const std::vector<IsoEntry> root = iso_list(f, block, le32(&pvd[156 + 2]), le32(&pvd[156 + 10]));
   const IsoEntry* home = iso_find(root, "home");
   if (!home || !home->dir)
      return images;
   const std::vector<IsoEntry> in_home = iso_list(f, block, home->extent, home->size);   // iso_find points into it
   const IsoEntry* partimag = iso_find(in_home, "partimag");
   if (!partimag || !partimag->dir)
      return images;
   for (const IsoEntry& folder : iso_list(f, block, partimag->extent, partimag->size))
   {
      if (!folder.dir)
         continue;
      const std::vector<IsoEntry> files = iso_list(f, block, folder.extent, folder.size);
      const IsoEntry* parts = iso_find(files, "parts");
      if (!parts || parts->dir || parts->size <= 0 || parts->size > 4096)
         continue;
      ClonezillaImage image;
      image.folder = folder.name;
      const std::vector<uint8_t> text = iso_read(f, parts->extent * block, static_cast<size_t>(parts->size));
      std::string word;
      for (size_t i = 0; i <= text.size(); i++)
      {
         const char c = i < text.size() ? static_cast<char>(text[i]) : ' ';
         if (c != ' ' && c != '\n' && c != '\r' && c != '\t')
         {
            word += c;
            continue;
         }
         if (word.empty())
            continue;
         ClonezillaPart part;
         part.name = word;
         word.clear();
         for (const IsoEntry& e : files)
         {
            if (e.dir || e.name.size() <= part.name.size() + 3 || !begins_i(e.name, part.name))
               continue;
            const char after = e.name[part.name.size()];
            if (after != '.' && after != '_')
               continue;
            // saved by dd ("sda2.dd-ptcl-img.gz.aa", "SDA2_DD_PTCL_IMG_GZ.AA"): a raw image, not partclone's
            const std::string kind = e.name.substr(part.name.size() + 1, 3);
            if (iequals(kind, "dd-") || iequals(kind, "dd_"))
               continue;
            if (ends_i(e.name, ".aa") && part.file.empty())
            {
               part.file = e.name;
               part.at = e.extent * block;
               part.size = e.size;
               part.split = part.split || e.size < 0;
            }
            else if (ends_i(e.name, ".ab"))
               part.split = true;
         }
         image.parts.push_back(part);
      }
      images.push_back(image);
   }
   return images;
}

std::unique_ptr<Stream> open_file_stream(const fs::path& p, int64_t base, int64_t length)
{
   return std::make_unique<FileStream>(p, base, length);
}

size_t MemoryStream::read(uint8_t* out, size_t n)
{
   const size_t k = std::min(n, m_b->size() - std::min(m_at, m_b->size()));
   if (k > 0)
      std::memcpy(out, m_b->data() + m_at, k);
   m_at += k;
   return k;
}

std::unique_ptr<Stream> open_inflate(std::unique_ptr<File> f, bool gzip)
{
   return std::make_unique<InflateStream>(std::move(f), gzip);
}

std::unique_ptr<Stream> open_inflate(std::unique_ptr<Stream> s, bool gzip)
{
   return std::make_unique<InflateStream>(std::move(s), gzip);
}

// ---------- the forward reader

ForwardReader::ForwardReader(std::unique_ptr<Stream> s) : m_stream(std::move(s)), m_scratch(1 << 20)
{
   m_seekable = m_stream->seekable();
}

void ForwardReader::skip_to(int64_t offset)
{
   if (offset < position)
      throw std::logic_error("ForwardReader cannot go back");
   if (m_seekable)
   {
      m_stream->seek(offset);
      position = offset;
      return;
   }
   while (position < offset)
   {
      const size_t n = m_stream->read(m_scratch.data(), static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(m_scratch.size()), offset - position)));
      if (n == 0)
         throw EndOfStream("The image ends early");
      position += static_cast<int64_t>(n);
   }
}

void ForwardReader::read_exactly(uint8_t* b, size_t count)
{
   while (count > 0)
   {
      const size_t n = m_stream->read(b, count);
      if (n == 0)
         throw EndOfStream("The image ends early");
      b += n;
      count -= n;
      position += static_cast<int64_t>(n);
   }
}

std::vector<uint8_t> ForwardReader::read_at(int64_t offset, size_t count)
{
   skip_to(offset);
   std::vector<uint8_t> b(count);
   read_exactly(b.data(), count);
   return b;
}

// ---------- the image

ImageSource::ImageSource(const fs::path& path) : m_path(path)
{
   const std::string name = name_of(path);
   m_zipped = name.size() >= 4 && (lower(name.substr(name.size() - 4)) == ".zip");
   if (name.size() >= 3 && lower(name.substr(name.size() - 3)) == ".7z")
   {
      m_7z = true;
      m_7z_entry = seven_zip_largest(path);
      entry_name = m_7z_entry.name;
      length = m_7z_entry.size;
      return;
   }
   if (!m_zipped)
   {
      std::error_code ec;
      const auto n = fs::file_size(path, ec);
      if (ec)
         throw BuildError(name + " can not be opened: " + ec.message());
      length = static_cast<int64_t>(n);
      entry_name = name;
      return;
   }
   File s(path);
   // the end of central directory record, and the ZIP64 one where its fields are full
   const int tail = static_cast<int>(std::min<int64_t>(s.length(), 22 + 65535));
   const std::vector<uint8_t> t = read_at(s, s.length() - tail, static_cast<size_t>(tail));
   int e = -1;
   for (int i = tail - 22; i >= 0 && e < 0; i--)
      if (le32(&t[static_cast<size_t>(i)]) == 0x06054b50)
         e = i;
   if (e < 0)
      throw BuildError("This is not a zip file.");
   int64_t count = le16(&t[static_cast<size_t>(e) + 10]), dir_at = le32(&t[static_cast<size_t>(e) + 16]);
   if ((count == 0xffff || dir_at == 0xffffffff) && e >= 20 && le32(&t[static_cast<size_t>(e) - 20]) == 0x07064b50)
   {
      const std::vector<uint8_t> z = read_at(s, static_cast<int64_t>(le64(&t[static_cast<size_t>(e) - 20 + 8])), 56);
      count = static_cast<int64_t>(le64(&z[32]));
      dir_at = static_cast<int64_t>(le64(&z[48]));
   }
   int64_t best_size = -1, best_header = 0;
   for (int64_t k = 0, at = dir_at; k < count; k++)
   {
      const std::vector<uint8_t> head = read_at(s, at, 46);
      if (le32(&head[0]) != 0x02014b50)
         throw BuildError("The zip's directory is damaged.");
      const int name_len = le16(&head[28]), extra_len = le16(&head[30]), comment_len = le16(&head[32]);
      const std::vector<uint8_t> rest = read_at(s, at + 46, static_cast<size_t>(name_len + extra_len));
      int64_t size = le32(&head[24]), packed = le32(&head[20]), header = le32(&head[42]);
      for (int x = name_len; x + 4 <= static_cast<int>(rest.size()); x += 4 + le16(&rest[static_cast<size_t>(x) + 2]))
      {
         if (le16(&rest[static_cast<size_t>(x)]) != 1)
            continue;   // ZIP64: the full fields, in order, for those the header marks
         size_t f = static_cast<size_t>(x) + 4;
         if (size == 0xffffffff && f + 8 <= rest.size()) { size = static_cast<int64_t>(le64(&rest[f])); f += 8; }
         if (packed == 0xffffffff && f + 8 <= rest.size()) { packed = static_cast<int64_t>(le64(&rest[f])); f += 8; }
         if (header == 0xffffffff && f + 8 <= rest.size()) { header = static_cast<int64_t>(le64(&rest[f])); }
      }
      if (size > best_size)
      {
         best_size = size;
         best_header = header;
         entry_name.assign(reinterpret_cast<const char*>(rest.data()), static_cast<size_t>(name_len));
         m_method = le16(&head[10]);
      }
      at += 46 + name_len + extra_len + comment_len;
   }
   if (best_size < 0)
      throw BuildError("The zip file is empty.");
   const std::vector<uint8_t> local = read_at(s, best_header, 30);
   if (le32(&local[0]) != 0x04034b50)
      throw BuildError("The zip's entry header is damaged.");
   m_data_at = best_header + 30 + le16(&local[26]) + le16(&local[28]);
   length = best_size;
}

ImageSource::ImageSource(std::string name, int64_t size, std::function<std::unique_ptr<Stream>()> open) : m_open(std::move(open))
{
   length = size;
   entry_name = std::move(name);
}

// A Clonezilla image's partition: its head says how long the partition is
ImageSource::ImageSource(const fs::path& path, int64_t at, int64_t size, const std::string& name) : m_path(path)
{
   m_partclone = true;
   m_data_at = at;
   m_packed = size;
   entry_name = name;
   auto s = open_inflate(open_file_stream(path, at, size), true);
   partclone = partclone_head(*s);
   length = partclone.length();
}

std::unique_ptr<ForwardReader> ImageSource::open() const
{
   if (m_open)
      return std::make_unique<ForwardReader>(m_open());
   if (m_partclone)
      return std::make_unique<ForwardReader>(open_partclone(open_inflate(open_file_stream(m_path, m_data_at, m_packed), true)));
   if (m_7z)
   {
      if (!m_7z_entry.unsupported.empty())
         throw BuildError(m_7z_entry.name + " is packed in the .7z in a way (" + m_7z_entry.unsupported
            + ") this builder does not read: unpack the .7z and choose " + m_7z_entry.name + ".");
      if (m_7z_entry.method == 0)
         return std::make_unique<ForwardReader>(open_file_stream(m_path, m_7z_entry.pack_pos + m_7z_entry.offset, m_7z_entry.size));
      return std::make_unique<ForwardReader>(std::make_unique<SevenZipStream>(m_path, m_7z_entry));
   }
   if (!m_zipped)
      return std::make_unique<ForwardReader>(open_file_stream(m_path));
   if (m_method == 0)
      return std::make_unique<ForwardReader>(open_file_stream(m_path, m_data_at, length));
   auto file = std::make_unique<File>(m_path);
   file->seek(m_data_at);
   if (m_method == 8)
      return std::make_unique<ForwardReader>(open_inflate(std::move(file), false));
   if (m_method == 9)
      return std::make_unique<ForwardReader>(open_inflate64(std::move(file)));
   throw BuildError(entry_name + " is compressed in a way (method " + std::to_string(m_method)
      + ") this builder does not read: unpack the .zip and choose " + entry_name + ".");
}

// ---------- xz, its container read here and its data through the LZMA SDK

std::vector<uint8_t> unxz(const uint8_t* d, size_t n, size_t limit)
{
   const auto bad = [] { return InvalidData("The .xz data is damaged, or packed in a way this builder does not read."); };
   static const uint8_t magic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0 };
   static const size_t check_size[16] = { 0, 4, 4, 4, 8, 8, 8, 16, 16, 16, 32, 32, 32, 64, 64, 64 };
   if (n < 24 || !std::equal(magic, magic + 6, d) || d[6] != 0 || d[7] > 15)
      throw bad();
   const size_t check = check_size[d[7]];
   std::vector<uint8_t> out;
   // blocks follow the 12-byte header; a header size of 0 is the index, after the last one
   for (size_t at = 12; at < n && d[at] != 0;)
   {
      const size_t block_end = at + (size_t(d[at]) + 1) * 4;
      if (block_end > n)
         throw bad();
      const uint8_t flags = d[at + 1];
      size_t p = at + 2;
      const auto number = [&]() {
         uint64_t v = 0;
         for (int shift = 0; shift < 63; shift += 7)
         {
            if (p >= block_end)
               break;
            const uint8_t b = d[p++];
            v |= uint64_t(b & 0x7F) << shift;
            if (!(b & 0x80))
               return v;
         }
         throw bad();
      };
      if (flags & 0x40)
         number();   // the packed size
      if (flags & 0x80)
         number();   // and the unpacked one: the data's own end mark is enough
      if ((flags & 3) != 0 || number() != 0x21 || number() != 1 || p >= block_end)
         throw bad();   // LZMA2 alone
      const Byte prop = d[p];
      CLzma2Dec dec;
      Lzma2Dec_CONSTRUCT(&dec);
      if (Lzma2Dec_Allocate(&dec, prop, &g_Alloc) != SZ_OK)
         throw bad();
      struct Free { CLzma2Dec& d; ~Free() { Lzma2Dec_Free(&d, &g_Alloc); } } free_it { dec };
      Lzma2Dec_Init(&dec);
      size_t in_at = block_end;
      for (ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED; status != LZMA_STATUS_FINISHED_WITH_MARK;)
      {
         const size_t was = out.size();
         if (was >= limit)
            throw bad();
         out.resize(std::min(limit, was + (size_t(1) << 20)));
         SizeT room = out.size() - was, in = n - in_at;
         const SRes r = Lzma2Dec_DecodeToBuf(&dec, out.data() + was, &room, d + in_at, &in, LZMA_FINISH_ANY, &status);
         in_at += in;
         out.resize(was + room);
         if (r != SZ_OK || (room == 0 && in == 0 && status != LZMA_STATUS_FINISHED_WITH_MARK))
            throw bad();
      }
      at = block_end + (in_at - block_end + 3) / 4 * 4 + check;
      if (at >= n)
         throw bad();
   }
   return out;
}

} // namespace rombuild
