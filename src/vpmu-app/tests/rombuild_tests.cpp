// license:BSD-3-Clause

// VPMU app: tests of the ROM builder (rombuild/) on files the tests make themselves - no game's software - so that
// they run on any machine, continuous integration's included:
//  - the card image's readers (ImageSource): a file; a zip, stored, Deflate and Deflate64; a .7z, LZMA and LZMA2;
//    ZIP64; past 4 GB, as a raw image and in a zip (File and, off Windows, the zip being written too)
//  - a set from a Stern Spike 1 package (.spk) through Builder::build, as `VPMU --build` makes it: its zip byte for
//    byte, and a ZIP64 zip for 65535 files and more
//  - a folder's build and what it finds, in folders of UTF-8 names
//  - the keys a user types: an encrypted update's (.pkg) and a Spike 1 game's videos', as they are pasted; the update
//    opened with its key, asked for again when it is wrong, in a folder's build too
//  - files encrypted with a passphrase (OpenPGP): GnuPG's, and ones the tests encrypt in each form the reader takes or
//    refuses; a Spooky Pinball update of that kind built, its passphrase asked for again when it is wrong
// Built with -DVPMU_ROMBUILD_TESTS=ON. It writes only in VPMU_TEST_DIR, which it needs (an empty scratch folder): about
// 30 MB, and three files of 4 GB that are sparse where the file system keeps holes (NTFS, ext4, APFS).
//    VPMU_TEST_BIG=0     leaves out the files past 4 GB
#include "common.h"
#include "sha256.h"
#include "rombuild/aes.h"
#include "rombuild/builder.h"
#include "rombuild/package.h"
#include "rombuild/pyinstaller.h"
#include "rombuild/sets.h"
#include "rombuild/source.h"
#include "rombuild_fixtures.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "rombuild/internal.h"

using rombuild::Bytes;

namespace
{

int failures = 0, passes = 0;

void check(bool ok, const std::string& what)
{
   std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
   std::fflush(stdout);
   (ok ? passes : failures)++;
}

fs::path env_path(const char* name)
{
#ifdef _WIN32
   const std::wstring w(name, name + std::strlen(name));
   const wchar_t* v = _wgetenv(w.c_str());
#else
   const char* v = std::getenv(name);
#endif
   return v ? fs::path(v) : fs::path();
}

// ---------- bytes

void put16(Bytes& b, uint32_t v) { for (int i = 0; i < 2; i++) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void put64(Bytes& b, uint64_t v) { for (int i = 0; i < 8; i++) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void put(Bytes& b, const std::string& s) { b.insert(b.end(), s.begin(), s.end()); }
void put(Bytes& b, const Bytes& s) { b.insert(b.end(), s.begin(), s.end()); }
uint32_t get16(const Bytes& b, size_t o) { return b[o] | b[o + 1] << 8; }
uint32_t get32(const Bytes& b, size_t o) { return rombuild::U32(b, o); }
uint64_t get64(const Bytes& b, size_t o) { return get32(b, o) | static_cast<uint64_t>(get32(b, o + 4)) << 32; }

uint32_t crc_of(const Bytes& b) { return rombuild::crc32_update(0, b.data(), b.size()); }

std::string sha_of(const Bytes& b) { return sha256_hex(std::string_view(reinterpret_cast<const char*>(b.data()), b.size())); }

// Bytes of no pattern (xorshift), the same on every machine
Bytes noise(size_t n, uint32_t seed)
{
   Bytes b(n);
   uint32_t x = seed * 2654435761u + 12345u;
   for (auto& c : b)
   {
      x ^= x << 13;
      x ^= x >> 17;
      x ^= x << 5;
      c = static_cast<uint8_t>(x >> 24);
   }
   return b;
}

Bytes unbase64(const char* s)
{
   Bytes b;
   uint32_t acc = 0;
   int bits = 0;
   for (; *s && *s != '='; s++)
   {
      const char c = *s;
      const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : 63;
      acc = acc << 6 | static_cast<uint32_t>(v);
      bits += 6;
      if (bits >= 8)
      {
         bits -= 8;
         b.push_back(static_cast<uint8_t>(acc >> bits));
      }
   }
   return b;
}

// The card image the fixtures hold: a partition table (one FAT partition inside the file, as a folder's build looks
// for), then text that repeats at 36000 bytes
Bytes card_image()
{
   Bytes b(512, 0);
   b[446 + 4] = 0x0C;
   b[446 + 8] = 1;      // starts at sector 1
   b[446 + 12] = 100;   // 100 sectors
   b[510] = 0x55;
   b[511] = 0xAA;
   static const char* const words[] = { "spike", "pinball", "flipper", "bumper", "ramp", "orbit", "magnet", "kicker" };
   std::string t;
   for (int i = 0; t.size() < 36000; i++)
   {
      for (int k = 0; k < 4; k++)
         t += std::string(k ? " " : "") + words[(i * i + 3 * k + i / 7) % 8];
      char n[16];
      std::snprintf(n, sizeof n, " %03d\n", i % 1000);
      t += n;
   }
   t.resize(36000);
   put(b, t);
   put(b, t);
   put(b, t.substr(0, 5000));
   return b;
}

// ---------- files

std::FILE* open_file(const fs::path& p, bool write)
{
#ifdef _WIN32
   return _wfopen(p.c_str(), write ? L"wb" : L"rb");
#else
   return std::fopen(p.c_str(), write ? "wb" : "rb");
#endif
}

bool save(const fs::path& p, const Bytes& b)
{
   std::FILE* f = open_file(p, true);
   if (!f)
      return false;
   const bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
   return std::fclose(f) == 0 && ok;
}

Bytes load(const fs::path& p)
{
   std::string s;
   if (!read_file(p, s))
      return {};
   return Bytes(s.begin(), s.end());
}

// A file of `length` bytes: head at its start, tail at its end, zeros between - a hole where the file system keeps one
bool save_sparse(const fs::path& p, const Bytes& head, int64_t length, const Bytes& tail)
{
   const int64_t tail_at = length - static_cast<int64_t>(tail.size());
#ifdef _WIN32
   HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
   if (h == INVALID_HANDLE_VALUE)
      return false;
   DWORD got = 0;
   DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &got, nullptr);   // NTFS keeps the hole; FAT writes zeros
   auto write_at = [h](int64_t at, const Bytes& b) {
      LARGE_INTEGER li;
      li.QuadPart = at;
      DWORD done = 0;
      return SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && WriteFile(h, b.data(), static_cast<DWORD>(b.size()), &done, nullptr)
         && done == b.size();
   };
   const bool ok = write_at(0, head) && write_at(tail_at, tail);
   return CloseHandle(h) && ok;
#else
   const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
   if (fd < 0)
      return false;
   auto write_at = [fd](int64_t at, const Bytes& b) {
      return ::pwrite(fd, b.data(), b.size(), static_cast<off_t>(at)) == static_cast<ssize_t>(b.size());
   };
   const bool ok = write_at(0, head) && write_at(tail_at, tail);
   return ::close(fd) == 0 && ok;
#endif
}

// ---------- zips, as the tests write them (one entry, stored)

Bytes stored_zip(const std::string& name, const Bytes& data)
{
   Bytes z;
   const uint32_t crc = crc_of(data), size = static_cast<uint32_t>(data.size());
   put32(z, 0x04034b50); put16(z, 10); put16(z, 0); put16(z, 0); put16(z, 0); put16(z, 0x21);
   put32(z, crc); put32(z, size); put32(z, size); put16(z, static_cast<uint32_t>(name.size())); put16(z, 0);
   put(z, name);
   put(z, data);
   const uint32_t cd = static_cast<uint32_t>(z.size());
   put32(z, 0x02014b50); put16(z, 20); put16(z, 10); put16(z, 0); put16(z, 0); put16(z, 0); put16(z, 0x21);
   put32(z, crc); put32(z, size); put32(z, size); put16(z, static_cast<uint32_t>(name.size()));
   put16(z, 0); put16(z, 0); put16(z, 0); put16(z, 0); put32(z, 0); put32(z, 0);
   put(z, name);
   const uint32_t cd_size = static_cast<uint32_t>(z.size()) - cd;
   put32(z, 0x06054b50); put16(z, 0); put16(z, 0); put16(z, 1); put16(z, 1); put32(z, cd_size); put32(z, cd); put16(z, 0);
   return z;
}

// A zip of several entries, each stored, in the order given
Bytes stored_zip_of(const std::vector<std::pair<std::string, Bytes>>& entries)
{
   Bytes z, cd;
   for (const auto& [name, data] : entries)
   {
      const uint32_t crc = crc_of(data), size = static_cast<uint32_t>(data.size()), at = static_cast<uint32_t>(z.size());
      put32(z, 0x04034b50); put16(z, 10); put16(z, 0); put16(z, 0); put16(z, 0); put16(z, 0x21);
      put32(z, crc); put32(z, size); put32(z, size); put16(z, static_cast<uint32_t>(name.size())); put16(z, 0);
      put(z, name);
      put(z, data);
      put32(cd, 0x02014b50); put16(cd, 20); put16(cd, 10); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0x21);
      put32(cd, crc); put32(cd, size); put32(cd, size); put16(cd, static_cast<uint32_t>(name.size()));
      put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, 0); put32(cd, at);
      put(cd, name);
   }
   const uint32_t cd_at = static_cast<uint32_t>(z.size()), cd_size = static_cast<uint32_t>(cd.size()), n = static_cast<uint32_t>(entries.size());
   put(z, cd);
   put32(z, 0x06054b50); put16(z, 0); put16(z, 0); put16(z, n); put16(z, n); put32(z, cd_size); put32(z, cd_at); put16(z, 0);
   return z;
}

