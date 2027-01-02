// license:BSD-3-Clause

// VPMU app: tests of the ROM builder (rombuild/) on files the tests make themselves - no game's software - so that
// they run on any machine, continuous integration's included:
//  - the card image's readers (ImageSource): a file; a zip, stored, Deflate and Deflate64; a .7z, LZMA and LZMA2;
//    ZIP64; past 4 GB, as a raw image and in a zip (File and, off Windows, the zip being written too)
//  - a set from a Stern Spike 1 package (.spk) through Builder::build, as `VPMU --build` makes it (the tests' own rows:
//    Builder::spike1_rows): its zip byte for byte, and a ZIP64 zip for 65535 files and more
//  - a Stern Spike 1 and a Spike 2 card (ext2 disks the tests make; their own rows): the set when VPMU has one for the
//    card's version; else, and for a package of no set, no zip and why (passed over in a folder's build), the zip
//    already in the output folder left as it was; a Spike 2 card that keeps another game's worth in its extended
//    partition, the set and a line that says which game it is; a Spike 2 card with a program that chooses the code,
//    the set with it and each code's own files (the same file told across files whose blocks lie apart)
//  - a custom version of a Spike 2 game, in no set of VPMU's: its devices read out of a program the tests make, compared with
//    the set's (Builder::spike2_devices), its name asked for, its set with the file that says what it is; an update, one from
//    an older day, a damaged file's sizes, and the refusals: another machine, a name that is taken
//  - a folder's build and what it finds, in folders of UTF-8 names
//  - the keys a user types: an encrypted update's (.pkg) and a Spike 1 game's videos', as they are pasted; the update
//    opened with its key, asked for again when it is wrong, in a folder's build too
//  - files encrypted with a passphrase (OpenPGP): GnuPG's, and ones the tests encrypt in each form the reader takes or
//    refuses; a Spooky Pinball update of that kind built, its passphrase asked for again when it is wrong
//  - Godot: a game's pack at its program's end, the trailer that has Godot open a zip as the pack, the release build out
//    of export templates; with VPMU_FAST, a Barrels of Fun game's set from an update of the tests' own game (their own
//    rows: Builder::fast_rows, godot_rows) and the engine installed beside it
//  - MPF's games: a partition out of partclone's image as Clonezilla packs it, checked as it is read; a Clonezilla
//    image's partitions in an ISO 9660 image; with VPMU_FAST on Windows, a set's zip from a test game's Clonezilla Live
//    ISO image (an ext2 disk the tests make; their own row: Builder::mpf_rows), and from the partition's own file
//  - Add a game's page and its file dialog: every game the builder has a row for is there (VPMU_TEST_CHOICES=1 prints them)
// Built with -DVPMU_ROMBUILD_TESTS=ON. It writes only in VPMU_TEST_DIR, which it needs (an empty scratch folder): about
// 30 MB, and three files of 4 GB that are sparse where the file system keeps holes (NTFS, ext4, APFS).
//    VPMU_TEST_BIG=0     leaves out the files past 4 GB
#include "common.h"
#include "sha256.h"
#include "rombuild/aes.h"
#include "rombuild/builder.h"
#include "rombuild/choices.h"
#include "rombuild/package.h"
#include "rombuild/partclone.h"
#include "rombuild/pyinstaller.h"
#include "rombuild/sets.h"
#include "rombuild/source.h"
#include "rombuild_fixtures.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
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
   uint64_t size = 0, offset = 0, packed = 0;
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
      en.packed = get32(z, p + 20);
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

// Deflate in stored blocks (the shape, not the packing: the app's zlib inflates only)
Bytes deflate_stored(const Bytes& data)
{
   Bytes d;
   size_t at = 0;
   do
   {
      const size_t n = std::min<size_t>(65535, data.size() - at);
      d.insert(d.end(), { static_cast<uint8_t>(at + n == data.size()), static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8),
                          static_cast<uint8_t>(~n), static_cast<uint8_t>(~n >> 8) });
      d.insert(d.end(), data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + n));
      at += n;
   } while (at < data.size());
   return d;
}