// `size` bytes of noise whose CRC-32 is `crc`: the last 4 chosen for it. CRC-32 is linear: 4 bytes XORed into the
// register after the rest act as the register XORed with them, so going back from the register wanted, 4 zero bytes'
// steps, gives them
Bytes with_crc(size_t size, uint32_t crc, uint32_t seed)
{
   uint32_t table[256];
   for (uint32_t i = 0; i < 256; i++)
   {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
         c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
   }
   Bytes b = noise(size, seed);
   const uint32_t before = ~rombuild::crc32_update(0, b.data(), size - 4);
   uint32_t r = ~crc;
   for (int step = 0; step < 4; step++)
   {
      uint32_t x = 0;
      while ((table[x] >> 24) != (r >> 24))
         x++;
      r = ((r ^ table[x]) << 8) | x;
   }
   const uint32_t v = r ^ before;
   for (int i = 0; i < 4; i++)
      b[size - 4 + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
   return b;
}

// A zip's entries, from its central directory (ZIP64's end record and fields when it has them)
struct Entry
{
   std::string name;
   uint32_t crc = 0;
   uint64_t size = 0, offset = 0;
   uint16_t method = 0;
};

bool list_zip(const Bytes& z, std::vector<Entry>& out, bool& zip64)
{
   out.clear();
   zip64 = false;
   if (z.size() < 22)
      return false;
   size_t e = z.size() - 22;
   while (e > 0 && get32(z, e) != 0x06054b50)
      e--;
   if (get32(z, e) != 0x06054b50)
      return false;
   uint64_t count = get16(z, e + 10), cd = get32(z, e + 16);
   if (e >= 20 && get32(z, e - 20) == 0x07064b50)
   {
      const size_t z64 = static_cast<size_t>(get64(z, e - 20 + 8));
      if (z64 + 56 > z.size() || get32(z, z64) != 0x06064b50)
         return false;
      zip64 = true;
      count = get64(z, z64 + 32);
      cd = get64(z, z64 + 48);
   }
   size_t p = static_cast<size_t>(cd);
   for (uint64_t i = 0; i < count; i++)
   {
      if (p + 46 > z.size() || get32(z, p) != 0x02014b50)
         return false;
      Entry en;
      en.method = static_cast<uint16_t>(get16(z, p + 10));
      en.crc = get32(z, p + 16);
      en.size = get32(z, p + 24);
      en.offset = get32(z, p + 42);
      const size_t n = get16(z, p + 28), x = get16(z, p + 30), c = get16(z, p + 32);
      en.name.assign(reinterpret_cast<const char*>(&z[p + 46]), n);
      for (size_t q = p + 46 + n; q + 4 <= p + 46 + n + x;)
      {
         const uint32_t id = get16(z, q), len = get16(z, q + 2);
         size_t f = q + 4;
         if (id == 1)
         {
            if (en.size == 0xFFFFFFFF) { en.size = get64(z, f); f += 8; }
            if (get32(z, p + 20) == 0xFFFFFFFF) f += 8;
            if (en.offset == 0xFFFFFFFF) en.offset = get64(z, f);
         }
         q += 4 + len;
      }
      out.push_back(en);
      p += 46 + n + x + c;
   }
   return true;
}

// The entry's data, from its local header (stored)
Bytes entry_data(const Bytes& z, const Entry& en)
{
   const size_t at = static_cast<size_t>(en.offset);
   if (at + 30 > z.size() || get32(z, at) != 0x04034b50)
      return {};
   const size_t data = at + 30 + get16(z, at + 26) + get16(z, at + 28);
   if (data + en.size > z.size())
      return {};
   return Bytes(z.begin() + static_cast<std::ptrdiff_t>(data), z.begin() + static_cast<std::ptrdiff_t>(data + en.size));
}

// ---------- Stern's .spk, as read_spk reads it: 'SPKS', then groups ('SPK0'), each an index ('SIDX': the group's
// name, its strings 'STRS', a 'FINF' per file) and the files' data ('SDAT'). A group's files are named
// <group>/<file>; the game folder is the group that has game and image.bin

using SpkFile = std::pair<std::string, Bytes>;

Bytes spk_group(const std::string& group, const std::vector<SpkFile>& files)
{
   Bytes strs, finf, data;
   for (const auto& [name, bytes] : files)
   {
      const uint32_t name_at = static_cast<uint32_t>(strs.size());
      put(strs, group + "/" + name);
      strs.push_back(0);
      put(finf, std::string("FINF")); put32(finf, 16);
      put32(finf, name_at); put32(finf, static_cast<uint32_t>(bytes.size())); put32(finf, static_cast<uint32_t>(data.size()));
      put32(finf, static_cast<uint32_t>(bytes.size()));
      put(data, bytes);
   }
   Bytes sidx(0x38, 0);
   std::memcpy(sidx.data(), group.data(), std::min<size_t>(group.size(), 15));
   for (int i = 0; i < 4; i++)
   {
      sidx[0x28 + i] = static_cast<uint8_t>(files.size() >> (8 * i));
      sidx[0x34 + i] = static_cast<uint8_t>(strs.size() >> (8 * i));
   }
   std::memcpy(&sidx[0x30], "STRS", 4);
   put(sidx, strs);
   put(sidx, finf);
   Bytes g;
   put(g, std::string("SPK0")); put32(g, static_cast<uint32_t>(8 + sidx.size() + 8 + data.size()));
   put(g, std::string("SIDX")); put32(g, static_cast<uint32_t>(sidx.size()));
   put(g, sidx);
   put(g, std::string("SDAT")); put32(g, static_cast<uint32_t>(data.size()));
   put(g, data);
   return g;
}

Bytes spk(const std::vector<Bytes>& groups, size_t installer)
{
   Bytes b = noise(installer, 99);   // what an installer puts before the package
   put(b, std::string("SPKS"));
   put32(b, 0);
   put32(b, 1);
   for (const auto& g : groups)
      put(b, g);
   return b;
}

// ---------- the tests

struct Log
{
   std::vector<std::string> lines;
   bool has(const std::string& s) const
   {
      return std::any_of(lines.begin(), lines.end(), [&s](const std::string& l) { return l.find(s) != std::string::npos; });
   }
   void show() const
   {
      for (const auto& l : lines)
         std::printf("     | %s\n", l.c_str());
   }
};

// What ImageSource reads from the file is the image, from the first pass and a second
void test_reader(const fs::path& file, const Bytes& image, const std::string& entry, const std::string& what)
{
   try
   {
      rombuild::ImageSource s(file);
      check(s.length == static_cast<int64_t>(image.size()), what + ": the image's length (" + std::to_string(s.length) + ")");
      if (!entry.empty())
         check(s.entry_name == entry, what + ": the image's name in it (" + s.entry_name + ")");
      for (int pass = 1; pass <= 2; pass++)
      {
         auto r = s.open();
         Bytes got(image.size());
         r->read_exactly(got.data(), got.size());
         check(got == image, what + ": pass " + std::to_string(pass) + " reads the image");
      }
      auto r = s.open();
      const Bytes part = r->read_at(40000, 1000);
      check(part == Bytes(image.begin() + 40000, image.begin() + 41000), what + ": a read further on");
   }
   catch (const std::exception& x)
   {
      check(false, what + ": " + x.what());
   }
}

void test_readers(const fs::path& dir)
{
   const Bytes image = card_image();
   check(image.size() == 77512, "the card image is 77512 bytes");
   check(save(dir / "card.img", image), "card.img written");
   test_reader(dir / "card.img", image, "", "a raw image");
   check(save(dir / "stored.zip", stored_zip("card.img", image)), "stored.zip written");
   test_reader(dir / "stored.zip", image, "card.img", "a zip, stored");
   const struct { const char* name; const char* b64; const char* what; } packed[] = {
      { "deflate.zip", fixture_deflate_zip, "a zip, Deflate" },
      { "deflate64.zip", fixture_deflate64_zip, "a zip, Deflate64" },
      { "lzma.7z", fixture_lzma_7z, "a .7z, LZMA" },
      { "lzma2.7z", fixture_lzma2_7z, "a .7z, LZMA2" },
   };
   for (const auto& p : packed)
   {
      check(save(dir / p.name, unbase64(p.b64)), std::string(p.name) + " written");
      test_reader(dir / p.name, image, "card.img", p.what);
   }
}

// Past 4 GB: a raw image and a ZIP64 zip of it (stored), each read at its start, across 4 GB and at its end; the file
// reader and the zip being written at such offsets
void test_big(const fs::path& dir)
{
   const int64_t mb = 1 << 20, length = (int64_t(4) << 30) + 3 * mb;
   const Bytes head = noise(static_cast<size_t>(mb), 1), tail = noise(static_cast<size_t>(mb), 2), zeros(static_cast<size_t>(mb), 0);
   uint32_t crc = crc_of(head);
   for (int64_t at = mb; at < length - mb; at += mb)
      crc = rombuild::crc32_update(crc, zeros.data(), zeros.size());
   crc = rombuild::crc32_update(crc, tail.data(), tail.size());

   auto read_big = [&](const fs::path& file, const std::string& what) {
      try
      {
         rombuild::ImageSource s(file);
         check(s.length == length, what + ": its length (" + std::to_string(s.length) + ")");
         auto r = s.open();
         Bytes got(static_cast<size_t>(mb));
         r->read_exactly(got.data(), got.size());
         check(got == head, what + ": its start");
         r->skip_to((int64_t(1) << 32) - 2048);
         Bytes across(4096);
         r->read_exactly(across.data(), across.size());
         check(across == Bytes(4096, 0), what + ": across 4 GB");
         r->skip_to(length - mb - 4096);
         Bytes end(static_cast<size_t>(mb) + 4096);
         r->read_exactly(end.data(), end.size());
         check(std::equal(tail.begin(), tail.end(), end.begin() + 4096) && std::all_of(end.begin(), end.begin() + 4096, [](uint8_t c) { return c == 0; }),
            what + ": its end");
      }
      catch (const std::exception& x)
      {
         check(false, what + ": " + x.what());
      }
   };

   const fs::path img = dir / "big.img";
   check(save_sparse(img, head, length, tail), "big.img written (4 GB)");
   read_big(img, "a raw image past 4 GB");
   try
   {
      rombuild::File f(img);
      f.seek(length - mb);
      Bytes got(static_cast<size_t>(mb));
      check(f.length() == length && f.read(got.data(), got.size()) == got.size() && got == tail, "the file reader past 4 GB");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("the file reader past 4 GB: ") + x.what());
   }
   std::error_code ec;
   fs::remove(img, ec);

   // the zip: its local header with ZIP64's sizes, the data, the directory with them too, ZIP64's end record and its
   // locator, the end record
   const std::string name = "big.img";
   Bytes local;
   put32(local, 0x04034b50); put16(local, 45); put16(local, 0); put16(local, 0); put16(local, 0); put16(local, 0x21);
   put32(local, crc); put32(local, 0xFFFFFFFF); put32(local, 0xFFFFFFFF); put16(local, static_cast<uint32_t>(name.size())); put16(local, 20);
   put(local, name);
   put16(local, 1); put16(local, 16); put64(local, static_cast<uint64_t>(length)); put64(local, static_cast<uint64_t>(length));
   const uint64_t cd = local.size() + static_cast<uint64_t>(length);
   Bytes end;
   put32(end, 0x02014b50); put16(end, 45); put16(end, 45); put16(end, 0); put16(end, 0); put16(end, 0); put16(end, 0x21);
   put32(end, crc); put32(end, 0xFFFFFFFF); put32(end, 0xFFFFFFFF); put16(end, static_cast<uint32_t>(name.size()));
   put16(end, 20); put16(end, 0); put16(end, 0); put16(end, 0); put32(end, 0); put32(end, 0);
   put(end, name);
   put16(end, 1); put16(end, 16); put64(end, static_cast<uint64_t>(length)); put64(end, static_cast<uint64_t>(length));
   const uint64_t cd_size = end.size(), z64 = cd + cd_size;
   put32(end, 0x06064b50); put64(end, 44); put16(end, 45); put16(end, 45); put32(end, 0); put32(end, 0);
   put64(end, 1); put64(end, 1); put64(end, cd_size); put64(end, cd);
   put32(end, 0x07064b50); put32(end, 0); put64(end, z64); put32(end, 1);
   put32(end, 0x06054b50); put16(end, 0); put16(end, 0); put16(end, 1); put16(end, 1);
   put32(end, static_cast<uint32_t>(cd_size)); put32(end, 0xFFFFFFFF); put16(end, 0);
   Bytes zip_head = local, zip_tail = tail;
   put(zip_head, head);
   put(zip_tail, end);
   const fs::path zip = dir / "big.zip";
   check(save_sparse(zip, zip_head, static_cast<int64_t>(local.size()) + length + static_cast<int64_t>(end.size()), zip_tail),
      "big.zip written (ZIP64, 4 GB)");
   read_big(zip, "a ZIP64 zip past 4 GB");
   fs::remove(zip, ec);

#ifndef _WIN32
   // (on Windows a write past the file's written part fills it with zeros: 4 GB of them. The real sets prove it there)
   try
   {
      const fs::path out = dir / "big.out";
      rombuild::OutFile o(out);
      o.set_length(length);
      o.write_at(length - mb, tail.data(), tail.size());
      Bytes got(static_cast<size_t>(mb));
      size_t n = 0;
      while (n < got.size())
      {
         const size_t r = o.read_at(length - mb + static_cast<int64_t>(n), got.data() + n, got.size() - n);
         if (r == 0)
            break;
         n += r;
      }
      o.close();
      check(n == got.size() && got == tail && fs::file_size(out, ec) == static_cast<uintmax_t>(length), "the zip being written past 4 GB");
      fs::remove(out, ec);
   }
   catch (const std::exception& x)
   {
      check(false, std::string("the zip being written past 4 GB: ") + x.what());
   }
#endif
}