// A zip of files as the tests write them, each stored (method 0) or Deflated (8), with no comment
Bytes zip_files(const std::vector<std::pair<std::string, Bytes>>& files, int method)
{
   Bytes z, cd;
   for (const auto& [name, data] : files)
   {
      const Bytes packed = method == 8 ? deflate_stored(data) : data;
      const uint32_t crc = crc_of(data), at = static_cast<uint32_t>(z.size());
      for (Bytes* h : { &z, &cd })
      {
         const bool central = h == &cd;
         put32(*h, central ? 0x02014b50 : 0x04034b50);
         if (central)
            put16(*h, 20);
         put16(*h, method == 8 ? 20 : 10); put16(*h, 0); put16(*h, static_cast<uint32_t>(method)); put16(*h, 0); put16(*h, 0x21);
         put32(*h, crc); put32(*h, static_cast<uint32_t>(packed.size())); put32(*h, static_cast<uint32_t>(data.size()));
         put16(*h, static_cast<uint32_t>(name.size())); put16(*h, 0);
         if (central)
         {
            put16(*h, 0); put16(*h, 0); put16(*h, 0); put32(*h, 0); put32(*h, at);
         }
         put(*h, name);
      }
      put(z, packed);
   }
   const uint32_t cd_at = static_cast<uint32_t>(z.size());
   put(z, cd);
   put32(z, 0x06054b50); put16(z, 0); put16(z, 0); put16(z, static_cast<uint32_t>(files.size())); put16(z, static_cast<uint32_t>(files.size()));
   put32(z, static_cast<uint32_t>(cd.size())); put32(z, cd_at); put16(z, 0);
   return z;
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

// What a zip holds, by name (folders' entries left out)
std::map<std::string, Bytes> zip_files(const fs::path& p)
{
   std::map<std::string, Bytes> got;
   const Bytes z = load(p);
   std::vector<Entry> entries;
   bool zip64 = false;
   if (!list_zip(z, entries, zip64))
      return got;
   for (const Entry& e : entries)
      if (!e.name.empty() && e.name.back() != '/')
         got[e.name] = entry_data(z, e);
   return got;
}

void test_spk(const fs::path& dir)
{
   // the game folder (vpmu_test: no set of PinMAME's comes from it) and a group before it that is not one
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

   // PinMAME's rows: no set, so no zip - a file's build is refused (not passed over, as a folder's build does it)
   const fs::path none = dir / "out-no-set";
   fs::create_directories(none);
   Log log0;
   try
   {
      rombuild::Builder b;
      b.log = [&log0](const std::string& s) { log0.lines.push_back(s); };
      const std::string got = b.build({ file }, none);
      check(false, "a .spk of no set: refused, but " + got + " was built");
   }
   catch (const rombuild::SetSkipped& x)
   {
      check(false, std::string("a .spk of no set: refused, not passed over: ") + x.what());
   }
   catch (const rombuild::BuildError& x)
   {
      const std::string got = x.what();
      check(got.find("VPMU has no set yet for the game in /vpmu_test at this version. No set of VPMU's comes from that folder. "
                     "Nothing was written.") != std::string::npos,
         "a .spk of no set: refused, and why (" + got + ")");
      check(log0.has("Game folder: /vpmu_test (5 files)"), "a .spk of no set: its game folder found");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a .spk of no set: ") + x.what());
   }
   std::error_code ec;
   check(fs::is_empty(none, ec), "a .spk of no set: nothing written");

   // a set of the tests' own from that folder: its files, by name as the zip holds them
   std::vector<SpkFile> sorted_set = in_set;
   std::stable_sort(sorted_set.begin(), sorted_set.end(), [](const SpkFile& a, const SpkFile& b) { return a.first < b.first; });
   std::vector<rombuild::KnownFile> known;
   for (const SpkFile& f : sorted_set)
      known.push_back({ f.first.c_str(), static_cast<int64_t>(f.second.size()), crc_of(f.second) });
   const rombuild::KnownSet row { "vpmutest_100", "vpmu_test", "VPMU test 1.00", false, known };
   Log log;
   try
   {
      rombuild::Builder b;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.spike1_rows = std::span<const rombuild::KnownSet>(&row, 1);
      const std::string got = b.build({ file }, out);
      const bool ok = check_set(got, out / "vpmutest_100.zip", in_set, "99e0c4c245a28735", false, "a set from a .spk");
      check(log.has("Package: at 1000, past its installer") && log.has("Game folder: /vpmu_test (5 files)")
         && log.has("Set: vpmutest_100 - VPMU test 1.00"), "a set from a .spk: what the build says");
      if (!ok)
         log.show();
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a set from a .spk: ") + x.what());
      log.show();
   }

   // names that differ only in case, and one name twice (a clip at the top and in video/, both under its own name):
   // the set takes the file of its exact name, the package's first of it - as it did when the files were searched
   // one by one. Each pair is of one size: the CRCs tell which one landed
   const std::vector<SpkFile> twins = {
      { "game", noise(3000, 12) },
      { "Game", noise(3000, 13) },
      { "image.bin", noise(2000, 14) },
      { "clip.mp4", noise(1500, 15) },
      { "video/clip.mp4", noise(1500, 16) },
   };
   const fs::path file3 = dir / "twins.spk", out3 = dir / "out-twins";
   fs::create_directories(out3);
   check(save(file3, spk({ spk_group("vpmu_twins", twins) }, 0)), "twins.spk written");
   const std::vector<SpkFile> twins_set = { { "clip.mp4", twins[3].second }, { "game", twins[0].second }, { "image.bin", twins[2].second } };
   std::vector<rombuild::KnownFile> twins_known;
   for (const SpkFile& f : twins_set)
      twins_known.push_back({ f.first.c_str(), static_cast<int64_t>(f.second.size()), crc_of(f.second) });
   const rombuild::KnownSet twins_row { "vpmutwins_100", "vpmu_twins", "VPMU test of twin names", false, twins_known };
   Log log3;
   try
   {
      rombuild::Builder b;
      b.log = [&log3](const std::string& s) { log3.lines.push_back(s); };
      b.spike1_rows = std::span<const rombuild::KnownSet>(&twins_row, 1);
      const std::string got = b.build({ file3 }, out3);
      check(fs::equivalent(path_u8(got), out3 / "vpmutwins_100.zip", ec), "twin names: the zip is vpmutwins_100.zip");
      const bool same = zip_files(out3 / "vpmutwins_100.zip") == std::map<std::string, Bytes>(twins_set.begin(), twins_set.end());
      check(same, "twin names: game, not Game; the clip at the top, not video/'s");
      if (!same)
         log3.show();
   }
   catch (const std::exception& x)
   {
      check(false, std::string("twin names: ") + x.what());
      log3.show();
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
   std::vector<SpkFile> many_sorted = many;
   std::stable_sort(many_sorted.begin(), many_sorted.end(), [](const SpkFile& a, const SpkFile& b) { return a.first < b.first; });
   std::vector<rombuild::KnownFile> many_known;
   many_known.reserve(many_sorted.size());
   for (const SpkFile& f : many_sorted)
      many_known.push_back({ f.first.c_str(), static_cast<int64_t>(f.second.size()), crc_of(f.second) });
   const rombuild::KnownSet many_row { "vpmumany_100", "vpmu_many", "VPMU test of 65602 files", false, many_known };
   Log log2;
   try
   {
      rombuild::Builder b;
      b.log = [&log2](const std::string& s) { log2.lines.push_back(s); };
      b.spike1_rows = std::span<const rombuild::KnownSet>(&many_row, 1);
      const std::string got = b.build({ file2 }, out);
      if (!check_set(got, out / "vpmumany_100.zip", many, "3981126c3ac98ecb", true, "a set of 65602 files"))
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
// Stern's update packages (the game code page's): no set, and the build says what to choose
void test_update_packages(const fs::path& dir)
{
   const fs::path out = dir / "packages-out";
   fs::create_directories(out);
   // a Spike 2 game's package: its game folder holds conagent beside game and image.bin
   const std::vector<SpkFile> game = { { "conagent", noise(4000, 21) }, { "game", noise(30000, 22) }, { "image.bin", noise(20000, 23) } };
   const Bytes package = spk({ spk_group("patches", { { "patch.txt", noise(100, 24) } }), spk_group("foo_fighters_le", game) }, 0);
   struct Case
   {
      std::string file;
      Bytes bytes;
      std::string says;
   };
   const std::vector<Case> cases = {
      { "foo_fighters_le-1_06_0_spike2.spk", package, "update package of a Stern Spike 2 game (game folder foo_fighters_le)" },
      { "foo_fighters_le-1_06_0_spike2.spk.zip", stored_zip("foo_fighters_le-1_06_0_spike2.spk", package), "a .spk in a zip" },
      { "foo_fighters_le-1_06_0_spike2.spk (1).zip", stored_zip("foo_fighters_le-1_06_0_spike2.spk", package), "a .spk in a zip" },
      { "game_le-1_00_0 (1).zip", stored_zip("game_le-1_00_0.spk.002.000", noise(5000, 25)), "a .spk in a zip" },
   };
   for (const Case& c : cases)
   {
      const fs::path file = dir / c.file;
      check(save(file, c.bytes), c.file + " written");
      for (const bool known_only : { false, true })
      {
         const std::string what = c.file + (known_only ? ", known sets only" : "") + ": no set, and what to choose";
         try
         {
            rombuild::Builder b;
            b.log = [](const std::string&) {};
            b.known_sets_only = known_only;
            b.build({ file }, out);
            check(false, what + ": a set was built");
         }
         catch (const rombuild::SetSkipped& x)
         {
            const std::string got = x.what();
            const bool ok = got.find(c.says) != std::string::npos;
            check(ok, ok ? what : what + ": " + got);
         }
         catch (const std::exception& x)
         {
            check(false, what + ": " + x.what());
         }
      }
   }
   std::error_code ec;
   check(fs::is_empty(out, ec), "update packages: nothing written");
}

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

// A tar of files, gzipped (in stored blocks: the gzip is the shape, not the packing): a Spooky Pinball game's package
// in shape, a Barrels of Fun game's update
Bytes tar_files(const std::vector<std::pair<std::string, Bytes>>& files)
{
   Bytes tar;
   for (const auto& [name, content] : files)
   {
      Bytes h(512, 0);
      std::memcpy(h.data(), name.data(), name.size());
      std::snprintf(reinterpret_cast<char*>(h.data()) + 124, 12, "%011o", static_cast<unsigned>(content.size()));
      h[156] = '0';
      std::memcpy(h.data() + 257, "ustar\0" "00", 8);
      tar.insert(tar.end(), h.begin(), h.end());
      tar.insert(tar.end(), content.begin(), content.end());
      tar.resize((tar.size() + 511) / 512 * 512, 0);
   }
   tar.resize(tar.size() + 1024, 0);
   return tar;
}

Bytes tar_gz_files(const std::vector<std::pair<std::string, Bytes>>& files)
{
   const Bytes tar = tar_files(files);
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

Bytes tar_gz(const std::string& name, const Bytes& content)
{
   return tar_gz_files({ { name, content } });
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
   const fs::path sha512 = in / "sha512.gpg";
   save(sha512, unbase64(fixture_gpg_sha512));
   try
   {
      check(rombuild::openpgp_unreadable(sha512).empty()
            && text(opened(sha512)) == "VPMU's OpenPGP reader test: a key made of the passphrase with SHA-512.\n",
         "GnuPG's file with a key made with SHA-512: opened");
   }
   catch (const std::exception& x)
   {
      check(false, std::string("GnuPG's file with a key made with SHA-512: ") + x.what());
   }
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
   PgpMade sha384;
   sha384.hash = 9;
   save(in / "sha384.gpg", pgp_message(Bytes(100, 'x'), passphrase, sha384));
   check(rombuild::openpgp_unreadable(in / "sha384.gpg").find("SHA-256, SHA-512 or SHA-1") != std::string::npos,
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
      answers = { "Another made-up passphrase", "\xC2\xA0" + passphrase + " \r\n" };   // and what a copy brings along around it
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
      check(build({ given, in / "notes.txt" }, dir / "ready-other", log).find("is not part of a game's set made already") != std::string::npos,
         "a set made already, with a file that is no part of it: refused");
   }
#elif VPMU_SPOOKY_PROC
   {
      // Linux: the game runs here on the set's own Python, which a set made on Windows does not hold
      Log log;
      check(build({ given }, out, log).find("holds no Python for this system") != std::string::npos && !fs::exists(target, ec),
         "The Big Lebowski's set made already on Windows, given on Linux: refused, nothing written");
   }
#else
   {
      Log log;
      check(build({ given }, out, log).find("Windows and Linux PCs only for now") != std::string::npos && !fs::exists(target, ec),
         "The Big Lebowski's set made already: Windows and Linux PCs only for now, nothing written");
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
      // before: the maker's PinMAME is not beside VPMU, and comes out of the set (no Python folder given: not looked at)
      rombuild::Builder q;
      q.pinmame_dir = vpmu / "pinmame";
      const auto need = q.needs("bop2_121", given);
      check(need.size() == 1 && need[0].what == "Bride of Pinbot 2.0's PinMAME" && need[0].from == "its set" && need[0].cannot.empty(),
         "Bride of Pinbot 2.0's set without its PinMAME beside VPMU: needs() says so, from the set");
      Log log;
      const std::string r = build({ given }, out, vpmu / "pinmame", log);
      check(r.rfind("built ", 0) == 0 && fs::exists(target, ec), "Bride of Pinbot 2.0's set made already goes where the set goes: " + r);
      check(q.needs("bop2_121", given).empty(), "Bride of Pinbot 2.0's PinMAME installed: needs() says nothing is missing");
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
      // players_only (the app's Install): the PinMAME out of the set into another VPMU folder; the set not copied, not changed
      const fs::path only = dir / "ready-bop2-vpmu-only", only_out = dir / "ready-bop2-only-out";
      fs::create_directories(only);
      save(only / "ftd2xx32.dll", stand_in);
      rombuild::Builder b;
      b.pinmame_dir = only / "pinmame";
      b.players_only = true;
      Log log;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      std::string r;
      try
      {
         r = b.build({ given }, only_out);
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      check(fs::equivalent(path_u8(r), given, ec) && load(only / "pinmame" / crc_hex / "pinmamep.exe") == program && load(given) == set
            && !fs::exists(only_out / "bop2_121.zip", ec) && log.has("left as it is") && b.needs("bop2_121", given).empty(),
         "players_only: Bride of Pinbot 2.0's PinMAME installed out of the set, the set left where it is: " + r);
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
      check(build({ given, in / "readme.txt" }, dir / "ready-bop2-other", vpmu / "pinmame", log).find("is not part of a game's set made already")
            != std::string::npos,
         "Bride of Pinbot 2.0's set, with a file that is no part of it: refused");
   }
#elif VPMU_SPOOKY_PROC
   {
      // Linux: the game runs here too, on the set's own Python, which a set made on Windows does not hold
      Log log;
      check(build({ given }, out, vpmu / "pinmame", log).find("holds no Python for this system") != std::string::npos
            && log.has("played by VPX's own PinMAME") && !fs::exists(target, ec),
         "Bride of Pinbot 2.0's set made already on Windows, given on Linux: refused for its Python, nothing written");
   }
#else
   {
      Log log;
      check(build({ given }, out, vpmu / "pinmame", log).find("Windows and Linux PCs only for now") != std::string::npos && !fs::exists(target, ec),
         "Bride of Pinbot 2.0's set made already: Windows and Linux PCs only for now, nothing written");
   }
#endif
}

// A Spooky Pinball Unity game's set made already (Texas Chainsaw Massacre's tcm_121.zip), moved to another computer
// without Unity's player: known by its files, and needs() names the player. On Windows a build of the set installs it
// first (here refused: no download allowed, nothing copied), or none when no VPMU folder is given (the set goes in); with
// the player there, players_only fetches nothing and leaves the set as it is. On Linux the set runs the game's own
// Linux player: nothing is missing
void test_ready_set_spooky(const fs::path& dir)
{
   const rombuild::SpookyGame* tcm = nullptr;
   for (size_t i = 0; i < rombuild::spooky_game_count; i++)
      if (std::string(rombuild::spooky_games[i].set) == "tcm_121")
         tcm = &rombuild::spooky_games[i];
   check(tcm != nullptr, "Texas Chainsaw Massacre's set is known");
   if (!tcm)
      return;
   std::vector<std::pair<std::string, Bytes>> entries;
   uint32_t seed = 900;
   for (const auto& rom : tcm->roms)
      entries.emplace_back(rom.name, with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
   entries.emplace_back(std::string("game/code/") + tcm->player + "/main_Data/Managed/UnityEngine.dll", noise(4000, 3));
   entries.emplace_back("game/code/assets/a.png", noise(3000, 4));
   std::sort(entries.begin(), entries.end());
   const Bytes set = stored_zip_of(entries);
   const fs::path in = dir / "ready-tcm", out = dir / "ready-tcm-out", vpmu = dir / "ready-tcm-vpmu";
   fs::create_directories(in);
   const fs::path given = in / "tcm_121.zip";
   save(given, set);
   rombuild::Builder q;
   q.unity_dir = vpmu / "unity";
   check(q.made_set(given).spooky == tcm && !q.made_set(given).proc, "a Spooky Unity game's set made already, by its files");
   const auto build = [](rombuild::Builder& b, const std::vector<fs::path>& what, const fs::path& to, Log& log) {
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
   std::error_code ec;
#if defined(_WIN32)
   const auto need = q.needs("tcm_121", given);
   check(need.size() == 1 && need[0].what == std::string("Unity ") + tcm->unity + "'s player" && need[0].from == "Unity's server" && need[0].bytes > 0,
      "a Spooky Unity game's set without Unity's player beside VPMU: needs() names it");
   {
      // an older set that holds Unity's player for Windows itself: VPMU takes it from there, nothing is missing
      std::vector<std::pair<std::string, Bytes>> older = entries;
      older.emplace_back("player/windows/UnityPlayer.dll", Bytes(10, 'u'));
      std::sort(older.begin(), older.end());
      const fs::path with_player = in / "older" / "tcm_121.zip";
      fs::create_directories(with_player.parent_path());
      save(with_player, stored_zip_of(older));
      check(q.made_set(with_player).spooky == tcm && q.needs("tcm_121", with_player).empty(),
         "a Spooky Unity game's older set that holds Unity's player for Windows: nothing missing");
   }
   {
      Log log;
      rombuild::Builder b;
      b.unity_dir = vpmu / "unity";
      const std::string r = build(b, { given }, out, log);
      check(r.find("Unity's player for Windows") != std::string::npos && r.find("put it beside the set") != std::string::npos
            && !fs::exists(out / "tcm_121.zip", ec),
         "the set given, no download allowed: refused before anything is copied: " + r);
   }
   // the player there as a build puts it, the class library files of one of the game's names asked for: not enough
   const fs::path player = vpmu / "unity" / tcm->unity;
   fs::create_directories(player);
   save(player / "UnityPlayer.dll", Bytes(10, 'u'));
   // as the library leaves it, out of an older set that held it: a record of no files, UnityPlayer.dll there. The game starts
   const std::string by_library = "Unity's player for Windows, put here by the library out of an older set\n";
   save(player / "vpmu-unity.txt", Bytes(by_library.begin(), by_library.end()));
   check(q.needs("tcm_121", given).empty(), "Unity's player put there by the library (a record of no files): nothing missing");
   const std::string record = "# a test\nfile 0 10 UnityPlayer.dll\nasked Assembly-CSharp.dll\n";
   save(player / "vpmu-unity.txt", Bytes(record.begin(), record.end()));
   check(q.needs("tcm_121", given).size() == 1, "Unity's player there, but not the class library files of every name the game has: needed");
   const std::string whole = record + "asked UnityEngine.dll\n";
   save(player / "vpmu-unity.txt", Bytes(whole.begin(), whole.end()));
   check(q.needs("tcm_121", given).empty(), "Unity's player there with the game's names: nothing missing");
   {
      Log log;
      rombuild::Builder b;
      b.unity_dir = vpmu / "unity";
      b.players_only = true;
      const std::string r = build(b, { given }, out, log);
      check(r.rfind("built ", 0) == 0 && fs::equivalent(path_u8(r.substr(6)), given, ec) && log.has("which VPMU has") && log.has("left as it is")
            && !fs::exists(out / "tcm_121.zip", ec) && load(given) == set,
         "players_only, the player there: nothing fetched, the set left as it is: " + r);
   }
   {
      Log log;
      rombuild::Builder b;   // no VPMU folder given: none installed, and the set goes where a build puts it
      const std::string r = build(b, { given }, out, log);
      check(r.rfind("built ", 0) == 0 && load(out / "tcm_121.zip") == set && log.has("installed none"),
         "a Spooky Unity game's set made already goes where the set goes, each file as it was: " + r);
   }
#elif !defined(__APPLE__)
   check(q.needs("tcm_121", given).empty(), "a Spooky Unity game's set on Linux: it holds the game's own player, nothing is missing");
   {
      Log log;
      rombuild::Builder b;
      const std::string r = build(b, { given }, out, log);
      check(r.rfind("built ", 0) == 0 && load(out / "tcm_121.zip") == set && log.has("own Linux player"),
         "a Spooky Unity game's set made already, on Linux: it goes where the set goes, nothing installed: " + r);
   }
#else
   {
      Log log;
      rombuild::Builder b;
      check(build(b, { given }, out, log).find("Mac") != std::string::npos && !fs::exists(out / "tcm_121.zip", ec),
         "a Spooky Unity game's set on a Mac: refused, nothing copied");
   }
#endif
}

// Galactic Tank Force's set made already (tank_260727b.zip): known by its files, and made for Python 3.14
// (ProcGame::python). A set made on Windows holds no Python: off Windows it is refused before anything is written, as
// Bride of Pinbot 2.0's is (test_ready_set_bop2)
void test_ready_set_gtf(const fs::path& dir)
{
   const rombuild::ProcGame* gtf = nullptr;
   for (size_t i = 0; i < rombuild::proc_game_count; i++)
      if (std::string(rombuild::proc_games[i].set) == "tank_260727b")
         gtf = &rombuild::proc_games[i];
   check(gtf != nullptr && gtf->python && std::string(gtf->python) == "3.14", "Galactic Tank Force's set is known, made for Python 3.14");
   if (!gtf)
      return;
   std::vector<std::pair<std::string, Bytes>> entries;
   uint32_t seed = 1100;
   for (const auto& rom : gtf->roms)
   {
      entries.emplace_back(rom.name, with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
      if (crc_of(entries.back().second) != rom.crc)
         check(false, std::string("a file made up to ") + rom.name + "'s CRC");
   }
   entries.emplace_back("game/tank/assets/video/radar_VP9.webm", noise(2000, 6));
   std::sort(entries.begin(), entries.end());
   const fs::path in = dir / "ready-gtf", out = dir / "ready-gtf-out";
   fs::create_directories(in);
   fs::create_directories(out);
   const fs::path given = in / "tank_260727b (1).zip";
   save(given, stored_zip_of(entries));
   check(rombuild::proc_game_of_set(given) == gtf && !rombuild::proc_game_of_zip(given),
       "Galactic Tank Force's set made already, by its files: not an update");
   std::error_code ec;
#if !defined(_WIN32) && !(defined(__APPLE__) && VPMU_MACOS_TANK_BUILD)
   Log log;
   rombuild::Builder b;
   b.log = [&log](const std::string& s) { log.lines.push_back(s); };
   std::string r;
   try
   {
      r = std::string("built ") + b.build({ given }, out);
   }
   catch (const std::exception& x)
   {
      r = x.what();
   }
   const char* const why = VPMU_SPOOKY_PROC ? "holds no Python for this system" : "Windows and Linux PCs only for now";
   check(r.find(why) != std::string::npos && !fs::exists(out / "tank_260727b.zip", ec)
          && !fs::exists(out / "tank_260727b.zip.partial", ec),
       "Galactic Tank Force's set made already off Windows: refused, nothing written: " + r);
#endif

#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD && !VPMU_SPOOKY_PROC
   // Synthetic files only; no game's package or key is needed.
   std::vector<std::pair<std::string, Bytes>> update_entries;
   for (const auto& entry : entries)
      if (entry.first.rfind("game/", 0) == 0)
         update_entries.emplace_back(entry.first.substr(5), entry.second);
   const fs::path update = in / "synthetic-gtf-update.zip";
   const Bytes original = stored_zip_of(update_entries);
   save(update, original);
   check(rombuild::proc_game_of_zip(update) == gtf, "the synthetic Galactic Tank Force update is identified");
   Log update_log;
   rombuild::Builder update_builder;
   update_builder.log = [&update_log](const std::string& s) { update_log.lines.push_back(s); };
   std::string update_result;
   try { update_result = std::string("built ") + update_builder.build({ update }, out); }
   catch (const std::exception& x) { update_result = x.what(); }
   const fs::path made = out / "tank_260727b.zip";
   const bool made_exists = fs::exists(made, ec);
   check(update_result.rfind("built ", 0) == 0 && made_exists, "the experimental Mac builder writes the synthetic set: " + update_result);
   if (made_exists)
   {
      const Bytes made_zip = load(made);
      std::vector<Entry> made_entries;
      bool zip64 = false;
      bool same = list_zip(made_zip, made_entries, zip64) && made_entries.size() == entries.size();
      for (size_t i = 0; same && i < made_entries.size(); i++)
         same = made_entries[i].name == entries[i].first && entry_data(made_zip, made_entries[i]) == entries[i].second;
      check(same, "the synthetic set contains exactly the synthetic update's game files");
      rombuild::Builder again;
      std::string refusal;
      try { again.build({ update }, out); }
      catch (const std::exception& x) { refusal = x.what(); }
      check(refusal.find("already exists") != std::string::npos && load(made) == made_zip,
         "an existing synthetic set is not overwritten: " + refusal);
   }
   check(update_log.has("separate macOS test runtime"), "the experimental builder reports its runtime requirement");
   {
      const fs::path plugin = dir / "gtf-auto-python";
      const fs::path result_dir = dir / "gtf-auto-out";
      fs::create_directories(plugin);
      fs::create_directories(result_dir);
      rombuild::Builder auto_builder;
      auto_builder.python_dir = plugin / "python";
      bool asked = false;
      int installs = 0;
      auto_builder.may_download = [&](const std::string& question) {
         asked = question.find("Astral") != std::string::npos && question.find("PyYAML") != std::string::npos;
         return true;
      };
      auto_builder.test_macos_python_install = [&](const fs::path& path) {
         ++installs;
         fs::create_directories(path / "bin");
         save(path / "bin/python", Bytes { 't', 'e', 's', 't' });
         fs::permissions(path / "bin/python", fs::perms::owner_exec, fs::perm_options::add);
      };
      check(auto_builder.needs("tank_260727b", given).size() == 1, "the Mac setup reports the missing Python runtime");
      std::string result;
      try { result = std::string("built ") + auto_builder.build({ update }, result_dir); }
      catch (const std::exception& x) { result = x.what(); }
      check(result.rfind("built ", 0) == 0 && asked && installs == 1
            && auto_builder.needs("tank_260727b", given).empty(),
         "a synthetic Mac update asks before installing its runtime once: " + result);

      rombuild::Builder ready;
      ready.python_dir = plugin / "python";
      ready.players_only = true;
      ready.test_macos_python_install = [&](const fs::path&) { ++installs; };
      std::string ready_result;
      try { ready_result = std::string("built ") + ready.build({ given }, result_dir); }
      catch (const std::exception& x) { ready_result = x.what(); }
      check(ready_result.rfind("built ", 0) == 0 && installs == 1,
         "an existing synthetic set reuses an existing runtime without downloading: " + ready_result);
   }
   {
      const fs::path plugin = dir / "gtf-no-consent";
      const fs::path result_dir = dir / "gtf-no-consent-out";
      fs::create_directories(plugin);
      fs::create_directories(result_dir);
      rombuild::Builder refused;
      refused.python_dir = plugin / "python";
      refused.may_download = [](const std::string&) { return false; };
      bool installed = false;
      refused.test_macos_python_install = [&](const fs::path&) { installed = true; };
      std::string why;
      try { refused.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(why.find("not installed") != std::string::npos && !installed && !fs::exists(plugin / "python3.14", ec)
            && !fs::exists(result_dir / "tank_260727b.zip", ec),
         "declining the runtime download leaves both the plugin and set untouched: " + why);
   }
   {
      const fs::path plugin = dir / "gtf-existing-incomplete";
      const fs::path runtime = plugin / "python3.14";
      const fs::path result_dir = dir / "gtf-existing-incomplete-out";
      fs::create_directories(runtime);
      fs::create_directories(result_dir);
      const Bytes prior = noise(27, 119);
      save(runtime / "user-file", prior);
      rombuild::Builder existing;
      existing.python_dir = plugin / "python";
      bool asked = false;
      existing.may_download = [&](const std::string&) { asked = true; return true; };
      std::string why;
      try { existing.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(why.find("incomplete") != std::string::npos && !asked && load(runtime / "user-file") == prior,
         "an incomplete existing runtime is never overwritten: " + why);
   }
   {
      const fs::path plugin = dir / "gtf-existing-python-link";
      const fs::path result_dir = dir / "gtf-existing-python-link-out";
      fs::create_directories(plugin);
      fs::create_directories(result_dir);
      const fs::path runtime = plugin / "python3.14";
      fs::create_symlink("missing-user-runtime", runtime, ec);
      const bool made_link = !ec;
      rombuild::Builder existing;
      existing.python_dir = plugin / "python";
      bool asked = false;
      existing.may_download = [&](const std::string&) { asked = true; return true; };
      std::string why;
      try { existing.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(made_link && why.find("incomplete") != std::string::npos && !asked
            && fs::is_symlink(fs::symlink_status(runtime, ec)) && fs::read_symlink(runtime, ec) == fs::path("missing-user-runtime"),
         "a dangling Python symlink is never replaced: " + why);
   }
   {
      const fs::path plugin = dir / "gtf-interrupted-python";
      const fs::path runtime = plugin / "python3.14";
      const fs::path result_dir = dir / "gtf-interrupted-python-out";
      fs::create_directories(runtime / "bin");
      fs::create_directories(result_dir);
      save(runtime / "bin/python", Bytes { 't', 'e', 's', 't' });
      fs::permissions(runtime / "bin/python", fs::perms::owner_exec, fs::perm_options::add);
      save(runtime / ".vpmu-python-incomplete", Bytes { 'x' });
      rombuild::Builder interrupted;
      interrupted.python_dir = plugin / "python";
      bool asked = false;
      interrupted.may_download = [&](const std::string&) { asked = true; return true; };
      const auto missing = interrupted.needs("tank_260727b", given);
      std::string why;
      try { interrupted.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(missing.size() == 1 && !missing[0].cannot.empty() && why.find("incomplete") != std::string::npos
            && !asked && fs::exists(runtime / ".vpmu-python-incomplete", ec),
         "an interrupted Python installation is not treated as ready or overwritten: " + why);
   }
   {
      const fs::path plugin = dir / "gtf-failed-python-install";
      const fs::path runtime = plugin / "python3.14";
      const fs::path result_dir = dir / "gtf-failed-python-install-out";
      fs::create_directories(plugin);
      fs::create_directories(result_dir);
      rombuild::Builder failed;
      failed.python_dir = plugin / "python";
      failed.may_download = [](const std::string&) { return true; };
      failed.test_macos_python_install = [&](const fs::path& path) {
         fs::create_directories(path);
         save(path / ".vpmu-python-incomplete", Bytes { 'x' });
         throw std::runtime_error("synthetic installer failure");
      };
      std::string why;
      try { failed.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(why.find("synthetic installer failure") != std::string::npos
            && fs::exists(runtime / ".vpmu-python-incomplete", ec)
            && !fs::exists(result_dir / "tank_260727b.zip", ec)
            && failed.needs("tank_260727b", given).size() == 1,
         "a failed installer leaves its incomplete runtime and does not create a set: " + why);
   }
   {
      const fs::path plugin = dir / "gtf-empty-python-install";
      const fs::path result_dir = dir / "gtf-empty-python-install-out";
      fs::create_directories(plugin);
      fs::create_directories(result_dir);
      rombuild::Builder empty;
      empty.python_dir = plugin / "python";
      empty.may_download = [](const std::string&) { return true; };
      empty.test_macos_python_install = [](const fs::path& path) { fs::create_directories(path); };
      std::string why;
      try { empty.build({ update }, result_dir); }
      catch (const std::exception& x) { why = x.what(); }
      check(why.find("did not produce bin/python") != std::string::npos
            && !fs::exists(result_dir / "tank_260727b.zip", ec),
         "an installer that does not produce Python is rejected: " + why);
   }
   {
      const fs::path blocked = dir / "gtf-existing-partial";
      fs::create_directories(blocked);
      const fs::path partial = blocked / "tank_260727b.zip.partial";
      const Bytes prior = noise(31, 98);
      save(partial, prior);
      rombuild::Builder again;
      std::string refusal;
      try { again.build({ update }, blocked); }
      catch (const std::exception& x) { refusal = x.what(); }
      check(!refusal.empty() && load(partial) == prior && !fs::exists(blocked / "tank_260727b.zip", ec),
         "an existing partial file is not overwritten or removed: " + refusal);
   }
   {
      const fs::path raced = dir / "gtf-created-during-build";
      fs::create_directories(raced);
      const fs::path target = raced / "tank_260727b.zip";
      const Bytes prior = noise(27, 99);
      bool created = false;
      rombuild::Builder again;
      again.progress = [&](const std::string& stage, double) {
         if (!created && stage == "Copying the game files") { save(target, prior); created = true; }
      };
      std::string refusal;
      try { again.build({ update }, raced); }
      catch (const std::exception& x) { refusal = x.what(); }
      check(created && !refusal.empty() && load(target) == prior, "a set created during the build is not overwritten: " + refusal);
   }
   for (bool partial : { false, true })
   {
      const fs::path linked = dir / (partial ? "gtf-partial-symlink" : "gtf-target-symlink");
      fs::create_directories(linked);
      const fs::path target = linked / (partial ? "tank_260727b.zip.partial" : "tank_260727b.zip");
      fs::create_symlink("missing-user-file", target, ec);
      const bool made_link = !ec;
      rombuild::Builder again;
      std::string refusal;
      try { again.build({ update }, linked); }
      catch (const std::exception& x) { refusal = x.what(); }
      check(made_link && !refusal.empty() && fs::is_symlink(fs::symlink_status(target, ec))
            && fs::read_symlink(target, ec) == fs::path("missing-user-file"),
         "an existing dangling symlink is not overwritten: " + refusal);
   }
   check(load(update) == original, "the synthetic update remains unchanged");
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

// ---------- a partition's backup: partclone's image format 0002, packed with Zstandard (rombuild/partclone.h)

// Zstandard frames that hold their data as it is (raw blocks, at most 128 KB each): what the decoder reads, made
// without an encoder
Bytes zstd_raw_frame(const Bytes& data)
{
   Bytes f;
   put32(f, 0xFD2FB528);
   f.push_back(0xA0);   // a single segment, the content size in 4 bytes, no checksum, no dictionary
   put32(f, static_cast<uint32_t>(data.size()));
   size_t at = 0;
   do
   {
      const size_t n = std::min<size_t>(data.size() - at, 128 << 10);
      const uint32_t last = at + n == data.size() ? 1 : 0;
      const uint32_t header = last | 0 << 1 | static_cast<uint32_t>(n) << 3;
      f.push_back(static_cast<uint8_t>(header));
      f.push_back(static_cast<uint8_t>(header >> 8));
      f.push_back(static_cast<uint8_t>(header >> 16));
      f.insert(f.end(), data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + n));
      at += n;
   } while (at < data.size());
   return f;
}

uint32_t ptcl_crc(uint32_t state, const Bytes& b, size_t at, size_t n)
{
   return rombuild::crc32_update(state ^ 0xFFFFFFFFu, b.data() + at, n) ^ 0xFFFFFFFFu;
}

// A partclone image of a device of `total` blocks, those `used` says holding `device`'s bytes: its CRC32 after each
// `per` blocks and after the last ones, each run's CRC started anew (reseed)
Bytes partclone_image(const Bytes& device, int bs, const std::vector<bool>& used, uint32_t per)
{
   Bytes h;
   put(h, std::string("partclone-image", 15));
   h.push_back(0);
   put(h, std::string("0.3.36", 6));
   h.resize(30, 0);
   put(h, std::string("0002"));
   put16(h, 0xC0DE);
   put(h, std::string("EXTFS"));
   h.resize(52, 0);
   const uint64_t total = used.size();
   uint64_t count = 0;
   for (bool u : used)
      count += u;
   put64(h, device.size());
   put64(h, total);
   put64(h, count);
   put64(h, count);
   put32(h, static_cast<uint32_t>(bs));
   put32(h, 0);    // the feature fields' size
   put16(h, 2);    // the image's version
   put16(h, 64);   // the CPU's bits
   put16(h, 0x20); // CRC32
   put16(h, 4);
   put32(h, per);
   h.push_back(1);   // each run's CRC anew
   h.push_back(1);   // a bit per block
   put32(h, ptcl_crc(0xFFFFFFFFu, h, 0, 106));
   Bytes bitmap((total + 7) / 8, 0);
   for (uint64_t i = 0; i < total; i++)
      if (used[i])
         bitmap[i >> 3] |= static_cast<uint8_t>(1u << (i & 7));
   put(h, bitmap);
   put32(h, ptcl_crc(0xFFFFFFFFu, bitmap, 0, bitmap.size()));
   uint32_t state = 0xFFFFFFFFu, in_run = 0;
   for (uint64_t i = 0; i < total; i++)
   {
      if (!used[i])
         continue;
      const size_t at = static_cast<size_t>(i) * static_cast<size_t>(bs);
      h.insert(h.end(), device.begin() + static_cast<std::ptrdiff_t>(at), device.begin() + static_cast<std::ptrdiff_t>(at + bs));
      state = ptcl_crc(state, device, at, static_cast<size_t>(bs));
      if (++in_run == per)
      {
         put32(h, state);
         state = 0xFFFFFFFFu;
         in_run = 0;
      }
   }
   if (in_run)
      put32(h, state);
   return h;
}

class BytesStream : public rombuild::Stream
{
public:
   explicit BytesStream(Bytes b, size_t step = SIZE_MAX) : m_b(std::move(b)), m_step(step) {}
   size_t read(uint8_t* out, size_t n) override
   {
      n = std::min({ n, m_b.size() - m_at, m_step });
      std::memcpy(out, m_b.data() + m_at, n);
      m_at += n;
      return n;
   }

private:
   Bytes m_b;
   size_t m_at = 0, m_step;
};

// Reads `s` to its end, in pieces of `step` bytes
Bytes read_all(rombuild::Stream& s, size_t step)
{
   Bytes out, piece(step);
   for (size_t n; (n = s.read(piece.data(), piece.size())) > 0;)
      out.insert(out.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(n));
   return out;
}

void test_backup(const fs::path& dir)
{
   // a device of 300 blocks of 4 KB: some used (in runs, alone, the first and the last), the others zeros
   const int bs = 4096;
   const size_t total = 300;
   std::vector<bool> used(total, false);
   for (size_t i : { 0, 1, 2, 3, 4, 9, 10, 11, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 100, 150, 151, 152, 153, 154, 155, 299 })
      used[i] = true;
   Bytes device = noise(total * bs, 77);
   for (size_t i = 0; i < total; i++)
      if (!used[i])
         std::fill(device.begin() + static_cast<std::ptrdiff_t>(i * bs), device.begin() + static_cast<std::ptrdiff_t>((i + 1) * bs), 0);
   const Bytes ptcl = partclone_image(device, bs, used, 4);
   // two frames, one after the other, as a multi-threaded encoder writes them
   const size_t half = ptcl.size() / 2;
   Bytes zst = zstd_raw_frame(Bytes(ptcl.begin(), ptcl.begin() + static_cast<std::ptrdiff_t>(half)));
   put(zst, zstd_raw_frame(Bytes(ptcl.begin() + static_cast<std::ptrdiff_t>(half), ptcl.end())));
   try
   {
      for (size_t step : { size_t(1) << 20, size_t(4096), size_t(1000), size_t(7) })
      {
         rombuild::PartcloneStream s(rombuild::open_zstd(std::make_unique<BytesStream>(zst, 5000), "the backup"), "the backup");
         check(s.length() == static_cast<int64_t>(device.size()) && s.file_system() == "EXTFS" && s.used_blocks() == 27 && s.block_size() == bs,
            "a partition's backup: its header");
         check(read_all(s, step) == device, "a partition's backup: the partition, read in pieces of " + std::to_string(step) + " bytes");
      }
   }
   catch (const std::exception& x)
   {
      check(false, std::string("a partition's backup: ") + x.what());
   }
   // a block changed: its run's CRC says so
   {
      Bytes bad = ptcl;
      bad[bad.size() - 4 - 2 * bs + 100] ^= 0x40;   // in block 155, in the last run (154, 155, 299)
      bool refused = false;
      try
      {
         rombuild::PartcloneStream s(rombuild::open_zstd(std::make_unique<BytesStream>(zstd_raw_frame(bad)), "the backup"), "the backup");
         read_all(s, 1 << 16);
      }
      catch (const rombuild::InvalidData& x)
      {
         refused = std::string(x.what()).find("do not match their CRC") != std::string::npos;
      }
      catch (const std::exception&)
      {
      }
      check(refused, "a partition's backup: a damaged block refused");
   }
   // cut short: said
   {
      bool refused = false;
      try
      {
         Bytes cut = zstd_raw_frame(ptcl);
         cut.resize(cut.size() - 3000);
         rombuild::PartcloneStream s(rombuild::open_zstd(std::make_unique<BytesStream>(cut), "the backup"), "the backup");
         read_all(s, 1 << 16);
      }
      catch (const rombuild::EndOfStream&)
      {
         refused = true;
      }
      catch (const std::exception&)
      {
      }
      check(refused, "a partition's backup: one cut short refused");
   }
   // the backup as a file on an image, in three runs out of order, a hole between them: open_runs reads it
   {
      const size_t a = zst.size() / 3, b = 2 * zst.size() / 3;
      Bytes image = noise(50000, 5);
      const int64_t run3 = static_cast<int64_t>(image.size());
      image.insert(image.end(), zst.begin() + static_cast<std::ptrdiff_t>(b), zst.end());
      put(image, noise(3000, 6));
      const int64_t run1 = static_cast<int64_t>(image.size());
      image.insert(image.end(), zst.begin(), zst.begin() + static_cast<std::ptrdiff_t>(a));
      put(image, noise(1234, 7));
      const int64_t run2 = static_cast<int64_t>(image.size());
      image.insert(image.end(), zst.begin() + static_cast<std::ptrdiff_t>(a), zst.begin() + static_cast<std::ptrdiff_t>(b));
      const fs::path file = dir / "backup-on-image.img";
      check(save(file, image), "backup-on-image.img written");
      try
      {
         const std::vector<std::array<int64_t, 3>> runs = { { static_cast<int64_t>(b), run3, static_cast<int64_t>(zst.size() - b) },
            { 0, run1, static_cast<int64_t>(a) }, { static_cast<int64_t>(a), run2, static_cast<int64_t>(b - a) } };
         auto open = [file] { return std::make_unique<rombuild::ForwardReader>(rombuild::open_file_stream(file)); };
         check(read_all(*rombuild::open_runs(open, runs, static_cast<int64_t>(zst.size())), 777) == zst, "a file of an image, by its runs");
         rombuild::PartcloneStream s(rombuild::open_zstd(rombuild::open_runs(open, runs, static_cast<int64_t>(zst.size())), "the backup"), "the backup");
         check(read_all(s, 1 << 16) == device, "a partition's backup on an image, by its runs");
         // a hole in the file reads as zeros
         const std::vector<std::array<int64_t, 3>> holed = { { 100, run1, 50 } };
         const Bytes got = read_all(*rombuild::open_runs(open, holed, 200), 64);
         check(got.size() == 200 && std::all_of(got.begin(), got.begin() + 100, [](uint8_t c) { return c == 0; })
               && Bytes(got.begin() + 100, got.begin() + 150) == Bytes(zst.begin(), zst.begin() + 50)
               && std::all_of(got.begin() + 150, got.end(), [](uint8_t c) { return c == 0; }),
            "a file of an image: its holes read as zeros");
      }
      catch (const std::exception& x)
      {
         check(false, std::string("a partition's backup on an image: ") + x.what());
      }
   }
}

// ---------- a Clonezilla Live image's backup: a file of an ISO 9660 image by its Joliet path, an ext file system's
// length (rombuild/partclone.h)

// A directory record: its data's sector and length, its flags (2: a directory), its name (Joliet: UCS-2 big-endian;
// "\0" and "\1" are "." and "..")
Bytes iso_record(uint32_t sector, uint32_t length, uint8_t flags, const std::string& name)
{
   Bytes n;
   if (name == std::string(1, '\0') || name == std::string(1, '\1'))
      n.push_back(static_cast<uint8_t>(name[0]));
   else
      for (char c : name)
      {
         n.push_back(0);
         n.push_back(static_cast<uint8_t>(c));
      }
   Bytes r(33, 0);
   r[0] = static_cast<uint8_t>(33 + n.size() + (n.size() % 2 == 0 ? 1 : 0));
   for (int i = 0; i < 4; i++)
   {
      r[2 + i] = static_cast<uint8_t>(sector >> 8 * i);
      r[9 - i] = static_cast<uint8_t>(sector >> 8 * i);
      r[10 + i] = static_cast<uint8_t>(length >> 8 * i);
      r[17 - i] = static_cast<uint8_t>(length >> 8 * i);
   }
   r[25] = flags;
   r[32] = static_cast<uint8_t>(n.size());
   r.insert(r.end(), n.begin(), n.end());
   r.resize(r[0], 0);
   return r;
}

void test_iso(const fs::path& dir)
{
   constexpr size_t sector = 2048;
   Bytes iso(26 * sector, 0);
   auto at = [&iso](size_t s) { return iso.data() + s * sector; };
   auto descriptor = [&](size_t s, uint8_t type) {
      at(s)[0] = type;
      std::memcpy(at(s) + 1, "CD001", 5);
      at(s)[6] = 1;
   };
   descriptor(16, 1);   // the primary volume: not the one read
   descriptor(17, 2);   // Joliet's
   std::memcpy(at(17) + 88, "%/E", 3);
   const Bytes root = iso_record(20, sector, 2, std::string(1, '\0'));
   std::memcpy(at(17) + 156, root.data(), root.size());
   descriptor(18, 255);
   auto directory = [&](size_t s, std::vector<Bytes> records, size_t second_from = 99) {
      size_t off = 0;
      for (size_t i = 0; i < records.size(); i++)
      {
         if (i == second_from)
            off = sector;   // the rest of the first sector is padding: a record never crosses one
         std::memcpy(at(s) + off, records[i].data(), records[i].size());
         off += records[i].size();
      }
   };
   directory(20, { iso_record(20, sector, 2, std::string(1, '\0')), iso_record(20, sector, 2, std::string(1, '\1')),
                    iso_record(24, 10, 0, "home;1"), iso_record(21, sector, 2, "home") });
   directory(21, { iso_record(21, sector, 2, std::string(1, '\0')), iso_record(20, sector, 2, std::string(1, '\1')),
                    iso_record(22, sector, 2, "partimag") });
   directory(22, { iso_record(22, sector, 2, std::string(1, '\0')), iso_record(21, sector, 2, std::string(1, '\1')),
                    iso_record(23, 2 * sector, 2, "Alien40") });
   directory(23, { iso_record(23, 2 * sector, 2, std::string(1, '\0')), iso_record(22, sector, 2, std::string(1, '\1')),
                    iso_record(25, 5, 0, "parts;1"), iso_record(24, 3000, 0, "sda2.dd-ptcl-img.gz.aa;1") }, 3);
   const fs::path file = dir / "clonezilla.iso";
   check(save(file, iso), "clonezilla.iso written");
   const auto found = rombuild::iso_find(file, "/home/partimag/alien40/sda2.dd-ptcl-img.gz.aa");
   check(found.at == static_cast<int64_t>(24 * sector) && found.length == 3000,
      "an ISO image's file by its Joliet path: letter case aside, past a sector's padding, a file named as a folder skipped");
   check(rombuild::iso_find(file, "/home/partimag/alien40/sda1.dd-ptcl-img.gz.aa").at < 0, "an ISO image: a file it has not");
   check(rombuild::iso_find(file, "/home/partimag/alien40/parts/x").at < 0, "an ISO image: a file taken for a folder");
   check(rombuild::iso_find(file, "/home/partimag").at < 0, "an ISO image: a folder taken for a file");
   std::memcpy(at(17) + 88, "\0\0\0", 3);
   const fs::path plain = dir / "plain.iso";
   check(save(plain, iso), "plain.iso written");
   check(rombuild::iso_find(plain, "/home/partimag/alien40/sda2.dd-ptcl-img.gz.aa").at < 0, "an ISO image without Joliet names");

   Bytes head(2048, 0);
   head[1024 + 0x38] = 0x53;
   head[1024 + 0x39] = 0xEF;
   head[1024 + 4] = 0xE8;   // 1000 blocks
   head[1024 + 5] = 0x03;
   head[1024 + 0x18] = 2;   // of 4096 bytes
   check(rombuild::ext_length(head.data(), head.size()) == 1000 * 4096, "an ext file system's length");
   head[1024 + 0x60] = 0x80;   // 64-bit: the count's high half
   head[1024 + 0x150] = 1;
   check(rombuild::ext_length(head.data(), head.size()) == ((int64_t(1) << 32) + 1000) * 4096, "an ext file system's length, 64-bit");
   head[1024 + 0x38] = 0;
   check(rombuild::ext_length(head.data(), head.size()) == 0 && rombuild::ext_length(head.data(), 1500) == 0,
      "no ext file system: no length");
}

// ---------- Barrels of Fun's games: Godot

// A program as a Godot game for Linux is made: the engine (`engine` bytes), the game's pack (of `version`, `flags`),
// and the trailer that says where the pack starts
Bytes godot_program(size_t engine, const std::string& version, uint32_t flags, uint32_t seed)
{
   Bytes b = noise(engine, seed), pack;
   unsigned major = 0, minor = 0, patch = 0;
   std::sscanf(version.c_str(), "%u.%u.%u", &major, &minor, &patch);
   put32(pack, 0x43504447); put32(pack, 2); put32(pack, major); put32(pack, minor); put32(pack, patch); put32(pack, flags);
   put64(pack, 0);              // the files' base, from the pack's start (flags 2)
   put(pack, Bytes(64, 0));     // reserved
   put32(pack, 0);              // no files listed: the test reads the header only
   put(pack, noise(3000, seed + 1));
   put(b, pack);
   put64(b, pack.size());
   put32(b, 0x43504447);
   return b;
}

// The same program as Barrels of Fun makes one from Dune on, and its pack as the set holds it: of format 3, its files first,
// its directory after them, "GBOF" and the directory encrypted (Godot's way: the count, the MD5 - here zeros, which VPMU
// does not read - the length, the IV, AES-256 in CFB mode to a whole block) or "GDPC" and the directory in plain, zeros
// after it in the room it leaves
struct LockedProgram
{
   Bytes locked, unlocked;
};
LockedProgram locked_godot_program(size_t engine, const std::string& version, const std::array<uint8_t, 32>& key, uint32_t seed, uint32_t file_flags = 0)
{
   unsigned v[3] = {};
   std::sscanf(version.c_str(), "%u.%u.%u", &v[0], &v[1], &v[2]);
   const Bytes files = noise(5000, seed + 1), iv = noise(16, seed + 2);
   Bytes d;   // the directory: two files' entries
   for (const std::string path : { std::string("res://project.binary\0\0\0\0", 24), std::string("res://made/up/path.gdc\0\0", 24) })
   {
      put32(d, static_cast<uint32_t>(path.size()));
      put(d, path);
      put64(d, 0); put64(d, 2500);
      put(d, Bytes(16, 7));
      put32(d, file_flags);
   }
   const size_t dir_at = 112 + files.size(), padded = (d.size() + 15) / 16 * 16;
   const auto made = [&](bool lock) {
      Bytes pack;
      put32(pack, lock ? 0x464F4247 : 0x43504447); put32(pack, 3);
      put32(pack, v[0]); put32(pack, v[1]); put32(pack, v[2]); put32(pack, lock ? 3 : 2);
      put64(pack, 112); put64(pack, dir_at);
      put(pack, Bytes(112 - pack.size(), 0));
      put(pack, files);
      put32(pack, 2);
      if (lock)
      {
         put(pack, Bytes(16, 0));
         put64(pack, d.size());
         put(pack, iv);
         const rombuild::Aes256Encrypt aes(key.data());
         Bytes text = d, before = iv;
         text.resize(padded, 0);
         for (size_t at = 0; at < padded; at += 16)
         {
            uint8_t pad[16];
            aes.encrypt_block(before.data(), pad);
            for (size_t i = 0; i < 16; i++)
               text[at + i] ^= pad[i];
            before.assign(text.begin() + static_cast<std::ptrdiff_t>(at), text.begin() + static_cast<std::ptrdiff_t>(at + 16));
         }
         put(pack, text);
      }
      else
      {
         put(pack, d);
         put(pack, Bytes(16 + 8 + 16 + padded - d.size(), 0));
      }
      return pack;
   };
   Bytes b = noise(engine, seed);
   const Bytes pack = made(true);
   put(b, pack);
   put64(b, pack.size());
   put32(b, 0x464F4247);
   return { b, made(false) };
}

rombuild::ReadAt read_of(const Bytes& b)
{
   return [&b](int64_t at, size_t n) {
      if (at < 0 || static_cast<uint64_t>(at) > b.size())
         return Bytes();
      const size_t from = static_cast<size_t>(at), m = std::min(n, b.size() - from);
      return Bytes(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(from + m));
   };
}

// A game's pack at its program's end, the trailer that has Godot open a set as the pack, Godot's release build out of
// export templates; with VPMU_FAST on Windows and Linux, a set from a test game's update (the tests' own rows) and the
// engine installed beside VPMU from templates beside the update
void test_fast(const fs::path& dir)
{
   const Bytes program = godot_program(20000, "9.9.1", 2, 31);
   rombuild::GodotPack pack = rombuild::godot_pack_at_end(read_of(program), static_cast<int64_t>(program.size()));
   check(pack.at == 20000 && pack.format == 2 && pack.version == "9.9.1" && pack.flags == 2
         && rombuild::godot_pack_problem(pack, "9.9.1").empty(), "a Godot game's pack at its program's end");
   check(rombuild::godot_pack_problem(pack, "9.9.2").find("not 9.9.2's") != std::string::npos, "a pack of another Godot version is refused");
   const Bytes locked = godot_program(100, "9.9.1", 3, 32), fixed = godot_program(100, "9.9.1", 0, 33), none = noise(5000, 34);
   check(rombuild::godot_pack_problem(rombuild::godot_pack_at_end(read_of(locked), static_cast<int64_t>(locked.size())), "9.9.1").find("encrypted")
         != std::string::npos, "a pack whose directory is encrypted is refused");
   check(rombuild::godot_pack_problem(rombuild::godot_pack_at_end(read_of(fixed), static_cast<int64_t>(fixed.size())), "9.9.1").find("nowhere else")
         != std::string::npos, "a pack that opens only where it is is refused");
   check(rombuild::godot_pack_at_end(read_of(none), static_cast<int64_t>(none.size())).at < 0, "a program with no pack");
   const Bytes trailer = rombuild::godot_pack_trailer(100, 1100);
   check(trailer.size() == 12 && get64(trailer, 0) == 1000 && get32(trailer, 8) == 0x43504447, "a pack's trailer");

   // Godot's release build out of its export templates (Deflate, read in parts of 8 MB)
   Bytes exe;
   put(exe, std::string("MZ a made-up release build of Godot\n"));
   put(exe, noise(9 << 20, 41));
   const Bytes templates = zip_files({ { "templates/version.txt", Bytes(12, '9') }, { "templates/windows_release_x86_64.exe", exe },
                                       { "templates/linux_release.x86_64", noise(1000, 42) } }, 8);
   std::vector<Entry> entries;
   bool zip64 = false;
   list_zip(templates, entries, zip64);
   const std::string exe_sha = sha_of(exe), other_sha = sha_of(noise(10, 43));
   rombuild::GodotEngine engine { "9.9.1", "Godot_v9.9.1-stable_export_templates.tpz", "https://example.invalid/templates.tpz",
      static_cast<int64_t>(templates.size()), "templates/windows_release_x86_64.exe", 0, 0, 8, static_cast<int64_t>(exe.size()),
      crc_of(exe), exe_sha.c_str() };
#ifndef _WIN32
   engine.on_linux = true;   // this system's: the row a build here takes
#endif
   for (const Entry& en : entries)
      if (en.name == engine.member)
      {
         engine.header_at = static_cast<int64_t>(en.offset);
         engine.packed = static_cast<int64_t>(en.packed);
      }
   const auto release_build = [&templates](const rombuild::GodotEngine& e) {
      try
      {
         return std::make_pair(rombuild::godot_release_build(read_of(templates), e), std::string());
      }
      catch (const std::exception& x)
      {
         return std::make_pair(Bytes(), std::string(x.what()));
      }
   };
   check(engine.packed > (8 << 20) && release_build(engine).first == exe, "Godot's release build out of its export templates");
   rombuild::GodotEngine wrong = engine;
   wrong.sha256 = other_sha.c_str();
   check(release_build(wrong).second.find("SHA-256") != std::string::npos, "a release build that is not the one pinned is refused");
   wrong = engine;
   wrong.header_at++;
   check(release_build(wrong).second.find("not where they have it") != std::string::npos, "a release build where the templates have none");
   wrong = engine;
   wrong.sha256 = "";
   check(release_build(wrong).second.find("does not know yet") != std::string::npos, "a release build not pinned yet");

   // The release builds VPMU pins: each inside its export templates, and one for the version of every Spooky game on Godot
   bool pinned_inside = true;
   for (size_t i = 0; i < rombuild::godot_engine_count; i++)
   {
      const rombuild::GodotEngine& e = rombuild::godot_engines[i];
      if (e.size > 0)
         pinned_inside = pinned_inside && std::strlen(e.sha256) == 64 && e.templates_size > 0
                         && e.header_at + 30 + static_cast<int64_t>(std::strlen(e.member)) + e.packed <= e.templates_size;
   }
   check(pinned_inside, "each pinned Godot release build is inside its export templates");
   bool spooky_pinned = !rombuild::spooky_godot_games.empty();
   for (const rombuild::FastGame& g : rombuild::spooky_godot_games)
   {
      bool has = false;
      for (size_t i = 0; i < rombuild::godot_engine_count; i++)
         has = has || (std::strcmp(rombuild::godot_engines[i].version, g.godot) == 0 && rombuild::godot_engines[i].size > 0);
      spooky_pinned = spooky_pinned && has;
   }
   check(spooky_pinned, "every Spooky game on Godot has its version's release build pinned");

#if VPMU_FAST
   // Which of them can be made here: on Windows all, on Linux those whose Godot has a release build for it, on a Mac none
   {
      const auto linux_build = [](const rombuild::FastGame& g) {
         return std::any_of(rombuild::godot_engines, rombuild::godot_engines + rombuild::godot_engine_count,
            [&g](const rombuild::GodotEngine& e) { return e.on_linux && e.size > 0 && std::strcmp(e.version, g.godot) == 0; });
      };
      bool as_told = true;
      size_t for_linux = 0;
      for (size_t i = 0; i < rombuild::fast_game_count; i++)
      {
         const rombuild::FastGame& g = rombuild::fast_games[i];
         for (const char* set : { "labyrinth_260130", "dune_261117", "winchester_261112" })
            for_linux += std::strcmp(g.set, set) == 0 && linux_build(g);
         const std::string why = rombuild::Builder::not_on_this_system({ fs::path(std::string(g.package) + "_1.fun") });
#if defined(_WIN32)
         as_told = as_told && why.empty();
#elif defined(__linux__)
         as_told = as_told && (linux_build(g) ? why.empty() : why.find(std::string(g.name) + " runs on Windows only") == 0);
#else
         as_told = as_told && why.find("macOS") != std::string::npos;
#endif
      }
      check(as_told, "Barrels of Fun's games: made where their Godot has a release build, refused by name elsewhere");
      check(for_linux == 3, "Labyrinth's, Dune's and Winchester's Godot each have a release build for Linux pinned");
   }
#endif

   // A Barrels of Fun game's set from its update, as `VPMU --build` makes it
   const std::string passphrase = "A made-up passphrase for a Godot game";
   const fs::path updates = dir / "fast", out = dir / "fast-out", godot = dir / "fast-godot";
   fs::create_directories(updates);
   fs::create_directories(out);
   const Bytes game_program = godot_program(30000, "9.9.1", 2, 51), main_file = noise(2000, 52);
   const std::string script = "#!/bin/bash\necho a made-up update script\n";
   const std::string updater = "#!/bin/bash\ngpg --batch --passphrase '" + passphrase + "' -d lab.tar.gz.gpg\n";   // as a cabinet's own
   const Bytes script_file(script.begin(), script.end()), updater_file(updater.begin(), updater.end());
   const fs::path update = updates / "fasttest.fun";
   save(update, pgp_message(tar_gz_files({ { "update/main", main_file }, { "update/update.sh", script_file },
                                           { "update/updatecode.sh", updater_file }, { "GDTest_linux_1.x86_64", game_program } }), passphrase));
   save(updates / engine.templates, templates);
   const rombuild::KnownFile roms[] = { { "update/main", static_cast<int64_t>(main_file.size()), crc_of(main_file) } };
   const rombuild::FastGame game { "Testgame", "vpmu_fasttest", "Testgame (a test)", "1.0", "9.9.1", "fasttest",
      { "GDTest_linux_1.x86_64", static_cast<int64_t>(game_program.size()), crc_of(game_program) }, roms };
   std::vector<rombuild::KeyRequest> asked;
   std::vector<std::string> answers;
   const auto build = [&](const fs::path& what, const fs::path& to, Log& log, rombuild::Builder& b, const rombuild::FastGame& row) {
      asked.clear();
      b.fast_rows = { &row, 1 };
      b.godot_rows = { &engine, 1 };
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.ask_key = [&](const rombuild::KeyRequest& ask) {
         asked.push_back(ask);
         return asked.size() <= answers.size() ? answers[asked.size() - 1] : std::string();
      };
      try
      {
         b.build({ what }, to);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
#if VPMU_FAST && !defined(__APPLE__)
   const auto no_passphrase = [&passphrase](const Log& log) {
      return std::none_of(log.lines.begin(), log.lines.end(), [&passphrase](const std::string& l) { return l.find(passphrase) != std::string::npos; });
   };
   {
      Log log;
      rombuild::Builder b;
      b.godot_dir = godot;
      answers = { "Another made-up passphrase", passphrase };
      const std::string why = build(update, out, log, b, game);
      check(why.empty() && asked.size() == 2 && asked[0].question.find("Testgame's update") != std::string::npos
            && asked[1].wrong.find("does not open") != std::string::npos, "a Godot game's set: its update's passphrase asked for, again when wrong");
      const Bytes z = load(out / "vpmu_fasttest.zip");
      std::vector<Entry> in_set;
      bool z64 = true;
      const bool listed = list_zip(z, in_set, z64) && !z64 && in_set.size() == 2;
      bool files_ok = listed;
      const std::vector<std::pair<std::string, Bytes>> want = { { "GDTest_linux_1.x86_64", game_program }, { "update/main", main_file } };
      for (size_t i = 0; files_ok && i < want.size(); i++)
         files_ok = in_set[i].name == want[i].first && in_set[i].method == 0 && in_set[i].crc == crc_of(want[i].second)
            && entry_data(z, in_set[i]) == want[i].second;
      check(files_ok, "a Godot game's set: the update's files its row names, stored, under their paths, and no others");
      check(std::search(z.begin(), z.end(), passphrase.begin(), passphrase.end()) == z.end(),
         "a Godot game's set: no passphrase in it (the update's own updater, which holds it, is left out)");
      // Godot opens the set itself as the game's pack: the zip's comment is the trailer, which says where the pack is
      size_t e = z.size() >= 22 ? z.size() - 22 : 0;
      while (e > 0 && get32(z, e) != 0x06054b50)
         e--;
      const rombuild::GodotPack in_zip = rombuild::godot_pack_at_end(read_of(z), static_cast<int64_t>(z.size()));
      const size_t program_data = listed ? static_cast<size_t>(in_set[0].offset) + 30 + get16(z, static_cast<size_t>(in_set[0].offset) + 26)
            + get16(z, static_cast<size_t>(in_set[0].offset) + 28) : 0;
      check(listed && get16(z, e + 20) == 12 && e + 22 + 12 == z.size() && in_zip.at == static_cast<int64_t>(program_data) + 30000
            && in_zip.version == "9.9.1" && get32(z, static_cast<size_t>(in_zip.at)) == 0x43504447,
         "a Godot game's set: Godot opens the zip as the game's pack (the trailer in its comment)");
      check(load(godot / "9.9.1" / "windows_release_x86_64.exe") == exe && fs::exists(godot / "9.9.1" / "vpmu-godot.txt")
            && log.has("Godot's export templates: " + std::string(engine.templates)), "Godot's release build installed from the templates beside the update");
      check(no_passphrase(log), "the passphrase is not in the log");
      if (failures)
         log.show();
   }
   {
      // a folder's build: no passphrase asked for when the set and the engine are there
      Log log;
      rombuild::Builder c;
      c.godot_dir = godot;
      answers = { passphrase };
      build(updates, out, log, c, game);
      check(asked.empty() && c.results.size() == 1 && c.results[0].text.find("vpmu_fasttest.zip is in") != std::string::npos,
         "a folder's build: no passphrase asked for a Godot game's set that is there already");
   }
   {
      // the set moved to another computer, without Godot's release build: needs() names it; players_only installs it
      // from the templates beside the set and leaves the set as it is
      const fs::path moved = dir / "fast-moved", vpmu = dir / "fast-moved-vpmu", set = moved / "vpmu_fasttest.zip";
      fs::create_directories(moved);
      std::error_code ec;
      fs::copy_file(out / "vpmu_fasttest.zip", set, fs::copy_options::overwrite_existing, ec);
      save(moved / engine.templates, templates);
      rombuild::Builder b;
      b.fast_rows = { &game, 1 };
      b.godot_rows = { &engine, 1 };
      b.godot_dir = vpmu / "godot";
      const auto need = b.needs("vpmu_fasttest", set);
      check(b.made_set(set).godot == &game && need.size() == 1 && need[0].what == "Godot 9.9.1's release build" && need[0].bytes == engine.packed,
         "a Barrels of Fun game's set made already, by its files: needs() names Godot's release build");
      Log log;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.players_only = true;
      const Bytes before = load(set);
      std::string r;
      try
      {
         r = b.build({ set }, dir / "fast-moved-out");
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      check(fs::equivalent(path_u8(r), set, ec) && load(vpmu / "godot" / "9.9.1" / "windows_release_x86_64.exe") == exe && load(set) == before
            && !fs::exists(dir / "fast-moved-out" / "vpmu_fasttest.zip", ec) && b.needs("vpmu_fasttest", set).empty(),
         "players_only: Godot's release build installed for the set made already, the set left as it is: " + r);
      // without players_only it goes where the set goes: byte for byte, its comment (the pack's trailer) too
      rombuild::Builder c;
      c.fast_rows = { &game, 1 };
      c.godot_rows = { &engine, 1 };
      c.godot_dir = vpmu / "godot";
      c.log = [&log](const std::string& s) { log.lines.push_back(s); };
      try
      {
         r = c.build({ set }, dir / "fast-moved-out");
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      check(load(dir / "fast-moved-out" / "vpmu_fasttest.zip") == before && log.has("byte for byte"),
         "a Barrels of Fun game's set made already goes where the set goes, byte for byte: " + r);
      if (failures)
         log.show();
   }
   {
      Log log;
      rombuild::Builder b;
      answers = {};
      fs::create_directories(dir / "fast-none");
      check(build(update, dir / "fast-none", log, b, game).find("No passphrase was given") != std::string::npos, "no passphrase: the build stops");
   }
   const auto refused = [&](rombuild::FastGame row, const std::string& folder, const std::string& expect, const std::string& what,
                            bool godot_beside = true) {
      fs::create_directories(dir / folder);
      Log log;
      rombuild::Builder b;
      if (godot_beside)
         b.godot_dir = godot;
      answers = { passphrase };
      const std::string why = build(update, dir / folder, log, b, row);
      std::error_code ec;
      const bool ok = why.find(expect) != std::string::npos && !fs::exists(dir / folder / "vpmu_fasttest.zip", ec);
      check(ok, what);
      if (!ok)
      {
         std::printf("     | %s\n", why.c_str());
         log.show();
      }
   };
   rombuild::FastGame row = game;
   row.program.size++;
   refused(row, "fast-version", "not those of a version PinMAME has a set for", "an update of another version: no set");
   const rombuild::KnownFile other_roms[] = { { "update/main", roms[0].size, roms[0].crc ^ 1 } };
   row = game;
   row.roms = other_roms;
   refused(row, "fast-crc", "do not match the set", "an update's file of another CRC: no set");
   row = game;
   row.godot = "9.9.2";
   refused(row, "fast-godot-version", "whose release build VPMU does not know yet", "a game of a Godot version VPMU does not know: no set");
   refused(row, "fast-pack-version", "is Godot 9.9.1's, not 9.9.2's", "a program whose pack is of another Godot version: no set", false);
   {
      // the engine not there and not to be fetched: the build stops before it writes the set
      Log log;
      rombuild::Builder b;
      b.godot_dir = dir / "fast-godot-none";
      answers = { passphrase };
      const fs::path alone = dir / "fast-alone";
      fs::create_directories(alone);
      fs::copy_file(update, alone / "fasttest.fun");
      fs::create_directories(dir / "fast-alone-out");
      const std::string why = build(alone / "fasttest.fun", dir / "fast-alone-out", log, b, game);
      check(why.find("Agree to fetch it from GitHub") != std::string::npos && !fs::exists(dir / "fast-alone-out" / "vpmu_fasttest.zip"),
         "Godot's release build not given and not to be fetched: the build says how to give it");
   }
   // A game whose pack is locked: its key asked for after the passphrase, the set's file the update's pack alone,
   // unlocked; the key in no set and no log
   std::array<uint8_t, 32> key {};
   std::string key_text;
   for (size_t i = 0; i < 32; i++)
   {
      key[i] = static_cast<uint8_t>(i * 7 + 3);   // made up
      char two[3];
      std::snprintf(two, sizeof(two), "%02x", key[i]);
      key_text += two;
   }
   const LockedProgram two_programs = locked_godot_program(30000, "9.9.1", key, 61), one_by_one = locked_godot_program(30000, "9.9.1", key, 61, 1);
   const fs::path locked_update = updates / "lockedtest.fun";
   const auto save_locked = [&](const Bytes& p) {
      save(locked_update, pgp_message(tar_gz_files({ { "update/updatecode.sh", updater_file }, { "Test_linux.x86_64", p }, { "update/main", main_file } }), passphrase));
   };
   save_locked(two_programs.locked);
   const rombuild::FastGame locked_game { "Lockedgame", "vpmu_lockedtest", "Lockedgame (a test)", "1.0", "9.9.1", "lockedtest",
      { "Test_linux.x86_64", static_cast<int64_t>(two_programs.locked.size()), crc_of(two_programs.locked) }, {},
      { 30000, { "lockedgame.pck", static_cast<int64_t>(two_programs.unlocked.size()), crc_of(two_programs.unlocked) } } };
   const auto no_key = [&](const Bytes& z, const Log& log) {
      return std::search(z.begin(), z.end(), key.begin(), key.end()) == z.end() && std::search(z.begin(), z.end(), key_text.begin(), key_text.end()) == z.end()
         && std::none_of(log.lines.begin(), log.lines.end(), [&](const std::string& l) { return l.find(key_text) != std::string::npos; });
   };
   {
      Log log;
      rombuild::Builder b;
      b.godot_dir = godot;
      std::string other = key_text;
      other[10] = other[10] == '0' ? '1' : '0';
      answers = { passphrase, "not a key", other, " " + key_text + "\r\n" };
      const fs::path to = dir / "fast-locked";
      fs::create_directories(to);
      const std::string why = build(locked_update, to, log, b, locked_game);
      check(asked.size() == 4 && asked[0].title == "Step 1 of 2: the update's passphrase" && asked[0].field == "Passphrase" && asked[0].more
            && asked[0].question.find("The game's key (64 hex digits) is asked for next") != std::string::npos
            && asked[1].title == "Step 2 of 2: the game's key" && asked[1].field == "Key" && !asked[1].more, "a locked Godot game's set: each question says which step it is, the first that a key follows");
      check(why.empty() && asked.size() == 4 && asked[1].question.find("Lockedgame also has a key of its own") != std::string::npos && asked[1].wrong.empty()
            && asked[2].wrong.find("not such a key") != std::string::npos && asked[3].wrong.find("does not open the game") != std::string::npos,
         "a locked Godot game's set: its key asked for after the passphrase, again when it is no key, again when it is another");
      const Bytes z = load(to / "vpmu_lockedtest.zip");
      std::vector<Entry> in_set;
      bool z64 = true;
      check(list_zip(z, in_set, z64) && in_set.size() == 1 && in_set[0].name == "lockedgame.pck" && in_set[0].crc == crc_of(two_programs.unlocked) && entry_data(z, in_set[0]) == two_programs.unlocked,
         "a locked Godot game's set: its pack alone, unlocked, every other byte as it was");
      const rombuild::GodotPack in_zip = rombuild::godot_pack_at_end(read_of(z), static_cast<int64_t>(z.size()));
      check(in_zip.at > 0 && in_zip.at < 200 && in_zip.format == 3 && in_zip.version == "9.9.1" && in_zip.flags == 2, "a locked Godot game's set: Godot opens the zip as the game's pack");
      check(no_key(z, log) && no_passphrase(log), "a locked Godot game's set: neither key in it, nor in the log");
      if (!why.empty())
      {
         std::printf("     | %s\n", why.c_str());
         log.show();
      }
   }
   // The two mixed up: the key typed where the passphrase is asked for
   const auto mixed = [&](const char* folder, const std::vector<std::string>& given, size_t questions, const std::string& what, const fs::path& from, const auto& also) {
      Log log;
      rombuild::Builder b;
      b.godot_dir = godot;
      answers = given;
      const fs::path to = dir / folder;
      fs::create_directories(to);
      const std::string why = build(from, to, log, b, locked_game);
      const Bytes z = load(to / "vpmu_lockedtest.zip");
      const bool ok = why.empty() && asked.size() == questions && !z.empty() && no_key(z, log) && no_passphrase(log) && also(log);
      check(ok, what);
      if (!ok)
      {
         std::printf("     | %zu questions; %s\n", asked.size(), why.c_str());
         log.show();
      }
   };
   std::string wrong_key = key_text, wrong_key_2 = key_text;
   wrong_key[20] = wrong_key[20] == '0' ? '1' : '0';
   wrong_key_2[30] = wrong_key_2[30] == '0' ? '1' : '0';
   const std::string looks = "That looks like the game's key";
   mixed("fast-mixed-1", { key_text, passphrase }, 2, "the key first, then the passphrase: said so, and the key not asked for again", locked_update, [&](const Log& log) {
      return asked[1].wrong.find(looks) == 0 && asked[1].title.find("Step 1 of 2") == 0 && log.has("The key given before the passphrase opens Lockedgame");
   });
   mixed("fast-mixed-2", { " \"" + key_text + "\"\r\n", "\t" + passphrase + "  " }, 2, "both with what a copy brings along around them", locked_update,
      [&](const Log&) { return asked[1].wrong.find(looks) == 0; });
   mixed("fast-mixed-3", { wrong_key, passphrase, key_text }, 3, "a wrong key first: asked for again after the passphrase, with what was wrong", locked_update,
      [&](const Log&) { return asked[2].title.find("Step 2 of 2") == 0 && asked[2].wrong.find("given before the passphrase does not open the game") != std::string::npos; });
   mixed("fast-mixed-4", { wrong_key, key_text, wrong_key_2, passphrase }, 4, "several keys first, as a key file may have them: the one that opens the game is found", locked_update,
      [&](const Log&) { return asked[2].wrong.find(looks) == 0 && asked[3].wrong.find(looks) == 0; });
   const fs::path renamed = updates / "renamed.fun";
   fs::copy_file(locked_update, renamed);
   mixed("fast-mixed-5", { key_text, passphrase }, 2, "an update of another name: no steps promised, the key taken all the same", renamed,
      [&](const Log&) { return asked[0].title == "The update's passphrase" && !asked[0].more && asked[1].wrong.find("That looks like a game's key") == 0; });
   fs::remove(renamed);
   {
      // a passphrase that has a key's shape opens its file as it was typed, and is no key for the game
      const fs::path hexed = updates / "lockedtest-hex.fun";
      save(hexed, pgp_message(tar_gz_files({ { "Test_linux.x86_64", two_programs.locked } }), wrong_key));
      mixed("fast-mixed-6", { wrong_key, key_text }, 2, "a passphrase that is 64 hex digits: taken as the passphrase", hexed, [&](const Log& log) {
         return asked[1].wrong.empty() && asked[1].title.find("Step 2 of 2") == 0
            && std::none_of(log.lines.begin(), log.lines.end(), [&](const std::string& l) { return l.find(wrong_key) != std::string::npos; });
      });
      fs::remove(hexed);
   }
   {
      // a game that is not locked, by its update's name: one question, and nothing said of a key
      Log log;
      rombuild::Builder b;
      b.godot_dir = godot;
      answers = { key_text, passphrase };
      const fs::path to = dir / "fast-mixed-7";
      fs::create_directories(to);
      const std::string why = build(update, to, log, b, game);
      check(why.empty() && asked.size() == 2 && asked[0].title == "The update's passphrase" && !asked[0].more && asked[1].wrong.find("That passphrase does not open") == 0,
         "a game that is not locked: 64 hex digits are a wrong passphrase like any other: " + why);
   }
   const auto locked_refused = [&](const rombuild::FastGame& r, const std::string& folder, const std::string& expect, const std::string& what) {
      fs::create_directories(dir / folder);
      Log log;
      rombuild::Builder b;
      b.godot_dir = godot;
      const std::string why = build(locked_update, dir / folder, log, b, r);
      const bool ok = why.find(expect) != std::string::npos && !fs::exists(dir / folder / "vpmu_lockedtest.zip");
      check(ok, what);
      if (!ok)
         std::printf("     | %s\n", why.c_str());
   };
   answers = { passphrase };
   locked_refused(locked_game, "fast-locked-none", "No key was given", "a locked Godot game, no key: the build stops");
   answers = { wrong_key, passphrase };
   locked_refused(locked_game, "fast-locked-early", "given before the passphrase does not open the game", "a wrong key before the passphrase and none after: the build stops, and says why");
   answers = { passphrase, key_text };
   rombuild::FastGame off = locked_game;
   off.lock.pack.crc ^= 1;
   locked_refused(off, "fast-locked-crc", "The files do not match the set", "a locked Godot game that unlocks to another program: no set");
   off = locked_game;
   off.lock.pack_at += 4;
   off.lock.pack.size -= 4;
   locked_refused(off, "fast-locked-at", "not locked the way VPMU knows", "a locked Godot game whose pack is elsewhere: no set");
   save_locked(one_by_one.locked);
   off = locked_game;
   off.program.crc = crc_of(one_by_one.locked);
   locked_refused(off, "fast-locked-files", "locked one by one", "a locked Godot game whose files are locked too: no set");
   fs::remove(locked_update);
#elif VPMU_FAST
   {
      Log log;
      rombuild::Builder b;
      answers = { passphrase };
      check(build(update, out, log, b, game).find("macOS") != std::string::npos && asked.empty(),
         "a Godot game on a Mac: refused before a passphrase is asked for");
   }
#else
   {
      Log log;
      rombuild::Builder b;
      answers = { passphrase };
      check(!build(update, out, log, b, game).empty() && asked.empty(), "a Godot game's update with VPMU_FAST off: not built, nothing asked");
   }
#endif
}


// ---------- Spooky Pinball's games on Godot

// A program as a Godot 4.1 game for Linux is made: the engine (`engine` bytes), the game's pack listing `files` - its
// files' base counted from the program's start, as Godot 4.1 writes an embedded pack (no flag 2) - the files after
// its directory, and the trailer that says where the pack starts
Bytes godot41_program(size_t engine, const std::vector<std::pair<std::string, Bytes>>& files, uint32_t seed)
{
   Bytes b = noise(engine, seed), d;
   const size_t pack_at = b.size();
   put32(d, 0x43504447); put32(d, 2); put32(d, 4); put32(d, 1); put32(d, 2); put32(d, 0);
   const size_t base_at = d.size();
   put64(d, 0);
   put(d, Bytes(64, 0));
   put32(d, static_cast<uint32_t>(files.size()));
   uint64_t ofs = 0;
   for (const auto& [path, data] : files)
   {
      Bytes name(path.begin(), path.end());
      name.resize((name.size() + 3) / 4 * 4, 0);
      put32(d, static_cast<uint32_t>(name.size()));
      put(d, name);
      put64(d, ofs);
      put64(d, data.size());
      put(d, Bytes(16, 0x5a));   // its MD5: Godot does not check it when it reads
      put32(d, 0);
      ofs += (data.size() + 15) / 16 * 16;
   }
   const size_t base = (pack_at + d.size() + 15) / 16 * 16;
   for (int i = 0; i < 8; i++)
      d[base_at + static_cast<size_t>(i)] = static_cast<uint8_t>(static_cast<uint64_t>(base) >> (8 * i));
   put(b, d);
   b.resize(base, 0);
   for (const auto& f : files)
   {
      put(b, f.second);
      b.resize((b.size() + 15) / 16 * 16, 0);
   }
   put64(b, b.size() - pack_at);
   put32(b, 0x43504447);
   return b;
}

// A file of a pack read as Godot 4.1 reads it from the file `z` holding it (PackedSourcePCK: the header the trailer
// points at, each file at the files' base plus its place); empty: not found
Bytes godot41_read(const Bytes& z, const std::string& want)
{
   const auto get64 = [&z](size_t at) { return static_cast<uint64_t>(get32(z, at)) | (static_cast<uint64_t>(get32(z, at + 4)) << 32); };
   if (z.size() < 12 || get32(z, z.size() - 4) != 0x43504447)
      return {};
   const size_t at = z.size() - 12 - static_cast<size_t>(get64(z.size() - 12));
   if (get32(z, at) != 0x43504447)
      return {};
   const uint64_t base = get64(at + 24);
   const uint32_t count = get32(z, at + 96);
   size_t e = at + 100;
   for (uint32_t i = 0; i < count && e + 4 <= z.size(); i++)
   {
      const uint32_t n = get32(z, e);
      const std::string path(reinterpret_cast<const char*>(z.data()) + e + 4, strnlen(reinterpret_cast<const char*>(z.data()) + e + 4, n));
      const size_t f = e + 4 + n;
      const uint64_t ofs = base + get64(f), size = get64(f + 8);
      if (path == want)
         return ofs + size <= z.size() ? Bytes(z.begin() + static_cast<std::ptrdiff_t>(ofs), z.begin() + static_cast<std::ptrdiff_t>(ofs + size)) : Bytes();
      e = f + 36;
   }
   return {};
}

// Looney Tunes' kind of set: a plain tar's program, whose Godot 4.1 pack counts its files from the program's start,
// opened from the zip through a moved copy of its directory
void test_spooky_godot(const fs::path& dir)
{
   const std::vector<std::pair<std::string, Bytes>> in_pack = { { "res://project.binary", noise(700, 61) },
      { "res://autoloads/warden.gd", noise(5000, 62) }, { "res://.godot/imported/a.ctex", noise(40000, 63) } };
   const Bytes program = godot41_program(25000, in_pack, 64);
   rombuild::GodotPack pack = rombuild::godot_pack_at_end(read_of(program), static_cast<int64_t>(program.size()));
   check(pack.at == 25000 && pack.flags == 0 && rombuild::godot_pack_copy_problem(pack, "4.1.2").empty()
         && !rombuild::godot_pack_problem(pack, "4.1.2").empty(), "a Godot 4.1 pack: its files counted from the program's start, copied, not opened where it lies");
   check(godot41_read(program, "res://autoloads/warden.gd") == in_pack[1].second, "the test's own reader reads a Godot 4.1 pack as Godot does");
   const Bytes moved = rombuild::godot_pack_directory_moved(read_of(program), pack, static_cast<int64_t>(program.size()), 1000);
   check(moved.size() > 100 && get32(moved, 24) == get32(program, 25000 + 24) + 1000 && std::equal(moved.begin() + 32, moved.end(), program.begin() + 25000 + 32),
      "a pack's directory copied: its files' base moved, all else as it lies");
   {
      bool refused = false;
      try
      {
         rombuild::godot_pack_directory_moved(read_of(program), pack, static_cast<int64_t>(program.size()) - 100, 0);   // its last file cut short
      }
      catch (const rombuild::InvalidData&)
      {
         refused = true;
      }
      check(refused, "a pack whose files lie past the program's end: its directory not copied");
   }

   // the set, as `VPMU --build` makes it from the update
   const fs::path updates = dir / "lt", out = dir / "lt-out";
   fs::create_directories(updates);
   fs::create_directories(out);
   const std::string v = "2026.10.16\n", kit = ":10000000 a made-up speaker kit\n";
   const Bytes version(v.begin(), v.end()), speaker(kit.begin(), kit.end());
   const fs::path update = updates / "1.0.looney";
   save(update, tar_files({ { "main.x86_64", program }, { "speaker_kit.hex", speaker }, { "version.txt", version } }));
   const rombuild::KnownFile roms[] = { { "version.txt", static_cast<int64_t>(version.size()), crc_of(version) } };
   const rombuild::FastGame game { "Testtunes", "vpmu_lttest", "Testtunes (a test)", "1.0", "4.1.2", "1.0",
      { "main.x86_64", static_cast<int64_t>(program.size()), crc_of(program) }, roms };
   const auto build = [&](const fs::path& what, const fs::path& to, Log& log, rombuild::Builder& b, const rombuild::FastGame& row) {
      b.spooky_godot_rows = { &row, 1 };
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      try
      {
         b.build({ what }, to);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   // a PC with Windows or Linux: Godot 4.1.2 has a release build for each (godot_engines)
   {
      Log log;
      rombuild::Builder b;
      const std::string why = build(update, out, log, b, game);
      check(why.empty(), "a Spooky game on Godot: its set made (" + why + ")");
      const Bytes z = load(out / "vpmu_lttest.zip");
      std::vector<Entry> in_set;
      bool z64 = true;
      const bool listed = list_zip(z, in_set, z64) && !z64 && in_set.size() == 3;
      bool files_ok = listed;
      const std::vector<std::pair<std::string, Bytes>> want = { { "game/main.x86_64", program }, { "game/version.txt", version } };
      for (size_t i = 0; files_ok && i < want.size(); i++)
         files_ok = in_set[i].name == want[i].first && in_set[i].method == 0 && in_set[i].crc == crc_of(want[i].second)
            && entry_data(z, in_set[i]) == want[i].second;
      check(files_ok && listed && in_set[2].name == "vpmu/pack-directory" && in_set[2].method == 0,
         "a Spooky game on Godot's set: its program and version.txt as the update has them, stored, under game/; the speaker kit's firmware left out");
      bool all = listed;
      for (const auto& f : in_pack)
         all = all && godot41_read(z, f.first) == f.second;
      check(all, "a Spooky game on Godot's set: Godot 4.1 opens the zip as the game's pack, each file where it lies in the program");
      if (failures)
         log.show();
   }
   {
      // the set made already, on a computer without Godot 4.1.2: known by its files, needs() names Godot's release build;
      // Install asks before it fetches (here: no, nothing written); with no VPMU folder given the set goes in, byte for
      // byte; a damaged copy of it is refused and leaves nothing
      const fs::path made = out / "vpmu_lttest.zip", vpmu = dir / "lt-moved-vpmu", moved_out = dir / "lt-moved-out";
      rombuild::Builder b;
      b.spooky_godot_rows = { &game, 1 };
      b.godot_dir = vpmu / "godot";
      const auto need = b.needs("vpmu_lttest", made);
      check(b.made_set(made).godot == &game && b.made_set(made).spooky_godot && need.size() == 1 && need[0].what == "Godot 4.1.2's release build"
            && need[0].bytes > 0, "a Spooky game on Godot's set made already, by its files: needs() names Godot's release build");
      Log log;
      b.players_only = true;
      const std::string r = build(made, moved_out, log, b, game);
      std::error_code ec;
      check(r.find("which VPMU does not ship") != std::string::npos && !fs::exists(vpmu / "godot", ec),
         "players_only, no download allowed: refused, nothing written: " + r);
      Log copied;
      rombuild::Builder c;
      const std::string r2 = build(made, moved_out, copied, c, game);
      check(r2.empty() && load(moved_out / "vpmu_lttest.zip") == load(made) && copied.has("installed none"),
         "a Spooky game on Godot's set made already goes where the set goes, byte for byte: " + r2);
      Bytes damaged = load(made);
      damaged[200] ^= 0x55;   // inside the program's data
      const fs::path bad = dir / "lt-bad" / "vpmu_lttest.zip", bad_out = dir / "lt-bad-out";
      fs::create_directories(bad.parent_path());
      save(bad, damaged);
      Log refused;
      rombuild::Builder d;
      const std::string r3 = build(bad, bad_out, refused, d, game);
      check(!r3.empty() && r3.find("Get vpmu_lttest.zip again") != std::string::npos && !fs::exists(bad_out / "vpmu_lttest.zip", ec)
            && !fs::exists(bad_out / "vpmu_lttest.zip.partial", ec), "a damaged copy of a byte-for-byte set: refused, nothing left: " + r3);
   }
   {
      Log log;
      rombuild::Builder b;
      rombuild::FastGame row = game;
      row.godot = "4.1.3";
      fs::create_directories(dir / "lt-version");
      check(build(update, dir / "lt-version", log, b, row).find("is Godot 4.1.2's, not 4.1.3's") != std::string::npos,
         "a Spooky game on Godot whose pack is of another Godot version: no set");
   }
#else
   {
      Log log;
      rombuild::Builder b;
#ifdef __APPLE__
      check(build(update, out, log, b, game).find("macOS") != std::string::npos, "a Spooky game on Godot on a Mac: refused");
#else
      check(build(update, out, log, b, game).find("run on Windows and Linux PCs only") != std::string::npos && !fs::exists(out / "vpmu_lttest.zip"),
         "a Spooky game on Godot where VPMU does not run it (an ARM64 board): refused");
#endif
   }
#endif
}

// ---------- files signed with a key and not encrypted (OpenPGP), and a plain .pkg

// A message as gpg --sign makes one (RFC 4880), as Spooky Pinball's Beetlejuice updates are: a one-pass signature
// packet (old form), the literal packet of `content` (old form with a 4-byte length, or new form in parts of `part`
// bytes), then the signature (here made-up bytes, which the reader does not read)
Bytes pgp_signed(const Bytes& content, size_t part = 0)
{
   Bytes m { 0x90, 13, 3, 0, 8, 1, 0xA2, 0x5D, 0xAD, 0x3A, 0x15, 0xF2, 0xB2, 0x54, 1 };
   Bytes lit { 'b', 10 };
   for (const char c : std::string("v2.beetle0"))
      lit.push_back(static_cast<uint8_t>(c));
   lit.insert(lit.end(), { 0x6A, 0xA9, 0x72, 0x5B });
   lit.insert(lit.end(), content.begin(), content.end());
   if (part)
   {
      const Bytes p = pgp_packet(11, lit, part);
      m.insert(m.end(), p.begin(), p.end());
   }
   else
   {
      m.push_back(0xAE);
      for (int s = 24; s >= 0; s -= 8)
         m.push_back(static_cast<uint8_t>(lit.size() >> s));
      m.insert(m.end(), lit.begin(), lit.end());
   }
   const Bytes sig = pgp_packet(2, Bytes(300, 0x5A));
   m.insert(m.end(), sig.begin(), sig.end());
   return m;
}

void test_signed(const fs::path& dir)
{
   std::printf("signed files (OpenPGP), a plain .pkg\n");
   const fs::path in = dir / "signed";
   fs::create_directories(in);
   const auto opened = [](const fs::path& p) {
      auto s = rombuild::open_openpgp_signed(p);
      Bytes out, buf(777);
      for (size_t n; (n = s->read(buf.data(), buf.size())) > 0;)
         out.insert(out.end(), buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
      return out;
   };
   Bytes big(300000);
   for (size_t i = 0; i < big.size(); i++)
      big[i] = static_cast<uint8_t>((i * 2654435761u) >> 11);
   bool all = true;
   for (const size_t part : { size_t(0), size_t(512), size_t(8192) })
   {
      const fs::path f = in / ("big-" + std::to_string(part) + ".beetlejuice");
      save(f, pgp_signed(big, part));
      try
      {
         all = all && rombuild::openpgp_is_signed_file(f) && opened(f) == big;
      }
      catch (const std::exception& x)
      {
         all = false;
         std::printf("     %s: %s\n", u8(f.filename()).c_str(), x.what());
      }
   }
   check(all, "signed files of 300 KB in one and in parts of 512 and 8192 bytes, the signature after: as they were");
   save(in / "plain.pkg", tar_gz("uptest/readme.txt", Bytes(100, 'x')));
   save(in / "houdini.pkg", unbase64(fixture_pkg));
   check(!rombuild::openpgp_is_signed_file(in / "plain.pkg") && !rombuild::openpgp_is_signed_file(in / "houdini.pkg")
         && !rombuild::openpgp_is_signed_file(dir / "openpgp" / "readme.gpg"),
      "a gzip, a P-ROC update and a file encrypted with a passphrase are not signed files");
   check(rombuild::spooky_pkg_is_gzip(in / "plain.pkg") && !rombuild::spooky_pkg_is_gzip(in / "houdini.pkg")
         && !rombuild::spooky_pkg_is_gzip(dir / "openpgp" / "readme.gpg"),
      "a plain .pkg by what it holds: not a P-ROC update, not an encrypted one");
   Bytes cut = pgp_signed(big);
   cut.resize(cut.size() / 2);
   save(in / "cut.beetlejuice", cut);
   std::string why;
   try
   {
      opened(in / "cut.beetlejuice");
   }
   catch (const std::exception& x)
   {
      why = x.what();
   }
   check(why.find("ends early") != std::string::npos, "a signed file cut short: it ends early");

#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   // the builder takes both as a Spooky game's package: each opened and read through, for a version it has no set of
   const fs::path out = dir / "signed-out";
   fs::create_directories(out);
   save(in / "v2026.01.01.01.beetlejuice", pgp_signed(tar_gz("main.x86_64", Bytes(100, 'x'))));
   for (const char* name : { "v2026.01.01.01.beetlejuice", "plain.pkg" })
   {
      rombuild::Builder b;
      Log log;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      why.clear();
      try
      {
         b.build({ in / name }, out);
      }
      catch (const std::exception& x)
      {
         why = x.what();
      }
      check(why.find("version PinMAME has a set for") != std::string::npos, std::string(name) + ": read as a Spooky game's package");
      if (failures)
         log.show();
   }
#endif
}

} // namespace

// ---------- MPF's games: a Clonezilla Live ISO image, a partition in it as partclone saves it

void put_at16(Bytes& b, size_t o, uint32_t v) { for (int i = 0; i < 2; i++) b[o + i] = static_cast<uint8_t>(v >> (8 * i)); }
void put_at32(Bytes& b, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) b[o + i] = static_cast<uint8_t>(v >> (8 * i)); }

// An ext2 file system as the builder reads one: 1 KB blocks, one group, 64 inodes of 128 bytes, file types in its
// directories (a block each), files in direct blocks and one indirect block. `folders` end in '/', parents first.
// `used`: the blocks it uses, all at its start. `gap_after`: a file of more blocks lies in two runs, a block apart
// `changed`: when its files were last written, in seconds since 1970
Bytes ext2_image(const std::vector<std::string>& folders, const std::vector<std::pair<std::string, Bytes>>& files, int blocks_total, int& used,
   size_t gap_after = 0, uint32_t changed = 0)
{
   const size_t bs = 1024;
   Bytes img(static_cast<size_t>(blocks_total) * bs, 0);
   put_at32(img, 1024 + 0, 64);
   put_at32(img, 1024 + 4, static_cast<uint32_t>(blocks_total));
   put_at32(img, 1024 + 20, 1);      // the first data block
   put_at32(img, 1024 + 32, 8192);   // blocks a group
   put_at32(img, 1024 + 40, 64);     // inodes a group
   put_at16(img, 1024 + 56, 0xEF53);
   put_at32(img, 1024 + 76, 1);      // revision 1: the inode size below
   put_at16(img, 1024 + 88, 128);
   put_at32(img, 1024 + 96, 0x2);    // file types in directories
   put_at32(img, 2 * bs + 0, 3);     // the group: its block bitmap, inode bitmap, inode table (blocks 5-12)
   put_at32(img, 2 * bs + 4, 4);
   put_at32(img, 2 * bs + 8, 5);
   uint32_t next_block = 13, next_inode = 11;
   const auto inode_at = [](uint32_t n) { return 5 * 1024 + static_cast<size_t>(n - 1) * 128; };
   const auto split = [](const std::string& p) {
      const size_t slash = p.rfind('/');
      return slash == std::string::npos ? std::make_pair(std::string(), p) : std::make_pair(p.substr(0, slash + 1), p.substr(slash + 1));
   };
   std::map<std::string, uint32_t> dir_inode { { "", 2 } };
   std::map<uint32_t, uint32_t> parent { { 2, 2 } };
   std::map<uint32_t, std::vector<std::tuple<std::string, uint32_t, uint8_t>>> entries { { 2, {} } };
   for (const std::string& f : folders)
   {
      const auto [up, name] = split(f.substr(0, f.size() - 1));
      const uint32_t n = next_inode++;
      dir_inode[f] = n;
      parent[n] = dir_inode.at(up);
      entries[dir_inode.at(up)].emplace_back(name, n, 2);
      entries[n];
   }
   for (const auto& [path, content] : files)
   {
      const auto [up, name] = split(path);
      const uint32_t n = next_inode++;
      entries[dir_inode.at(up)].emplace_back(name, n, 1);
      const size_t ino = inode_at(n), count = (content.size() + bs - 1) / bs;
      std::vector<uint32_t> blocks;
      for (size_t k = 0; k < count; k++)
      {
         if (gap_after && k == gap_after)
            next_block++;
         blocks.push_back(next_block);
         std::memcpy(&img[next_block * bs], content.data() + k * bs, std::min(bs, content.size() - k * bs));
         next_block++;
      }
      put_at16(img, ino + 0, 0x81A4);
      put_at32(img, ino + 4, static_cast<uint32_t>(content.size()));
      put_at32(img, ino + 16, changed);
      put_at16(img, ino + 26, 1);
      for (size_t k = 0; k < count && k < 12; k++)
         put_at32(img, ino + 40 + 4 * k, blocks[k]);
      if (count > 12)
      {
         const uint32_t ind = next_block++;
         put_at32(img, ino + 40 + 48, ind);
         for (size_t k = 12; k < count; k++)
            put_at32(img, ind * bs + 4 * (k - 12), blocks[k]);
      }
   }
   for (const auto& [d, list] : entries)
   {
      const uint32_t block = next_block++;
      std::vector<std::tuple<std::string, uint32_t, uint8_t>> all { { ".", d, 2 }, { "..", parent.at(d), 2 } };
      all.insert(all.end(), list.begin(), list.end());
      size_t o = block * bs;
      for (size_t k = 0; k < all.size(); k++)
      {
         const auto& [name, n, type] = all[k];
         const size_t rec = k + 1 == all.size() ? block * bs + bs - o : (8 + name.size() + 3) / 4 * 4;
         put_at32(img, o, n);
         put_at16(img, o + 4, static_cast<uint32_t>(rec));
         img[o + 6] = static_cast<uint8_t>(name.size());
         img[o + 7] = type;
         std::memcpy(&img[o + 8], name.data(), name.size());
         o += rec;
      }
      const size_t ino = inode_at(d);
      put_at16(img, ino + 0, 0x41ED);
      put_at32(img, ino + 4, static_cast<uint32_t>(bs));
      put_at16(img, ino + 26, 2);
      put_at32(img, ino + 40, block);
   }
   used = static_cast<int>(next_block);
   return img;
}

// ---------- Stern Spike 1 and Spike 2 cards: a set when VPMU has one for the card's version, else no zip

// A card image: its partition table, then the partitions (Linux), one after another from sector 8; then, with
// `logical`, an extended partition after them that holds those, each after its boot record (EBR), as Stern's cards
// keep the machine's settings
Bytes mbr_card(const std::vector<Bytes>& parts, const std::vector<Bytes>& logical = {})
{
   Bytes img(8 * 512, 0);
   uint32_t lba = 8;
   for (size_t i = 0; i < parts.size(); i++)
   {
      const size_t e = 446 + 16 * i;
      const uint32_t sectors = static_cast<uint32_t>(parts[i].size() / 512);
      img[e + 4] = 0x83;
      put_at32(img, e + 8, lba);
      put_at32(img, e + 12, sectors);
      img.insert(img.end(), parts[i].begin(), parts[i].end());
      lba += sectors;
   }
   if (!logical.empty())
   {
      const size_t e = 446 + 16 * parts.size();
      const uint32_t ext_start = lba;
      uint32_t ext_sectors = 0;
      for (const Bytes& l : logical)
         ext_sectors += 1 + static_cast<uint32_t>(l.size() / 512);
      img[e + 4] = 0x0F;
      put_at32(img, e + 8, ext_start);
      put_at32(img, e + 12, ext_sectors);
      for (size_t i = 0; i < logical.size(); i++)
      {
         const uint32_t sectors = static_cast<uint32_t>(logical[i].size() / 512);
         Bytes ebr(512, 0);
         ebr[446 + 4] = 0x83;
         put_at32(ebr, 446 + 8, 1);   // the file system, after its boot record
         put_at32(ebr, 446 + 12, sectors);
         if (i + 1 < logical.size())
         {
            ebr[462 + 4] = 0x05;      // the next boot record, from the extended partition's start
            put_at32(ebr, 462 + 8, lba + 1 + sectors - ext_start);
            put_at32(ebr, 462 + 12, 1 + static_cast<uint32_t>(logical[i + 1].size() / 512));
         }
         ebr[510] = 0x55;
         ebr[511] = 0xAA;
         img.insert(img.end(), ebr.begin(), ebr.end());
         img.insert(img.end(), logical[i].begin(), logical[i].end());
         lba += 1 + sectors;
      }
   }
   img[510] = 0x55;
   img[511] = 0xAA;
   return img;
}

// One card, with the rows the build is given: the set it makes (`set`, its `files`), or none (`set` empty) - then its
// refusal says each of `says`, a file's build not built (BuildError), a folder's passed over (SetSkipped). Either
// way the zip already in the output folder, named after the game folder, is left as it was, and nothing else written
struct CardCase
{
   std::string what, out, folder;
   std::span<const rombuild::KnownSet> spike1;
   std::span<const rombuild::Spike2Set> spike2;
   std::span<const rombuild::KnownFile> spike2_root;
   std::string set;
   std::map<std::string, Bytes> files;
   std::vector<std::string> says;
   std::vector<std::string> not_says = {};   // nor is any of these in its log
};

void build_card(const fs::path& dir, const fs::path& card, const CardCase& c)
{
   for (const bool known_only : { false, true })
   {
      const std::string what = c.what + (known_only ? ", known sets only" : "");
      const fs::path out = dir / (c.out + (known_only ? "-known" : ""));
      fs::create_directories(out);
      const Bytes older = noise(777, 99);
      const fs::path older_zip = out / (c.folder + ".zip");
      check(save(older_zip, older), what + ": " + c.folder + ".zip there already");
      Log log;
      try
      {
         rombuild::Builder b;
         b.log = [&log](const std::string& s) { log.lines.push_back(s); };
         b.known_sets_only = known_only;
         b.spike1_rows = c.spike1;
         b.spike2_rows = c.spike2;
         b.spike2_root_rows = c.spike2_root;
         const std::string got = b.build({ card }, out);
         if (c.set.empty())
         {
            check(false, what + ": no set, but " + got + " was built");
            log.show();
         }
         else
         {
            std::error_code ec;
            const fs::path want = out / (c.set + ".zip");
            check(fs::equivalent(path_u8(got), want, ec), what + ": the zip is " + c.set + ".zip");
            const auto files = zip_files(want);
            bool same = files.size() == c.files.size();
            for (const auto& [name, bytes] : c.files)
            {
               const auto it = files.find(name);
               same = same && it != files.end() && it->second == bytes;
            }
            check(same, what + ": its " + std::to_string(c.files.size()) + " files, each the card's");
            bool says = true;
            for (const std::string& s : c.says)
               says = says && log.has(s);
            for (const std::string& s : c.not_says)
               says = says && !log.has(s);
            check(says, what + ": what the build says");
            if (!same || !says)
               log.show();
         }
      }
      catch (const rombuild::SetSkipped& x)
      {
         const std::string got = x.what();
         bool says = c.set.empty() && known_only;
         for (const std::string& s : c.says)
            says = says && got.find(s) != std::string::npos;
         check(says, what + (c.set.empty() && known_only ? ": passed over, and why (" : ": passed over (") + got + ")");
         if (!says)
            log.show();
      }
      catch (const rombuild::BuildError& x)
      {
         const std::string got = x.what();
         bool says = c.set.empty() && !known_only;
         for (const std::string& s : c.says)
            says = says && got.find(s) != std::string::npos;
         check(says, what + (c.set.empty() && !known_only ? ": not built, and why (" : ": not built (") + got + ")");
         if (!says)
            log.show();
      }
      catch (const std::exception& x)
      {
         check(false, what + ": " + x.what());
         log.show();
      }
      check(load(older_zip) == older, what + ": " + c.folder + ".zip left as it was");
      std::vector<std::string> names;
      std::error_code ec;
      for (const auto& e : fs::directory_iterator(out, ec))
         names.push_back(u8(e.path().filename()));
      std::sort(names.begin(), names.end());
      std::vector<std::string> want { c.folder + ".zip" };
      if (!c.set.empty())
         want.push_back(c.set + ".zip");
      std::sort(want.begin(), want.end());
      check(names == want, what + (c.set.empty() ? ": nothing written" : ": nothing written but the set"));
   }
}

void test_spike_cards(const fs::path& dir)
{
   int used = 0;
   // Spike 1: the game folder, its files - and Sound.bin, of sound.bin's size, that the set does not take
   const Bytes s1_game = noise(30000, 41), s1_image = noise(20000, 42), s1_sound = noise(9000, 43), s1_twin = noise(9000, 44);
   const fs::path s1 = dir / "spike1-card.img";
   check(save(s1, mbr_card({ ext2_image({ "vpmu_s1/" },
                   { { "vpmu_s1/Sound.bin", s1_twin }, { "vpmu_s1/game", s1_game }, { "vpmu_s1/image.bin", s1_image },
                     { "vpmu_s1/sound.bin", s1_sound } },
                   1024, used) })),
      "a Spike 1 card written");
   const std::vector<rombuild::KnownFile> s1_files = {
      { "game", 30000, crc_of(s1_game) },
      { "image.bin", 20000, crc_of(s1_image) },
      { "sound.bin", 9000, crc_of(s1_sound) },
   };
   std::vector<rombuild::KnownFile> s1_other = s1_files;
   s1_other[0].size = 30001;   // another version's program
   const rombuild::KnownSet s1_known { "vpmus1_100", "vpmu_s1", "VPMU Spike 1 test 1.00", false, s1_files };
   const rombuild::KnownSet s1_unknown { "vpmus1_100", "vpmu_s1", "VPMU Spike 1 test 1.00", false, s1_other };

   // Spike 2: the root partition (lib, etc and usr; a file its sets take) and the games partition (the game folder,
   // with conagent, a subfolder and clip.bin in both, and the install index that gives its version); no boot partition
   const Bytes s2_conagent = noise(4000, 51), s2_game = noise(30000, 52), s2_image = noise(20000, 53), s2_clip = noise(5000, 54),
               s2_conf = noise(3000, 55), s2_top_clip = noise(5000, 57);
   const Bytes s2_root_part = ext2_image({ "etc/", "lib/", "usr/" }, { { "etc/vpmu.conf", s2_conf } }, 1024, used);
   const Bytes s2_games_part = ext2_image({ "spk/", "spk/index/", "vpmu_s2/", "vpmu_s2/sub/" },
      { { "spk/index/vpmu_s2-1_02_0.sidx", noise(100, 56) }, { "vpmu_s2/clip.bin", s2_top_clip }, { "vpmu_s2/conagent", s2_conagent },
        { "vpmu_s2/game", s2_game }, { "vpmu_s2/image.bin", s2_image }, { "vpmu_s2/sub/clip.bin", s2_clip } },
      1024, used);
   const fs::path s2 = dir / "spike2-card.img";
   check(save(s2, mbr_card({ s2_root_part, s2_games_part })), "a Spike 2 card written");
   const std::vector<rombuild::KnownFile> s2_own = {
      { "conagent", 4000, crc_of(s2_conagent) },
      { "game", 30000, crc_of(s2_game) },
      { "image.bin", 20000, crc_of(s2_image) },
   };
   std::vector<rombuild::KnownFile> s2_other = s2_own;
   s2_other[1].size = 30002;
   const std::vector<rombuild::KnownFile> s2_root = { { "root/etc/vpmu.conf", 3000, crc_of(s2_conf) } };
   const rombuild::Spike2Set s2_known { "vpmus2_102", "vpmu_s2", "VPMU Spike 2 test 1.02", { "boot/zImage", 0, 0 }, s2_own };
   const rombuild::Spike2Set s2_unknown { "vpmus2_102", "vpmu_s2", "VPMU Spike 2 test 1.02", { "boot/zImage", 0, 0 }, s2_other };

   const std::span<const rombuild::KnownSet> s1_none;
   const std::span<const rombuild::Spike2Set> s2_none;
   build_card(dir, s1, { "a Spike 1 card of a set", "s1-set", "vpmu_s1", { &s1_known, 1 }, s2_none, s2_root, "vpmus1_100",
      { { "game", s1_game }, { "image.bin", s1_image }, { "sound.bin", s1_sound } },
      { "Game folder: /vpmu_s1", "Set: vpmus1_100 - VPMU Spike 1 test 1.00", "all CRCs match" } });
   build_card(dir, s1, { "a Spike 1 card of no set", "s1-none", "vpmu_s1", { &s1_unknown, 1 }, s2_none, s2_root, "", {},
      { "VPMU has no set yet for the game in /vpmu_s1 at this version.",
        "Its sets from that folder: vpmus1_100 (VPMU Spike 1 test 1.00); vpmus1_100's game is 30001 bytes, 30000 here.",
        "Nothing was written." } });
   build_card(dir, s2, { "a Spike 2 card of a set", "s2-set", "vpmu_s2", s1_none, { &s2_known, 1 }, s2_root, "vpmus2_102",
      { { "clip.bin", s2_top_clip }, { "conagent", s2_conagent }, { "game", s2_game }, { "image.bin", s2_image },
        { "sub/clip.bin", s2_clip }, { "root/etc/vpmu.conf", s2_conf } },
      { "A Stern Spike 2 card: read again as one.", "Set: vpmus2_102 - VPMU Spike 2 test 1.02", "all ROM CRCs match" },
      { "The card holds more" } });
   // The same card with an extended partition: a file system with little in use (as Stern's settings, audits and
   // scores), then one of 2 MB, all in use (another game's worth: the game folder holds 64000 bytes). The set is the
   // same; the log says the card holds more, once, and which game the set is
   int small_used = 0;
   Bytes small = ext2_image({ "audits/" }, { { "audits/a.bin", noise(2000, 58) } }, 1024, small_used);
   put_at32(small, 1024 + 12, static_cast<uint32_t>(1024 - small_used));   // its free blocks
   int big_used = 0;
   const Bytes big = ext2_image({ "img1/", "img1/vpmu_s2/" }, { { "img1/vpmu_s2/game", noise(30000, 59) } }, 2048, big_used);
   const fs::path s2x = dir / "spike2-card-more.img";
   check(save(s2x, mbr_card({ s2_root_part, s2_games_part }, { small, big })), "a Spike 2 card with an extended partition written");
   build_card(dir, s2x, { "a Spike 2 card that holds more", "s2-more", "vpmu_s2", s1_none, { &s2_known, 1 }, s2_root, "vpmus2_102",
      { { "clip.bin", s2_top_clip }, { "conagent", s2_conagent }, { "game", s2_game }, { "image.bin", s2_image },
        { "sub/clip.bin", s2_clip }, { "root/etc/vpmu.conf", s2_conf } },
      { "Set: vpmus2_102 - VPMU Spike 2 test 1.02", "all ROM CRCs match",
        "The card holds more than this game: 2 MB in use in another partition (2 MB, in its extended partition), which the "
        "build does not read. A game kept there is not built; the set is the game in /vpmu_s2, on the games partition." },
      { "1 MB in use" } });
   // A card with a program that chooses the code, as one that holds several codes of the game: the root partition has
   // it (/usr/local/codeselect: the program, its list of codes, a font and a picture, and what the set leaves out - a
   // script and a code's own modes) and the linker it names; the games partition the first code; the extended
   // partition the settings and the other codes' game folders, in img1/ and img2/. The list's fourth code is not on
   // the card, nor is its fifth's partition. The set: the first code, the program, and of each
   // other code the files the first does not have the same of - a file both have the same of once. The first code's
   // big.bin and code 1's are the same, code 1's in two runs: told the same all the same
   {
      const Bytes m_prog = noise(6000, 61), m_font = noise(1500, 62), m_pic = noise(2500, 63), m_ld = noise(2000, 64);
      const std::string conf_text = "# the codes\ndefault=0\ntimeout=10\nimage=/dev/mmcblk0p2|First|one|a.png||\n"
                                    "image=/dev/mmcblk0p6:img1|Second|two|a.png||\r\n  image=/dev/mmcblk0p6:img2|Third|three|a.png||\n"
                                    "image=/dev/mmcblk0p6:img3|Fourth|four||\nimage=/dev/mmcblk0p9:img1|Fifth|five||\n";
      const Bytes m_conf(conf_text.begin(), conf_text.end());
      const Bytes menu_root = ext2_image({ "etc/", "lib/", "usr/", "usr/local/", "usr/local/codeselect/", "usr/local/codeselect/media/",
                                           "usr/local/codeselect/modes/", "usr/local/codeselect/modes/img1/" },
         { { "etc/vpmu.conf", s2_conf }, { "lib/ld-linux-armhf.so.3", m_ld }, { "usr/local/codeselect/codeselect", m_prog },
           { "usr/local/codeselect/font.ttf", m_font }, { "usr/local/codeselect/images.conf", m_conf },
           { "usr/local/codeselect/media/a.png", m_pic }, { "usr/local/codeselect/modes/img1/x.bin", noise(300, 65) },
           { "usr/local/codeselect/select.sh", noise(400, 66) } },
         1024, used);
      const Bytes big = noise(200 * 1024 + 300, 67);
      const Bytes menu_games = ext2_image({ "spk/", "spk/index/", "vpmu_s2/", "vpmu_s2/sub/" },
         { { "spk/index/vpmu_s2-1_02_0.sidx", noise(100, 56) }, { "vpmu_s2/big.bin", big }, { "vpmu_s2/clip.bin", s2_top_clip },
           { "vpmu_s2/conagent", s2_conagent }, { "vpmu_s2/game", s2_game }, { "vpmu_s2/image.bin", s2_image },
           { "vpmu_s2/sub/clip.bin", s2_clip } },
         1024, used);
      const Bytes c1_game = noise(30000, 68), c12_clip = noise(5000, 69), c2_game = noise(30000, 70), c2_clip = noise(5001, 71),
                  c2_extra = noise(700, 72);
      int multi_used = 0;
      const Bytes multi = ext2_image({ "img1/", "img1/vpmu_s2/", "img1/vpmu_s2/sub/", "img2/", "img2/vpmu_s2/", "img2/vpmu_s2/sub/" },
         { { "img1/vpmu_s2/big.bin", big }, { "img1/vpmu_s2/clip.bin", s2_top_clip }, { "img1/vpmu_s2/conagent", s2_conagent },
           { "img1/vpmu_s2/game", c1_game }, { "img1/vpmu_s2/image.bin", s2_image }, { "img1/vpmu_s2/sub/clip.bin", c12_clip },
           { "img2/vpmu_s2/clip.bin", c2_clip }, { "img2/vpmu_s2/conagent", s2_conagent }, { "img2/vpmu_s2/extra.bin", c2_extra },
           { "img2/vpmu_s2/game", c2_game }, { "img2/vpmu_s2/image.bin", s2_image }, { "img2/vpmu_s2/sub/clip.bin", c12_clip } },
         1024, multi_used, 70);
      int settings_used = 0;
      const Bytes settings = ext2_image({ "audits/" }, { { "audits/a.bin", noise(2000, 58) } }, 1024, settings_used);
      const fs::path s2m = dir / "spike2-card-codes.img";
      check(save(s2m, mbr_card({ menu_root, menu_games }, { settings, multi })), "a Spike 2 card with codes to choose from written");
      build_card(dir, s2m, { "a Spike 2 card with codes to choose from", "s2-codes", "vpmu_s2", s1_none, { &s2_known, 1 }, s2_root, "vpmus2_102",
         { { "big.bin", big }, { "clip.bin", s2_top_clip }, { "conagent", s2_conagent }, { "game", s2_game }, { "image.bin", s2_image },
           { "sub/clip.bin", s2_clip }, { "root/etc/vpmu.conf", s2_conf },
           { "root/usr/local/codeselect/codeselect", m_prog }, { "root/usr/local/codeselect/font.ttf", m_font },
           { "root/usr/local/codeselect/images.conf", m_conf }, { "root/usr/local/codeselect/media/a.png", m_pic },
           { "root/lib/ld-linux-armhf.so.3", m_ld },
           { "code1/game", c1_game }, { "code1,2/sub/clip.bin", c12_clip }, { "code2/clip.bin", c2_clip }, { "code2/extra.bin", c2_extra },
           { "code2/game", c2_game } },
         { "Set: vpmus2_102 - VPMU Spike 2 test 1.02", "all ROM CRCs match",
           "The card holds 5 codes of this game and a program that chooses one: \"First\", \"Second\", \"Third\", \"Fourth\" and "
           "\"Fifth\". The set takes them all: VPMU runs that program first, then the code chosen.",
           "Code 1, \"Second\" (/dev/mmcblk0p6:img1/vpmu_s2, 6 files): 2 of its own (1 MB), 4 the same as the first code's.",
           "Code 2, \"Third\" (/dev/mmcblk0p6:img2/vpmu_s2, 6 files): 3 of its own (1 MB), 2 the same as the first code's, 1 the same "
           "as code 1's.",
           "Code 2 has no copy of 1 of the first code's files: VPMU gives it the first code's.",
           "Code 3, \"Fourth\", is left out: no /vpmu_s2 at /dev/mmcblk0p6:img3 on the card.",
           "Code 4, \"Fifth\", is left out: the card has no /dev/mmcblk0p9.", "The program that chooses the code: 5 files (1 MB)." },
         { "The card holds more" } });
      // The same card without the linker that program names: the set is the first code, as from a card without it
      const Bytes no_ld_root = ext2_image({ "etc/", "lib/", "usr/", "usr/local/", "usr/local/codeselect/", "usr/local/codeselect/media/" },
         { { "etc/vpmu.conf", s2_conf }, { "usr/local/codeselect/codeselect", m_prog }, { "usr/local/codeselect/font.ttf", m_font },
           { "usr/local/codeselect/images.conf", m_conf }, { "usr/local/codeselect/media/a.png", m_pic } },
         1024, used);
      const fs::path s2n = dir / "spike2-card-codes-no-ld.img";
      check(save(s2n, mbr_card({ no_ld_root, menu_games }, { settings, multi })), "a Spike 2 card with codes to choose from, no linker, written");
      build_card(dir, s2n, { "a Spike 2 card with codes to choose from, no linker", "s2-codes-no-ld", "vpmu_s2", s1_none, { &s2_known, 1 }, s2_root,
         "vpmus2_102",
         { { "big.bin", big }, { "clip.bin", s2_top_clip }, { "conagent", s2_conagent }, { "game", s2_game }, { "image.bin", s2_image },
           { "sub/clip.bin", s2_clip }, { "root/etc/vpmu.conf", s2_conf } },
         { "Set: vpmus2_102 - VPMU Spike 2 test 1.02", "all ROM CRCs match",
           "The card has a program that chooses the code (/usr/local/codeselect), but not /lib/ld-linux-armhf.so.3, which it needs: "
           "the set is the first code, as before." },
         { "The card holds 5 codes", "The program that chooses the code:" } });
   }
   build_card(dir, s2, { "a Spike 2 card of no set", "s2-none", "vpmu_s2", s1_none, { &s2_unknown, 1 }, s2_root, "", {},
      { "VPMU has no set yet for the game in /vpmu_s2, version 1.02.0 (the card's install index).",
        "Its sets from that folder: vpmus2_102 (VPMU Spike 2 test 1.02); vpmus2_102's game is 30002 bytes, 30000 here.",
        "Nothing was written." } });
   build_card(dir, s2, { "a Spike 2 card, no set from its folder", "s2-folder", "vpmu_s2", s1_none, s2_none, s2_root, "", {},
      { "VPMU has no set yet for the game in /vpmu_s2, version 1.02.0 (the card's install index).",
        "No set of VPMU's comes from that folder.", "Nothing was written." } });
}

// ---------- a custom version of a Spike 2 game

// A Spike 2 game's program as far as the builder reads one: an ARM ELF with one segment, and in it the devices' table, the
// boards' and those with the manual's numbers, as the games have them. `size`: the file's, the rest of it `seed`'s noise
Bytes spike2_program(const std::vector<rombuild::Spike2Device>& devices, size_t size, unsigned seed)
{
   constexpr uint32_t base = 0x10000, head = 84;
   Bytes data(size - head, 0);
   uint32_t at = 64;   // the tables' descriptors are at its start
   const auto word = [&data](uint32_t o, uint32_t v) { put_at32(data, o, v); };
   const auto address = [](uint32_t o) { return base + head + o; };
   const auto name_list = [&](const std::string& s) {
      std::memcpy(&data[at], s.c_str(), s.size() + 1);
      const uint32_t text = at;
      at = (at + static_cast<uint32_t>(s.size()) + 4) & ~3u;
      word(at, address(text));
      at += 4;
      return address(at - 4);
   };
   int tables = 0;
   const auto table = [&](uint32_t count, uint32_t entry) {
      const uint32_t where = at;
      at += count * entry;
      word(static_cast<uint32_t>(tables) * 12, address(where));
      word(static_cast<uint32_t>(tables) * 12 + 4, count);
      word(static_cast<uint32_t>(tables) * 12 + 8, entry);
      tables++;
      return where;
   };
   std::vector<int> nodes { 0, 0 };   // INVALID, the CPU board
   for (const auto& d : devices)
      if (std::find(nodes.begin(), nodes.end(), d.board) == nodes.end())
         nodes.push_back(d.board);
   std::vector<uint32_t> names;
   for (const auto& d : devices)
      names.push_back(name_list(d.name.empty() ? "Lamp" : d.name));
   const uint32_t none = name_list("NONE");
   const uint32_t n = static_cast<uint32_t>(devices.size()) + 1;
   const uint32_t dev = table(n, 24);
   word(dev + 12, none);
   for (uint32_t i = 1; i < n; i++)
   {
      const auto& d = devices[i - 1];
      const uint32_t board = d.board ? static_cast<uint32_t>(std::find(nodes.begin() + 2, nodes.end(), d.board) - nodes.begin()) : 1;
      word(dev + i * 24 + 12, names[i - 1]);
      word(dev + i * 24 + 16, board | static_cast<uint32_t>(d.position) << 16);
      word(dev + i * 24 + 20, d.kind == 'c' ? 2 : d.kind == 'l' ? 4 : 7);
   }
   std::vector<uint32_t> board_names { name_list("INVALID"), name_list("CPU") };
   for (size_t i = 2; i < nodes.size(); i++)
      board_names.push_back(name_list("Board " + std::to_string(nodes[i])));
   const uint32_t brd = table(static_cast<uint32_t>(nodes.size()), 16);
   for (uint32_t i = 0; i < nodes.size(); i++)
   {
      word(brd + i * 16 + 8, board_names[i]);
      word(brd + i * 16 + 12, static_cast<uint32_t>(nodes[i]) << 16 | 1);
   }
   const auto numbers = [&](char kind, uint32_t entry, auto put_entry) {
      std::vector<uint32_t> of;
      for (uint32_t i = 1; i < n; i++)
         if (devices[i - 1].kind == kind)
            of.push_back(i);
      const uint32_t t = table(static_cast<uint32_t>(of.size()) + 1, entry);
      for (uint32_t i = 0; i < of.size(); i++)
         put_entry(t + (i + 1) * entry, of[i], static_cast<uint32_t>(devices[of[i] - 1].number));
   };
   numbers('s', 40, [&](uint32_t e, uint32_t i, uint32_t v) { word(e + 20, i << 16 | v); });
   numbers('c', 52, [&](uint32_t e, uint32_t i, uint32_t v) { word(e + 32, i); word(e + 48, v << 16); });
   numbers('l', 24, [&](uint32_t e, uint32_t i, uint32_t v) { word(e + 12, i << 16 | v); });
   const Bytes rest = noise(data.size() - at, seed);
   for (size_t i = 0; i < rest.size(); i++)
      data[at + i] = static_cast<uint8_t>(rest[i] | 0x80);   // no text, no address of the segment's
   Bytes elf(head, 0);
   std::memcpy(&elf[0], "\x7f" "ELF\1\1\1", 7);
   put_at16(elf, 16, 2);
   put_at16(elf, 18, 40);
   put_at32(elf, 28, 52);
   put_at16(elf, 42, 32);
   put_at16(elf, 44, 1);
   put_at32(elf, 52, 1);
   put_at32(elf, 56, head);
   put_at32(elf, 60, base + head);
   put_at32(elf, 68, static_cast<uint32_t>(data.size()));
   put_at32(elf, 72, static_cast<uint32_t>(data.size()));
   put_at32(elf, 76, 6);
   elf.insert(elf.end(), data.begin(), data.end());
   return elf;
}

void test_custom_cards(const fs::path& dir)
{
   std::vector<rombuild::Spike2Device> machine;
   for (int i = 0; i < 12; i++)
      machine.push_back({ 's', 8, i, 20 + i, "Target " + std::to_string(i) });
   for (int i = 0; i < 6; i++)
      machine.push_back({ 'c', 9, i, 1 + i, "Coil " + std::to_string(i) });
   for (int i = 0; i < 8; i++)
      machine.push_back({ 'l', 8, 20 + i, 30 + i, "Lamp " + std::to_string(i) });
   const auto sorted = [](std::vector<rombuild::Spike2Device> v) {
      std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return std::tie(a.kind, a.board, a.position) < std::tie(b.kind, b.board, b.position); });
      return rombuild::spike2_devices_text(v);
   };
   const Bytes stock = spike2_program(machine, 30000, 201);
   const std::string read = rombuild::spike2_devices_text(rombuild::spike2_devices_of(stock));
   check(read == sorted(machine), "a Spike 2 program's devices read");
   if (read != sorted(machine))
      std::printf("%s---\n%s", read.c_str(), sorted(machine).c_str());
   std::vector<rombuild::Spike2Device> other = machine, no_numbers = machine;
   other[3].position = 40;     // a target somewhere else
   other[13].number = 9;       // a coil with another number
   for (auto& d : no_numbers)
      d.number = d.kind == 'c' ? 0 : d.number;
   check(rombuild::spike2_devices_of(noise(30000, 5)).empty(), "no devices in a file that is no program");
   check(rombuild::spike2_devices_differ(machine, no_numbers).empty(), "a program without the coils' numbers is the same machine");
   check(rombuild::spike2_devices_differ(machine, other)
         == std::vector<std::string>({ "coil 2 (Coil 1, board 9, place 1) is coil 9 in the custom", "switch 23 (Target 3, board 8, place 3) is missing",
                                       "switch 23 (Target 3, board 8, place 40) is new" }),
      "what differs, in words");
   check(rombuild::read_spike2_devices(std::string("set a b\n") + read + "set c\ns 1 2 3 X\n").size() == 3, "the sets' devices read from their text");

   std::string wrong;
   check(rombuild::custom_set_name("jpark", " Dino Park ", wrong) == "jpark_dino_park" && wrong.empty(), "a custom's name from what is typed");
   check(rombuild::custom_set_name("jpark", "jpark_dino", wrong) == "jpark_dino" && wrong.empty(), "a custom's whole name typed");
   for (const char* bad : { "", "x", "116h", "dino!", "a_name_that_is_longer_than_a_set_s_name_can_ever_be" })
   {
      rombuild::custom_set_name("jpark", bad, wrong);
      check(!wrong.empty(), std::string("not a custom's name: \"") + bad + "\" (" + wrong + ")");
   }

   // the cards: the set's own, a changed game from two days, one of another machine, one with the set's sizes
   int used = 0;
   const Bytes conagent = noise(4000, 51), image = noise(20000, 53), conf = noise(3000, 55), clip = noise(5000, 54), image2 = noise(21000, 58);
   const Bytes root_part = ext2_image({ "etc/", "lib/", "usr/" }, { { "etc/vpmu.conf", conf } }, 1024, used);
   const auto card = [&](const std::string& name, const Bytes& game, const Bytes& pictures, uint32_t changed,
      const std::string& version = "1_02_0") {
      const fs::path p = dir / name;
      const Bytes part = ext2_image({ "spk/", "spk/index/", "vpmu_s2/", "vpmu_s2/sub/" },
         { { "spk/index/vpmu_s2-" + version + ".sidx", noise(100, 56) }, { "vpmu_s2/conagent", conagent }, { "vpmu_s2/game", game },
           { "vpmu_s2/image.bin", pictures }, { "vpmu_s2/sub/clip.bin", clip } },
         1024, used, 0, changed);
      check(save(p, mbr_card({ root_part, part })), name + " written");
      return p;
   };
   const Bytes changed = spike2_program(no_numbers, 34000, 202), newer = spike2_program(machine, 34500, 203), moved = spike2_program(other, 34000, 204),
               same_size = spike2_program(machine, 30000, 205);
   constexpr uint32_t day = 86400, dec30 = 1798588800;   // 2026-12-30
   const fs::path c_stock = card("custom-stock.img", stock, image, dec30 - 300 * day), c_first = card("custom-first.img", changed, image2, dec30),
                  c_newer = card("custom-newer.img", newer, image2, dec30 + day), c_moved = card("custom-moved.img", moved, image2, dec30),
                  c_same = card("custom-same-size.img", same_size, image, dec30), c_later = card("custom-later.img", newer, image2, dec30, "1_03_0");
   const std::vector<rombuild::KnownFile> own = { { "conagent", 4000, crc_of(conagent) }, { "game", 30000, crc_of(stock) } };
   const std::vector<rombuild::KnownFile> root = { { "root/etc/vpmu.conf", 3000, crc_of(conf) } };
   const std::vector<rombuild::KnownFile> pro_own = { { "conagent", 4000, crc_of(conagent) }, { "game", 40000, 1 } };
   const std::vector<rombuild::Spike2Set> rows = { { "vpmux_101", "vpmu_s2", "VPMU Spike 2 test 1.01", { "boot/zImage", 0, 0 }, pro_own },
                                                   { "vpmux_102", "vpmu_s2", "VPMU Spike 2 test 1.02.0", { "boot/zImage", 0, 0 }, own },
                                                   { "vpmux_102x", "vpmu_s2", "VPMU Spike 2 test 1.02.0, a MOD", { "boot/zImage", 0, 0 }, pro_own },
                                                   { "vpmux_100p", "vpmu_s2_pro", "VPMU Spike 2 Pro test 1.00", { "boot/zImage", 0, 0 }, pro_own } };
   const std::string devices = "set vpmux_100p vpmux_101 vpmux_102\n" + read;
   const fs::path out = dir / "custom-out";
   fs::create_directories(out);

   struct Made
   {
      std::string target, error;
      std::vector<rombuild::CustomRequest> asked;
      Log log;
      bool skipped = false;
   };
   // a build, each question answered with the next of `answers` (none left: no name)
   const auto build = [&](const fs::path& file, std::vector<rombuild::CustomAnswer> answers, bool as_custom = false, bool can_ask = true, bool known_only = false) {
      Made m;
      rombuild::Builder b;
      b.log = [&m](const std::string& s) { m.log.lines.push_back(s); };
      b.spike2_rows = rows;
      b.spike2_root_rows = root;
      b.spike2_devices = devices;
      b.as_custom = as_custom;
      b.known_sets_only = known_only;
      if (can_ask)
         b.ask_custom = [&](const rombuild::CustomRequest& r) {
            m.asked.push_back(r);
            return m.asked.size() <= answers.size() ? answers[m.asked.size() - 1] : rombuild::CustomAnswer();
         };
      try
      {
         m.target = b.build({ file }, out);
      }
      catch (const rombuild::SetSkipped& x)
      {
         m.error = x.what();
         m.skipped = true;
      }
      catch (const std::exception& x)
      {
         m.error = x.what();
      }
      return m;
   };
   const auto names = [&out] {
      std::string all;
      std::vector<std::string> n;
      for (const auto& e : fs::directory_iterator(out))
         n.push_back(u8(e.path().filename()));
      std::sort(n.begin(), n.end());
      for (const auto& s : n)
         all += s + " ";
      return all;
   };
   const auto has = [](const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; };
   const auto info = [&](const Bytes& game, const std::string& title, const std::string& version, const std::string& date) {
      char t[300];
      std::snprintf(t, sizeof(t), "rom=4000 %08x conagent\nrom=%d %08x game\nrom=3000 %08x root/etc/vpmu.conf\n", crc_of(conagent),
         static_cast<int>(game.size()), crc_of(game), crc_of(conf));
      std::string coils;   // the program without numbers for its coils: the set's, by name
      for (const auto& d : machine)
         if (&game == &changed && d.kind == 'c')
            coils += "coil=" + std::to_string(d.number) + " " + d.name + "\n";
      return "VPMU custom 1\nbase=vpmux_102\ntitle=" + title + "\n" + (version.empty() ? "" : "version=" + version + "\n") + "date=" + date + "\n" + t + coils;
   };
   const auto right = [&](const Made& m, const std::string& set, const Bytes& game, const Bytes& pictures, const std::string& text, const std::string& what) {
      const fs::path zip = out / (set + ".zip");
      const auto files = m.error.empty() ? zip_files(zip) : std::map<std::string, Bytes>();
      const std::map<std::string, Bytes> want { { "conagent", conagent }, { "game", game }, { "image.bin", pictures }, { "sub/clip.bin", clip },
         { "root/etc/vpmu.conf", conf }, { "vpmu/custom.txt", Bytes(text.begin(), text.end()) } };
      check(files == want, what + ": its files, and the one that says what it is" + (m.error.empty() ? "" : " (" + m.error + ")"));
      if (files != want)
      {
         m.log.show();
         if (files.count("vpmu/custom.txt"))
            std::printf("%s---\n%s", std::string(files.at("vpmu/custom.txt").begin(), files.at("vpmu/custom.txt").end()).c_str(), text.c_str());
      }
   };

   Made m = build(c_stock, {});
   check(m.error.empty() && m.asked.empty() && names() == "vpmux_102.zip ", "VPMU's own version is its own set, nothing asked");
   const Bytes stock_zip = load(out / "vpmux_102.zip");
   m = build(c_first, {}, false, false);
   check(has(m.error, "VPMU has no set yet for the game in /vpmu_s2, version 1.02.0") && has(m.error, "If it is a custom"), "nobody to ask: not built, and how");
   m = build(c_first, {}, false, true, true);
   check(m.skipped && m.asked.empty() && has(m.error, "add this file by itself"), "a custom in a folder's build: passed over, and how to add it");
   m = build(c_first, {});
   check(m.asked.size() == 1 && has(m.error, "it was given no name") && names() == "vpmux_102.zip ", "no name given: nothing written");
   m = build(c_first, { { "9dino", "", "" }, { "Dino", "My dino", "3" } });
   check(m.asked.size() == 2 && m.asked[0].game == "vpmux" && m.asked[0].base == "vpmux_102" && m.asked[0].base_title == "VPMU Spike 2 test 1.02.0" && m.asked[0].title == m.asked[0].base_title
         && m.asked[0].version == "1.02.0" && m.asked[0].date == "2026-12-30" && m.asked[0].differ.empty() && m.asked[0].wrong.empty()
         && has(m.asked[1].wrong, "must start with a letter"),
      "a custom asked for its name, and again when it can not be one");
   right(m, "vpmux_dino", changed, image2, info(changed, "My dino", "3", "2026-12-30"), "a custom");
   check(m.log.has("Custom set: vpmux_dino - My dino, version 3, from 2026-12-30. It runs on the machine of vpmux_102"), "a custom: what the build says");
   m = build(c_newer, { { "dino", "", "4" } });
   right(m, "vpmux_dino", newer, image2, info(newer, "My dino", "4", "2026-12-31"), "its update");
   check(m.log.has("It takes the place of the vpmux_dino there, from 2026-12-30"), "its update: what the build says");
   m = build(c_first, { { "dino", "", "" } });
   check(m.asked.size() == 2 && m.asked[1].older && has(m.asked[1].wrong, "from 2026-12-31, this one from 2026-12-30"), "an older one: asked first");
   right({}, "vpmux_dino", newer, image2, info(newer, "My dino", "4", "2026-12-31"), "the newer one stays");
   m = build(c_first, { { "dino", "", "" }, { "dino", "", "", true } });
   right(m, "vpmux_dino", changed, image2, info(changed, "My dino", "", "2026-12-30"), "an older one all the same");
   m = build(c_moved, { { "moved", "", "" } });
   check(m.asked.empty() && has(m.error, "for another machine than VPMU's vpmux_102 (VPMU Spike 2 test 1.02.0)") && has(m.error, "its program (/vpmu_s2/game)")
         && has(m.error, "switch 23 (Target 3, board 8, place 3) is missing") && names() == "vpmux_102.zip vpmux_dino.zip ",
      "another machine: refused, and which devices (" + m.error + ")");
   m = build(c_same, {});
   check(m.asked.size() == 1 && m.asked[0].differ == std::vector<std::string> { "game" } && has(m.error, "it was given no name")
         && names() == "vpmux_102.zip vpmux_dino.zip ",
      "the set's sizes and another program: asked, and nothing written without a name");
   m = build(c_same, { { "twin", "", "" } });
   right(m, "vpmux_twin", same_size, image, info(same_size, "VPMU Spike 2 test 1.02.0, twin", "", "2026-12-30"), "the set's sizes and another program");
   m = build(c_same, {}, false, false);
   check(has(m.error, "The files do not match the set. Is the file complete?"), "the set's sizes and another program, nobody to ask: as before");
   m = build(c_stock, { { "own", "", "" } }, true);
   right(m, "vpmux_own", stock, image, info(stock, "VPMU Spike 2 test 1.02.0, own", "", "2026-03-05"), "VPMU's own version as a custom");
   m = build(c_later, { { "later", "", "" } });
   right(m, "vpmux_later", newer, image2, info(newer, "VPMU Spike 2 test 1.03.0, later", "", "2026-12-30"), "a custom of a version VPMU has no set of");
   check(m.asked.size() == 1 && m.asked[0].base == "vpmux_102" && m.asked[0].base_title == "VPMU Spike 2 test 1.02.0" && m.asked[0].title == "VPMU Spike 2 test 1.03.0",
      "asked with its own version, and the nearest set's machine");
   fs::remove(out / "vpmux_later.zip");
   check(save(out / "vpmux_taken.zip", stored_zip("a", noise(10, 1))), "another zip written");
   m = build(c_first, { { "taken", "", "" } });
   check(m.asked.size() == 2 && has(m.asked[1].wrong, "it is no custom made here"), "a name another zip has");
   check(load(out / "vpmux_102.zip") == stock_zip, "VPMU's own set left as it was");

   // each set in its table's folder: a custom of the set's sizes, begun under the set's name, goes where the custom is; the
   // one there stays when the new one can not take its place
   const fs::path its = out / "its table", sets = out / "the sets' table";
   fs::create_directories(its);
   fs::rename(out / "vpmux_twin.zip", its / "vpmux_twin.zip");
   const Bytes twin = load(its / "vpmux_twin.zip");
   const auto placed = [&](const fs::path& file, const std::string& version) {
      Made m;
      rombuild::Builder b;
      b.spike2_rows = rows;
      b.spike2_root_rows = root;
      b.spike2_devices = devices;
      b.ask_custom = [&](const rombuild::CustomRequest&) { return rombuild::CustomAnswer { "twin", "", version }; };
      b.place = [&](const std::string& set) { return set == "vpmux_twin" ? its : sets; };
      try
      {
         m.target = b.build({ file }, out);
      }
      catch (const std::exception& x)
      {
         m.error = x.what();
      }
      return m;
   };
   m = placed(c_same, "2");
   check(m.error.empty() && m.target == u8(its / "vpmux_twin.zip") && load(its / "vpmux_twin.zip") != twin && fs::is_empty(sets),
      "an update in another folder than it was begun in (" + m.error + ")");
#ifdef _WIN32
   const Bytes second = load(its / "vpmux_twin.zip");
   {
      std::ifstream game(its / "vpmux_twin.zip", std::ios::binary);   // a game that runs holds its set open
      m = placed(c_same, "3");
   }
   check(has(m.error, "is in use: close the game") && load(its / "vpmux_twin.zip") == second && !fs::exists(its / "vpmux_twin.zip.partial") && fs::is_empty(sets),
      "the custom there is in use: it stays, and nothing else is left (" + m.error + ")");
#endif

   // another maker's or system's game is no custom, also when VPMU has a set for it
   const fs::path s1 = dir / "custom-spike1.img";
   check(save(s1, mbr_card({ ext2_image({ "vpmu_s1/" }, { { "vpmu_s1/game", stock }, { "vpmu_s1/image.bin", image } }, 1024, used) })), "a Spike 1 card written");
   const std::vector<rombuild::KnownFile> s1_files = { { "game", 30000, crc_of(stock) }, { "image.bin", 20000, crc_of(image) } };
   const rombuild::KnownSet s1_known { "vpmus1_100", "vpmu_s1", "VPMU Spike 1 test 1.00", false, s1_files };
   for (const bool as_custom : { true, false })
   {
      rombuild::Builder b;
      b.as_custom = as_custom;
      b.spike1_rows = { &s1_known, 1 };
      const fs::path s1_out = dir / (as_custom ? "custom-s1" : "custom-s1-own");
      fs::create_directories(s1_out);
      std::string why;
      try
      {
         b.build({ s1 }, s1_out);
      }
      catch (const std::exception& x)
      {
         why = x.what();
      }
      if (as_custom)
         check(has(why, "Only a Stern Spike 2 game can be added as a custom version") && fs::is_empty(s1_out), "a Spike 1 game as a custom: refused (" + why + ")");
      else
         check(why.empty() && fs::exists(s1_out / "vpmus1_100.zip"), "the same card, not as a custom: its set " + why);
   }
}

// A gzip of the data, in stored Deflate blocks
Bytes gzip_stored(const Bytes& data)
{
   Bytes gz { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF };
   for (size_t at = 0; at == 0 || at < data.size(); at += 65535)
   {
      const size_t n = std::min<size_t>(65535, data.size() - at);
      gz.insert(gz.end(), { static_cast<uint8_t>(at + n == data.size()), static_cast<uint8_t>(n), static_cast<uint8_t>(n >> 8),
                              static_cast<uint8_t>(~n), static_cast<uint8_t>(~n >> 8) });
      gz.insert(gz.end(), data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + n));
   }
   const uint32_t crc = rombuild::crc32_update(0, data.data(), data.size());
   for (const uint32_t v : { crc, static_cast<uint32_t>(data.size()) })
      for (int s = 0; s < 32; s += 8)
         gz.push_back(static_cast<uint8_t>(v >> s));
   return gz;
}

// partclone's image (format 0002) of a partition: the blocks `keep` marks, a CRC-32 (zlib's, not inverted at its
// end) after every `per` of them and after the last
Bytes partclone_image(const Bytes& part, int bs, const std::vector<bool>& keep, uint32_t per, bool reseed, const char* fs = "EXTFS")
{
   const int64_t blocks = static_cast<int64_t>(part.size()) / bs;
   int64_t used = 0;
   for (bool k : keep)
      used += k;
   Bytes h(110, 0);
   std::memcpy(&h[0], "partclone-image", 15);
   std::memcpy(&h[16], "0.3.18", 6);
   std::memcpy(&h[30], "0002", 4);
   put_at16(h, 34, 0xC0DE);
   std::memcpy(&h[36], fs, std::strlen(fs));
   put_at32(h, 52, static_cast<uint32_t>(part.size()));
   put_at32(h, 60, static_cast<uint32_t>(blocks));
   put_at32(h, 68, static_cast<uint32_t>(used));
   put_at32(h, 76, static_cast<uint32_t>(used));
   put_at32(h, 84, static_cast<uint32_t>(bs));
   put_at32(h, 88, 18);
   put_at16(h, 92, 2);
   put_at16(h, 94, 64);
   put_at16(h, 96, 0x20);
   put_at16(h, 98, 4);
   put_at32(h, 100, per);
   h[104] = reseed ? 1 : 0;
   h[105] = 1;
   put_at32(h, 106, ~rombuild::crc32_update(0, h.data(), 106));
   Bytes out = h;
   Bytes list(static_cast<size_t>((blocks + 7) / 8), 0);
   for (int64_t b = 0; b < blocks; b++)
      if (keep[static_cast<size_t>(b)])
         list[static_cast<size_t>(b / 8)] |= static_cast<uint8_t>(1 << (b % 8));
   put(out, list);
   put32(out, ~rombuild::crc32_update(0, list.data(), list.size()));
   uint32_t crc = 0, since = 0;
   int64_t taken = 0;
   for (int64_t b = 0; b < blocks; b++)
   {
      if (!keep[static_cast<size_t>(b)])
         continue;
      out.insert(out.end(), part.begin() + b * bs, part.begin() + (b + 1) * bs);
      crc = rombuild::crc32_update(crc, part.data() + b * bs, static_cast<size_t>(bs));
      taken++;
      if (++since == per || taken == used)
      {
         put32(out, ~crc);
         since = 0;
         if (reseed)
            crc = 0;
      }
   }
   return out;
}

// An ISO 9660 image (2 KB sectors): its directories (paths ending in '/', parents first) and files, by their ISO 9660
// names, each file's data in sectors of its own, in order
Bytes iso_image(const std::vector<std::string>& folders, const std::vector<std::pair<std::string, Bytes>>& files)
{
   const size_t ss = 2048;
   std::map<std::string, uint32_t> sector { { "", 18 } };
   uint32_t next = 19;
   for (const std::string& f : folders)
      sector[f] = next++;
   std::vector<uint32_t> file_at;
   for (const auto& entry : files)
   {
      file_at.push_back(next);
      next += static_cast<uint32_t>((entry.second.size() + ss - 1) / ss);
      next += entry.second.empty() ? 1 : 0;
   }
   Bytes img(static_cast<size_t>(next) * ss, 0);
   const auto record = [](uint32_t extent, uint32_t size, uint8_t flags, const std::string& name) {
      Bytes r(33 + name.size() + (name.size() % 2 == 0 ? 1 : 0), 0);
      r[0] = static_cast<uint8_t>(r.size());
      put_at32(r, 2, extent);
      put_at32(r, 10, size);
      r[25] = flags;
      r[32] = static_cast<uint8_t>(name.size());
      std::memcpy(&r[33], name.data(), name.size());
      return r;
   };
   const auto split = [](const std::string& p) {
      const size_t slash = p.rfind('/', p.size() - 2);
      return slash == std::string::npos ? std::string() : p.substr(0, slash + 1);
   };
   std::map<std::string, Bytes> dirs;
   for (const auto& [path, at] : sector)
   {
      const std::string up = path.empty() ? std::string() : split(path);
      put(dirs[path], record(at, static_cast<uint32_t>(ss), 2, std::string(1, '\0')));
      put(dirs[path], record(sector.at(up), static_cast<uint32_t>(ss), 2, std::string(1, '\1')));
   }
   for (const std::string& f : folders)
      put(dirs[split(f)], record(sector.at(f), static_cast<uint32_t>(ss), 2, f.substr(split(f).size(), f.size() - split(f).size() - 1)));
   for (size_t k = 0; k < files.size(); k++)
   {
      const std::string& path = files[k].first;
      const size_t slash = path.rfind('/');
      const std::string up = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
      put(dirs[up], record(file_at[k], static_cast<uint32_t>(files[k].second.size()), 0, path.substr(up.size()) + ";1"));
      std::memcpy(&img[file_at[k] * ss], files[k].second.data(), files[k].second.size());
   }
   for (const auto& [path, d] : dirs)
      std::memcpy(&img[sector.at(path) * ss], d.data(), std::min(d.size(), ss));
   img[16 * ss] = 1;
   std::memcpy(&img[16 * ss + 1], "CD001", 5);
   img[16 * ss + 6] = 1;
   put_at16(img, 16 * ss + 128, static_cast<uint32_t>(ss));
   const Bytes root = record(18, static_cast<uint32_t>(ss), 2, std::string(1, '\0'));
   std::memcpy(&img[16 * ss + 156], root.data(), 34);
   img[17 * ss] = 255;
   std::memcpy(&img[17 * ss + 1], "CD001", 5);
   return img;
}

std::string listing_sha(std::vector<std::string> lines)
{
   std::sort(lines.begin(), lines.end());
   std::string all;
   for (const std::string& l : lines)
      all += l;
   return sha256_hex(all);
}

#if VPMU_FAST && defined(_WIN32)
// What runs an MPF game (sets.h, MpfKit), installed beside VPMU out of its makers' files: small ones made here, a file
// of each kind the kit is made of but Python's installer packages
void test_mpf_kit(const fs::path& dir, const fs::path& update, const rombuild::MpfGame& game)
{
   const auto text = [](const std::string& t) { return Bytes(t.begin(), t.end()); };
   const Bytes exe = noise(900, 81), dll = noise(700, 82), module = noise(600, 83), name_space = text("__path__ = 1");
   const std::vector<std::pair<std::string, Bytes>> made {
      { "python-9.9-embed.zip", zip_files({ { "python.exe", exe }, { "python3.dll", noise(300, 84) }, { "LICENSE.txt", text("PSF") } }, 8) },
      { "mpf-9.whl", zip_files({ { "mpf/__init__.py", text("mpf") }, { "ns/__init__.py", name_space }, { "mpf-9.dist-info/LICENSE.md", text("MIT") },
                                 { "mpf-9.data/data/share/thing/bin/x.dll", dll }, { "mpf-9.data/platlib/plat.py", text("plat") },
                                 { "mpf-9.data/scripts/mpf.py", text("#!python") } }, 8) },
      { "media-1.whl", zip_files({ { "ns/__init__.py", name_space }, { "media-1.data/data/share/media/share/licenses/x/GPL-2+.txt", text("GPL") } }, 8) },
      { "mpf-mc-9.tar.gz", tar_gz_files({ { "mpf-mc-9/mpfmc/__init__.py", text("mc 9") }, { "mpf-mc-9/mpfmc/tests/test_a.py", text("test") },
                                           { "mpf-mc-9/mpf_mc.egg-info/entry_points.txt", text("[mpf.command]") }, { "mpf-mc-9/LICENSE", text("MIT mc") },
                                           { "mpf-mc-9/setup.py", text("setup") } }) },
      { "mpf_mc-9.dev.whl", zip_files({ { "mpfmc/__init__.py", text("mc 9.dev") }, { "mpfmc/core/audio.pyd", module } }, 8) },
      { "one.yaml-1.tar.gz", tar_gz_files({ { "one.yaml-1/__init__.py", text("one") }, { "one.yaml-1/ext/reader.c", text("c") }, { "one.yaml-1/setup.py", text("setup") },
                                            { "one.yaml-1/one.yaml.egg-info/PKG-INFO", text("Name: one.yaml") }, { "one.yaml-1/LICENSE", text("MIT one") } }) },
   };
   using rombuild::KitPart;
   std::vector<std::string> shas, urls;
   for (const auto& [name, bytes] : made)
   {
      shas.push_back(sha_of(bytes));
      urls.push_back("https://example.invalid/" + name);
   }
   std::vector<KitPart> parts;
   for (size_t i = 0; i < made.size(); i++)
      parts.push_back({ made[i].first.c_str(), i == 0 ? "python.org" : "PyPI", urls[i].c_str(), static_cast<int64_t>(made[i].second.size()), shas[i].c_str(),
         i == 0 ? KitPart::python_embed : i == 3 ? KitPart::sdist_folders : i == 4 ? KitPart::wheel_modules : i == 5 ? KitPart::sdist_package
            : KitPart::wheel_data });
   parts[1].terms = "MIT";
   parts[2].gpl = "Media's x plugin (GPL version 2 or later)";
   parts[3].take = "mpfmc mpf_mc.egg-info";
   parts[3].licence = "LICENSE";
   parts[4].licence_url = "https://example.invalid/licence";
   parts[5].take = "one/yaml";
   parts[5].licence = "LICENSE";
   const rombuild::MpfKit kit { "0.57.1", "Python 9.9 and MPF 9", 5000000, parts.data(), parts.size() };

   const fs::path with = dir / "mpf-kit-files", mpf = dir / "mpf-kit-vpmu" / "mpf", folder = mpf / "0.57.1", out = dir / "mpf-kit-out",
                  set = out / "vpmu_mpftest.zip";
   std::error_code ec;
   for (const fs::path& p : { with, dir / "mpf-kit-vpmu", out })
   {
      fs::remove_all(p, ec);
      fs::create_directories(p);
   }
   std::vector<fs::path> all { update };
   for (const auto& [name, bytes] : made)
   {
      save(with / path_u8(name), bytes);
      all.push_back(with / path_u8(name));
   }
   int asked = 0;
   std::string question;
   const auto build = [&](const std::vector<fs::path>& what, bool yes, Log& log, bool keep = false) {
      rombuild::Builder b;
      b.mpf_rows = { &game, 1 };
      b.mpf_kit_rows = { &kit, 1 };
      b.mpf_dir = mpf;
      b.keep_existing = keep;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      b.may_download = [&asked, &question, yes](const std::string& q) {
         asked++;
         question = q;
         return yes;
      };
      try
      {
         b.build(what, out);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
   // every file below the kit's folder, by its path there
   const auto on_disk = [&folder]() {
      std::map<std::string, Bytes> files;
      std::error_code none;
      for (fs::recursive_directory_iterator it(folder, none), end; !none && it != end; it.increment(none))
         if (it->is_regular_file())
         {
            std::string rel = u8(it->path().lexically_relative(folder));
            std::replace(rel.begin(), rel.end(), '\\', '/');
            files[rel] = load(it->path());
         }
      return files;
   };
   const auto shown = [](const Bytes& b) { return std::string(b.begin(), b.end()); };
   {
      Log log;
      const std::string why = build({ update }, false, log);
      check(asked == 1 && why.find("does not ship") != std::string::npos && why.find(urls[4]) != std::string::npos && !fs::exists(folder, ec) && !fs::exists(set, ec),
         "what runs an MPF game: asked first; no: nothing fetched or made, and where to get its files");
      check(question.find("6 files, ") != std::string::npos && question.find(" MB in all") != std::string::npos && question.find("python.org and PyPI") != std::string::npos
            && question.find("GNU GPL: Media's x plugin (GPL version 2 or later)") != std::string::npos && question.find("licences.txt") != std::string::npos,
         "... the question says how many files, how much, from where, and which parts are under the GPL");
   }
   asked = 0;
   {
      Log log;
      const std::string why = build({ update }, true, log);
      check(asked == 1 && why.find("could not be fetched") != std::string::npos && !fs::exists(folder, ec) && !fs::exists(set, ec),
         "... a download that fails: the build stops, and nothing is installed: " + why);
   }
   asked = 0;
   std::map<std::string, Bytes> installed;
   {
      Log log;
      const std::string why = build(all, false, log);
      installed = on_disk();
      check(why.empty() && asked == 0 && fs::exists(set, ec), "... its files chosen with the update: installed, nothing asked: " + why);
      const std::string site = "Lib/site-packages/";
      check(installed.size() == 19 && installed[site + "one/yaml/__init__.py"] == text("one") && installed.count(site + "one.yaml.egg-info/PKG-INFO")
            && installed[site + "licences/one.yaml-LICENSE"] == text("MIT one") && installed["python.exe"] == exe && installed["share/thing/bin/x.dll"] == dll && installed[site + "plat.py"] == text("plat")
            && installed[site + "ns/__init__.py"] == name_space && installed[site + "mpfmc/__init__.py"] == text("mc 9")
            && installed[site + "mpfmc/core/audio.pyd"] == module && installed.count(site + "mpfmc/tests/test_a.py")
            && installed.count(site + "mpf_mc.egg-info/entry_points.txt") && installed[site + "licences/mpf-mc-LICENSE"] == text("MIT mc"),
         "... each file where pip puts it: a wheel's data, a source package's folders, the compiled modules alone (" + std::to_string(installed.size()) + " files)");
      const std::string licences = shown(installed["licences.txt"]);
      check(licences.find("Media's x plugin (GPL version 2 or later)\n  in media-1.whl") != std::string::npos
            && licences.find("Version 2's text: share/media/share/licenses/x/GPL-2+.txt") != std::string::npos
            && licences.find("Text: " + site + "mpf-9.dist-info/LICENSE.md") != std::string::npos
            && licences.find("Text: " + site + "licences/mpf-mc-LICENSE") != std::string::npos && licences.find("Text: share/media/share/licenses/\n") != std::string::npos
            && licences.find("holds no licence text. Text: https://example.invalid/licence") != std::string::npos && licences.find(shas[2]) != std::string::npos,
         "... its list of licences: the GPL's parts first, each file's licence and where its text is");
      if (!why.empty() || installed.size() != 19)
      {
         for (const auto& [path, bytes] : installed)
            std::printf("     %s\n", path.c_str());
         log.show();
      }
   }
   {
      Log log;
      check(build({ update }, false, log).empty() && asked == 0 && log.has("which VPMU has") && on_disk() == installed, "... there already: nothing asked, nothing touched");
      check(build({ update }, false, log, true).find("already") != std::string::npos, "... a folder's build passes over a set that is there with what runs it");
   }
   {
      // a file of it gone: what is there stays as it is until every file of the kit is in hand
      fs::remove(folder / "python.exe", ec);
      const std::map<std::string, Bytes> before = on_disk();
      Log log;
      const std::string why = build({ all[0], all[1], all[2], all[3], all[4], all[6] }, true, log, true);
      check(asked == 1 && question.find("1 file, ") != std::string::npos && why.find("could not be fetched") != std::string::npos && on_disk() == before,
         "... a file of it gone: only what is missing of the kit's files is asked for; the download fails, and the folder is as it was: " + why);
      Bytes other = made[4].second;
      other[other.size() / 2] ^= 1;
      save(with / "mpf_mc-9.dev.whl", other);
      const std::string wrong = build(all, true, log);
      check(asked == 1 && wrong.find("its SHA-256 is not " + shas[4]) != std::string::npos && on_disk() == before,
         "... a file that is not the one VPMU knows (its SHA-256) is refused, and the folder is as it was");
      save(with / "mpf_mc-9.dev.whl", made[4].second);
      check(build(all, false, log).empty() && on_disk() == installed, "... made whole again with the right files");
   }
   {
      Log log;
      save(with / "other.whl", noise(100, 85));
      check(build({ update, with / "other.whl" }, false, log).find("other.whl is not part of") != std::string::npos, "... a file that is no part of it is refused");
   }
}
#endif

void test_mpf(const fs::path& dir)
{
   // the partition's bytes out of partclone's image, as Clonezilla packs it, where it lies in a file
   const int bs = 512;
   const Bytes part = noise(64 * bs, 61);
   std::vector<bool> keep(64);
   for (size_t b = 0; b < keep.size(); b++)
      keep[b] = (b * 7) % 5 < 2 || b == 63;
   Bytes expected = part;
   for (size_t b = 0; b < keep.size(); b++)
      if (!keep[b])
         std::fill(expected.begin() + static_cast<std::ptrdiff_t>(b * bs), expected.begin() + static_cast<std::ptrdiff_t>((b + 1) * bs), 0);
   const fs::path holder = dir / "mpf-holder.bin";
   const auto read_part = [&holder](const Bytes& gz, int64_t skip) {
      Bytes file = noise(100, 62);
      put(file, gz);
      put(file, noise(50, 63));
      save(holder, file);
      try
      {
         rombuild::ImageSource image(holder, 100, static_cast<int64_t>(gz.size()), "sda9");
         auto r = image.open();
         r->skip_to(skip);
         Bytes got(static_cast<size_t>(image.length - skip));
         r->read_exactly(got.data(), got.size());
         return std::make_pair(got, std::string());
      }
      catch (const std::exception& x)
      {
         return std::make_pair(Bytes(), std::string(x.what()));
      }
   };
   for (const bool reseed : { true, false })
   {
      const Bytes gz = gzip_stored(partclone_image(part, bs, keep, 3, reseed));
      check(read_part(gz, 0).first == expected, std::string("a partition out of partclone's image, gzipped") + (reseed ? "" : ", one checksum running on"));
      check(read_part(gz, 41 * bs + 100).first == Bytes(expected.begin() + 41 * bs + 100, expected.end()), "... from a seek past blocks it holds");
   }
   {
      Bytes img = partclone_image(part, bs, keep, 3, true);
      img[img.size() - 100] ^= 1;
      check(read_part(gzip_stored(img), 0).second.find("checksum of its data") != std::string::npos, "a partition image's damaged data is refused");
      img = partclone_image(part, bs, keep, 3, true);
      img[70] ^= 1;
      check(read_part(gzip_stored(img), 0).second.find("checksum of its head") != std::string::npos, "a partition image's damaged head is refused");
      img = partclone_image(part, bs, keep, 3, true);
      img.resize(img.size() - 600);
      check(read_part(gzip_stored(img), 0).second.find("ends early") != std::string::npos, "a partition image cut short is refused");
      img = partclone_image(part, bs, keep, 3, true);
      img[0] = 'q';
      check(read_part(gzip_stored(img), 0).second.find("not a partition image") != std::string::npos, "a file that is no partition image is refused");
   }

   // An MPF game's disk: its game partition (ext2 here) with the game's folder, as the cabinet has it
   const Bytes variables = noise(300, 64), big = noise(14000, 65), song = noise(3000, 66), log1 = noise(200, 67);
   const std::vector<std::string> disk_folders { "code/", "code/config/", "code/logs/", "code/sounds/", "code/sounds/music/", "code/a:b/", "code/a:b/inner/", "other/" };
   const std::vector<std::pair<std::string, Bytes>> disk_files { { "code/config/variables.yaml", variables }, { "code/mpf_config.bundle", big },
      { "code/sounds/music/song.wav", song }, { "code/empty.txt", {} }, { "code/logs/cabinet.log", log1 }, { "other/x.bin", noise(100, 68) } };
   int used = 0;
   const Bytes disk = ext2_image(disk_folders, disk_files, 2048, used);
   std::vector<bool> kept(2048);
   for (int b = 0; b < used; b++)
      kept[static_cast<size_t>(b)] = true;
   const Bytes game_part = gzip_stored(partclone_image(disk, 1024, kept, 7, true));
   const std::string pc = "TESTIMG/";
   const Bytes iso = iso_image({ "HOME/", "HOME/PARTIMAG/", "HOME/PARTIMAG/" + pc },
      { { "HOME/PARTIMAG/" + pc + "PARTS", { 's', 'd', 'a', '1', ' ', 's', 'd', 'a', '3', '\n' } },
        { "HOME/PARTIMAG/" + pc + "SDA1_VFA.AA", gzip_stored(noise(1000, 69)) }, { "HOME/PARTIMAG/" + pc + "SDA3_EXT.AA", game_part } });
   const fs::path updates = dir / "mpf", out = dir / "mpf-out";
   fs::create_directories(updates);
   fs::create_directories(out);
   const fs::path update = updates / "testgame-mp1.iso";
   save(update, iso);
   const std::vector<rombuild::ClonezillaImage> images = rombuild::clonezilla_images(update);
   check(images.size() == 1 && images[0].folder == "TESTIMG" && images[0].parts.size() == 2 && images[0].parts[1].name == "sda3"
         && images[0].parts[1].file == "SDA3_EXT.AA" && images[0].parts[1].size == static_cast<int64_t>(game_part.size())
         && !images[0].parts[1].split, "a Clonezilla image's partitions in an ISO 9660 image");
   const fs::path split_iso = dir / "mpf-split.iso";
   save(split_iso, iso_image({ "HOME/", "HOME/PARTIMAG/", "HOME/PARTIMAG/" + pc },
      { { "HOME/PARTIMAG/" + pc + "PARTS", { 's', 'd', 'a', '3' } }, { "HOME/PARTIMAG/" + pc + "SDA3_EXT.AA", game_part },
        { "HOME/PARTIMAG/" + pc + "SDA3_EXT.AB", noise(10, 70) } }));
   const std::vector<rombuild::ClonezillaImage> split = rombuild::clonezilla_images(split_iso);
   check(split.size() == 1 && split[0].parts.size() == 1 && split[0].parts[0].split, "... one saved in pieces is marked");
   // a partition saved by dd (as a Pinball Brothers restore image's are): no partclone file, so no MPF game's update
   const fs::path dd_iso = dir / "mpf-dd.iso";
   save(dd_iso, iso_image({ "HOME/", "HOME/PARTIMAG/", "HOME/PARTIMAG/" + pc },
      { { "HOME/PARTIMAG/" + pc + "PARTS", { 's', 'd', 'a', '3' } }, { "HOME/PARTIMAG/" + pc + "SDA3_DD_PTCL_IMG_GZ.AA", game_part } }));
   const std::vector<rombuild::ClonezillaImage> dd = rombuild::clonezilla_images(dd_iso);
   check(dd.size() == 1 && dd[0].parts.size() == 1 && dd[0].parts[0].file.empty(), "... one saved by dd has no partclone file");
   check(!rombuild::mpf_is_update(dd_iso), "... and is no MPF game's update");
   check(rombuild::clonezilla_images(holder).empty(), "a file that is no ISO 9660 image holds no Clonezilla image");

   // The set: the game's folder, its logs/ empty, the folder Windows does not take left out
   const std::vector<std::string> set_folders { "config/", "logs/", "sounds/", "sounds/music/" };
   const std::vector<std::pair<std::string, Bytes>> set_files { { "config/variables.yaml", variables }, { "mpf_config.bundle", big },
      { "sounds/music/song.wav", song }, { "empty.txt", {} } };
   std::vector<std::string> lines;
   int64_t bytes = 0;
   for (const std::string& f : set_folders)
      lines.push_back(f + "\n");
   for (const auto& [path, content] : set_files)
   {
      lines.push_back(path + " " + std::to_string(content.size()) + " " + rombuild::hex8(crc_of(content)) + "\n");
      bytes += static_cast<int64_t>(content.size());
   }
   const std::string sha = listing_sha(lines), other = std::string(64, '0');
   const rombuild::KnownFile roms[] = { { "config/variables.yaml", static_cast<int64_t>(variables.size()), crc_of(variables) } };
   const rombuild::MpfGame game { "Testgame", "Test Pinball", "vpmu_mpftest", "Testgame (a test)", "7", "0.57.1", "sda3", "code",
      static_cast<int>(set_files.size()), bytes, sha.c_str(), roms };
   rombuild::MpfGame wrong = game;
   wrong.listing = other.c_str();
   const auto build = [&](const fs::path& what, const fs::path& to, Log& log, rombuild::Builder& b, const rombuild::MpfGame& row) {
      b.mpf_rows = { &row, 1 };
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      try
      {
         b.build({ what }, to);
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
      return std::string();
   };
   const fs::path set = out / "vpmu_mpftest.zip";
   // the set's zip: an entry for each folder and each file, every one stored, a file's bytes as the game has them
   const auto zip_is = [&set_folders, &set_files](const fs::path& zip) {
      const Bytes z = load(zip);
      std::vector<Entry> entries;
      bool zip64 = false;
      if (!list_zip(z, entries, zip64) || zip64 || entries.size() != set_folders.size() + set_files.size())
         return false;
      std::map<std::string, Entry> by;
      for (const Entry& e : entries)
         if (e.method != 0 || !by.emplace(e.name, e).second)
            return false;
      for (const std::string& d : set_folders)
         if (!by.count(d) || by[d].size != 0)
            return false;
      for (const auto& [path, content] : set_files)
         if (!by.count(path) || by[path].crc != crc_of(content) || entry_data(z, by[path]) != content)
            return false;
      return true;
   };
   const auto set_is = [&set, &zip_is]() { return zip_is(set); };
   // a file of the set, from its zip
   const auto from_zip = [](const fs::path& zip, const std::string& name) {
      const Bytes z = load(zip);
      std::vector<Entry> entries;
      bool zip64 = false;
      if (list_zip(z, entries, zip64))
         for (const Entry& e : entries)
            if (e.name == name)
               return entry_data(z, e);
      return Bytes();
   };
#if VPMU_FAST && defined(_WIN32)
   {
      Log log;
      rombuild::Builder b;
      const std::string why = build(update, out, log, b, game);
      std::error_code ec;
      check(why.empty() && set_is() && !fs::exists(out / "vpmu_mpftest", ec) && log.has("1 folder whose name Windows does not take, which holds no files (1 folder in it)")
               && log.has("its log folder's 1 files left out"),
            "an MPF game's set from its Clonezilla Live ISO image, as `VPMU --build` makes it: one zip, stored, with its folders");
      if (!why.empty() || !set_is())
      {
         std::printf("     %s\n", why.c_str());
         log.show();
      }
   }
   {
      // the set made already, moved to a computer without MPF: needs() names it; a build of the set installs it first
      // (here refused: no download allowed, nothing copied); with no VPMU folder given the set goes where a build puts it
      const fs::path vpmu = dir / "mpf-moved-vpmu", moved_out = dir / "mpf-moved-out";
      rombuild::Builder b;
      b.mpf_rows = { &game, 1 };
      b.mpf_dir = vpmu / "mpf";
      const auto need = b.needs("vpmu_mpftest", set);
      check(b.made_set(set).mpf == &game && need.size() == 1 && need[0].what == "MPF 0.57.1" && need[0].bytes > 0 && !need[0].from.empty(),
         "an MPF game's set made already, by its files: needs() names MPF");
      Log log;
      b.log = [&log](const std::string& s) { log.lines.push_back(s); };
      std::string r;
      try
      {
         r = b.build({ set }, moved_out);
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      std::error_code ec;
      check(r.find("which VPMU does not ship") != std::string::npos && r.find("put them beside the set") != std::string::npos
            && !fs::exists(moved_out / "vpmu_mpftest.zip", ec),
         "an MPF game's set made already, no download allowed: refused before anything is copied: " + r);
      Log none;
      rombuild::Builder c;
      c.mpf_rows = { &game, 1 };
      c.log = [&none](const std::string& s) { none.lines.push_back(s); };
      try
      {
         r = c.build({ set }, moved_out);
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      check(zip_is(moved_out / "vpmu_mpftest.zip") && none.has("installed none"), "an MPF game's set made already goes where the set goes: " + r);
      if (failures)
         none.show();
   }
   {
      save(set, noise(10, 71));
      Log log;
      rombuild::Builder b;
      check(build(update, out, log, b, game).empty() && set_is(), "... built again: the zip in place of the one there");
   }
   {
      // an update that is a zip of the game's folder with its script (MpfGame::script): the script, its tools and Python's
      // caches of the maker's changes to MPF left out, a module that is a cache alone beside its folder
      const Bytes bundle = noise(9000, 72), module = noise(400, 73), change = noise(500, 74), picture = noise(700, 75);
      const std::string site = "usr/local/lib/python3.8/dist-packages/mpf/";
      const std::vector<std::pair<std::string, Bytes>> given { { "update.sh", noise(50, 76) }, { "tools/flash.bin", noise(60, 77) },
         { "mpf_config.bundle", bundle }, { "code/__pycache__/game.cpython-38.pyc", module }, { "modes/a/images/x.png", picture },
         { site + "core/player.py", change }, { site + "core/__pycache__/player.cpython-38.pyc", noise(80, 78) }, { "empty.txt", {} } };
      const std::vector<std::string> zip_folders { "code/", "modes/", "modes/a/", "modes/a/images/", "usr/", "usr/local/", "usr/local/lib/",
         "usr/local/lib/python3.8/", "usr/local/lib/python3.8/dist-packages/", site, site + "core/" };
      const std::map<std::string, Bytes> zip_files { { "mpf_config.bundle", bundle }, { "code/game.pyc", module }, { "modes/a/images/x.png", picture },
         { site + "core/player.py", change }, { "empty.txt", {} } };
      std::vector<std::string> listing;
      int64_t total = 0;
      for (const std::string& f : zip_folders)
         listing.push_back(f + "\n");
      for (const auto& [path, content] : zip_files)
      {
         listing.push_back(path + " " + std::to_string(content.size()) + " " + rombuild::hex8(crc_of(content)) + "\n");
         total += static_cast<int64_t>(content.size());
      }
      const std::string zip_sha = listing_sha(listing);
      const rombuild::KnownFile zip_roms[] = { { "mpf_config.bundle", static_cast<int64_t>(bundle.size()), crc_of(bundle) } };
      const rombuild::MpfGame zipped { "Zipgame", "Test Pinball", "vpmu_mpfzip", "Zipgame (a test)", "1.002", "0.55.1", "", "",
         static_cast<int>(zip_files.size()), total, zip_sha.c_str(), zip_roms, "update.sh", "modes/a/images/x.png" };
      const fs::path zip_update = dir / "zipgame_1.002.zip", zip_set = out / "vpmu_mpfzip.zip";
      save(zip_update, stored_zip_of(given));
      Log log;
      rombuild::Builder b;
      b.mpf_rows = { &zipped, 1 };
      check(rombuild::mpf_is_update(zip_update, b.mpf_rows) && b.made_set(zip_update).mpf == nullptr, "an MPF game's update that is a zip is an update, not a set made already");
      const std::string why = build(zip_update, out, log, b, zipped);
      std::map<std::string, Entry> by;
      const Bytes z = why.empty() ? load(zip_set) : Bytes();
      std::vector<Entry> entries;
      bool zip64 = false, right = why.empty() && list_zip(z, entries, zip64) && entries.size() == zip_folders.size() + zip_files.size();
      for (const Entry& e : entries)
         right = right && e.method == 0 && by.emplace(e.name, e).second;
      for (const std::string& f : zip_folders)
         right = right && by.count(f);
      for (const auto& [path, content] : zip_files)
         right = right && by.count(path) && entry_data(z, by[path]) == content;
      check(right && log.has("3 of the update's own left out"), "... and its set: one zip, stored, with its folders: " + why);
      check(b.made_set(zip_set).mpf == &zipped && !rombuild::mpf_is_update(zip_set, b.mpf_rows), "... which is a set made already, not an update");
      std::vector<std::pair<std::string, Bytes>> newer = given;
      newer[2].second = noise(9000, 79);
      save(zip_update, stored_zip_of(newer));
      Log other_log;
      rombuild::Builder c;
      const std::string refusal = build(zip_update, out, other_log, c, zipped);
      check(refusal.find("is not the update of Zipgame VPMU takes") != std::string::npos && refusal.find("version 1.002 only") != std::string::npos,
         "... another version's update is refused, by the game's name and the version there is a set for: " + refusal);
      newer[4].first = "modes/b/images/y.png";
      save(zip_update, stored_zip_of(newer));
      const std::string unknown = build(zip_update, out, other_log, c, zipped);
      check(unknown.find("a game VPMU has no set for") != std::string::npos && unknown.find("Zipgame 1.002") != std::string::npos,
         "... and one of a game it does not know, with those it does: " + unknown);
   }
   {
      // an earlier builder's set, a folder of its name beside the zip: removed when it holds only the set's files
      const fs::path earlier = out / "vpmu_mpftest";
      for (const std::string& d : set_folders)
         fs::create_directories(earlier / path_u8(d));
      for (const auto& [path, content] : set_files)
         save(earlier / path_u8(path), content);
      Log log;
      rombuild::Builder b;
      std::error_code ec;
      check(build(update, out, log, b, game).empty() && set_is() && !fs::exists(earlier, ec) && log.has("Removed: "),
            "... an earlier builder's folder of the set beside it is removed: the zip is the set");
      for (const std::string& d : set_folders)
         fs::create_directories(earlier / path_u8(d));
      save(earlier / "mine.txt", noise(10, 72));
      Log log2;
      rombuild::Builder b2;
      check(build(update, out, log2, b2, game).empty() && set_is() && fs::exists(earlier / "mine.txt", ec) && log2.has("Kept: "),
            "... one with files of the user's own in it is kept, and the log says VPMU uses it");
      fs::remove_all(earlier, ec);
   }
   {
      Log log;
      rombuild::Builder b;
      b.keep_existing = true;
      check(build(update, out, log, b, game).find("already") != std::string::npos && set_is(), "... a set that is there is kept, when asked");
   }
   test_mpf_kit(dir, update, game);
   {
      const fs::path out2 = dir / "mpf-out2";
      Log log;
      rombuild::Builder b;
      std::error_code ec;
      const std::string why = build(update, out2, log, b, wrong);
      check(why.find("not the set's whole") != std::string::npos && !fs::exists(out2 / "vpmu_mpftest.zip", ec) && !fs::exists(out2 / "vpmu_mpftest.zip.partial", ec),
            "... a folder that is not the whole set is refused, and nothing is left");
   }
   {
      const fs::path out3 = dir / "mpf-out3", part_file = updates / "sda3.ext2-ptcl-img.gz.aa";
      save(part_file, game_part);
      Log log;
      rombuild::Builder b;
      std::error_code ec;
      check(build(part_file, out3, log, b, game).empty() && zip_is(out3 / "vpmu_mpftest.zip") && from_zip(out3 / "vpmu_mpftest.zip", "mpf_config.bundle") == big,
            "... from the game partition's own file of the Clonezilla image");
      fs::remove(part_file, ec);
   }
   {
      const std::vector<fs::path> found = rombuild::Builder::find_software(updates);
      check(found.size() == 1 && found[0] == update, "a folder's build finds an MPF game's ISO image");
   }
#elif VPMU_FAST
   {
      Log log;
      rombuild::Builder b;
      check(build(update, out, log, b, game).find("Windows only") != std::string::npos, "an MPF game's update off Windows: refused in one line");
   }
#else
   {
      Log log;
      rombuild::Builder b;
      std::error_code ec;
      check(!build(update, out, log, b, game).empty() && !fs::exists(set, ec), "an MPF game's update with VPMU_FAST off: not built");
   }
#endif
}

// Add a game's page and its file dialog: every game the builder has a row for is on the page, once, with its maker, and
// the dialog shows its software
void test_choices()
{
   using namespace rombuild;
   const std::vector<Choice> rows = add_game_choices();
   const std::string shown = ";" + software_extensions() + ";";
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   const auto tank_row = std::find_if(rows.begin(), rows.end(), [](const Choice& row) {
      return row.maker == "American Pinball" && row.games.find("Galactic Tank Force") != std::string::npos;
   });
   check(tank_row != rows.end() && tank_row->only.empty() && tank_row->choose.find("experimental macOS") != std::string::npos
         && tank_row->games.find("Houdini") == std::string::npos,
      "the Mac choice labels Galactic Tank Force as experimental, without enabling other P-ROC games");
#endif
   auto listed = [&](const std::string& maker, const std::string& game, const std::string& software) {
      int times = 0;
      for (const Choice& row : rows)
         if (row.maker == maker && (", " + row.games + ",").find(", " + game + ",") != std::string::npos)
            times++;
      check(times == 1, "Add a game's page names " + maker + "'s " + game + " once (" + std::to_string(times) + ")");
      const size_t dot = software.rfind('.');
      if (dot != std::string::npos)
         check(shown.find(";" + software.substr(dot + 1) + ";") != std::string::npos, "the file dialog shows " + game + "'s software, " + software);
   };
   for (const CgcGame* g : { &pulp_fiction, &pulp_fiction_104, &cactus_canyon_115, &cactus_canyon_117, &medieval_madness, &attack_from_mars, &monster_bash })
      listed("Chicago Gaming", g->name, "");
   for (const PedrettiKit* g : pedretti_kits)
      for (const std::string& package : g->packages)
         listed("Pedretti Gaming", g->name, package);
   listed("Pedretti Gaming", totan::name, "");
   for (size_t i = 0; i < spooky_game_count; i++)
      listed("Spooky Pinball", spooky_games[i].name, std::string("1") + spooky_games[i].extension);
   for (const FastGame& g : spooky_godot_games)
      listed("Spooky Pinball", g.name, "1.looney");
   for (size_t i = 0; i < proc_game_count; i++)
      listed(proc_games[i].maker, proc_games[i].name, proc_games[i].package);
   for (size_t i = 0; i < pb_game_count; i++)
      listed(pb_games[i].maker, pb_games[i].name, pb_games[i].image);
#if VPMU_FAST
   for (size_t i = 0; i < fast_game_count; i++)
      listed("Barrels of Fun", fast_games[i].name, std::string(fast_games[i].package) + ".fun");
   for (size_t i = 0; i < mpf_game_count; i++)
      listed(mpf_games[i].maker, mpf_games[i].name, mpf_games[i].script ? "1.zip" : "1.iso");
#endif
   bool whole = true;
   for (const Choice& row : rows)
   {
#ifdef _WIN32
      whole = whole && row.choose.find("in VPMU for Windows") == std::string::npos;
#endif
      whole = whole && !row.maker.empty() && !row.choose.empty() && row.choose.find("()") == std::string::npos;
      // "Windows only" stands at MPF's games alone; a PC's games are made here, or say where they are
      const bool mpf = row.maker == "Haggis Pinball" || row.maker == "HEXA Pinball";
      const bool pc = row.maker == "Spooky Pinball" || row.maker == "American Pinball" || row.maker == "Dutch Pinball"
         || row.maker == "Pinball Brothers" || row.maker == "Heighway Pinball" || row.maker == "Barrels of Fun";
      const bool mac_tank = VPMU_MACOS_TANK_BUILD && row.maker == "American Pinball"
         && row.games == "Galactic Tank Force" && row.choose.find("experimental macOS") != std::string::npos;
      check(row.only == (mpf ? "Windows only, for now" : pc && !VPMU_SPOOKY_PROC && !mac_tank ? "Windows and Linux PCs only" : ""),
         row.maker + "'s games (" + row.games + "): where they run: " + (row.only.empty() ? "here" : row.only));
      if (u8(env_path("VPMU_TEST_CHOICES")) == "1")
         std::printf("   %s%s | %s | %s\n", row.maker.c_str(), row.only.empty() ? "" : (" (" + row.only + ")").c_str(), row.choose.c_str(), row.games.c_str());
   }
   check(whole, "Add a game's page: every row says what to choose here");
   if (u8(env_path("VPMU_TEST_CHOICES")) == "1")
      std::printf("   files: %s\n", shown.c_str());
}

// ---------- a Pinball Brothers game's update

// The maker's update over the version it goes over: that version's set and the update, chosen together or lying in one
// folder, make the newer version's set; the older set stays as it is
void test_pb_update(const fs::path& dir)
{
   using rombuild::PbGame;
   const PbGame* older = nullptr;
   const PbGame* newer = nullptr;
   for (size_t i = 0; i < rombuild::pb_game_count; i++)
   {
      const PbGame& g = rombuild::pb_games[i];
      if (std::string(g.set) == "alien_40")
         older = &g;
      if (std::string(g.set) == "alien_411")
         newer = &g;
      if (!g.over)
         continue;
      const bool there = std::any_of(rombuild::pb_games, rombuild::pb_games + rombuild::pb_game_count,
         [&g](const PbGame& o) { return std::string(o.set) == g.over; });
      check(there && g.update, std::string(g.set) + ": the version it goes over has a row, and the update a name");
   }
   check(older && newer, "Alien's sets are known");
   if (!older || !newer)
      return;
   uint32_t seed = 900;
   const auto programs = [&seed](const PbGame& g) {
      std::vector<std::pair<std::string, Bytes>> files;
      for (const auto& rom : g.roms)
         files.emplace_back(rom.name, with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
      return files;
   };
   const std::string base = "game/root/";
   const auto before = programs(*older), after = programs(*newer);
   const Bytes kept = noise(4000, 1), old_picture = noise(3000, 2), new_picture = noise(3500, 3), new_sound = noise(700, 4), twin = noise(90, 5);
   auto entries = before;
   entries.emplace_back(base + "game/alien/video/intro.mp4", kept);
   entries.emplace_back(base + "game/alien/pics/coil.png", old_picture);
   entries.emplace_back(base + "game/alien/pics/Lamp.png", twin);
   entries.emplace_back(base + "usr/lib/libm.so.6", noise(500, 6));
   std::sort(entries.begin(), entries.end());
   const Bytes without_threads = stored_zip_of(entries);   // as sets were before they held the threads library
   entries.emplace_back(base + "lib/libpthsem.so.20", noise(600, 7));
   std::sort(entries.begin(), entries.end());
   const Bytes set = stored_zip_of(entries);
   // as the maker packs it: "./" before the names
   std::vector<std::pair<std::string, Bytes>> packed;
   for (const auto& [name, data] : after)
      packed.emplace_back("./" + name.substr(base.size()), data);
   packed.emplace_back("./game/alien/pics/coil.png", new_picture);
   packed.emplace_back("./game/alien/pics/lamp.png", new_picture);
   packed.emplace_back("./game/alien/sfx/new.wav", new_sound);
   const Bytes update = tar_gz_files(packed);

   const fs::path in = dir / "pb-update", out = dir / "pb-update-out";
   fs::create_directories(in);
   const fs::path set_file = in / "my alien.zip", update_file = in / "pbap411.upd";
   save(set_file, set);
   save(update_file, update);
   check(rombuild::pb_game_of_set(set_file) == older && rombuild::pb_is_update(update_file) && !rombuild::pb_is_update(set_file),
      "a Pinball Brothers set and update are told by what they hold");

   const auto build = [](const std::vector<fs::path>& what, const fs::path& to, Log& log, bool known_only = false) {
      rombuild::Builder b;
      b.known_sets_only = known_only;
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
   const auto holds = [](const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; };
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   const auto right = [&](const fs::path& target) {
      std::map<std::string, Bytes> want(entries.begin(), entries.end());
      for (const auto& [name, data] : packed)
         want[base + name.substr(2)] = data;
      want.erase(base + "game/alien/pics/Lamp.png");   // lamp.png's older twin
      const Bytes made = load(target);
      std::vector<Entry> got;
      bool z64 = false;
      bool same = list_zip(made, got, z64) && got.size() == want.size();
      for (size_t i = 0; same && i < got.size(); i++)
         same = want.count(got[i].name) && entry_data(made, got[i]) == want[got[i].name] && got[i].crc == crc_of(want[got[i].name]);
      return same;
   };
   {
      Log log;
      const std::string r = build({ set_file, update_file }, out, log);
      check(r.rfind("built ", 0) == 0 && right(out / "alien_411.zip"), "the update over the set: the newer version's set, each file as it should be: " + r);
      check(load(set_file) == set && !fs::exists(out / "alien_40.zip"), "the older set stays as it is");
      if (failures)
         log.show();
   }
   {
      Log log;
      const std::string r = build({ update_file }, dir / "pb-update-alone", log);
      check(holds(r, "holds only what changed") && holds(r, "alien_40.zip"), "the update alone says what else it needs: " + r);
   }
   {
      const fs::path beside = dir / "pb-update-beside";
      fs::create_directories(beside);
      save(beside / "alien_40.zip", set);
      save(beside / "pbap411.upd", update);
      Log log;
      const std::string r = build({ beside / "pbap411.upd" }, dir / "pb-update-beside-out", log);
      check(r.rfind("built ", 0) == 0 && right(dir / "pb-update-beside-out" / "alien_411.zip"), "the set beside the update is taken: " + r);
      // the set where a build put it
      const fs::path placed = dir / "pb-update-placed";
      fs::create_directories(placed);
      save(placed / "alien_40.zip", set);
      Log second;
      const std::string r2 = build({ update_file }, placed, second);
      check(r2.rfind("built ", 0) == 0 && right(placed / "alien_411.zip") && load(placed / "alien_40.zip") == set,
         "the set in the output folder is taken, and stays: " + r2);
      Log third;
      const std::string r3 = build({ placed / "alien_411.zip", update_file }, out, third);
      check(holds(r3, "goes over Alien 4.0"), "an update over the version it makes: refused: " + r3);
   }
   {
      // a set without the threads library: made on Windows, with a line that it plays there only and what to do; on Linux
      // it is refused, and says the same
      const fs::path older_set = dir / "pb-older" / "alien_40.zip", to = dir / "pb-older-out";
      fs::create_directories(older_set.parent_path());
      save(older_set, without_threads);
      Log log, log2;
      const std::string r = build({ older_set }, to, log), r2 = build({ older_set, update_file }, to, log2);
#ifdef _WIN32
      check(r.rfind("built ", 0) == 0 && r2.rfind("built ", 0) == 0, "an older set, alone and with the update: made: " + r + " / " + r2);
      const auto told = [&holds](const Log& l, const std::string& what) {
         return std::count_if(l.lines.begin(), l.lines.end(), [&](const std::string& s) {
                   return holds(s, "plays on Windows only") && holds(s, "To play it on Linux too") && holds(s, what);
                }) == 1;
      };
      check(told(log, older->image) && told(log2, std::string(older->image) + " and " + newer->update),
         "each says once that it plays on Windows only, and what a set for both is made from");
      Log log3, log4;
      const std::string r3 = build({ set_file }, dir / "pb-both-out", log3), r4 = build({ set_file, update_file }, dir / "pb-both-out", log4);
      check(r3.rfind("built ", 0) == 0 && r4.rfind("built ", 0) == 0 && !log3.has("plays on Windows only") && !log4.has("plays on Windows only"),
         "a set with the library says nothing of it: " + r3 + " / " + r4);
#else
      check(holds(r, "plays on Windows only") && holds(r, older->image) && holds(r2, "plays on Windows only") && holds(r2, newer->update)
            && !fs::exists(to / "alien_40.zip") && !fs::exists(to / "alien_411.zip"), "an older set, alone and with the update: refused on Linux: " + r + " / " + r2);
#endif
   }
   {
      const fs::path ready = dir / "pb-ready";
      Log log, again;
      const std::string r = build({ set_file }, ready, log);
      check(r.rfind("built ", 0) == 0 && load(ready / "alien_40.zip").size() == set.size() && rombuild::pb_game_of_set(ready / "alien_40.zip") == older,
         "a set made already goes where the set goes, under its name: " + r);
      const std::string r2 = build({ ready / "alien_40.zip" }, ready, again);
      check(r2.rfind("built ", 0) == 0 && again.has("where the set goes already"), "a set where it goes already stays: " + r2);
      Bytes damaged = set;
      std::vector<Entry> list;
      bool z64 = false;
      list_zip(damaged, list, z64);
      for (const Entry& en : list)
         if (en.name == base + "game/alien/video/intro.mp4")
            damaged[static_cast<size_t>(en.offset) + 30 + en.name.size() + 100] ^= 0x55;
      const fs::path bad = in / "alien_40.zip";
      save(bad, damaged);
      Log log2, log3;
      const std::string r3 = build({ bad }, dir / "pb-ready-bad", log2), r4 = build({ bad, update_file }, dir / "pb-ready-bad", log3);
      check(r3.rfind("built ", 0) != 0 && r4.rfind("built ", 0) != 0 && !fs::exists(dir / "pb-ready-bad" / "alien_40.zip")
            && !fs::exists(dir / "pb-ready-bad" / "alien_411.zip"), "a damaged set: neither copied nor updated: " + r3);
   }
   {
      auto other = packed;
      other[0].second.push_back(0);
      const fs::path newest = in / "pbap500.upd";
      save(newest, tar_gz_files(other));
      Log log, log2;
      check(holds(build({ set_file, newest }, out, log), "not an update PinMAME has a set for yet"), "an update of a version with no set says so");
      check(holds(build({ set_file, newest, update_file }, out, log2), "Choose one update"), "two updates at once: refused");
      other = packed;
      other.emplace_back("../../outside.txt", twin);
      save(newest, tar_gz_files(other));
      Log log3;
      check(holds(build({ set_file, newest }, out, log3), "outside the machine's folders"), "an update with a path out of its folders: refused");
      other = packed;
      other[0].second[100] ^= 1;   // the right size, other bytes
      save(newest, tar_gz_files(other));
      Log log4;
      const fs::path bad = dir / "pb-update-bad";
      const std::string r = build({ set_file, newest }, bad, log4);
      check(holds(r, "do not match the set") && !fs::exists(bad / "alien_411.zip"), "a damaged update makes no set: " + r);
   }
#else
   Log log;
   check(holds(build({ set_file, update_file }, out, log), "Windows and Linux PCs only"), "Windows and Linux PCs only, for now, and it says so");
   const std::string no = "Alien runs on Windows and Linux PCs only for now.";
   check(build({ set_file }, out, log) == no && build({ update_file }, out, log) == no, "its set alone and its update alone too");
   save(in / "renamed.upd", update);
   check(holds(build({ in / "renamed.upd" }, out, log), "Windows and Linux PCs only"), "an update of another name too");
   save(in / "zipped.zip", stored_zip("files/pbap411.upd", update));
   check(build({ in / "zipped.zip" }, out, log) == no, "and one in a zip");
   save(in / older->image, kept);
   check(build({ in / older->image }, out, log) == no, "and the maker's restore image, by its name");
   check(!fs::exists(out), "nothing is made");
#endif
}

// Alien 4.14 goes over 4.11, whose update holds files 4.14's does not: 4.0 and 4.14 alone ask for it, and a set made
// without it (as the builder made them before) is told and, in a folder's build, made again
void test_pb_between(const fs::path& dir)
{
   using rombuild::PbGame;
   const auto row = [](const char* set) -> const PbGame* {
      for (size_t i = 0; i < rombuild::pb_game_count; i++)
         if (std::string(rombuild::pb_games[i].set) == set)
            return &rombuild::pb_games[i];
      return nullptr;
   };
   const PbGame *const v40 = row("alien_40"), *const v411 = row("alien_411"), *const v414 = row("alien_414");
   check(v40 && v411 && v414 && std::string(v411->over) == "alien_40" && std::string(v414->over) == "alien_411" && v414->between.name
         && !v411->between.name, "Alien 4.14 goes over 4.11, which goes over 4.0");
   if (!v40 || !v411 || !v414)
      return;
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   using Files = std::map<std::string, Bytes>;
   uint32_t seed = 970;
   const std::string base = "game/root/", intro = v414->between.name;
   const auto programs = [&seed](const PbGame& g) {
      Files files;
      for (const auto& rom : g.roms)
         files[rom.name] = with_crc(static_cast<size_t>(rom.size), rom.crc, seed++);
      return files;
   };
   const auto packed = [&base](const Files& files) {
      std::vector<std::pair<std::string, Bytes>> list;
      for (const auto& [name, data] : files)
         list.emplace_back("./" + name.substr(base.size()), data);
      return tar_gz_files(list);
   };
   const auto zipped = [](const Files& files) { return stored_zip_of(std::vector<std::pair<std::string, Bytes>>(files.begin(), files.end())); };
   const auto lay = [](Files under, const Files& over) {
      for (const auto& [name, data] : over)
         under[name] = data;
      return under;
   };
   Files first = programs(*v40), middle = programs(*v411), last = programs(*v414);
   first[intro] = noise(900, 401);
   first[base + "game/alien/only40.png"] = noise(901, 402);
   first[base + "lib/libpthsem.so.20"] = noise(600, 403);
   middle[intro] = with_crc(static_cast<size_t>(v414->between.size), v414->between.crc, 404);
   last[base + "game/alien/media/pics/service/bg.png"] = noise(902, 405);
   const Files want = lay(lay(first, middle), last);
   Files leftovers = middle;   // the maker's: not in a set
   leftovers[base + "tmp/mnt/usb/pbap40.upd.install.sh"] = noise(133, 406);
   leftovers[base + "etc/init.d/S02pinprog"] = noise(50, 407);

   const fs::path in = dir / "pb-between", out = dir / "pb-between-out";
   fs::create_directories(in / "game");
   const fs::path set40 = in / "forty.zip", up411 = in / "middle.upd", up414 = in / "last.upd", old = in / "old.zip";
   save(set40, zipped(first));
   save(up411, packed(leftovers));
   save(up414, packed(last));
   save(old, zipped(lay(first, last)));
   const auto build = [](const std::vector<fs::path>& what, const fs::path& to, Log& log, bool keep = false) {
      rombuild::Builder b;
      b.keep_existing = keep;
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
   const auto holds = [](const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; };
   const auto right = [&want](const fs::path& target) {
      const Bytes made = load(target);
      std::vector<Entry> got;
      bool z64 = false;
      bool same = list_zip(made, got, z64) && got.size() == want.size();
      for (size_t i = 0; same && i < got.size(); i++)
      {
         const auto it = want.find(got[i].name);
         same = it != want.end() && entry_data(made, got[i]) == it->second;
      }
      return same;
   };
   Log log, log2, log3, log4, log5, log6;
   std::string r = build({ set40, up414 }, out, log);
   check(holds(r, "goes over Alien 4.11") && holds(r, "pbap411.upd") && holds(r, "does not hold") && !fs::exists(out / "alien_414.zip"),
      "4.0 and 4.14's update alone: asks for 4.11's, and why: " + r);
   r = build({ up414, set40, up411 }, out, log2);
   check(r.rfind("built ", 0) == 0 && right(out / "alien_414.zip") && !rombuild::pb_set_lacks_update(*v414, out / "alien_414.zip"),
      "4.0 with both updates: 4.14's set, 4.11's files in it, and nothing of the maker's /tmp or /etc: " + r);
   check(rombuild::pb_game_of_set(old) == v414 && rombuild::pb_set_lacks_update(*v414, old) && !rombuild::pb_set_lacks_update(*v40, set40),
      "a 4.14 set made without 4.11 is told");
   r = build({ old }, dir / "pb-between-old", log3);
   check(r.rfind("built ", 0) == 0 && log3.has("was made without pbap411.upd"), "added as it is, it says so: " + r);
   // a folder's build keeps a set that is right, and makes one without 4.11's files again
   r = build({ up414, set40, up411 }, dir / "pb-between-old", log4, true);
   check(r.rfind("built ", 0) == 0 && log4.has("was made without pbap411.upd") && right(dir / "pb-between-old" / "alien_414.zip"),
      "where such a set is, a folder's build makes it again: " + r);
   r = build({ up414, set40, up411 }, dir / "pb-between-old", log5, true);
   check(holds(r, "already") && !log5.has("was made without"), "and keeps the right one: " + r);
   r = build({ out / "alien_414.zip" }, dir / "pb-between-copy", log6);
   check(r.rfind("built ", 0) == 0 && !log6.has("was made without"), "a right set says nothing of it: " + r);
#endif
}


// Queen: its restore image's backup lies in pieces; and its newest update goes over another update, not over the image
void test_pb_queen(const fs::path& dir)
{
   using rombuild::PbGame;
   const auto row = [](const char* set) -> const PbGame* {
      for (size_t i = 0; i < rombuild::pb_game_count; i++)
         if (std::string(rombuild::pb_games[i].set) == set)
            return &rombuild::pb_games[i];
      return nullptr;
   };
   const PbGame *const q20 = row("queen_20"), *const q204 = row("queen_204"), *const q210 = row("queen_210");
   check(q20 && q204 && q210 && q20->backup && !q20->over && std::string(q204->over) == "queen_20" && std::string(q210->over) == "queen_204",
      "Queen's sets are known: 2.10 goes over 2.04, 2.04 over 2.0");
   if (!q20 || !q204 || !q210)
      return;
   const fs::path in = dir / "pb-queen";
   fs::create_directories(in);

   // the restore image, its backup in `pieces`
   const auto restore_image = [&](const std::string& name, const std::vector<Bytes>& pieces) {
      constexpr size_t sector = 2048;
      Bytes iso(25 * sector, 0);
      const auto put = [&iso](size_t at, const Bytes& b) { std::memcpy(iso.data() + at, b.data(), b.size()); };
      for (const auto& [s, type] : { std::pair<size_t, uint8_t> { 16, uint8_t(1) }, { 17, uint8_t(2) }, { 18, uint8_t(255) } })
      {
         iso[s * sector] = type;
         std::memcpy(&iso[s * sector + 1], "CD001", 5);
      }
      std::memcpy(&iso[17 * sector + 88], "%/E", 3);
      put(17 * sector + 156, iso_record(20, sector, 2, std::string(1, '\0')));
      const std::string path = q20->backup;   // /home/partimag/<image>/<file>.aa
      std::vector<std::string> parts;
      for (size_t from = 1; from < path.size();)
      {
         const size_t end = std::min(path.find('/', from), path.size());
         parts.push_back(path.substr(from, end - from));
         from = end + 1;
      }
      uint32_t at = 25;
      std::vector<Bytes> files;
      for (size_t i = 0; i < pieces.size(); i++)
      {
         std::string file = parts[3];
         file.back() = static_cast<char>('a' + i);
         files.push_back(iso_record(at, static_cast<uint32_t>(pieces[i].size()), 0, file + ";1"));
         Bytes padded = pieces[i];
         padded.resize((padded.size() + sector - 1) / sector * sector + sector, 0xEE);   // a sector of something else after each
         iso.insert(iso.end(), padded.begin(), padded.end());
         at += static_cast<uint32_t>(padded.size() / sector);
      }
      for (uint32_t d = 0; d < 4; d++)
      {
         std::vector<Bytes> records { iso_record(20 + d, sector, 2, std::string(1, '\0')), iso_record(d ? 19 + d : 20, sector, 2, std::string(1, '\1')) };
         if (d < 3)
            records.push_back(iso_record(21 + d, sector, 2, parts[d]));
         else
            records.insert(records.end(), files.begin(), files.end());
         size_t o = (20 + d) * sector;
         for (const Bytes& r : records)
         {
            put(o, r);
            o += r.size();
         }
      }
      save(in / name, iso);
      return in / name;
   };
   int used = 0;
   const Bytes packed = gzip_stored(ext2_image({ "home/" }, { { "home/a.txt", noise(3000, 300) } }, 400, used));
   const auto cut = [&packed](size_t from, size_t to) {
      return Bytes(packed.begin() + static_cast<std::ptrdiff_t>(from), packed.begin() + static_cast<std::ptrdiff_t>(std::min(to, packed.size())));
   };
   // the first piece ends before the file system's first 2 KB do, the second in the middle of its inodes
   const fs::path three = restore_image("three.iso", { cut(0, 700), cut(700, 6000), cut(6000, packed.size()) });
   const fs::path one = restore_image("one.iso", { packed });
   const fs::path short_one = restore_image("short.iso", { cut(0, 700) });
   for (const fs::path& p : { three, one, short_one })
      check(rombuild::pb_game_of_image(p) == q20, p.filename().string() + ": Queen's restore image, by its backup's first piece");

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
   const auto holds = [](const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; };
   uint32_t seed = 950;
   const std::string base = "game/root/", vo = "game/queen/audio/Audio_Master_Files/VO/";
   using Files = std::vector<std::pair<std::string, Bytes>>;
   const auto programs = [&seed](const PbGame& g) {
      Files files;
      for (const auto& rom : g.roms)
         files.emplace_back(std::string(rom.name).substr(10), with_crc(static_cast<size_t>(rom.size), rom.crc, seed++));
      return files;
   };
   const auto set_of = [&base](const std::map<std::string, Bytes>& files) {
      Files named;
      for (const auto& [name, data] : files)
         named.emplace_back(base + name, data);
      return stored_zip_of(named);
   };
   const auto lay = [](std::map<std::string, Bytes>& under, const Files& over) {
      for (const auto& [name, data] : over)
         if (name.rfind("etc/", 0) != 0)
            under[name] = data;
   };
   Files first = programs(*q20), middle = programs(*q204), last = programs(*q210);
   first.emplace_back("game/queen/pics/a.png", noise(900, 301));
   first.emplace_back("game/queen/pics/b.png", noise(901, 302));
   first.emplace_back(vo + "VO_SuperJackpotV2b.ogg", noise(902, 303));
   first.emplace_back("lib/libpthsem.so.20", noise(600, 304));
   middle.emplace_back("etc/init.d/S02pinprog", noise(50, 305));
   middle.emplace_back("etc/pinball.conf", noise(20, 306));
   middle.emplace_back("game/queen/pics/a.png", noise(903, 307));
   middle.emplace_back("game/queen/sfx/only204.ogg", noise(904, 308));
   middle.emplace_back(vo + "VO_SuperJackpotV2B.ogg", noise(905, 309));
   last.emplace_back("game/queen/pics/b.png", noise(906, 310));
   std::map<std::string, Bytes> want;
   lay(want, first);
   const Bytes set20 = set_of(want);
   lay(want, middle);
   want[vo + "VO_SuperJackpotV2b.ogg"] = want[vo + "VO_SuperJackpotV2B.ogg"];   // the newer one, under the name the game opens
   want.erase(vo + "VO_SuperJackpotV2B.ogg");
   const auto want204 = want;
   lay(want, last);
   const Bytes up204 = tar_gz_files(middle), up210 = tar_gz_files(last);
   const fs::path set_file = in / "queen set.zip", a = in / "a.upd", b = in / "b.upd";
   save(set_file, set20);
   save(a, up204);
   save(b, up210);
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   {
      Log log, log2, log3;
      std::string r = build({ three }, dir / "pb-queen-iso", log), r1 = build({ one }, dir / "pb-queen-iso", log2);
      check(holds(r, "has no /game/queen") && holds(r1, "has no /game/queen") && log.has("and the 2 after it") && !log2.has("after it"),
         "a backup in three pieces reads as one in one piece does: " + r + " / " + r1);
      r = build({ short_one }, dir / "pb-queen-iso", log3);
      check(r.rfind("built ", 0) != 0 && !holds(r, "has no /game/queen") && !fs::exists(dir / "pb-queen-iso" / "queen_20.zip"), "one that ends after its first: " + r);
   }
   const auto right = [&base](const fs::path& target, const std::map<std::string, Bytes>& files) {
      const Bytes made = load(target);
      std::vector<Entry> got;
      bool z64 = false;
      bool same = list_zip(made, got, z64) && got.size() == files.size();
      for (size_t i = 0; same && i < got.size(); i++)
      {
         const auto it = files.find(got[i].name.substr(std::min(base.size(), got[i].name.size())));
         same = it != files.end() && got[i].name.rfind(base, 0) == 0 && entry_data(made, got[i]) == it->second;
      }
      return same;
   };
   const fs::path out = dir / "pb-queen-out";
   {
      Log log;
      const std::string r = build({ set_file, a }, out / "204", log);
      check(r.rfind("built ", 0) == 0 && right(out / "204" / "queen_204.zip", want204),
         "2.04 over 2.0's set: no start scripts, and a sound with a twin under the name the game opens: " + r);
      if (failures)
         log.show();
   }
   {
      Log log;
      const std::string r = build({ b, set_file, a }, out / "both", log);
      check(r.rfind("built ", 0) == 0 && right(out / "both" / "queen_210.zip", want) && !fs::exists(out / "both" / "queen_204.zip"),
         "both updates over 2.0's set, in any order: 2.10's set: " + r);
      if (failures)
         log.show();
   }
   {
      Log log;
      const std::string r = build({ b, out / "204" / "queen_204.zip" }, out / "over204", log);
      check(r.rfind("built ", 0) == 0 && right(out / "over204" / "queen_210.zip", want), "2.10 over 2.04's set: the same: " + r);
   }
   {
      Log log;
      const std::string r = build({ b, set_file }, out / "gap", log);
      check(holds(r, "goes over Queen 2.04") && holds(r, q204->update) && !fs::exists(out / "gap"), "2.10 and 2.0 alone: asks for the update between: " + r);
      Log log2;
      const std::string r2 = build({ a, b }, out / "gap", log2);
      check(holds(r2, "holds only what changed") && holds(r2, q20->image), "both updates and no game: asks for it: " + r2);
      Log log3;
      const std::string r3 = build({ a, out / "both" / "queen_210.zip" }, out / "gap", log3);
      check(holds(r3, "goes over Queen 2.0"), "an update over a newer version: refused: " + r3);
   }
   {
      const fs::path beside = dir / "pb-queen-beside";
      fs::create_directories(beside);
      save(beside / "queen_20.zip", set20);
      save(beside / q204->update, up204);
      save(beside / q210->update, up210);
      Log log;
      const std::string r = build({ beside / q210->update }, out / "beside", log);
      check(r.rfind("built ", 0) == 0 && right(out / "beside" / "queen_210.zip", want), "2.04's update and 2.0's set beside 2.10's update are taken: " + r);
      save(beside / q204->update, up210);
      Log log2;
      const std::string r2 = build({ beside / q210->update }, out / "wrong", log2);
      check(holds(r2, "is not Queen 2.04's update") && !fs::exists(out / "wrong"), "another file under that name: refused: " + r2);
   }
#endif
}

// Predator: the maker's whole update and the newest, told by their first file; its libraries out of Debian's packages
void test_pb_whole(const fs::path& dir)
{
   static const char packed[] =
      "\xfd\x37\x7a\x58\x5a\x00\x00\x04\xe6\xd6\xb4\x46\x02\x00\x21\x01\x16\x00\x00\x00\x74\x2f\xe5\xa3\xe0\x04\x37\x00"
      "\x27\x5d\x00\x22\x19\x48\x46\xb8\xca\x68\x89\x37\x00\xda\xe7\x89\x1b\x14\x08\x55\x23\xa5\xad\xbb\x01\x0a\x5b\x7e"
      "\xe3\xf8\xca\xb5\x3c\xcd\x5b\x49\x41\x00\xf5\xb3\x73\x00\x00\x00\x32\xf6\xfb\x44\x5c\xe2\x47\xee\x00\x01\x43\xb8"
      "\x08\x00\x00\x00\x25\xc7\x9a\xaf\xb1\xc4\x67\xfb\x02\x00\x00\x00\x00\x04\x59\x5a";
   const uint8_t* const xz = reinterpret_cast<const uint8_t*>(packed);
   const size_t xz_size = sizeof(packed) - 1;
   std::string want;
   for (int i = 0; i < 40; i++)
      want += "Debian packs its files so. ";
   const Bytes got = rombuild::unxz(xz, xz_size, 1 << 20);
   check(std::string(got.begin(), got.end()) == want, "an .xz unpacks");
   int refused = 0;
   Bytes wrong(xz, xz + xz_size);
   wrong[0] ^= 1;
   for (const auto& [d, n, limit] : { std::tuple<const uint8_t*, size_t, size_t> { xz, xz_size / 2, 1 << 20 }, { xz, xz_size, 100 }, { wrong.data(), wrong.size(), 1 << 20 } })
      try
      {
         rombuild::unxz(d, n, limit);
      }
      catch (const std::exception&)
      {
         refused++;
      }
   check(refused == 3, "one cut short, past the limit or of another kind does not");
#if VPMU_FAST
   const auto row = std::find_if(rombuild::pb_games, rombuild::pb_games + rombuild::pb_game_count, [](const rombuild::PbGame& g) { return g.whole != 0; });
   check(row != rombuild::pb_games + rombuild::pb_game_count && !row->packages.empty(), "Predator has its row and its packages");
   if (row == rombuild::pb_games + rombuild::pb_game_count)
      return;
   std::set<std::string> names;
   bool good = true;
   for (const rombuild::KitPart& p : row->packages)
      good = good && p.kind == rombuild::KitPart::deb && p.take && *p.take && p.size > 0 && std::string(p.sha256).size() == 64
         && std::string(p.url).rfind("https://snapshot.debian.org/archive/debian/", 0) == 0 && names.insert(p.file).second;
   check(good, "each package: a pinned address, a size, a SHA-256, what is taken of it");
   check(std::any_of(names.begin(), names.end(), [](const std::string& n) { return n.rfind("libpth", 0) == 0; }),
      "the threads library is among them everywhere: a set made on Windows plays on Linux too");
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   const std::string program = std::string(row->roms[0].name).substr(10);
   const fs::path in = dir / "pb-whole", alone = dir / "pb-whole-alone";
   fs::create_directories(in);
   fs::create_directories(alone);
   const Bytes whole = tar_gz_files({ { program, noise(static_cast<size_t>(row->whole), 71) }, { "opt/game/media/a.png", noise(500, 72) } });
   const Bytes newer = tar_gz_files({ { program, noise(static_cast<size_t>(row->roms[0].size), 73) } });
   save(in / row->image, whole);
   save(in / row->update, newer);
   save(alone / "a.upd", whole);
   save(alone / "b.upd", newer);
   const auto said = [&](const std::vector<fs::path>& what, std::string* asked = nullptr) {
      rombuild::Builder b;
      if (asked)
         b.may_download = [asked](const std::string& q) { *asked = q; return false; };
      try
      {
         return std::string("built ") + b.build(what, dir / "pb-whole-out");
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
   };
   const auto holds = [](const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; };
   std::string r = said({ alone / "b.upd" });
   check(holds(r, "holds only what changed") && holds(r, row->image), "the newest update alone asks for the whole game: " + r);
   r = said({ alone / "a.upd" });
   check(holds(r, "an older version") && holds(r, row->update), "the whole game alone asks for the newest update: " + r);
   for (const auto& what : { std::vector<fs::path> { in / row->update }, { in / row->image }, { alone / "b.upd", alone / "a.upd" } })
   {
      std::string asked;
      r = said(what, &asked);
      check(holds(asked, "snapshot.debian.org") && holds(r, "does not ship") && holds(r, row->packages[0].url), "both: Debian's packages are asked for, and a no names them");
      check(holds(asked, "nothing is installed on this PC"), "the question says that nothing is installed");
   }
   rombuild::Builder finder;
   const std::vector<fs::path> found = finder.find_software(in);
   check(found.size() == 1 && found[0].filename() == row->update, "a folder with both is one game");
#else
   const fs::path in = dir / "pb-whole", out = dir / "pb-whole-out";
   fs::create_directories(in);
   const Bytes part = tar_gz_files({ { std::string(row->roms[0].name).substr(10), noise(500, 71) } });
   for (const char* const name : { row->image, row->update })
      save(in / name, part);
   const auto said = [&](const std::vector<fs::path>& what) {
      bool asked = false;
      rombuild::Builder b;
      b.may_download = [&asked](const std::string&) { asked = true; return false; };
      try
      {
         return "built " + b.build(what, out);
      }
      catch (const std::exception& x)
      {
         return (asked ? "asked, then: " : "") + std::string(x.what());
      }
   };
   const std::string no = "Predator runs on Windows and Linux PCs only for now.";
   check(said({ in / row->image, in / row->update }) == no && said({ in / row->image }) == no && said({ in / row->update }) == no && !fs::exists(out),
      "Predator: Windows and Linux PCs only, for now, and nothing is asked for");
#endif
#endif
}

// Heighway Pinball's Alien: the image of its whole disk, packed with gzip or not, told by its MBR's signature
void test_pb_disk(const fs::path& dir)
{
   const auto row = std::find_if(rombuild::pb_games, rombuild::pb_games + rombuild::pb_game_count,
      [](const rombuild::PbGame& g) { return std::string(g.set) == "alienh_14"; });
   check(row != rombuild::pb_games + rombuild::pb_game_count && row->disk && row->root == 2 && !row->backup, "Heighway's Alien has its row");
   if (row == rombuild::pb_games + rombuild::pb_game_count)
      return;
   Bytes disk(64 * 512, 0);
   const auto put = [&disk](size_t at, uint32_t v) { for (int i = 0; i < 4; i++) disk[at + size_t(i)] = uint8_t(v >> (8 * i)); };
   put(440, row->disk);
   disk[446] = 0x80;
   disk[450] = disk[466] = 0x83;
   put(454, 8); put(458, 8);
   put(470, 16); put(474, 48);
   disk[510] = 0x55;
   disk[511] = 0xAA;
   const fs::path in = dir / "pb-disk";
   fs::create_directories(in);
   save(in / "alien.img.gz", gzip_stored(disk));
   save(in / "alien.img", disk);
   check(rombuild::pb_game_of_image(in / "alien.img.gz") == &*row && rombuild::pb_game_of_image(in / "alien.img") == &*row, "its disk's image is told, packed or not");
#if VPMU_SPOOKY_PROC && !defined(__APPLE__)
   const auto said = [&](const char* file) {
      rombuild::Builder b;
      try
      {
         return std::string("built ") + b.build(std::vector<fs::path> { in / file }, dir / "pb-disk-out");
      }
      catch (const std::exception& x)
      {
         return std::string(x.what());
      }
   };
   std::string r = said("alien.img.gz");
   check(r.find("partition 2 is not an ext file system") != std::string::npos, "a disk whose root is something else makes no set: " + r);
   disk.resize(10 * 512);
   save(in / "short.img.gz", gzip_stored(disk));
   r = said("short.img.gz");
   check(r.find("ends before its root partition") != std::string::npos, "nor one that ends before it: " + r);
#else
   save(in / "hpa18.upd", tar_gz_files({ { "./game/a.png", noise(500, 74) } }));
   for (const char* const file : { "alien.img.gz", "alien.img", "hpa18.upd" })
   {
      std::string r = "built";
      try
      {
         rombuild::Builder b;
         b.build(std::vector<fs::path> { in / file }, dir / "pb-disk-out");
      }
      catch (const std::exception& x)
      {
         r = x.what();
      }
      check(r == "Alien runs on Windows and Linux PCs only for now." && !fs::exists(dir / "pb-disk-out"),
         std::string(file) + ": Windows and Linux PCs only, for now: " + r);
   }
#endif
   put(440, row->disk ^ 1);
   save(in / "other.img.gz", gzip_stored(disk));
   check(!rombuild::pb_game_of_image(in / "other.img.gz"), "another disk's image is not");
}

// --spike2-devices <folder of VPMU's sets> <file>: writes rombuild/spike2_devices.txt, the devices of every Spike 2 set VPMU
// has (spike2_tables.h), out of the sets' own programs. To run again when a set is added
int write_spike2_devices(const fs::path& sets, const fs::path& file)
{
   std::vector<std::pair<std::string, std::string>> out;   // a list of devices, and the sets it is of
   int bad = 0;
   for (size_t i = 0; i < rombuild::spike2_set_count; i++)
   {
      const rombuild::Spike2Set& s = rombuild::spike2_sets[i];
      if (std::strstr(s.title, " MOD"))
         continue;   // a custom of another one of them
      const fs::path zip = sets / path_u8(std::string(s.set) + ".zip");
      std::string text;
      try
      {
         const auto open = [&zip] { return rombuild::open_file_stream(zip); };
         const auto stream = open();
         for (const rombuild::ZipMember& m : rombuild::list_zip(*stream, static_cast<int64_t>(fs::file_size(zip)), s.set))
            if (m.name == "game")
               text = rombuild::spike2_devices_text(rombuild::spike2_devices_of(rombuild::read_zip_member(open, m, m.name)));
      }
      catch (const std::exception& x)
      {
         std::printf("%s: %s\n", s.set, x.what());
      }
      if (text.empty())
      {
         std::printf("%s: no devices read\n", s.set);
         bad++;
         continue;
      }
      const auto same = std::find_if(out.begin(), out.end(), [&text](const auto& o) { return o.first == text; });
      if (same != out.end())
         same->second += std::string(" ") + s.set;
      else
         out.push_back({ text, s.set });
   }
   std::string all;
   for (const auto& o : out)
      all += "set " + o.second + "\n" + o.first;
   if (bad || !write_file(file, all))
      return 1;
   std::printf("%zu lists, %zu bytes\n", out.size(), all.size());
   return 0;
}

int main(int argc, char** argv)
{
   if (argc == 4 && std::string(argv[1]) == "--spike2-devices")
      return write_spike2_devices(path_u8(argv[2]), path_u8(argv[3]));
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
   test_spike_cards(dir);
   test_custom_cards(dir);
   test_update_packages(dir);
   test_folder(dir);
   test_choices();
   test_keys();
   test_pkg(dir);
   test_openpgp(dir);
   test_ready_set(dir);
   test_ready_set_bop2(dir);
   test_ready_set_gtf(dir);
   test_ready_set_spooky(dir);
   test_pyinstaller();
   test_backup(dir);
   test_iso(dir);
   test_pb_update(dir);
   test_pb_between(dir);
   test_pb_queen(dir);
   test_pb_disk(dir);
   test_pb_whole(dir);
   test_signed(dir);
   test_fast(dir);
   test_mpf(dir);
   test_spooky_godot(dir);
   std::printf("%d passed, %d failed\n", passes, failures);
   return failures ? 1 : 0;
}