// The zip Builder::build made from the package: where it is, its SHA-256 (it begins with want_sha: the same zip,
// byte for byte, on every system), and every entry the file it came from
bool check_set(const std::string& got, const fs::path& want_path, const std::vector<SpkFile>& files, const std::string& want_sha,
   bool want_zip64, const std::string& what)
{
   std::error_code ec;
   bool ok = true;
   check(fs::equivalent(path_u8(got), want_path, ec), what + ": the zip is " + u8(want_path.filename()));
   const Bytes z = load(want_path);
   const std::string sha = sha_of(z);
   const bool same = sha.rfind(want_sha, 0) == 0;
   check(same, what + ": its SHA-256 (" + sha + ")");
   ok = ok && same;
   std::vector<Entry> entries;
   bool zip64 = false;
   check(list_zip(z, entries, zip64), what + ": its directory reads");
   check(zip64 == want_zip64, what + (want_zip64 ? ": a ZIP64 zip" : ": not a ZIP64 zip"));
   std::vector<SpkFile> sorted = files;
   std::stable_sort(sorted.begin(), sorted.end(), [](const SpkFile& a, const SpkFile& b) { return a.first < b.first; });
   bool all = entries.size() == sorted.size();
   for (size_t i = 0; all && i < entries.size(); i++)
   {
      const Entry& e = entries[i];
      all = e.name == sorted[i].first && e.method == 0 && e.size == sorted[i].second.size() && e.crc == crc_of(sorted[i].second)
         && entry_data(z, e) == sorted[i].second;
      if (!all)
         std::printf("     entry %u: %s\n", static_cast<unsigned>(i), e.name.c_str());
   }
   check(all, what + ": its " + std::to_string(sorted.size()) + " entries, by name, stored, each the package's file");
   return ok && all;
}

void test_spk(const fs::path& dir)
{
   // the game folder (vpmu_test: no set of PinMAME's, so its zip is named after it) and a group before it that is not one
   std::vector<SpkFile> game = {
      { "game", noise(300000, 3) },
      { "image.bin", noise(200001, 4) },
      { "sound.bin", noise(70000, 5) },
      { "Zeta.dat", noise(1234, 6) },
   };
   std::vector<SpkFile> in_package = game;
   in_package.push_back({ "video/attract.mp4", noise(50000, 7) });   // LCD clips: under their own names
   in_package.push_back({ "sub/skipped", noise(10, 8) });            // in a subfolder: not in the set
   const std::vector<SpkFile> other = { { "patch.txt", noise(500, 9) } };
   const fs::path out = dir / "out", file = dir / "vpmutest.spk";
   fs::create_directories(out);
   check(save(file, spk({ spk_group("patches", other), spk_group("vpmu_test", in_package) }, 1000)), "vpmutest.spk written");
   std::vector<SpkFile> in_set = game;
   in_set.push_back({ "attract.mp4", in_package[4].second });
   Log log;
   try
   {
      rombuild::Builder b;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      const std::string got = b.build({ file }, out);
      const bool ok = check_set(got, out / "vpmu_test.zip", in_set, "99e0c4c245a28735", false, "a set from a .spk");
      check(log.has("Package: at 1000, past its installer") && log.has("Game folder: /vpmu_test (5 files)")
         && log.has("no PinMAME set yet"), "a set from a .spk: what the build says");
      if (!ok)
         log.show();
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a set from a .spk: ") + x.what());
      log.show();
   }

   // 65537 files and more: a ZIP64 zip (its directory's count past 65535)
   std::vector<SpkFile> many = { { "game", noise(1000, 10) }, { "image.bin", noise(1000, 11) } };
   for (int i = 0; i < 65600; i++)
   {
      char n[16];
      std::snprintf(n, sizeof n, "f%05d", i);
      many.push_back({ n, noise(1 + static_cast<size_t>(i % 16), 100 + static_cast<uint32_t>(i)) });
   }
   const fs::path file2 = dir / "many.spk";
   check(save(file2, spk({ spk_group("vpmu_many", many) }, 0)), "many.spk written (65602 files)");
   Log log2;
   try
   {
      rombuild::Builder b;
      b.log = [&log2](const std::string& s) { log2.lines.push_back(s); };
      const std::string got = b.build({ file2 }, out);
      if (!check_set(got, out / "vpmu_many.zip", many, "3981126c3ac98ecb", true, "a set of 65602 files"))
         log2.show();
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a set of 65602 files: ") + x.what());
      log2.show();
   }
}

// What a folder's build finds, and what it makes of it: a package of no PinMAME set is passed over, a file that is no
// package is not built; a subfolder of a UTF-8 name
void test_folder(const fs::path& dir)
{
   const fs::path find = dir / "find", sub = find / path_u8("Sp\xC3\xBCl \xE2\x9C\x93 Fl\xC3\xADpper");
   fs::create_directories(sub);
   const Bytes image = card_image();
   save(find / "card.img", image);
   save(find / "Card.zip", stored_zip("card.img", image));
   save(find / "card.7z", unbase64(fixture_lzma_7z));
   save(find / "notes.zip", stored_zip("notes.txt", Bytes(2000, 'x')));   // no image in it
   save(find / "plain.img", Bytes(4096, 0));                             // no partition table
   save(find / "readme.txt", Bytes(10, 'x'));
   save(sub / "game.spk", Bytes(100, 1));
   save(sub / "a.iso.zip", Bytes(100, 1));
   const std::vector<fs::path> found = rombuild::Builder::find_software(find);
   std::vector<std::string> names;
   for (const auto& p : found)
   {
      std::string n = u8(p.lexically_relative(find));
      std::replace(n.begin(), n.end(), '\\', '/');
      names.push_back(n);
   }
   const std::string s = u8(sub.filename());
   const std::vector<std::string> want = { "card.7z", "card.img", "Card.zip", s + "/a.iso.zip", s + "/game.spk" };
   std::string listed;
   for (const auto& n : names)
      listed += (listed.empty() ? "" : ", ") + n;
   check(names == want, "a folder's software, in its order: " + listed);

   const fs::path folder = dir / "folder", in = folder / path_u8("Gr\xC3\xBC\xC3\x9F" "e");
   fs::create_directories(in);
   fs::create_directories(dir / "records");
   rombuild::Builder::records_dir = dir / "records";
   std::error_code ec;
   fs::copy_file(dir / "vpmutest.spk", in / "vpmutest.spk", ec);
   save(folder / "broken.spk", noise(5000, 12));
   save(folder / "readme.txt", Bytes(10, 'x'));
   const fs::path out = dir / "folder-out";
   fs::create_directories(out);
   Log log;
   try
   {
      rombuild::Builder b;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.build({ folder }, out);
      check(b.built == 0 && b.skipped == 1 && b.failed == 1 && b.results.size() == 2, "a folder's build: none built, 1 skipped, 1 not built");
      check(b.results.size() == 2 && b.results[0].file == "broken.spk" && b.results[0].kind == "failed"
         && b.results[0].text.find("not a Stern .spk") != std::string::npos, "a folder's build: broken.spk is not built, and why");
      check(b.results.size() == 2 && b.results[1].kind == "skipped" && b.results[1].file.find("vpmutest.spk") != std::string::npos
         && b.results[1].file.find(u8(in.filename())) != std::string::npos, "a folder's build: the package of no set, under its UTF-8 folder, skipped");
      check(fs::is_empty(out, ec), "a folder's build: nothing in the output folder");
      check(fs::is_empty(dir / "records", ec), "a folder's build: its record gone once it ends");
      if (failures)
         log.show();
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a folder's build: ") + x.what());
      log.show();
   }
}

// The keys as users paste them
void test_keys()
{
   const std::string key = "VPMU made-up key, for tests only";   // 32 characters, the fixture's
   std::string hex, spaced, prefixed;
   for (const char c : key)
   {
      char b[8];
      std::snprintf(b, sizeof b, "%02x", static_cast<unsigned char>(c));
      hex += b;
      spaced += (spaced.empty() ? "" : " ") + std::string(b);
      std::snprintf(b, sizeof b, "0x%02X", static_cast<unsigned char>(c));
      prefixed += (prefixed.empty() ? "" : ", ") + std::string(b);
   }
   const auto opens = [&key](const std::string& typed) {
      try
      {
         const auto k = rombuild::spooky_pkg_key(typed);
         return std::memcmp(k.data(), key.data(), 32) == 0;
      }
      catch (const rombuild::BuildError&)
      {
         return false;
      }
   };
   check(opens(key) && opens(key + "\r\n"), "an update's key: 32 characters");
   check(opens(" " + key + "  ") && opens("\t" + key + " \r\n") && opens("\xEF\xBB\xBF" + key) && opens("\xC2\xA0" + key + "\xE2\x80\x8B"),
      "an update's key: spaces, a line's end and a byte order mark around it");
   check(opens("\"" + key + "\"") && opens(" '" + key + "' "), "an update's key: in quotes");
   check(opens(hex) && opens(" " + hex + "\n") && opens(spaced) && opens(prefixed), "an update's key: 64 hex digits");
   std::string own = " " + key.substr(0, 31);   // 32 characters, the first a space: the key as it is
   check(rombuild::spooky_pkg_key(own)[0] == ' ', "an update's key: 32 characters that start with a space stay as they are");
   std::string why;
   try
   {
      rombuild::spooky_pkg_key("too short");
   }
   catch (const rombuild::BuildError& x)
   {
      why = x.what();
   }
   check(why.find("9 characters") != std::string::npos && why.find("32 characters") != std::string::npos && why.find("64 hex digits") != std::string::npos,
      "an update's key: one that is too short, and what a key looks like");
   check(!opens(hex.substr(0, 63)) && !opens(hex.substr(0, 63) + "g") && !opens(""), "an update's key: 63 digits, no digit, none");

   const std::string digits = hex.substr(0, 32);
   check(rombuild::video_key_digits(digits) == digits && rombuild::video_key_digits(" " + spaced.substr(0, 47) + "\r\n") == digits
      && rombuild::video_key_digits(prefixed.substr(0, 94)).size() == 32, "the videos' key: 32 hex digits, with spaces, commas and 0x");
   check(rombuild::video_key_digits(digits + "0").empty() && rombuild::video_key_digits(key).empty() && rombuild::video_key_digits("").empty(),
      "the videos' key: 33 digits, no digits, none");
}

// An encrypted update: opened with its key, and the build that asks for it
void test_pkg(const fs::path& dir)
{
   const std::string key = "VPMU made-up key, for tests only";
   const fs::path in = dir / "updates", out = dir / "updates-out";
   fs::create_directories(in);
   fs::create_directories(out);
   const fs::path pkg = in / "houdini-gamecode_1.pkg";
   save(pkg, unbase64(fixture_pkg));
   const int64_t length = rombuild::spooky_pkg_zip_length(pkg);
   check(length > 0 && rombuild::spooky_pkg_zip_length(dir / "vpmutest.spk") < 0, "an encrypted update by its shape");
   try
   {
      auto zip = rombuild::open_spooky_pkg(pkg, rombuild::spooky_pkg_key(key));
      const auto files = rombuild::list_zip(*zip, length, "the update");
      check(files.size() == 2 && files[0].name == "readme.txt" && files[1].size == 300, "an encrypted update opened with its key");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("an encrypted update opened with its key: ") + x.what());
   }
   bool refused = false;
   try
   {
      rombuild::open_spooky_pkg(pkg, rombuild::spooky_pkg_key("Another made-up key for the test"));
   }
   catch (const rombuild::BuildError&)
   {
      refused = true;
   }
   check(refused, "an encrypted update not opened with another key");

   // What is asked, and what is answered in turn
   std::vector<rombuild::KeyRequest> asked;
   std::vector<std::string> answers;
   const auto build = [&](const fs::path& what, Log& log, rombuild::Builder& b) {
      asked.clear();
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.ask_key = [&](const rombuild::KeyRequest& ask) {
         asked.push_back(ask);
         return asked.size() <= answers.size() ? answers[asked.size() - 1] : std::string();
      };
      try
      {
         b.build({ what }, out);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   {
      Log log;
      rombuild::Builder b;
      answers = { "short", "Another made-up key for the test", " " + key + " " };
      const std::string why = build(pkg, log, b);
      const bool ok = asked.size() == 3 && asked[0].wrong.empty() && !asked[0].optional && asked[0].format.find("64 hex digits") != std::string::npos
         && asked[1].wrong.find("5 characters") != std::string::npos && asked[2].wrong.find("does not open") != std::string::npos;
      check(ok, "an update's key asked for again, with what was wrong");
      check(log.has("The key opens it: 2 files") && why.find("version PinMAME has a set for") != std::string::npos, "the third answer opens the update");
      check(std::none_of(log.lines.begin(), log.lines.end(), [&key](const std::string& l) { return l.find(key) != std::string::npos; }),
         "the key is not in the log");
      if (failures)
         log.show();
   }
   {
      Log log;
      rombuild::Builder b;
      answers = {};
      check(build(pkg, log, b).find("No key was given") != std::string::npos && asked.size() == 1, "no key: the build stops");
      answers = { "short" };
      rombuild::Builder c;
      check(build(pkg, log, c).find("5 characters") != std::string::npos && asked.size() == 2, "a wrong key, then none: the build stops and says what was wrong");
   }
   {
      // a folder of two updates: each asks for its own key; one whose set is there already asks for none
      save(in / "ac-gamecode.pkg", unbase64(fixture_pkg));
      save(out / "acnc_1105.zip", Bytes(10, 'x'));
      Log log;
      rombuild::Builder b;
      answers = { key };
      build(in, log, b);
      check(asked.size() == 1 && asked[0].question.find("houdini-gamecode_1.pkg") != std::string::npos, "a folder's build asks for an update's key");
      check(b.results.size() == 2 && b.results[0].text.find("acnc_1105.zip is in") != std::string::npos && log.has("The key opens it: 2 files"),
         "a folder's build: no key asked for a set that is there already");
      if (failures)
         log.show();
   }
#else
   {
      Log log;
      rombuild::Builder b;
      answers = { key };
      check(!build(pkg, log, b).empty() && asked.empty(), "an update VPMU does not run here: no key asked for");
   }
#endif
}

// ---------- files encrypted with a passphrase (OpenPGP)

// An OpenPGP packet (new form): its body in one, or in parts of `part` bytes (a power of 2, 512 or more) and the
// rest, as gpg writes what it reads from a pipe
Bytes pgp_packet(int tag, const Bytes& body, size_t part = 0)
{
   Bytes p { static_cast<uint8_t>(0xC0 | tag) };
   size_t at = 0;
   if (part)
   {
      int bits = 0;
      while ((size_t(1) << bits) < part)
         bits++;
      for (; body.size() - at > part; at += part)
      {
         p.push_back(static_cast<uint8_t>(0xE0 | bits));
         p.insert(p.end(), body.begin() + static_cast<std::ptrdiff_t>(at), body.begin() + static_cast<std::ptrdiff_t>(at + part));
      }
   }
   const size_t n = body.size() - at;
   if (n < 192)
      p.push_back(static_cast<uint8_t>(n));
   else if (n < 8384)
   {
      p.push_back(static_cast<uint8_t>(((n - 192) >> 8) + 192));
      p.push_back(static_cast<uint8_t>(n - 192));
   }
   else
   {
      p.push_back(0xFF);
      for (int s = 24; s >= 0; s -= 8)
         p.push_back(static_cast<uint8_t>(n >> s));
   }
   p.insert(p.end(), body.begin() + static_cast<std::ptrdiff_t>(at), body.end());
   return p;
}

// A message as gpg makes one with a passphrase alone (RFC 4880): the passphrase's packet (S2K iterated and salted,
// SHA-256), then the encrypted data (AES-256, OpenPGP's CFB, version 1 with the integrity packet: here zeros, which
// the reader does not read) holding a literal packet of `content`. The options make the kinds it refuses
struct PgpMade
{
   uint8_t cipher = 9;       // 9 AES-256
   uint8_t hash = 8;         // 8 SHA-256 (the key is made with it whatever this says)
   int data_tag = 18;        // 18 with an integrity packet, 9 without (the old kind)
   int inner_tag = 11;       // 11 a file, 8 a compressed one
   size_t part = 0;          // the packets in parts
   bool old_form = true;     // the passphrase's packet's header in the old form, as gpg writes it
};

Bytes pgp_message(const Bytes& content, const std::string& passphrase, const PgpMade& o = {})
{
   const uint8_t salt[8] = { 0x56, 0x50, 0x4D, 0x55, 0x74, 0x65, 0x73, 0x74 }, count = 0x60;   // 65536 bytes hashed
   Bytes m { static_cast<uint8_t>(o.old_form ? 0x8C : 0xC3), 13, 4, o.cipher, 3, o.hash };
   m.insert(m.end(), salt, salt + 8);
   m.push_back(count);
   std::string hashed, data(reinterpret_cast<const char*>(salt), 8);
   data += passphrase;
   while (hashed.size() < 65536)
      hashed.append(data, 0, std::min(data.size(), 65536 - hashed.size()));
   const std::string hex = sha256_hex(hashed);
   uint8_t key[32];
   for (int i = 0; i < 32; i++)
      key[i] = static_cast<uint8_t>(std::stoi(hex.substr(static_cast<size_t>(2 * i), 2), nullptr, 16));
   Bytes plain;
   for (int i = 0; i < 16; i++)
      plain.push_back(static_cast<uint8_t>(i * 37 + 11));
   plain.push_back(plain[14]);
   plain.push_back(plain[15]);
   Bytes literal { 'b', 10 };
   for (const char c : std::string("readme.txt"))
      literal.push_back(static_cast<uint8_t>(c));
   literal.insert(literal.end(), { 0, 0, 0, 0 });
   literal.insert(literal.end(), content.begin(), content.end());
   const Bytes inner = pgp_packet(o.inner_tag, literal, o.part);
   plain.insert(plain.end(), inner.begin(), inner.end());
   plain.insert(plain.end(), { 0xD3, 0x14 });
   plain.resize(plain.size() + 20, 0);
   // CFB: each block of the data the cipher of the block before it (zeros first) XORed in
   const rombuild::Aes256Encrypt aes(key);
   Bytes body { 1 };
   uint8_t before[16] = {}, stream[16];
   for (size_t i = 0; i < plain.size(); i++)
   {
      if (i % 16 == 0)
         aes.encrypt_block(before, stream);
      const uint8_t c = static_cast<uint8_t>(plain[i] ^ stream[i % 16]);
      before[i % 16] = c;
      body.push_back(c);
   }
   if (o.data_tag != 18)
      body.erase(body.begin());   // the old kind has no version
   const Bytes packet = pgp_packet(o.data_tag, body, o.part);
   m.insert(m.end(), packet.begin(), packet.end());
   return m;
}

// What a reader of it gives, read in pieces of odd sizes, none larger than b
Bytes read_all(rombuild::Stream& s)
{
   Bytes all;
   uint8_t b[1000];
   for (size_t n = 1;; n = n % 997 + 7)
   {
      const size_t got = s.read(b, std::min(n, sizeof b));
      if (got == 0)
         return all;
      all.insert(all.end(), b, b + got);
   }
}

// A tar of one file, gzipped (in stored blocks: the gzip is the shape, not the packing): a Spooky Pinball game's
// package in shape
Bytes tar_gz(const std::string& name, const Bytes& content)
{
   Bytes tar(512, 0);
   std::memcpy(tar.data(), name.data(), name.size());
   std::snprintf(reinterpret_cast<char*>(tar.data()) + 124, 12, "%011o", static_cast<unsigned>(content.size()));
   tar[156] = '0';
   std::memcpy(tar.data() + 257, "ustar\0" "00", 8);
   tar.insert(tar.end(), content.begin(), content.end());
   tar.resize((tar.size() + 511) / 512 * 512 + 1024, 0);
   Bytes gz { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF };
   for (size_t at = 0; at < tar.size(); at += 65535)
   {
      const size_t n = std::min<size_t>(65535, tar.size() - at);
      gz.insert(gz.end(), { static_cast<uint8_t>(at + n == tar.size()), static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8),
                              static_cast<uint8_t>(~n), static_cast<uint8_t>(~n >> 8) });
      gz.insert(gz.end(), tar.begin() + static_cast<std::ptrdiff_t>(at), tar.begin() + static_cast<std::ptrdiff_t>(at + n));
   }
   const uint32_t crc = rombuild::crc32_update(0, tar.data(), tar.size());
   for (const uint32_t v : { crc, static_cast<uint32_t>(tar.size()) })
      for (int s = 0; s < 32; s += 8)
         gz.push_back(static_cast<uint8_t>(v >> s));
   return gz;
}

void test_openpgp(const fs::path& dir)
{
   const std::string passphrase = "VPMU made-up passphrase, for tests only";
   const fs::path in = dir / "openpgp";
   fs::create_directories(in);
   const auto opened = [&passphrase](const fs::path& p, const std::string& given = std::string()) {
      auto s = rombuild::open_openpgp(p, given.empty() ? passphrase : given);
      return read_all(*s);
   };
   const auto text = [](const Bytes& b) { return std::string(b.begin(), b.end()); };

   // GnuPG's own
   const fs::path gpg = in / "readme.gpg";
   save(gpg, unbase64(fixture_gpg));
   check(rombuild::openpgp_is_passphrase_file(gpg) && rombuild::openpgp_unreadable(gpg).empty(), "GnuPG's file: one VPMU opens with a passphrase");
   try
   {
      check(text(opened(gpg)) == "VPMU's OpenPGP reader test: a file GnuPG encrypted with a passphrase.\n", "GnuPG's file opened with its passphrase");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("GnuPG's file opened with its passphrase: ") + x.what());
   }
   std::string why;
   try
   {
      opened(gpg, passphrase + " ");
   }
   catch (const rombuild::WrongKey& x)
   {
      why = x.what();
   }
   check(why.find("does not open readme.gpg") != std::string::npos, "GnuPG's file: another passphrase does not open it");
   const fs::path sha1 = in / "sha1.gpg";
   save(sha1, unbase64(fixture_gpg_sha1));
   try
   {
      check(rombuild::openpgp_unreadable(sha1).empty()
            && text(opened(sha1)) == "VPMU's OpenPGP reader test: a key made of the passphrase with SHA-1, 65011712 bytes hashed.\n",
         "GnuPG's file with a key made with SHA-1 (65 MB hashed, two hashes for AES-256's key): opened");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("GnuPG's file with a key made with SHA-1: ") + x.what());
   }
   why.clear();
   try
   {
      opened(sha1, "VPMU made-up passphrase, for tests only!");
   }
   catch (const rombuild::WrongKey& x)
   {
      why = x.what();
   }
   check(why.find("does not open sha1.gpg") != std::string::npos, "GnuPG's file with a key made with SHA-1: another passphrase does not open it");
   save(in / "houdini.pkg", unbase64(fixture_pkg));
   check(!rombuild::openpgp_is_passphrase_file(in / "houdini.pkg") && !rombuild::openpgp_is_passphrase_file(dir / "vpmutest.spk"),
      "a P-ROC update and a Spike 1 package are not such files");

   // its forms: in one, in parts (each packet, read across their ends), the passphrase's packet's header in the new form
   Bytes big(300000);
   for (size_t i = 0; i < big.size(); i++)
      big[i] = static_cast<uint8_t>((i * 2654435761u) >> 13);
   bool all = true;
   for (const size_t part : { size_t(0), size_t(512), size_t(8192) })
      for (const bool old_form : { true, false })
      {
         PgpMade o;
         o.part = part;
         o.old_form = old_form;
         const fs::path f = in / ("big-" + std::to_string(part) + (old_form ? "-old" : "-new") + ".gpg");
         save(f, pgp_message(big, passphrase, o));
         try
         {
            all = all && rombuild::openpgp_is_passphrase_file(f) && opened(f) == big;
         }
         catch (const std::exception& x)
         {
            all = false;
            std::printf("     %s: %s\n", u8(f.filename()).c_str(), x.what());
         }
      }
   check(all, "files of 300 KB in one and in parts of 512 and 8192 bytes, read in pieces: as they were");

   // what it refuses, before a passphrase is asked for, and after
   PgpMade aes128;
   aes128.cipher = 7;
   PgpMade old_kind;
   old_kind.data_tag = 9;
   save(in / "aes128.gpg", pgp_message(big, passphrase, aes128));
   save(in / "old.gpg", pgp_message(big, passphrase, old_kind));
   check(rombuild::openpgp_unreadable(in / "aes128.gpg").find("not AES-256") != std::string::npos
         && rombuild::openpgp_unreadable(in / "old.gpg").find("no integrity check") != std::string::npos,
      "another cipher, the old kind without the integrity packet: refused before a passphrase");
   PgpMade sha512;
   sha512.hash = 10;
   save(in / "sha512.gpg", pgp_message(Bytes(100, 'x'), passphrase, sha512));
   check(rombuild::openpgp_unreadable(in / "sha512.gpg").find("SHA-256 or SHA-1") != std::string::npos,
      "a key made with another hash: refused before a passphrase");
   PgpMade compressed;
   compressed.inner_tag = 8;
   save(in / "compressed.gpg", pgp_message(big, passphrase, compressed));
   why.clear();
   try
   {
      opened(in / "compressed.gpg");
   }
   catch (const rombuild::WrongKey&)
   {
      why = "wrong key";
   }
   catch (const rombuild::BuildError& x)
   {
      why = x.what();
   }
   check(why.find("compressed") != std::string::npos, "a compressed file inside: refused, not taken for a wrong passphrase");
   Bytes cut = unbase64(fixture_gpg);
   cut.resize(60);
   save(in / "cut.gpg", cut);
   why.clear();
   try
   {
      opened(in / "cut.gpg");
   }
   catch (const std::exception& x)
   {
      why = x.what();
   }
   check(why.find("ends early") != std::string::npos, "a file cut short: it ends early");

   // A Spooky Pinball update of that kind: the passphrase asked for, again when it is wrong; a folder's build asks
   // for none when the set is there
   const fs::path updates = dir / "pinheck", out = dir / "pinheck-out";
   fs::create_directories(updates);
   fs::create_directories(out);
   const fs::path pkg = updates / "code_H78_1.pkg";
   save(pkg, pgp_message(tar_gz("uptest/readme.txt", Bytes(100, 'x')), passphrase));
   std::vector<rombuild::KeyRequest> asked;
   std::vector<std::string> answers;
   const auto build = [&](const fs::path& what, Log& log, rombuild::Builder& b) {
      asked.clear();
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.ask_key = [&](const rombuild::KeyRequest& ask) {
         asked.push_back(ask);
         return asked.size() <= answers.size() ? answers[asked.size() - 1] : std::string();
      };
      try
      {
         b.build({ what }, out);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   {
      Log log;
      rombuild::Builder b;
      answers = { "Another made-up passphrase", passphrase + "\r\n" };
      why = build(pkg, log, b);
      check(asked.size() == 2 && asked[0].wrong.empty() && asked[0].question.find("passphrase") != std::string::npos
            && asked[0].question.find("Halloween") != std::string::npos && asked[1].wrong.find("does not open") != std::string::npos,
         "a Spooky update's passphrase asked for again, with what was wrong");
      check(why.find("version PinMAME has a set for") != std::string::npos, "the second answer (a line's end after it) opens the update");
      check(std::none_of(log.lines.begin(), log.lines.end(), [&passphrase](const std::string& l) { return l.find(passphrase) != std::string::npos; }),
         "the passphrase is not in the log");
      if (failures)
         log.show();
   }
   {
      Log log;
      rombuild::Builder b;
      answers = {};
      check(build(pkg, log, b).find("No passphrase was given") != std::string::npos && asked.size() == 1, "no passphrase: the build stops");
      save(out / "halloween_119.zip", Bytes(10, 'x'));
      rombuild::Builder c;
      answers = { passphrase };
      build(updates, log, c);
      check(asked.empty() && c.results.size() == 1 && c.results[0].text.find("halloween_119.zip is in") != std::string::npos,
         "a folder's build: no passphrase asked for a set that is there already");
   }
#else
   {
      Log log;
      rombuild::Builder b;
      answers = { passphrase };
      check(!build(pkg, log, b).empty() && asked.empty(), "an update VPMU does not run here: no passphrase asked for");
   }
#endif
}

// A P-ROC game's set made already (The Big Lebowski's tbl_115.zip, as shared or downloaded): its ROMs at their paths,
// sizes and CRCs (made up to them), and assets. Add a game copies it where a build puts the set, under the set's name,
// each file checked, the file chosen not changed; checks one that is there already where it is; refuses a damaged one
// and leaves no copy; and installs what the game runs on (here no VPMU folder is given: none, and it says so)
void test_ready_set(const fs::path& dir)
{
   const rombuild::ProcGame* tbl = nullptr;
   for (size_t i = 0; i < rombuild::proc_game_count; i++)
      if (std::string(rombuild::proc_games[i].set) == "tbl_115")
         tbl = &rombuild::proc_games[i];
   check(tbl != nullptr, "The Big Lebowski's set is known");
   if (!tbl)
      return;
   std::vector<std::pair<std::string, Bytes>> entries;
   uint32_t seed = 700;
   for (const auto& rom : tbl->roms)
   {
      entries.emplace_back(rom.name, with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
      if (crc_of(entries.back().second) != rom.crc)
         check(false, std::string("a file made up to ") + rom.name + "'s CRC");
   }
   entries.emplace_back("game/code/assets/sound/dude.wav", noise(3000, 1));
   entries.emplace_back("game/code/assets/sequences/rug/rug.cdmd", noise(5000, 2));
   std::sort(entries.begin(), entries.end());
   const Bytes set = stored_zip_of(entries);
   const fs::path in = dir / "ready", out = dir / "ready-out";
   fs::create_directories(in);
   const fs::path given = in / "tbl_115 (1).zip";   // a download, renamed by the browser
   save(given, set);
   check(rombuild::proc_game_of_set(given) == tbl && !rombuild::proc_game_of_zip(given), "a set made already, by its files: not an update");

   const auto build = [](const std::vector<fs::path>& what, const fs::path& to, Log& log) {
      rombuild::Builder b;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      try
      {
         return std::string("built ") + b.build(what, to);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
   };
   const fs::path target = out / "tbl_115.zip";
   std::error_code ec;
#if VPMU_SPOOKY_PROC && defined(_WIN32)
   {
      Log log;
      const std::string r = build({ given }, out, log);
      check(r.rfind("built ", 0) == 0 && fs::exists(target, ec), "a set made already goes where the set goes, under its name: " + r);
      std::vector<Entry> got;
      bool z64 = false;
      const Bytes copy = load(target);
      bool same = list_zip(copy, got, z64) && got.size() == entries.size();
      for (size_t i = 0; same && i < got.size(); i++)
         same = got[i].name == entries[i].first && got[i].crc == crc_of(entries[i].second) && entry_data(copy, got[i]) == entries[i].second;
      check(same, "the copy holds the set's files, each as it was");
      check(load(given) == set, "the set chosen is not changed");
      check(log.has("the set made already") && log.has("installed none"), "what it runs on: no VPMU folder given, none installed, and it says so");
      if (failures)
         log.show();

      Log again;
      const auto when = fs::last_write_time(target, ec);
      const std::string r2 = build({ target }, out, again);
      check(r2.rfind("built ", 0) == 0 && again.has("where the set goes already") && fs::last_write_time(target, ec) == when,
         "a set where it goes already: checked there, not written again");
   }
   {
      // a byte of an asset changed: its directory's CRC no longer matches
      Bytes damaged = set;
      std::vector<Entry> list;
      bool z64 = false;
      list_zip(damaged, list, z64);
      for (const Entry& en : list)
         if (en.name == "game/code/assets/sound/dude.wav")
            damaged[static_cast<size_t>(en.offset) + 30 + en.name.size() + 100] ^= 0x55;
      const fs::path bad = in / "tbl_115.zip", bad_out = dir / "ready-bad";
      save(bad, damaged);
      Log log;
      const std::string r = build({ bad }, bad_out, log);
      check(r.find("dude.wav") != std::string::npos && r.find("Get tbl_115.zip again") != std::string::npos, "a damaged set refused: " + r);
      check(!fs::exists(bad_out / "tbl_115.zip", ec) && !fs::exists(bad_out / "tbl_115.zip.partial", ec), "a damaged set: no copy left");
   }
   {
      save(in / "notes.txt", Bytes(10, 'x'));
      Log log;
      check(build({ given, in / "notes.txt" }, dir / "ready-other", log).find("is not part of a P-ROC game's set made already") != std::string::npos,
         "a set made already, with a file that is no part of it: refused");
   }
#else
   {
      Log log;
      check(build({ given }, out, log).find("Windows only for now") != std::string::npos && !fs::exists(target, ec),
         "The Big Lebowski's set made already: Windows only for now, nothing written");
   }
#endif
}

// Bride of Pinbot 2.0's set made already (bop2_121.zip), as The Big Lebowski's (test_ready_set), and what it runs on
// besides VPMU's Python: the maker's own PinMAME for the 1991 game, out of the set into VPMU's folder's pinmame/<its
// CRC>/ with VPMU's 32-bit stand-in for the USB chip's library beside it as FTD2XX.dll (from VPMU's folder's
// ftd2xx32.dll) and its record. A second build leaves them as they are; with no stand-in it installs none and says
// so; a damaged program is refused, nothing of it installed and no copy of the set left
void test_ready_set_bop2(const fs::path& dir)
{
   const rombuild::ProcGame* bop2 = nullptr;
   for (size_t i = 0; i < rombuild::proc_game_count; i++)
      if (std::string(rombuild::proc_games[i].set) == "bop2_121")
         bop2 = &rombuild::proc_games[i];
   check(bop2 != nullptr && bop2->maker_pinmame, "Bride of Pinbot 2.0's set is known, with its maker's PinMAME");
   if (!bop2 || !bop2->maker_pinmame)
      return;
   const std::string program_path = std::string("game/") + bop2->folder + "/" + bop2->maker_pinmame;
   std::vector<std::pair<std::string, Bytes>> entries;
   uint32_t seed = 900, program_crc = 0;
   for (const auto& rom : bop2->roms)
   {
      entries.emplace_back(rom.name, with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
      if (crc_of(entries.back().second) != rom.crc)
         check(false, std::string("a file made up to ") + rom.name + "'s CRC");
      if (rom.name == program_path)
         program_crc = rom.crc;
   }
   check(program_crc != 0, "the maker's PinMAME is one of the set's ROMs");
   entries.emplace_back("game/code/config/pinmame.yaml", noise(2000, 3));
   entries.emplace_back("game/code/assets/sound/helmet.wav", noise(3000, 4));
   std::sort(entries.begin(), entries.end());
   Bytes program;
   for (const auto& e : entries)
      if (e.first == program_path)
         program = e.second;
   const Bytes set = stored_zip_of(entries);
   const fs::path in = dir / "ready-bop2", out = dir / "ready-bop2-out", vpmu = dir / "ready-bop2-vpmu";
   fs::create_directories(in);
   fs::create_directories(vpmu);
   const fs::path given = in / "bop2_121 (1).zip";
   save(given, set);
   check(rombuild::proc_game_of_set(given) == bop2 && !rombuild::proc_game_of_zip(given), "Bride of Pinbot 2.0's set made already, by its files: not an update");
   const Bytes stand_in = noise(1500, 5);
   save(vpmu / "ftd2xx32.dll", stand_in);
   char crc_hex[16];
   std::snprintf(crc_hex, sizeof crc_hex, "%08x", program_crc);

   const auto build = [](const std::vector<fs::path>& what, const fs::path& to, const fs::path& pinmame, Log& log) {
      rombuild::Builder b;
      b.pinmame_dir = pinmame;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      try
      {
         return std::string("built ") + b.build(what, to);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
   };
   const fs::path target = out / "bop2_121.zip", pm = vpmu / "pinmame" / crc_hex;
   std::error_code ec;
#if VPMU_SPOOKY_PROC && defined(_WIN32)
   {
      Log log;
      const std::string r = build({ given }, out, vpmu / "pinmame", log);
      check(r.rfind("built ", 0) == 0 && fs::exists(target, ec), "Bride of Pinbot 2.0's set made already goes where the set goes: " + r);
      std::vector<Entry> got;
      bool z64 = false;
      const Bytes copy = load(target);
      bool same = list_zip(copy, got, z64) && got.size() == entries.size();
      for (size_t i = 0; same && i < got.size(); i++)
         same = got[i].name == entries[i].first && got[i].crc == crc_of(entries[i].second) && entry_data(copy, got[i]) == entries[i].second;
      check(same && load(given) == set, "the copy holds the set's files, each as it was; the set chosen is not changed");
      check(load(pm / "pinmamep.exe") == program && load(pm / "FTD2XX.dll") == stand_in && fs::exists(pm / "vpmu-pinmame.txt", ec),
         "the maker's PinMAME out of the set, in VPMU's pinmame/" + std::string(crc_hex) + "/ with the stand-in as FTD2XX.dll and its record");
      check(log.has("installed none"), "VPMU's Python: no folder given, none installed, and it says so");
      if (failures)
         log.show();

      Log again;
      const auto when = fs::last_write_time(target, ec), program_when = fs::last_write_time(pm / "pinmamep.exe", ec);
      const std::string r2 = build({ target }, out, vpmu / "pinmame", again);
      check(r2.rfind("built ", 0) == 0 && again.has("where the set goes already") && fs::last_write_time(target, ec) == when
            && fs::last_write_time(pm / "pinmamep.exe", ec) == program_when,
         "Bride of Pinbot 2.0's set where it goes already: checked there; its PinMAME left as it is: " + r2);
   }
   {
      const fs::path bare = dir / "ready-bop2-vpmu-bare";
      fs::create_directories(bare);
      Log log;
      const std::string r = build({ given }, dir / "ready-bop2-out2", bare / "pinmame", log);
      check(r.rfind("built ", 0) == 0 && log.has("is not there") && !fs::exists(bare / "pinmame", ec),
         "no 32-bit stand-in in VPMU's folder: the set goes in, no PinMAME, and it says so: " + r);
   }
   {
      // one byte of the program changed: its directory's CRC no longer matches
      std::vector<Entry> list;
      bool z64 = false;
      list_zip(set, list, z64);
      for (const std::string& name : { program_path, std::string("game/code/assets/sound/helmet.wav") })
      {
         Bytes damaged = set;
         for (const Entry& en : list)
            if (en.name == name)
               damaged[static_cast<size_t>(en.offset) + 30 + en.name.size() + 100] ^= 0x55;
         const fs::path bad = in / "bop2_121.zip", bad_out = dir / "ready-bop2-bad", bad_vpmu = dir / "ready-bop2-vpmu-bad";
         fs::remove_all(bad_out, ec);
         fs::remove_all(bad_vpmu, ec);
         fs::create_directories(bad_vpmu);
         save(bad_vpmu / "ftd2xx32.dll", stand_in);
         save(bad, damaged);
         Log log;
         const std::string r = build({ bad }, bad_out, bad_vpmu / "pinmame", log);
         const std::string file = name.substr(name.rfind('/') + 1);
         check(r.find(file) != std::string::npos && r.find("Get bop2_121.zip again") != std::string::npos, "a damaged set (" + file + ") refused: " + r);
         check(!fs::exists(bad_out / "bop2_121.zip", ec) && !fs::exists(bad_out / "bop2_121.zip.partial", ec), "a damaged set (" + file + "): no copy left");
         if (name == program_path)
            check(!fs::exists(bad_vpmu / "pinmame" / crc_hex / "pinmamep.exe", ec), "a damaged program: no PinMAME installed");
      }
   }
   {
      save(in / "readme.txt", Bytes(10, 'x'));
      Log log;
      check(build({ given, in / "readme.txt" }, dir / "ready-bop2-other", vpmu / "pinmame", log).find("is not part of a P-ROC game's set made already")
            != std::string::npos,
         "Bride of Pinbot 2.0's set, with a file that is no part of it: refused");
   }
#else
   {
      Log log;
      check(build({ given }, out, vpmu / "pinmame", log).find("Windows only for now") != std::string::npos && !fs::exists(target, ec),
         "Bride of Pinbot 2.0's set made already: Windows only for now, nothing written");
   }
#endif
}

// A PyInstaller program's Python (rombuild/pyinstaller.h), made up here as PyInstaller writes one: a script as its
// source (PyInstaller 2: a NUL at its end, cut) and one compiled (3 on: a code object, kept as it is, its last 0
// too), and its PYZ archive's module table as a program built on Windows writes it, the places and lengths as Python 2
// longs (one of two 15-bit digits); a module outside the tops asked for is left out
void test_pyinstaller()
{
   const auto be = [](Bytes& b, uint32_t v) { for (int i = 3; i >= 0; i--) b.push_back(static_cast<uint8_t>(v >> (8 * i))); };
   const auto str = [](Bytes& b, char type, const std::string& s) {
      b.push_back(static_cast<uint8_t>(type));
      put32(b, static_cast<uint32_t>(s.size()));
      b.insert(b.end(), s.begin(), s.end());
   };
   const auto py_long = [](Bytes& b, uint32_t v) {
      std::vector<uint16_t> digits;
      for (; v; v >>= 15)
         digits.push_back(static_cast<uint16_t>(v & 0x7fff));
      b.push_back('l');
      put32(b, static_cast<uint32_t>(digits.size()));
      for (const uint16_t d : digits)
         put16(b, d);
   };
   // a zlib stream of stored blocks (what PyInstaller packs, inflated as any other)
   const auto packed = [](const std::string& s) {
      Bytes out = { 0x78, 0x01 };
      uint32_t a = 1, b = 0;
      for (const char c : s)
      {
         a = (a + static_cast<uint8_t>(c)) % 65521;
         b = (b + a) % 65521;
      }
      for (size_t at = 0;;)
      {
         const size_t n = std::min<size_t>(s.size() - at, 65535);
         out.push_back(at + n == s.size() ? 1 : 0);
         put16(out, static_cast<uint32_t>(n));
         put16(out, static_cast<uint32_t>(~n & 0xffff));
         out.insert(out.end(), s.begin() + static_cast<std::ptrdiff_t>(at), s.begin() + static_cast<std::ptrdiff_t>(at + n));
         at += n;
         if (at == s.size())
            break;
      }
      const uint32_t adler = (b << 16) | a;
      for (int i = 3; i >= 0; i--)
         out.push_back(static_cast<uint8_t>(adler >> (8 * i)));
      return out;
   };
   const std::string script = "print 'started'\n", code_game = "made-up code of game", code_other = "made-up code of other";
   // the PYZ: its header, 40000 bytes of nothing (so that a place needs two digits), the modules, the table
   Bytes pyz = { 'P', 'Y', 'Z', 0, 0x03, 0xf3, 0x0d, 0x0a, 0, 0, 0, 0 };
   pyz.resize(pyz.size() + 40000, 0);
   const Bytes g = packed(code_game), o = packed(code_other);
   const uint32_t at_game = static_cast<uint32_t>(pyz.size());
   pyz.insert(pyz.end(), g.begin(), g.end());
   const uint32_t at_other = static_cast<uint32_t>(pyz.size());
   pyz.insert(pyz.end(), o.begin(), o.end());
   const uint32_t table = static_cast<uint32_t>(pyz.size());
   for (int i = 0; i < 4; i++)
      pyz[8 + i] = static_cast<uint8_t>(table >> (8 * (3 - i)));
   pyz.push_back('[');
   put32(pyz, 2);
   pyz.push_back('(');
   put32(pyz, 2);
   str(pyz, 't', "game");
   pyz.push_back('(');
   put32(pyz, 3);
   pyz.push_back('i');
   put32(pyz, 1);   // a package
   py_long(pyz, at_game);
   py_long(pyz, static_cast<uint32_t>(g.size()));
   pyz.push_back('(');
   put32(pyz, 2);
   str(pyz, 't', "other");
   pyz.push_back('(');
   put32(pyz, 3);
   pyz.push_back('i');
   put32(pyz, 0);
   py_long(pyz, at_other);
   pyz.push_back('i');
   put32(pyz, static_cast<uint32_t>(o.size()));
   // the program: a stub, then the archive (the script packed, the PYZ stored), its table and its cookie
   Bytes program(1000, 0x90);
   const size_t start = program.size();
   const Bytes s = packed(script + std::string(1, '\0'));
   const uint32_t at_script = static_cast<uint32_t>(program.size() - start);
   program.insert(program.end(), s.begin(), s.end());
   const Bytes compiled = { 'c', 0, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 0x40, 0, 0, 0, 's', 1, 0, 0, 0, 'S', 'N', 0 };
   const uint32_t at_compiled = static_cast<uint32_t>(program.size() - start);
   program.insert(program.end(), compiled.begin(), compiled.end());
   const uint32_t at_pyz = static_cast<uint32_t>(program.size() - start);
   program.insert(program.end(), pyz.begin(), pyz.end());
   const uint32_t toc = static_cast<uint32_t>(program.size() - start);
   const auto entry = [&program, &be](uint32_t pos, uint32_t length, uint32_t size, bool zipped, char type, const std::string& name) {
      const uint32_t n = static_cast<uint32_t>(18 + name.size() + 1 + 7) / 8 * 8;
      be(program, n);
      be(program, pos);
      be(program, length);
      be(program, size);
      program.push_back(zipped ? 1 : 0);
      program.push_back(static_cast<uint8_t>(type));
      program.insert(program.end(), name.begin(), name.end());
      program.resize(program.size() + (n - 18 - name.size()), 0);
   };
   entry(at_script, static_cast<uint32_t>(s.size()), static_cast<uint32_t>(script.size() + 1), true, 's', "start");
   entry(at_compiled, static_cast<uint32_t>(compiled.size()), static_cast<uint32_t>(compiled.size()), false, 's', "run");
   entry(at_pyz, static_cast<uint32_t>(pyz.size()), static_cast<uint32_t>(pyz.size()), false, 'z', "PYZ-00.pyz");
   const uint32_t toc_length = static_cast<uint32_t>(program.size() - start) - toc;
   const uint8_t magic[8] = { 'M', 'E', 'I', 014, 013, 012, 013, 016 };
   program.insert(program.end(), magic, magic + 8);
   be(program, static_cast<uint32_t>(program.size() - start) + 80);   // the archive's length, its cookie's 88 bytes in
   be(program, toc);
   be(program, toc_length);
   be(program, 27);
   const std::string lib = "python27.dll";
   program.insert(program.end(), lib.begin(), lib.end());
   program.resize(program.size() + 64 - lib.size(), 0);
   bool read = false;
   std::vector<rombuild::PythonFile> files;
   try
   {
      files = rombuild::pyinstaller_python(program, { "game" }, "start.exe");
      read = true;
   }
   catch (const rombuild::BuildError& e)
   {
      std::printf("     %s\n", e.what());
   }
   check(read, "a PyInstaller program built on Windows: its module table's longs read");
   const auto file = [&files](const std::string& path) -> const Bytes* {
      for (const auto& f : files)
         if (f.path == path)
            return &f.data;
      return nullptr;
   };
   const Bytes* st = file("start.py");
   const Bytes* run = file("run.py");
   const Bytes* gm = file("game/__init__.pyc");
   const Bytes pyc_game = [&code_game] {
      Bytes b = { 0x03, 0xf3, 0x0d, 0x0a, 0, 0, 0, 0 };
      b.insert(b.end(), code_game.begin(), code_game.end());
      return b;
   }();
   check(files.size() == 3 && st && *st == Bytes(script.begin(), script.end()) && gm && *gm == pyc_game,
      "a PyInstaller program built on Windows: its script's source and the package asked for, the other module left out");
   check(run && *run == compiled, "a PyInstaller program: a script kept compiled comes as it is, its last 0 too");
}

} // namespace

int main()
{
   const fs::path dir = env_path("VPMU_TEST_DIR");
   std::error_code ec;
   if (dir.empty() || !fs::is_directory(dir, ec) || !fs::is_empty(dir, ec))
   {
      std::printf("VPMU_TEST_DIR must name an empty scratch folder\n");
      return 2;
   }
   test_readers(dir);
   if (u8(env_path("VPMU_TEST_BIG")) != "0")
      test_big(dir);
   else
      std::printf("(VPMU_TEST_BIG=0: past 4 GB left out)\n");
   test_spk(dir);
   test_folder(dir);
   test_keys();
   test_pkg(dir);
   test_openpgp(dir);
   test_ready_set(dir);
   test_ready_set_bop2(dir);
   test_pyinstaller();
   std::printf("%d passed, %d failed\n", passes, failures);
   return failures ? 1 : 0;
}
