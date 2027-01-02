// license:BSD-3-Clause

// The ROM builder's engine: the image read in forward passes, its partitions and file systems (ext2/3/4, FAT's root
// directory, a disk image nested in a file), a Stern .spk package, the zip written, and a folder's build

#include "internal.h"
#include "package.h"
#include "unity.h"
#include "../sha256.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cstring>
#include <ctime>
#include <thread>
#include <tuple>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/stdio.h>
#endif
#endif

namespace rombuild
{

fs::path Builder::records_dir;

std::string hex8(uint32_t v)
{
   char b[9];
   std::snprintf(b, sizeof(b), "%08x", v);
   return b;
}

int64_t size_of(const Bytes& inode)
{
   int64_t s = U32(inode, 4);
   if ((U16(inode, 0) & 0xF000) == 0x8000)
      s |= static_cast<int64_t>(U32(inode, 108)) << 32;
   return s;
}

bool walk_less(const std::string& a, const std::string& b)
{
   const std::vector<std::string> x = split(a, '/'), y = split(b, '/');
   for (size_t i = 0;; i++)
   {
      const bool last_x = i == x.size() - 1, last_y = i == y.size() - 1;
      if (last_x != last_y)
         return last_x;
      const int c = x[i].compare(y[i]);
      if (c != 0 || last_x)
         return c < 0;
   }
}

std::shared_ptr<Nest> Nest::of(const std::vector<uint32_t>& blocks, int64_t part_start, int block_size, int64_t size)
{
   auto n = std::make_shared<Nest>();
   n->length = size;
   const int64_t count = static_cast<int64_t>(blocks.size());
   for (int64_t i = 0; i < count;)
   {
      int64_t j = i + 1;
      if (blocks[static_cast<size_t>(i)] == 0)
      {
         i = j;
         continue;
      }
      while (j < count && blocks[static_cast<size_t>(j)] == blocks[static_cast<size_t>(j - 1)] + 1)
         j++;
      n->runs.push_back({ i * block_size, part_start + static_cast<int64_t>(blocks[static_cast<size_t>(i)]) * block_size,
         std::min((j - i) * block_size, size - i * block_size) });
      i = j;
   }
   return n;
}

// ---------- the zip being written

#ifdef _WIN32
OutFile::OutFile(const fs::path& p, bool exclusive)
{
   HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, exclusive ? CREATE_NEW : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
   if (h == INVALID_HANDLE_VALUE)
      throw BuildError(u8(p) + " can not be written.");
   m_f = reinterpret_cast<std::FILE*>(h);
}
OutFile::~OutFile() { close(); }
void OutFile::close()
{
   if (m_f)
      CloseHandle(reinterpret_cast<HANDLE>(m_f));
   m_f = nullptr;
}
void OutFile::seek(int64_t at)
{
   LARGE_INTEGER li;
   li.QuadPart = at;
   if (!SetFilePointerEx(reinterpret_cast<HANDLE>(m_f), li, nullptr, FILE_BEGIN))
      throw BuildError("The zip can not be written.");
}
void OutFile::set_length(int64_t n)
{
   seek(n);
   if (!SetEndOfFile(reinterpret_cast<HANDLE>(m_f)))
      throw BuildError("The zip can not be written (no room for it?).");
}
void OutFile::write(const void* b, size_t n)
{
   const auto* p = static_cast<const uint8_t*>(b);
   while (n > 0)
   {
      DWORD done = 0;
      const DWORD part = static_cast<DWORD>(std::min<size_t>(n, 1 << 24));
      if (!WriteFile(reinterpret_cast<HANDLE>(m_f), p, part, &done, nullptr) || done == 0)
         throw BuildError("The zip can not be written (the disk full?).");
      p += done;
      n -= done;
   }
}
size_t OutFile::read_at(int64_t at, void* b, size_t n)
{
   seek(at);
   DWORD done = 0;
   if (!ReadFile(reinterpret_cast<HANDLE>(m_f), b, static_cast<DWORD>(std::min<size_t>(n, 1 << 24)), &done, nullptr))
      throw BuildError("The zip can not be read back.");
   return done;
}
#else
OutFile::OutFile(const fs::path& p, bool exclusive)
{
   const int fd = ::open(p.c_str(), O_RDWR | O_CREAT | (exclusive ? O_EXCL : O_TRUNC), 0644);
   if (fd < 0)
      throw BuildError(u8(p) + " can not be written.");
   m_f = reinterpret_cast<std::FILE*>(static_cast<intptr_t>(fd + 1));
}
OutFile::~OutFile() { close(); }
static int fd_of(std::FILE* f) { return static_cast<int>(reinterpret_cast<intptr_t>(f)) - 1; }
void OutFile::close()
{
   if (m_f)
      ::close(fd_of(m_f));
   m_f = nullptr;
}
void OutFile::seek(int64_t at)
{
   if (::lseek(fd_of(m_f), static_cast<off_t>(at), SEEK_SET) < 0)
      throw BuildError("The zip can not be written.");
}
void OutFile::set_length(int64_t n)
{
   if (::ftruncate(fd_of(m_f), static_cast<off_t>(n)) != 0)
      throw BuildError("The zip can not be written (no room for it?).");
}
void OutFile::write(const void* b, size_t n)
{
   const auto* p = static_cast<const uint8_t*>(b);
   while (n > 0)
   {
      const ssize_t done = ::write(fd_of(m_f), p, n);
      if (done <= 0)
         throw BuildError("The zip can not be written (the disk full?).");
      p += done;
      n -= static_cast<size_t>(done);
   }
}
size_t OutFile::read_at(int64_t at, void* b, size_t n)
{
   const ssize_t done = ::pread(fd_of(m_f), b, n, static_cast<off_t>(at));
   if (done < 0)
      throw BuildError("The zip can not be read back.");
   return static_cast<size_t>(done);
}
#endif
void OutFile::write_at(int64_t at, const void* b, size_t n)
{
   seek(at);
   write(b, n);
}

// ---------- the builder

struct Builder::Request
{
   int64_t offset;
   int length;
   OnBytes done;
};

Builder::Builder() = default;
Builder::~Builder() = default;

// Where a build may stop or wait: waits while paused, throws when cancelled
void Builder::check()
{
   while (paused() && !cancelled())
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
   if (cancelled())
      throw Cancelled();
}

// A read past the end of the image is never served: a damaged file system
void Builder::want(int64_t offset, int length, OnBytes done)
{
   if (offset < 0 || offset + length > m_image->length)
      return;
   m_pending.push_back(std::make_unique<Request>(Request { offset, length, std::move(done) }));
}

// A read of a nested image (nest null: of the image itself), served from the image's reads of the pieces it lies in
void Builder::read(const std::shared_ptr<Nest>& nest, int64_t offset, int length, OnBytes done)
{
   if (!nest)
   {
      want(offset, length, std::move(done));
      return;
   }
   if (offset < 0 || offset + length > nest->length)
      return;
   struct Gather
   {
      Bytes data;
      int left = 1;
      OnBytes done;
   };
   auto g = std::make_shared<Gather>();
   g->data.resize(static_cast<size_t>(length));
   g->done = std::move(done);
   nest->each(offset, length, [&](int64_t at, int64_t into, int64_t n) {
      g->left++;
      want(at, static_cast<int>(n), [g, into](Bytes& d) {
         std::memcpy(g->data.data() + into, d.data(), d.size());
         if (--g->left == 0)
            g->done(g->data);
      });
   });
   if (--g->left == 0)
      g->done(g->data);
}

// Runs the queued reads, as many forward passes as their order needs. The image is read in aligned windows, which
// stay cached: a read that lands in one already seen (the next inode in the same table block, say) is served at once
// instead of waiting for another pass
static constexpr int64_t Window = 1 << 16;

bool Builder::try_serve(Request& q)
{
   const int64_t first = q.offset / Window, last = (q.offset + q.length - 1) / Window;
   for (int64_t w = first; w <= last; w++)
      if (!m_windows.count(w))
         return false;
   Bytes d(static_cast<size_t>(q.length));
   for (int done = 0; done < q.length;)
   {
      const int64_t at = q.offset + done;
      const Bytes& win = m_windows[at / Window];
      const int from = static_cast<int>(at % Window), n = std::min(q.length - done, static_cast<int>(win.size()) - from);
      if (n <= 0)
         return false;   // past the end of the image
      std::memcpy(d.data() + done, win.data() + from, static_cast<size_t>(n));
      done += n;
   }
   q.done(d);
   return true;
}

void Builder::run_metadata_passes()
{
   for (int pass = 1; !m_pending.empty(); pass++)
   {
      if (pass > 12)
         throw BuildError("The image's file system needs too many passes to read");
      const std::string stage_name = "Reading the image's file system (pass " + std::to_string(pass) + ")";
      stage(stage_name, -1);
      std::unique_ptr<ForwardReader> r = m_image->open();
      while (true)
      {
         check();
         for (bool served = true; served;)
         {
            served = false;
            // the reads queued now, in order; those their callbacks queue wait for the next round
            const size_t n = m_pending.size();
            for (size_t i = 0; i < n; i++)
            {
               Request* q = m_pending[i].get();
               if (try_serve(*q))
               {
                  m_pending[i].reset();
                  served = true;
               }
            }
            m_pending.erase(std::remove(m_pending.begin(), m_pending.end(), nullptr), m_pending.end());
         }
         // The read whose first window still to read comes next; one with a window to read that the stream has
         // passed waits for the next pass
         Request* next = nullptr;
         int64_t from = 0, end = 0;
         for (const auto& q : m_pending)
         {
            end = std::max(end, q->offset);
            int64_t missing = -1;
            for (int64_t w = q->offset / Window; w <= (q->offset + q->length - 1) / Window; w++)
            {
               if (m_windows.count(w))
                  continue;
               if (w * Window < r->position)
               {
                  missing = -1;
                  break;
               }
               if (missing < 0)
                  missing = w;
            }
            if (missing >= 0 && (!next || missing < from))
            {
               next = q.get();
               from = missing;
            }
         }
         if (!next)
            break;
         for (int64_t w = from; w <= (next->offset + next->length - 1) / Window; w++)
         {
            if (m_windows.count(w))
               continue;
            advance(*r, w * Window, stage_name, end);
            const int64_t n = std::min(Window, m_image->length - w * Window);
            Bytes win(static_cast<size_t>(n));
            r->read_exactly(win.data(), win.size());
            m_windows[w] = std::move(win);
         }
      }
   }
   m_windows.clear();
}

// A long skip through the stream, with progress
void Builder::advance(ForwardReader& r, int64_t offset, const std::string& stage_name, int64_t end)
{
   while (r.position < offset)
   {
      check();
      r.skip_to(std::min(offset, r.position + (int64_t(64) << 20)));
      stage(stage_name, std::min(1.0, static_cast<double>(r.position) / static_cast<double>(std::max<int64_t>(1, end))));
   }
}

// ---------- partitions

void Builder::read_mbr(Bytes& mbr, const std::shared_ptr<Nest>& nest)
{
   if (mbr[510] != 0x55 || mbr[511] != 0xAA)
      throw BuildError("This is not an SD-card image (no partition table).");
   for (int i = 0; i < 4; i++)
   {
      const int e = 446 + 16 * i;
      const uint8_t type = mbr[static_cast<size_t>(e) + 4];
      const int64_t lba = U32(mbr, static_cast<size_t>(e) + 8);
      if (type == 0x83)
         add_linux(lba, nest);
      else if (type == 0x05 || type == 0x0F)
      {
         if (m_set_aside_logical && !nest)
            m_logical.push_back(lba);
         else
            read_ebr(lba, lba, nest);
      }
      else if (m_fat_found && !nest && (type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0B || type == 0x0C || type == 0x0E))
         m_fat_found(lba);
   }
}

void Builder::read_ebr(int64_t ext_start, int64_t ebr, const std::shared_ptr<Nest>& nest)
{
   read(nest, ebr * 512, 512, [this, ext_start, ebr, nest](Bytes& d) {
      if (d[510] != 0x55 || d[511] != 0xAA)
         return;
      if (d[446 + 4] == 0x83)
         add_linux(ebr + U32(d, 446 + 8), nest);
      const uint8_t next = d[462 + 4];
      if (next == 0x05 || next == 0x0F)
         read_ebr(ext_start, ext_start + U32(d, 462 + 8), nest);
   });
}

void Builder::add_linux(int64_t lba, const std::shared_ptr<Nest>& nest)
{
   const int64_t start = lba * 512;
   read(nest, start + 1024, 1024, [this, start, nest](Bytes& sb) {
      if (U16(sb, 56) != 0xEF53)
         return;
      const uint32_t incompat = U32(sb, 96);
      // read: file types in directories, a journal to replay, extents, 64-bit group descriptors, multiple mount
      // protection, flexible block groups and a checksum seed (ext4, as a Pedretti kit's card and a Spike 2 card's
      // games partition have it)
      if ((incompat & ~0x23C6u) != 0)
      {
         char hex[16];
         std::snprintf(hex, sizeof(hex), "%x", incompat & ~0x23C6u);
         say(std::string("A partition uses ext4 features this builder does not read (0x") + hex + "); skipped.");
         return;
      }
      auto p = std::make_shared<Partition>();
      p->start = start;
      p->nest = nest;
      if ((incompat & 0x80) != 0)
         p->desc_size = std::max(32, static_cast<int>(U16(sb, 254)));
      p->block_size = 1024 << U32(sb, 24);
      p->first_data_block = U32(sb, 20);
      p->blocks_per_group = U32(sb, 32);
      p->inodes_per_group = U32(sb, 40);
      p->inode_size = U32(sb, 76) >= 1 ? U16(sb, 88) : 128;
      p->file_type = (incompat & 0x2) != 0;
      p->group_csum = (U32(sb, 100) & (0x10 | 0x400)) != 0;   // gdt_csum or metadata_csum: a group's uninit flag and unused count hold
      if (p->blocks_per_group == 0 || p->inodes_per_group == 0 || p->inode_size < 128)
         return;   // not a file system this reads: damaged
      p->groups = (U32(sb, 4) - p->first_data_block + p->blocks_per_group - 1) / p->blocks_per_group;
      m_partitions.push_back(p);
      const int64_t gdt_bytes = static_cast<int64_t>(p->groups) * p->desc_size;
      read(nest, start + static_cast<int64_t>(p->first_data_block + 1) * p->block_size,
         static_cast<int>((gdt_bytes + p->block_size - 1) / p->block_size * p->block_size), [this, p, nest](Bytes& gdt) {
            p->gdt = gdt;
            if (m_whole_up_front || (m_preload_nested && nest))
               preload(p);
            read_inode(p, 2, [this, p](Bytes& root) {
               read_dir(p, root, [this, p](DirList& list) {
                  if (m_root_listed)
                     m_root_listed(p, list);
                  else
                     root_listed(p, list);
               });
            });
         });
   });
}

// Asks for all that a walk through the whole file system reads: every inode table, as far as it is in use, and every
// directory's blocks (those in use by the inode bitmaps). They stay in the windows, so the walk is served from them
// and a deep directory tree costs no pass per level: a pass for the tables, one for the directories. What it cannot
// make out it leaves to the walk
void Builder::preload(const std::shared_ptr<Partition>& p)
{
   const bool wide = p->desc_size >= 64;
   for (uint32_t g = 0; g < p->groups; g++)
   {
      const size_t d = static_cast<size_t>(g) * p->desc_size;
      const int64_t bitmap = U32(p->gdt, d + 4) | (wide ? static_cast<int64_t>(U32(p->gdt, d + 0x24)) << 32 : 0);
      const int64_t table = U32(p->gdt, d + 8) | (wide ? static_cast<int64_t>(U32(p->gdt, d + 0x28)) << 32 : 0);
      if (p->group_csum && (U16(p->gdt, d + 18) & 1) != 0)
         continue;   // no inode of the group in use
      const uint32_t unused = p->group_csum ? (U16(p->gdt, d + 28) | (wide ? static_cast<uint32_t>(U16(p->gdt, d + 0x32)) << 16 : 0)) : 0;
      const uint32_t used = unused < p->inodes_per_group ? p->inodes_per_group - unused : 0;
      if (used == 0)
         continue;
      struct Both
      {
         Bytes bm, tb;
         bool has_bm = false, has_tb = false;
      };
      auto both = std::make_shared<Both>();
      auto take = [this, p, used, both]() {
         for (uint32_t i = 0; i < used; i++)
         {
            const size_t at = static_cast<size_t>(i) * p->inode_size;
            if ((both->bm[i >> 3] >> (i & 7) & 1) == 0 || (U16(both->tb, at) & 0xF000) != 0x4000 || U16(both->tb, at + 26) == 0)
               continue;
            Bytes inode(both->tb.begin() + static_cast<std::ptrdiff_t>(at), both->tb.begin() + static_cast<std::ptrdiff_t>(at + p->inode_size));
            if (size_of(inode) > (16 << 20))
               continue;
            map_blocks(p, inode, [this, p](std::vector<uint32_t>& blocks) {
               for (uint32_t b : blocks)
                  if (b != 0)
                     read(p->nest, p->start + static_cast<int64_t>(b) * p->block_size, p->block_size, [](Bytes&) {});
            }, true);
         }
      };
      read(p->nest, p->start + bitmap * p->block_size, static_cast<int>((used + 7) / 8), [both, take](Bytes& b) {
         both->bm = b;
         both->has_bm = true;
         if (both->has_tb)
            take();
      });
      read(p->nest, p->start + table * p->block_size, static_cast<int>(used) * p->inode_size, [both, take](Bytes& t) {
         both->tb = t;
         both->has_tb = true;
         if (both->has_bm)
            take();
      });
   }
}

// ---------- ext2/ext3/ext4

void Builder::read_inode(const std::shared_ptr<Partition>& p, uint32_t n, OnBytes done)
{
   if (n == 0)
      return;   // no inode: a damaged file system
   const uint32_t g = (n - 1) / p->inodes_per_group, i = (n - 1) % p->inodes_per_group;
   if (g >= p->groups)
      return;
   int64_t table = U32(p->gdt, static_cast<size_t>(g) * p->desc_size + 8);
   if (p->desc_size >= 64)
      table |= static_cast<int64_t>(U32(p->gdt, static_cast<size_t>(g) * p->desc_size + 0x28)) << 32;
   read(p->nest, p->start + table * p->block_size + static_cast<int64_t>(i) * p->inode_size, p->inode_size, std::move(done));
}

// The physical blocks of a file, in file order, gathered through its indirect blocks, or on ext4 through its extent
// tree. A block left 0 is a hole, which reads as zeros. Where the tree is damaged the build stops; asked to be
// lenient (preload), what is damaged is left out
void Builder::map_blocks(const std::shared_ptr<Partition>& p, const Bytes& inode, OnBlocks done, bool lenient)
{
   const int64_t size = size_of(inode);
   auto st = std::make_shared<MapState>();
   st->p = p;
   st->count = (size + p->block_size - 1) / p->block_size;
   st->blocks.assign(static_cast<size_t>(st->count), 0);
   st->per = p->block_size / 4;
   st->lenient = lenient;
   st->done = std::move(done);
   if ((U32(inode, 32) & 0x80000) != 0)
   {
      map_extent_node(st, inode, 40);
      map_finish(st);
      return;
   }
   for (int k = 0; k < 12 && k < st->count; k++)
      st->blocks[static_cast<size_t>(k)] = U32(inode, 40 + 4 * static_cast<size_t>(k));
   map_indirect(st, U32(inode, 40 + 48), 12, 1);
   map_indirect(st, U32(inode, 40 + 52), 12 + st->per, 2);
   map_indirect(st, U32(inode, 40 + 56), 12 + st->per + static_cast<int64_t>(st->per) * st->per, 3);
   map_finish(st);
}

void Builder::map_finish(const std::shared_ptr<MapState>& st)
{
   if (--st->outstanding == 0)
      st->done(st->blocks);
}

// An extent tree's node: its header (magic, entries, depth), then leaves (first block of the file, length, first
// block on the disk) or, above them, the blocks of the nodes below
void Builder::map_extent_node(const std::shared_ptr<MapState>& st, const Bytes& d, int at)
{
   const int entries = U16(d, static_cast<size_t>(at) + 2), depth = U16(d, static_cast<size_t>(at) + 6);
   if (U16(d, static_cast<size_t>(at)) != 0xF30A || static_cast<size_t>(at) + 12 + 12 * static_cast<size_t>(entries) > d.size())
   {
      if (st->lenient)
         return;
      throw BuildError("The image's file system is damaged (an extent tree).");
   }
   const auto& p = st->p;
   for (int k = 0; k < entries; k++)
   {
      const size_t e = static_cast<size_t>(at) + 12 + 12 * static_cast<size_t>(k);
      if (depth > 0)
      {
         const int64_t below = static_cast<int64_t>(U16(d, e + 8)) << 32 | U32(d, e + 4);
         st->outstanding++;
         read(p->nest, p->start + below * p->block_size, p->block_size, [this, st](Bytes& b) {
            map_extent_node(st, b, 0);
            map_finish(st);
         });
         continue;
      }
      const int64_t first = U32(d, e), start = static_cast<int64_t>(U16(d, e + 6)) << 32 | U32(d, e + 8);
      const int length = U16(d, e + 4);
      if (length > 32768)
         continue;   // set aside and never written: zeros
      if (start + length > 0xFFFFFFFFLL)
      {
         if (st->lenient)
            continue;
         throw BuildError("The image's file system is larger than this builder reads.");
      }
      for (int i = 0; i < length && first + i < st->count; i++)
         st->blocks[static_cast<size_t>(first + i)] = static_cast<uint32_t>(start + i);
   }
}

void Builder::map_indirect(const std::shared_ptr<MapState>& st, uint32_t block, int64_t first, int depth)
{
   if (block == 0 || first >= st->count)
      return;
   st->outstanding++;
   const auto& p = st->p;
   read(p->nest, p->start + static_cast<int64_t>(block) * p->block_size, p->block_size, [this, st, first, depth](Bytes& d) {
      int64_t span = 1;
      for (int k = 1; k < depth; k++)
         span *= st->per;
      for (int k = 0; k < st->per; k++)
      {
         const int64_t at = first + k * span;
         if (at >= st->count)
            break;
         const uint32_t b = U32(d, 4 * static_cast<size_t>(k));
         if (depth == 1)
            st->blocks[static_cast<size_t>(at)] = b;
         else
            map_indirect(st, b, at, depth - 1);
      }
      map_finish(st);
   });
}

void Builder::read_dir(const std::shared_ptr<Partition>& p, const Bytes& inode, OnDir done)
{
   map_blocks(p, inode, [this, p, done = std::move(done)](std::vector<uint32_t>& blocks) {
      if (blocks.empty())
      {
         DirList list;
         done(list);
         return;
      }
      struct Parts
      {
         std::vector<Bytes> parts;
         size_t left;
         OnDir done;
      };
      auto parts = std::make_shared<Parts>();
      parts->parts.resize(blocks.size());
      parts->left = blocks.size();
      parts->done = done;
      for (size_t b = 0; b < blocks.size(); b++)
         read(p->nest, p->start + static_cast<int64_t>(blocks[b]) * p->block_size, p->block_size, [p, parts, b](Bytes& d) {
            parts->parts[b] = d;
            if (--parts->left > 0)
               return;
            DirList list;
            for (const Bytes& block : parts->parts)
               for (size_t o = 0; o + 8 <= block.size();)
               {
                  const uint32_t child = U32(block, o);
                  const int rec = U16(block, o + 4);
                  const int nl = p->file_type ? block[o + 6] : U16(block, o + 6);
                  if (rec < 8)
                     break;
                  if (child != 0 && nl > 0 && o + 8 + static_cast<size_t>(nl) <= block.size())
                  {
                     list.entries.emplace_back(std::string(reinterpret_cast<const char*>(block.data() + o + 8), static_cast<size_t>(nl)), child);
                     list.types.push_back(p->file_type ? block[o + 7] : 0);
                  }
                  o += static_cast<size_t>(rec);
               }
            parts->done(list);
         });
   });
}

// A regular file of the game folder, mapped to its blocks
void Builder::add_file(const std::shared_ptr<Partition>& p, const std::string& name, uint32_t inode)
{
   read_inode(p, inode, [this, p, name](Bytes& fi) {
      if ((U16(fi, 0) & 0xF000) != 0x8000)
         return;
      auto found = std::make_shared<FoundFile>();
      found->name = name;
      found->size = size_of(fi);
      found->part_start = p->start;
      found->block_size = p->block_size;
      m_files.push_back(found);
      map_blocks(p, fi, [found](std::vector<uint32_t>& blocks) {
         found->blocks = std::move(blocks);
         found->mapped = true;
      });
   });
}

// Files of a few MB, whole, in memory: read in the next metadata passes
std::vector<std::shared_ptr<Bytes>> Builder::want_files(const std::vector<std::shared_ptr<FoundFile>>& files)
{
   std::vector<std::shared_ptr<Bytes>> out;
   for (const auto& f : files)
   {
      auto data = std::make_shared<Bytes>(static_cast<size_t>(f->size), static_cast<uint8_t>(0));   // a hole reads as zeros
      out.push_back(data);
      const int64_t bs = f->block_size, count = static_cast<int64_t>(f->blocks.size());
      for (int64_t i = 0; i < count && i * bs < f->size;)
      {
         int64_t j = i + 1;
         const uint32_t first = f->blocks[static_cast<size_t>(i)];
         if (first == 0)
         {
            i = j;
            continue;
         }
         while (j < count && (j - i) * bs < (1 << 20) && f->blocks[static_cast<size_t>(j)] == first + static_cast<uint32_t>(j - i))
            j++;
         const int64_t at = i * bs, length = std::min((j - i) * bs, f->size - at);
         read(f->nest, f->part_start + static_cast<int64_t>(first) * bs, static_cast<int>(length),
            [data, at](Bytes& d) { std::memcpy(data->data() + at, d.data(), d.size()); });
         i = j;
      }
   }
   return out;
}

// The entry so named in a directory, by its inode
void Builder::lookup(const std::shared_ptr<Partition>& p, uint32_t dir, const std::string& name, OnInode found)
{
   read_inode(p, dir, [this, p, name, found = std::move(found)](Bytes& ino) {
      if ((U16(ino, 0) & 0xF000) != 0x4000)
         return;
      read_dir(p, ino, [name, found](DirList& list) {
         for (const auto& e : list.entries)
            if (e.first == name)
            {
               found(e.second);
               return;
            }
      });
   });
}

// What a symbolic link names: kept in the inode itself when short (the inode then has no block of its own, but for
// one of extended attributes), in a block otherwise
void Builder::read_link(const std::shared_ptr<Partition>& p, const Bytes& inode, std::function<void(const std::string&)> done)
{
   const int size = static_cast<int>(U32(inode, 4));
   const int64_t attr_blocks = U32(inode, 104) != 0 ? p->block_size / 512 : 0;
   if (size < 60 && (U32(inode, 32) & 0x80000) == 0 && U32(inode, 28) == attr_blocks)
   {
      done(std::string(reinterpret_cast<const char*>(inode.data() + 40), static_cast<size_t>(size)));
      return;
   }
   map_blocks(p, inode, [this, p, size, done = std::move(done)](std::vector<uint32_t>& blocks) {
      if (blocks.size() != 1 || blocks[0] == 0)
         return;
      read(p->nest, p->start + static_cast<int64_t>(blocks[0]) * p->block_size, p->block_size, [size, done](Bytes& d) {
         done(std::string(reinterpret_cast<const char*>(d.data()), std::min(static_cast<size_t>(size), d.size())));
      });
   });
}

void Builder::read_small(const std::shared_ptr<Partition>& p, const Bytes& inode, OnBytes done)
{
   const int64_t size = size_of(inode);
   if ((U16(inode, 0) & 0xF000) != 0x8000 || size > (1 << 20))
      return;
   map_blocks(p, inode, [this, p, size, done = std::move(done)](std::vector<uint32_t>& blocks) {
      struct Gather
      {
         Bytes data;
         int left = 1;
         OnBytes done;
      };
      auto g = std::make_shared<Gather>();
      g->data.assign(static_cast<size_t>(size), 0);   // a hole reads as zeros
      g->done = done;
      const int64_t bs = p->block_size;
      for (size_t b = 0; b < blocks.size() && static_cast<int64_t>(b) * bs < size; b++)
      {
         if (blocks[b] == 0)
            continue;
         const int64_t at = static_cast<int64_t>(b) * bs;
         g->left++;
         read(p->nest, p->start + static_cast<int64_t>(blocks[b]) * bs, static_cast<int>(bs), [g, at](Bytes& d) {
            std::memcpy(g->data.data() + at, d.data(), static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(d.size()),
               static_cast<int64_t>(g->data.size()) - at)));
            if (--g->left == 0)
               g->done(g->data);
         });
      }
      if (--g->left == 0)
         g->done(g->data);
   });
}

// The inode a path names, the symbolic links on its way followed (a library is a link to the file that carries its
// version). A path that names nothing is never found
void Builder::resolve(const std::shared_ptr<Partition>& p, const std::string& path, int depth, OnInode found)
{
   if (depth > 40)
      return;
   auto parts = std::make_shared<std::vector<std::string>>();
   for (const std::string& s : split(path, '/'))
      if (!s.empty())
         parts->push_back(s);
   resolve_step(p, parts, 2, 0, depth, std::move(found));
}

void Builder::resolve_step(const std::shared_ptr<Partition>& p, const std::shared_ptr<std::vector<std::string>>& parts, uint32_t dir, size_t i,
   int depth, OnInode found)
{
   if (i == parts->size())
   {
      found(dir);
      return;
   }
   lookup(p, dir, (*parts)[i], [this, p, parts, i, depth, found](uint32_t child) {
      read_inode(p, child, [this, p, parts, i, depth, found, child](Bytes& ino) {
         if ((U16(ino, 0) & 0xF000) != 0xA000)
         {
            resolve_step(p, parts, child, i + 1, depth, found);
            return;
         }
         read_link(p, ino, [this, p, parts, i, depth, found](const std::string& target) {
            std::string here = "/", rest;
            for (size_t k = 0; k < i; k++)
               here += (k ? "/" : "") + (*parts)[k];
            for (size_t k = i + 1; k < parts->size(); k++)
               rest += (k > i + 1 ? "/" : "") + (*parts)[k];
            while (!here.empty() && here.back() == '/')
               here.pop_back();
            const std::string full = !target.empty() && target[0] == '/' ? target : here + "/" + target;
            resolve(p, full + (!rest.empty() ? "/" + rest : ""), depth + 1, found);
         });
      });
   });
}

// An ELG title's game folder (Transformers, Avengers The Pin): /usr/local/games/<name>-elg on the root file system,
// holding the programs and a sounds directory, whose WAV files the set holds under their own names
void Builder::elg_games(const std::shared_ptr<Partition>& p, uint32_t games)
{
   read_inode(p, games, [this, p](Bytes& gi) {
      if ((U16(gi, 0) & 0xF000) != 0x4000)
         return;
      read_dir(p, gi, [this, p](DirList& folders) {
         for (size_t k = 0; k < folders.entries.size(); k++)
         {
            const std::string name = folders.entries[k].first;
            if (name.size() < 4 || name.compare(name.size() - 4, 4, "-elg") != 0 || (folders.types[k] != 0 && folders.types[k] != 2))
               continue;
            read_inode(p, folders.entries[k].second, [this, p, name](Bytes& fi) {
               if ((U16(fi, 0) & 0xF000) != 0x4000)
                  return;
               read_dir(p, fi, [this, p, name](DirList& files) {
                  int sounds = -1;
                  for (size_t i = 0; i < files.entries.size() && sounds < 0; i++)
                     if (files.entries[i].first == "sounds")
                        sounds = static_cast<int>(i);
                  if (sounds < 0 || m_has_folder)
                     return;
                  m_folder = name;
                  m_has_folder = true;
                  m_game_part = p;
                  say("Game folder: /usr/local/games/" + name + " (" + std::to_string(files.entries.size()) + " entries)");
                  for (size_t i = 0; i < files.entries.size(); i++)
                     if (files.entries[i].first != "." && files.entries[i].first != ".." && static_cast<int>(i) != sounds
                        && (files.types[i] == 0 || files.types[i] == 1))
                        add_file(p, files.entries[i].first, files.entries[i].second);
                  read_inode(p, files.entries[static_cast<size_t>(sounds)].second, [this, p](Bytes& si) {
                     if ((U16(si, 0) & 0xF000) != 0x4000)
                        return;
                     read_dir(p, si, [this, p](DirList& wavs) {
                        for (size_t w = 0; w < wavs.entries.size(); w++)
                           if (wavs.entries[w].first != "." && wavs.entries[w].first != ".." && (wavs.types[w] == 0 || wavs.types[w] == 1))
                              add_file(p, wavs.entries[w].first, wavs.entries[w].second);
                     });
                  });
               });
            });
         }
      });
   });
}

// The game folder is the partition's directory that holds "game" and "image.bin"
void Builder::root_listed(const std::shared_ptr<Partition>& p, DirList& list)
{
   for (size_t i = 0; i < list.entries.size(); i++)
   {
      const std::string name = list.entries[i].first;
      if (name == "." || name == ".." || name == "lost+found" || (list.types[i] != 0 && list.types[i] != 2))
         continue;
      const uint32_t child = list.entries[i].second;
      if (name == "usr")
         lookup(p, child, "local", [this, p](uint32_t local) { lookup(p, local, "games", [this, p](uint32_t games) { elg_games(p, games); }); });
      read_inode(p, child, [this, p, name](Bytes& ino) {
         if ((U16(ino, 0) & 0xF000) != 0x4000)
            return;
         read_dir(p, ino, [this, p, name](DirList& files) {
            bool has_game = false, has_image = false;
            for (const auto& f : files.entries)
            {
               if (f.first == "game")
                  has_game = true;
               if (f.first == "image.bin")
                  has_image = true;
            }
            if (!has_game || !has_image || m_has_folder)
               return;
            m_folder = name;
            m_has_folder = true;
            m_game_part = p;
            say("Game folder: /" + name + " (" + std::to_string(files.entries.size()) + " entries)");
            for (size_t k = 0; k < files.entries.size(); k++)
            {
               const std::string& fname = files.entries[k].first;
               if (fname == "." || fname == "..")
                  continue;
               if (fname == "video" && (files.types[k] == 0 || files.types[k] == 2))
               {
                  // WWE's LCD clips: the files of the folder's video directory, under their own names
                  read_inode(p, files.entries[k].second, [this, p](Bytes& vi) {
                     if ((U16(vi, 0) & 0xF000) != 0x4000)
                        return;
                     read_dir(p, vi, [this, p](DirList& clips) {
                        for (size_t c = 0; c < clips.entries.size(); c++)
                           if (clips.entries[c].first != "." && clips.entries[c].first != ".." && (clips.types[c] == 0 || clips.types[c] == 1))
                              add_file(p, clips.entries[c].first, clips.entries[c].second);
                     });
                  });
                  continue;
               }
               if (files.types[k] != 0 && files.types[k] != 1)
                  continue;
               add_file(p, fname, files.entries[k].second);
            }
         });
      });
   }
}

// ---------- a FAT partition

// A file of the partition's root directory, by its name as the directory holds it (eight characters and three,
// upper case, padded with spaces). Its clusters are its blocks, counted from where cluster 0 would lie
void Builder::fat_root_file(int64_t lba, const std::string& name, std::function<void(std::shared_ptr<FoundFile>)> found)
{
   const int64_t start = lba * 512;
   want(start, 512, [this, start, name, found](Bytes& bs) {
      const int bps = U16(bs, 11), spc = bs[13], reserved = U16(bs, 14), fats = bs[16], root_entries = U16(bs, 17);
      if (bs[510] != 0x55 || bs[511] != 0xAA || bps < 512 || (bps & (bps - 1)) != 0 || spc == 0 || fats == 0)
         return;
      const int64_t sectors = U16(bs, 19) != 0 ? U16(bs, 19) : U32(bs, 32);
      const int64_t fat_sectors = U16(bs, 22) != 0 ? U16(bs, 22) : U32(bs, 36);
      const int64_t root_sectors = (root_entries * int64_t(32) + bps - 1) / bps;
      const int64_t data_sector = reserved + fats * fat_sectors + root_sectors;
      const int64_t clusters = (sectors - data_sector) / spc;
      const int bits = root_entries == 0 ? 32 : clusters < 4085 ? 12 : 16;
      const int cluster_bytes = bps * spc;
      const uint32_t root_cluster = U32(bs, 44);
      want(start + static_cast<int64_t>(reserved) * bps, static_cast<int>(fat_sectors * bps),
         [this, start, name, found, bits, spc, bps, data_sector, cluster_bytes, reserved, fats, fat_sectors, root_sectors, root_cluster](Bytes& fat_in) {
            auto fat = std::make_shared<Bytes>(std::move(fat_in));
            // the cluster after this one in its file's chain; -1 at the chain's end
            auto next = [fat, bits](int64_t c) -> int64_t {
               const Bytes& f = *fat;
               if (bits == 12)
               {
                  if (c + c / 2 + 2 > static_cast<int64_t>(f.size()))
                     return -1;
                  int v = U16(f, static_cast<size_t>(c + c / 2));
                  v = (c & 1) != 0 ? v >> 4 : v & 0xFFF;
                  return v >= 0xFF8 ? -1 : v;
               }
               if (bits == 16)
               {
                  if (2 * c + 2 > static_cast<int64_t>(f.size()))
                     return -1;
                  const int v = U16(f, static_cast<size_t>(2 * c));
                  return v >= 0xFFF8 ? -1 : v;
               }
               if (4 * c + 4 > static_cast<int64_t>(f.size()))
                  return -1;
               const int64_t w = U32(f, static_cast<size_t>(4 * c)) & 0x0FFFFFFF;
               return w >= 0x0FFFFFF8 ? -1 : w;
            };
            auto cluster_at = [start, data_sector, spc, bps](int64_t c) { return start + (data_sector + (c - 2) * spc) * bps; };
            auto scan = [name, found, bits, cluster_bytes, next, cluster_at](Bytes& dir) {
               for (size_t o = 0; o + 32 <= dir.size(); o += 32)
               {
                  if (dir[o] == 0)
                     break;
                  if (dir[o] == 0xE5 || (dir[o + 11] & 0x18) != 0)
                     continue;   // deleted, long-name part, volume label, directory
                  if (std::memcmp(dir.data() + o, name.data(), 11) != 0)
                     continue;
                  const int64_t size = U32(dir, o + 28);
                  auto f = std::make_shared<FoundFile>();
                  f->blocks.assign(static_cast<size_t>((size + cluster_bytes - 1) / cluster_bytes), 0);
                  int64_t c = U16(dir, o + 26) | (bits == 32 ? static_cast<int64_t>(U16(dir, o + 20)) << 16 : 0);
                  for (size_t i = 0; i < f->blocks.size() && c >= 2; i++, c = next(c))
                     f->blocks[i] = static_cast<uint32_t>(c);
                  f->name = trim(name);
                  f->size = size;
                  f->mapped = true;
                  f->part_start = cluster_at(0);
                  f->block_size = cluster_bytes;
                  found(f);
               }
            };
            if (bits != 32)
            {
               want(start + (reserved + fats * fat_sectors) * bps, static_cast<int>(root_sectors * bps), scan);
               return;
            }
            int64_t n = 0;
            for (int64_t c = root_cluster; c >= 2 && n < 4096; c = next(c), n++)
               want(cluster_at(c), cluster_bytes, scan);
         });
   });
}

// ---------- Stern Spike 2's game folder

// Every regular file under a directory, its subdirectories' with it, and those subdirectories. A symbolic link is left out
void Builder::add_tree(const std::shared_ptr<Partition>& p, uint32_t dir, const std::string& prefix, const std::shared_ptr<Tree>& tree)
{
   if (!tree->seen.insert(dir).second)
      return;
   read_inode(p, dir, [this, p, prefix, tree](Bytes& di) {
      if ((U16(di, 0) & 0xF000) != 0x4000)
         return;
      read_dir(p, di, [this, p, prefix, tree](DirList& list) {
         for (const auto& entry : list.entries)
         {
            if (entry.first == "." || entry.first == "..")
               continue;
            const std::string name = prefix + entry.first;
            const uint32_t child = entry.second;
            read_inode(p, child, [this, p, name, child, tree](Bytes& ci) {
               const int kind = U16(ci, 0) & 0xF000;
               if (kind == 0x4000)
               {
                  tree->folders.push_back(name + "/");
                  add_tree(p, child, name + "/", tree);
               }
               else if (kind == 0xA000)
                  tree->links.push_back(name);
               else if (kind == 0x8000)
               {
                  auto found = std::make_shared<FoundFile>();
                  found->name = name;
                  found->size = size_of(ci);
                  found->part_start = p->start;
                  found->block_size = p->block_size;
                  found->changed = U32(ci, 16);
                  tree->files.push_back(found);
                  map_blocks(p, ci, [found](std::vector<uint32_t>& blocks) {
                     found->blocks = std::move(blocks);
                     found->mapped = true;
                  });
               }
            });
         }
      });
   });
}

// ---------- which files are the same

// A file's digest: the SHA-256 of its pieces' SHA-256s, each 64 KB of the file in order. Its bytes come in the order
// they lie on the input, not the file's: a piece cut where the file's blocks lie apart is finished when its last part
// comes. Files of the same blocks (hard links) are read once. Each input is read once, front to back
std::vector<std::string> Builder::digest_files(const std::vector<std::shared_ptr<FoundFile>>& files)
{
   static constexpr int64_t Piece = 1 << 16;
   struct Digest
   {
      std::shared_ptr<FoundFile> f;
      std::vector<std::string> pieces;
      std::map<int64_t, std::pair<Bytes, int64_t>> partial;   // a piece's bytes so far, and how many
      bool broken = false;
   };
   std::vector<Digest> digests;
   std::vector<size_t> of(files.size());
   using Key = std::tuple<int, int64_t, int64_t, const Nest*, std::vector<uint32_t>>;   // a file's place: its input, blocks
   std::map<Key, size_t> same;
   for (size_t i = 0; i < files.size(); i++)
   {
      const FoundFile& f = *files[i];
      const Key key { f.input, f.source >= 0 ? f.source : f.part_start, f.size, f.nest.get(), f.source >= 0 ? std::vector<uint32_t>() : f.blocks };
      const auto it = same.find(key);
      if (it != same.end())
      {
         of[i] = it->second;
         continue;
      }
      of[i] = digests.size();
      same.emplace(key, digests.size());
      Digest d;
      d.f = files[i];
      d.pieces.resize(static_cast<size_t>((f.size + Piece - 1) / Piece));
      digests.push_back(std::move(d));
   }

   auto feed = [](Digest& d, int64_t from, const uint8_t* p, int64_t n) {
      while (n > 0)
      {
         const int64_t k = from / Piece, start = k * Piece, len = std::min(Piece, d.f->size - start), off = from - start;
         const int64_t take = std::min(n, len - off);
         if (take <= 0)
            return;   // past the file's end
         if (off == 0 && take == len)
            d.pieces[static_cast<size_t>(k)] = sha256_hex(std::string_view(reinterpret_cast<const char*>(p), static_cast<size_t>(take)));
         else
         {
            auto& part = d.partial[k];
            if (part.first.empty())
               part.first.resize(static_cast<size_t>(len));
            std::memcpy(part.first.data() + off, p, static_cast<size_t>(take));
            part.second += take;
            if (part.second >= len)
            {
               d.pieces[static_cast<size_t>(k)] = sha256_hex(std::string_view(reinterpret_cast<const char*>(part.first.data()), part.first.size()));
               d.partial.erase(k);
            }
         }
         from += take;
         p += take;
         n -= take;
      }
   };

   struct Run
   {
      int64_t input, at, len;
      size_t d;
      int64_t from;   // where in the file
   };
   std::vector<Run> runs;
   const Bytes zeros(static_cast<size_t>(Piece), 0);
   auto zero_fill = [&](Digest& d, int64_t from, int64_t len) {
      for (int64_t left = len; left > 0;)
      {
         const int64_t n = std::min<int64_t>(left, Piece);
         feed(d, from, zeros.data(), n);
         from += n;
         left -= n;
      }
   };
   for (size_t i = 0; i < digests.size(); i++)
   {
      Digest& d = digests[i];
      const FoundFile& f = *d.f;
      if (f.source >= 0)
      {
         if (f.size > 0)
            runs.push_back({ f.input, f.source, f.size, i, 0 });
         continue;
      }
      const int64_t bs = f.block_size, n_blocks = static_cast<int64_t>(f.blocks.size());
      if (bs <= 0)
      {
         d.broken = true;
         continue;
      }
      for (int64_t b = 0; b < n_blocks && b * bs < f.size;)
      {
         int64_t e = b + 1;
         if (f.blocks[static_cast<size_t>(b)] == 0)
         {
            zero_fill(d, b * bs, std::min(bs, f.size - b * bs));   // a hole reads as zeros
            b = e;
            continue;
         }
         while (e < n_blocks && f.blocks[static_cast<size_t>(e)] == f.blocks[static_cast<size_t>(e - 1)] + 1)
            e++;
         const int64_t len = std::min((e - b) * bs, f.size - b * bs), from = b * bs;
         const int64_t at = f.part_start + static_cast<int64_t>(f.blocks[static_cast<size_t>(b)]) * bs;
         if (!f.nest)
            runs.push_back({ f.input, at, len, i, from });
         else
            f.nest->each(at, len, [&](int64_t outer, int64_t into, int64_t n) { runs.push_back({ f.input, outer, n, i, from + into }); });
         b = e;
      }
      if (n_blocks * bs < f.size)
         zero_fill(d, n_blocks * bs, f.size - n_blocks * bs);
   }
   std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.input != b.input ? a.input < b.input : a.at < b.at; });
   int64_t total = 0, done = 0;
   for (const Run& r : runs)
      total += r.len;
   const std::string stage_name = "Comparing the codes' files";
   Bytes buf(1 << 20);
   for (size_t r = 0; r < runs.size();)
   {
      const int64_t input = runs[r].input;
      std::unique_ptr<ForwardReader> reader = m_inputs[static_cast<size_t>(input)]();
      const int64_t end = [&] {
         int64_t e = 0;
         for (size_t j = r; j < runs.size() && runs[j].input == input; j++)
            e = std::max(e, runs[j].at + runs[j].len);
         return e;
      }();
      for (; r < runs.size() && runs[r].input == input; r++)
      {
         const Run& run = runs[r];
         if (run.at < reader->position)
         {
            digests[run.d].broken = true;   // its blocks where another file's lie
            continue;
         }
         advance(*reader, run.at, stage_name, end);
         for (int64_t left = run.len, from = run.from; left > 0;)
         {
            check();
            const size_t n = static_cast<size_t>(std::min<int64_t>(left, static_cast<int64_t>(buf.size())));
            reader->read_exactly(buf.data(), n);
            feed(digests[run.d], from, buf.data(), static_cast<int64_t>(n));
            from += static_cast<int64_t>(n);
            left -= static_cast<int64_t>(n);
            done += static_cast<int64_t>(n);
            stage(stage_name, static_cast<double>(done) / static_cast<double>(std::max<int64_t>(1, total)));
         }
      }
   }

   std::vector<std::string> out(files.size());
   std::vector<std::string> whole(digests.size());
   for (size_t i = 0; i < digests.size(); i++)
   {
      const Digest& d = digests[i];
      if (d.broken || !d.partial.empty())
         continue;
      std::string all;
      bool complete = true;
      for (const std::string& piece : d.pieces)
      {
         complete = complete && !piece.empty();
         all += piece;
      }
      if (complete)
         whole[i] = sha256_hex(all) + ":" + std::to_string(d.f->size);
   }
   for (size_t i = 0; i < files.size(); i++)
      out[i] = whole[of[i]];
   return out;
}

// ---------- a .spk package

// 'SPKS', a CRC and a version, then groups, each 'SPK0' and its size: an index ('SIDX' and its size: the group's
// name in 16 bytes, at 0x28 the file count, at 0x30 'STRS', its size and the path table, then per file 'FINF', the
// record's size, and the path's offset, the size, the data offset, the stored size and the mode), then 'SDAT', a
// size and the files' bytes. The game's group is the one holding <name>/game and <name>/image.bin. An older package
// (WWE's) starts with its installer, a gzipped tar, and the package proper follows it
static void read_full(File& s, uint8_t* b, size_t n)
{
   while (n > 0)
   {
      const size_t got = s.read(b, n);
      if (got == 0)
         throw EndOfStream("The package ends early");
      b += got;
      n -= got;
   }
}

void Builder::read_spk(const fs::path& path)
{
   File s(path);
   // where 'SPKS' and its first group's 'SPK0' are, within the first 16 MB
   int64_t at = -1;
   {
      Bytes head(static_cast<size_t>(std::min<int64_t>(s.length(), 16 << 20)));
      read_full(s, head.data(), head.size());
      for (size_t i = 0; i + 16 <= head.size() && at < 0; i++)
         if (std::memcmp(&head[i], "SPKS", 4) == 0 && std::memcmp(&head[i + 12], "SPK0", 4) == 0)
            at = static_cast<int64_t>(i);
   }
   if (at < 0)
      throw BuildError("This is not a Stern .spk package.");
   if (at > 0)
      say("Package: at " + std::to_string(at) + ", past its installer");
   const BuildError unexpected("The package's index is not as expected.");
   for (int64_t pos = at + 12; pos + 16 <= s.length() && !m_has_folder;)
   {
      s.seek(pos);
      uint8_t g[16];
      read_full(s, g, 16);
      if (std::memcmp(g, "SPK0", 4) != 0 || std::memcmp(g + 8, "SIDX", 4) != 0)
         break;
      const Bytes gb(g, g + 16);
      const int64_t start = pos + 8, next = start + U32(gb, 4);
      const uint32_t sidx_size = U32(gb, 12);
      if (sidx_size < 0x38 || sidx_size > s.length())
         throw unexpected;
      Bytes sidx(sidx_size);
      read_full(s, sidx.data(), sidx.size());
      std::string name(reinterpret_cast<const char*>(sidx.data()), 16);
      name = name.substr(0, name.find('\0'));
      if (std::memcmp(&sidx[0x30], "STRS", 4) != 0)
         throw unexpected;
      const int count = static_cast<int>(U32(sidx, 0x28)), strs_at = 0x38, strs_size = static_cast<int>(U32(sidx, 0x34));
      const int64_t data = start + 8 + static_cast<int64_t>(sidx.size()) + 8;   // past 'SDAT' and its size
      std::vector<std::shared_ptr<FoundFile>> files;
      bool has_game = false, has_image = false;
      for (int64_t i = 0, fo = strs_at + static_cast<int64_t>(strs_size); i < count; i++)
      {
         if (fo < 0 || fo + 24 > static_cast<int64_t>(sidx.size()) || std::memcmp(&sidx[static_cast<size_t>(fo)], "FINF", 4) != 0)
            throw unexpected;
         const size_t p = static_cast<size_t>(fo) + 8;
         const size_t name_at = strs_at + static_cast<size_t>(U32(sidx, p));
         const int64_t size = U32(sidx, p + 4), offset = U32(sidx, p + 8), stored = U32(sidx, p + 12);
         if (name_at >= sidx.size())
            throw unexpected;
         const auto name_end = std::find(sidx.begin() + static_cast<std::ptrdiff_t>(name_at), sidx.end(), uint8_t(0));
         if (name_end == sidx.end())
            throw unexpected;
         const std::string file(sidx.begin() + static_cast<std::ptrdiff_t>(name_at), name_end);
         fo += 8 + static_cast<int64_t>(U32(sidx, static_cast<size_t>(fo) + 4));
         if (file.rfind(name + "/", 0) != 0)
            continue;
         std::string rel = file.substr(name.size() + 1);
         if (rel == "game")
            has_game = true;
         if (rel == "image.bin")
            has_image = true;
         if (rel.rfind("video/", 0) == 0)
            rel = rel.substr(6);   // LCD clips, under their own names
         if (rel.find('/') != std::string::npos)
            continue;
         if (stored != size)
            throw BuildError(rel + " is compressed in the package, which this builder does not read.");
         auto f = std::make_shared<FoundFile>();
         f->name = rel;
         f->size = size;
         f->source = data + offset;
         files.push_back(f);
      }
      if (has_game && has_image)
      {
         m_folder = name;
         m_has_folder = true;
         m_files.insert(m_files.end(), files.begin(), files.end());
         say("Game folder: /" + name + " (" + std::to_string(files.size()) + " files)");
      }
      if (next <= pos)
         break;
      pos = next;
   }
}

// ---------- the zip, written

static void put16(uint8_t* b, int v) { b[0] = static_cast<uint8_t>(v); b[1] = static_cast<uint8_t>(v >> 8); }
static void put32(uint8_t* b, uint32_t v) { b[0] = static_cast<uint8_t>(v); b[1] = static_cast<uint8_t>(v >> 8); b[2] = static_cast<uint8_t>(v >> 16); b[3] = static_cast<uint8_t>(v >> 24); }
static void put64(uint8_t* b, int64_t v) { put32(b, static_cast<uint32_t>(v)); put32(b + 4, static_cast<uint32_t>(static_cast<uint64_t>(v) >> 32)); }

static Bytes local_header(const FoundFile& f)
{
   const bool big = f.size >= 0xFFFFFFFFLL;   // its sizes in a ZIP64 field after its name
   Bytes h(static_cast<size_t>(zip_header_size(f)));
   put32(&h[0], 0x04034b50); put16(&h[4], big ? 45 : 10); put16(&h[6], 0); put16(&h[8], 0);
   put16(&h[10], 0); put16(&h[12], 0x21);   // 1980-01-01 00:00
   put32(&h[14], f.crc);
   put32(&h[18], big ? 0xFFFFFFFFu : static_cast<uint32_t>(f.size)); put32(&h[22], big ? 0xFFFFFFFFu : static_cast<uint32_t>(f.size));
   put16(&h[26], static_cast<int>(f.name.size())); put16(&h[28], big ? 20 : 0);
   std::memcpy(&h[30], f.name.data(), f.name.size());
   if (big)
   {
      put16(&h[30 + f.name.size()], 1);
      put16(&h[32 + f.name.size()], 16);
      put64(&h[34 + f.name.size()], f.size);
      put64(&h[42 + f.name.size()], f.size);
   }
   return h;
}

// Lays the zip out, copies every file to its place in one forward pass over each input, and takes the CRCs of what
// landed. verify then says what is wrong with them, if anything: the zip is finished either way, and stays a .partial
// when it is refused. A set that needs it - over 4 GB, or of 65535 files and more (a Spike 2 set) - is a ZIP64 zip:
// the entries past 4 GB carry their place in a ZIP64 field of the directory, a file of 4 GB and more its sizes (in its
// local header and in the directory), and the directory's own place and count are in a ZIP64 end record. A smaller
// set's zip has none of it. A comment, when the set has one, ends the zip (a Godot
// game's pack trailer)
// The set's own folder, when the caller places each set (a table's roms folder); else the output folder
fs::path Builder::set_folder(const fs::path& out_dir, const std::string& set_name)
{
   if (as_custom && !m_may_be_custom)
      throw BuildError("Only a Stern Spike 2 game can be added as a custom version so far, and this is none. Nothing was written.");
   if (!place)
      return out_dir;
   if (m_placed != set_name)
   {
      m_placed_dir = place(set_name);
      m_placed = set_name;
   }
   return m_placed_dir.empty() ? out_dir : m_placed_dir;
}

std::string Builder::write_zip(const fs::path& out_dir, const std::string& set_name, std::vector<std::shared_ptr<FoundFile>>& files,
   const std::function<std::string(OutFile&)>& verify, const std::function<Bytes(OutFile&, int64_t comment_at)>& comment,
   const std::function<LateFiles()>& late)
{
   std::error_code ec;
   const fs::path dir = set_folder(out_dir, set_name);
   fs::create_directories(dir, ec);
   fs::path target = dir / path_u8(set_name + ".zip");
   if (keep_existing && fs::exists(target, ec))
      throw SetSkipped(set_name + ".zip is in " + (dir == out_dir ? std::string("the output folder") : u8(dir)) + " already.");
   const fs::path partial = path_u8(u8(target) + ".partial");
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   // Never replace a user's ROM or partial file in the experimental Mac build.
   // The final exclusive rename below also protects against a race.
   const bool exclusive = set_name == "tank_260727b";
   if (exclusive)
   {
      const fs::file_status status = fs::symlink_status(target, ec);
      if (!ec && fs::exists(status))
         throw BuildError(u8(target) + " already exists; it was not changed.");
      if (ec && ec != std::errc::no_such_file_or_directory)
         throw BuildError("Cannot check " + u8(target) + ": " + ec.message());
      ec.clear();
   }
#else
   const bool exclusive = false;
#endif
   int64_t pos = 0, sizes = 0;
   for (auto& f : files)
   {
      f->data_offset = pos + zip_header_size(*f);
      pos = f->data_offset + f->size;
      sizes += f->size;
   }
   int64_t directory_at = pos;
   bool zip64 = directory_at >= 0xFFFFFFFFLL || files.size() >= 0xFFFF;
   {
      const fs::space_info space = fs::space(dir, ec);
      if (!ec && space.available != static_cast<std::uintmax_t>(-1) && static_cast<int64_t>(space.available) < directory_at + (1 << 20))
      {
         const fs::path abs = fs::absolute(dir, ec);
         throw BuildError("The set needs " + std::to_string(directory_at >> 20) + " MB; " + u8(abs.root_path()) + " has "
            + std::to_string(static_cast<int64_t>(space.available) >> 20) + " MB free.");
      }
   }

   std::vector<std::array<int64_t, 4>> runs;   // input, offset in it, length, destination
   for (const auto& f : files)
   {
      if (f->source >= 0)
      {
         if (f->size > 0)
            runs.push_back({ f->input, f->source, f->size, f->data_offset });
         continue;
      }
      const int64_t bs = f->block_size, n_blocks = static_cast<int64_t>(f->blocks.size());
      for (int64_t i = 0; i < n_blocks;)
      {
         int64_t j = i + 1;
         if (f->blocks[static_cast<size_t>(i)] == 0)
         {
            i = j;   // a hole reads as zeros
            continue;
         }
         while (j < n_blocks && f->blocks[static_cast<size_t>(j)] == f->blocks[static_cast<size_t>(j - 1)] + 1)
            j++;
         const int64_t len = std::min((j - i) * bs, f->size - i * bs), to = f->data_offset + i * bs;
         if (!f->nest)
            runs.push_back({ f->input, f->part_start + static_cast<int64_t>(f->blocks[static_cast<size_t>(i)]) * bs, len, to });
         else
            f->nest->each(f->part_start + static_cast<int64_t>(f->blocks[static_cast<size_t>(i)]) * bs, len,
               [&](int64_t at, int64_t into, int64_t n) { runs.push_back({ f->input, at, n, to + into }); });
         i = j;
      }
   }
   std::sort(runs.begin(), runs.end(), [](const auto& a, const auto& b) { return a[0] != b[0] ? a[0] < b[0] : a[1] < b[1]; });
   int64_t total = 0;
   for (const auto& r : runs)
      total += r[2];

   std::string refused;
   {
      OutFile output(partial, exclusive);
      m_partial = u8(partial);   // only a partial file this build successfully created
      output.set_length(directory_at);
      // Each input is read once, front to back. Runs that share bytes of it (two names for one file: hard links)
      // are filled from the same read
      int64_t copied = 0;
      Bytes buf(1 << 20);
      std::vector<std::array<int64_t, 4>> active;
      for (size_t at = 0; at < runs.size();)
      {
         const int64_t input = runs[at][0];
         std::unique_ptr<ForwardReader> reader = m_inputs[static_cast<size_t>(input)]();
         while (!active.empty() || (at < runs.size() && runs[at][0] == input))
         {
            check();
            if (active.empty())
               reader->skip_to(runs[at][1]);
            const int64_t from = reader->position;
            while (at < runs.size() && runs[at][0] == input && runs[at][1] <= from)
               active.push_back(runs[at++]);
            int64_t stop = from;
            for (const auto& r : active)
               stop = std::max(stop, r[1] + r[2]);
            stop = std::min(stop, from + static_cast<int64_t>(buf.size()));
            if (at < runs.size() && runs[at][0] == input)
               stop = std::min(stop, runs[at][1]);
            const size_t n = static_cast<size_t>(stop - from);
            reader->read_exactly(buf.data(), n);
            for (const auto& r : active)
            {
               const int64_t upto = std::min(stop, r[1] + r[2]);
               if (upto <= from)
                  continue;
               output.write_at(r[3] + (from - r[1]), buf.data(), static_cast<size_t>(upto - from));
               copied += upto - from;
            }
            active.erase(std::remove_if(active.begin(), active.end(), [stop](const auto& r) { return r[1] + r[2] <= stop; }), active.end());
            stage("Copying the game files", static_cast<double>(copied) / static_cast<double>(std::max<int64_t>(1, total)));
         }
      }

      // CRCs from what landed in the zip
      int64_t checked = 0;
      for (auto& f : files)
      {
         uint32_t crc = 0;
         int64_t at = f->data_offset;
         for (int64_t left = f->size; left > 0;)
         {
            check();
            const size_t n = output.read_at(at, buf.data(), static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(buf.size()), left)));
            if (n == 0)
               throw EndOfStream("The zip ends early");
            crc = crc32_update(crc, buf.data(), n);
            left -= static_cast<int64_t>(n);
            at += static_cast<int64_t>(n);
            checked += static_cast<int64_t>(n);
            stage("Checking the files", static_cast<double>(checked) / static_cast<double>(std::max<int64_t>(1, sizes)));
         }
         f->crc = crc;
      }
      refused = verify(output);

      // what the set gets once its files are known: after them, before the directory
      if (refused.empty() && late)
      {
         const LateFiles more = late();
         for (const auto& [name, bytes] : more.files)
         {
            auto f = std::make_shared<FoundFile>();
            f->name = name;
            f->size = static_cast<int64_t>(bytes.size());
            f->source = 0;
            f->crc = crc32_update(0, bytes.data(), bytes.size());
            f->data_offset = directory_at + zip_header_size(*f);
            output.write_at(f->data_offset, bytes.data(), bytes.size());
            directory_at = f->data_offset + f->size;
            files.push_back(f);
         }
         zip64 = directory_at >= 0xFFFFFFFFLL || files.size() >= 0xFFFF;
         if (!more.set_name.empty() && more.set_name != set_name)
         {
            const fs::path its = set_folder(out_dir, more.set_name);
            fs::create_directories(its, ec);
            target = its / path_u8(more.set_name + ".zip");
         }
      }

      // Headers and the central directory
      Bytes central;
      for (const auto& f : files)
      {
         const Bytes lh = local_header(*f);
         const int64_t header_at = f->data_offset - static_cast<int64_t>(lh.size());
         output.write_at(header_at, lh.data(), lh.size());
         const bool beyond = header_at >= 0xFFFFFFFFLL, big = f->size >= 0xFFFFFFFFLL;
         // the ZIP64 field: the sizes (a file of 4 GB and more), then the header's place (past 4 GB), each 8 bytes
         const size_t field = (big ? 16 : 0) + (beyond ? 8 : 0);
         Bytes ch(46 + f->name.size() + (field ? 4 + field : 0));
         put32(&ch[0], 0x02014b50); put16(&ch[4], beyond || big ? 45 : 20); put16(&ch[6], beyond || big ? 45 : 10);
         std::memcpy(&ch[8], &lh[6], 26 - 6 + 2);   // flags .. name length: same fields as the local header
         put16(&ch[30], field ? static_cast<int>(4 + field) : 0); put16(&ch[32], 0); put16(&ch[34], 0); put16(&ch[36], 0); put32(&ch[38], 0);
         put32(&ch[42], beyond ? 0xFFFFFFFFu : static_cast<uint32_t>(header_at));
         std::memcpy(&ch[46], f->name.data(), f->name.size());
         if (field)
         {
            size_t at = 46 + f->name.size();
            put16(&ch[at], 1);
            put16(&ch[at + 2], static_cast<int>(field));
            at += 4;
            if (big)
            {
               put64(&ch[at], f->size);
               put64(&ch[at + 8], f->size);
               at += 16;
            }
            if (beyond)
               put64(&ch[at], header_at);
         }
         central.insert(central.end(), ch.begin(), ch.end());
      }
      output.write_at(directory_at, central.data(), central.size());
      const int64_t count = static_cast<int64_t>(files.size());
      if (zip64)
      {
         // the ZIP64 end record, and the locator that says where it is
         uint8_t end64[56 + 20] = {};
         put32(&end64[0], 0x06064b50); put64(&end64[4], 44); put16(&end64[12], 45); put16(&end64[14], 45);
         put64(&end64[24], count); put64(&end64[32], count); put64(&end64[40], static_cast<int64_t>(central.size())); put64(&end64[48], directory_at);
         put32(&end64[56], 0x07064b50); put32(&end64[60], 0); put64(&end64[64], directory_at + static_cast<int64_t>(central.size())); put32(&end64[72], 1);
         output.write(end64, sizeof(end64));
      }
      // the zip's comment, when the set has one (a Godot game's pack trailer): it ends the zip
      Bytes tail;
      if (comment && refused.empty())
         tail = comment(output, directory_at + static_cast<int64_t>(central.size()) + (zip64 ? 76 : 0) + 22);
      if (tail.size() > 0xFFFF)
         throw BuildError("The zip's comment is too long.");
      uint8_t end[22] = {};
      put32(&end[0], 0x06054b50); put16(&end[8], static_cast<int>(std::min<int64_t>(count, 0xFFFF))); put16(&end[10], static_cast<int>(std::min<int64_t>(count, 0xFFFF)));
      put32(&end[12], static_cast<uint32_t>(central.size())); put32(&end[16], zip64 ? 0xFFFFFFFFu : static_cast<uint32_t>(directory_at));
      put16(&end[20], static_cast<int>(tail.size()));
      output.write(end, sizeof(end));
      if (!tail.empty())
         output.write(tail.data(), tail.size());
      output.close();
   }
   if (!refused.empty())
   {
      fs::remove(partial, ec);   // a refused set is no set: nothing of it is left
      m_partial.clear();
      throw BuildError(refused);
   }
#if defined(__APPLE__) && VPMU_MACOS_TANK_BUILD
   if (exclusive)
   {
      ec.clear();
      if (::renamex_np(partial.c_str(), target.c_str(), RENAME_EXCL) != 0)
         ec = std::error_code(errno, std::generic_category());
   }
   else
#endif
   {
   fs::path whole = partial;
   if (target.parent_path() != partial.parent_path())
   {
      // named another way than it was begun, its folder may be on another drive. What is there stays until all of it is over
      whole = path_u8(u8(target) + ".partial");
      fs::rename(partial, whole, ec);
      if (ec)
      {
         ec.clear();
         stage("Moving the set to its folder", -1);
         const bool copied = fs::copy_file(partial, whole, fs::copy_options::overwrite_existing, ec);
         std::error_code gone;
         fs::remove(copied ? partial : whole, gone);
         if (!copied)
            throw BuildError("The set can not be written in " + u8(target.parent_path()) + ": " + ec.message());
      }
      m_partial = u8(whole);
   }
   if (fs::exists(target, ec))
      fs::remove(target, ec);
   fs::rename(whole, target, ec);
   }
   if (ec)
      throw BuildError("The zip can not be named " + u8(target.filename()) + ": " + ec.message()
         + (fs::exists(target) ? ". The " + u8(target.filename()) + " there is in use: close the game, and build it again." : ""));
   m_partial.clear();
   return u8(target);
}

// ---------- a folder

namespace
{

// What a folder's build has finished, file by file, so that a build stopped (Stop, the window closed, Ctrl+C, the
// machine off) can go on where it left off: one small text file for each folder and output folder, in
// Builder::records_dir, deleted when the build ends. A line: what the file gave (built, skipped, failed), its path
// under the folder, its size and last write time (a file changed since is read again), the zip's name or why there
// is none, and when the line was written
class RunRecord
{
public:
   struct Entry
   {
      std::string kind, text;
   };

   RunRecord(const fs::path& folder, const fs::path& out_dir)
   {
      std::error_code ec;
      m_folder = u8(fs::absolute(folder, ec));
      m_out = u8(fs::absolute(out_dir, ec));
      auto bare = [](std::string s) {
         while (s.size() > 1 && (s.back() == '\\' || s.back() == '/'))
            s.pop_back();
         return lower(s);
      };
      const std::string key = bare(m_folder) + "|" + bare(m_out);
      m_path = Builder::records_dir.empty() ? fs::path() : Builder::records_dir / path_u8(sha256_hex(key).substr(0, 16) + ".txt");
   }

   bool exists() const
   {
      std::error_code ec;
      return !m_path.empty() && fs::exists(m_path, ec);
   }

   static std::string stamp(const fs::path& path)
   {
      std::error_code ec;
      const auto size = fs::file_size(path, ec);
      if (ec)
         return "";
      const auto when = fs::last_write_time(path, ec);
      if (ec)
         return "";
      return std::to_string(size) + "\t" + std::to_string(static_cast<long long>(when.time_since_epoch().count()));
   }

   static std::string flat(std::string text)
   {
      for (char& c : text)
         if (c == '\t' || c == '\r' || c == '\n')
            c = ' ';
      return text;
   }

   void load()
   {
      m_done.clear();
      std::string data;
      if (m_path.empty() || !read_file(m_path, data))
         return;
      for (const std::string& raw : split(data, '\n'))
      {
         std::string line = raw;
         if (!line.empty() && line.back() == '\r')
            line.pop_back();
         if (line.empty() || line[0] == '#')
            continue;
         const std::vector<std::string> part = split(line, '\t');
         if (part.size() < 5)
            continue;
         m_done[lower(part[1]) + "\t" + part[2] + "\t" + part[3]] = Entry { part[0], part[4] };
      }
   }

   // What the file gave in the earlier build, if it was finished then and is unchanged since
   const Entry* finished(const std::string& shown, const fs::path& path) const
   {
      const std::string s = stamp(path);
      if (s.empty())
         return nullptr;
      const auto it = m_done.find(lower(shown) + "\t" + s);
      return it == m_done.end() ? nullptr : &it->second;
   }

   // A file finished; false when the record can not be written (the build goes on without it)
   bool add(const std::string& kind, const std::string& shown, const fs::path& path, const std::string& text)
   {
      if (m_path.empty())
         return false;
      std::error_code ec;
      fs::create_directories(m_path.parent_path(), ec);
      std::string line = kind + "\t" + flat(shown) + "\t" + stamp(path) + "\t" + flat(text) + "\t"
         + std::to_string(static_cast<int64_t>(std::time(nullptr))) + "\n";
      if (!fs::exists(m_path, ec))
         line = "# VPMU: the build of " + m_folder + " into " + m_out + "\n" + line;
#ifdef _WIN32
      std::FILE* f = _wfopen(m_path.c_str(), L"ab");
#else
      std::FILE* f = std::fopen(m_path.c_str(), "ab");
#endif
      if (!f)
         return false;
      const bool ok = std::fwrite(line.data(), 1, line.size(), f) == line.size();
      return std::fclose(f) == 0 && ok;
   }

   void remove()
   {
      std::error_code ec;
      if (!m_path.empty())
         fs::remove(m_path, ec);
   }

   // The earlier build's finished files, and when the last was
   bool summary(int& n, std::time_t& last) const
   {
      std::string data;
      n = 0;
      last = 0;
      if (m_path.empty() || !read_file(m_path, data))
         return false;
      for (const std::string& raw : split(data, '\n'))
      {
         if (raw.empty() || raw[0] == '#' || raw == "\r")
            continue;
         n++;
         const std::vector<std::string> part = split(raw, '\t');
         if (part.size() >= 6)
            last = std::max<std::time_t>(last, static_cast<std::time_t>(std::atoll(part[5].c_str())));
      }
      return true;
   }

private:
   fs::path m_path;
   std::string m_folder, m_out;
   std::map<std::string, Entry> m_done;
};

bool sort_less_ci(const std::string& a, const std::string& b)
{
   const size_t n = std::min(a.size(), b.size());
   for (size_t i = 0; i < n; i++)
   {
      const unsigned char x = static_cast<unsigned char>(a[i] >= 'a' && a[i] <= 'z' ? a[i] - 32 : a[i]);
      const unsigned char y = static_cast<unsigned char>(b[i] >= 'a' && b[i] <= 'z' ? b[i] - 32 : b[i]);
      if (x != y)
         return x < y;
   }
   return a.size() < b.size();
}

bool is_partition_table(const uint8_t* b, int64_t length)
{
   if (b[510] != 0x55 || b[511] != 0xAA)
      return false;
   const int64_t sectors = length / 512;
   bool inside = false;
   for (int e = 446; e < 510; e += 16)
   {
      if (b[e] != 0 && b[e] != 0x80)
         return false;
      const uint32_t start = b[e + 8] | b[e + 9] << 8 | b[e + 10] << 16 | static_cast<uint32_t>(b[e + 11]) << 24;
      if (b[e + 4] != 0 && start > 0 && start < sectors)
         inside = true;
   }
   return inside;
}

// A whole disk image: an MBR (its signature, every entry's status 0 or 0x80) with a partition that starts inside the
// file
bool has_partition_table(const fs::path& path)
{
   try
   {
      File s(path);
      if (s.length() < 1024)
         return false;
      uint8_t b[512];
      if (s.read(b, 512) != 512)
         return false;
      return is_partition_table(b, s.length());
   }
   catch (const std::exception&)
   {
      return false;
   }
}

const char* const raw_images[] = { ".iso", ".img", ".bin", ".raw" };

bool ends_with_any(const std::string& name, std::initializer_list<const char*> endings)
{
   for (const char* e : endings)
      if (ends_with_i(name, e))
         return true;
   return false;
}

// A .zip whose largest file is a whole card image (.img, .iso or .raw that starts with a partition table), as Cactus
// Canyon 1.1.7's software is; not a set's zip (its largest file image.bin, a library or a sound file), nor one that is
// not a zip. One whose image can not be unpacked here counts, so that its build says why
bool zip_holds_image(const fs::path& path)
{
   std::unique_ptr<ImageSource> source;
   try
   {
      source = std::make_unique<ImageSource>(path);
   }
   catch (const std::exception&)
   {
      return false;
   }
   if (source->length < 1024 || !ends_with_any(source->entry_name, { ".img", ".iso", ".raw" }))
      return false;
   try
   {
      auto r = source->open();
      uint8_t b[512];
      r->read_exactly(b, 512);
      return is_partition_table(b, source->length);
   }
   catch (const std::exception&)
   {
      return true;
   }
}

// A .7z whose largest file is a disk image, by its name; one that can not be listed counts, so that its build says why
bool holds_image(const fs::path& path)
{
   try
   {
      const std::string entry = ImageSource(path).entry_name;
      for (const char* e : raw_images)
         if (ends_with_i(entry, e))
            return true;
      return false;
   }
   catch (const std::exception&)
   {
      return true;
   }
}

bool skipped_folder(const fs::path& p)
{
   std::error_code ec;
   if (fs::is_symlink(fs::symlink_status(p, ec)))
      return true;
#ifdef _WIN32
   const DWORD a = GetFileAttributesW(p.c_str());
   if (a == INVALID_FILE_ATTRIBUTES)
      return true;
   if ((a & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
      return true;
   if ((a & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) == (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
      return true;
#endif
   return false;
}

void find_in(const fs::path& folder, std::vector<fs::path>& found)
{
   std::vector<std::pair<std::string, fs::path>> files, folders;
   std::error_code ec;
   fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
   if (ec)
      return;
   for (; it != fs::directory_iterator(); it.increment(ec))
   {
      if (ec)
         return;
      std::error_code e2;
      const fs::file_status st = it->symlink_status(e2);
      if (e2)
         continue;
      if (fs::is_directory(st))
         folders.emplace_back(name_of(it->path()), it->path());
      else if (fs::is_regular_file(st) || (fs::is_symlink(st) && fs::is_regular_file(it->status(e2))))
         files.emplace_back(name_of(it->path()), it->path());
      else if (fs::is_symlink(st))
         continue;   // a link to a folder is not followed
   }
   auto by_name = [](const auto& a, const auto& b) { return sort_less_ci(a.first, b.first); };
   std::sort(files.begin(), files.end(), by_name);
   std::sort(folders.begin(), folders.end(), by_name);
   std::vector<const PedrettiKit*> kits;
   for (const auto& [name, path] : files)
   {
      if (const PedrettiKit* kit = pedretti_kit_with(name))
      {
         if (std::find(kits.begin(), kits.end(), kit) == kits.end())
            found.push_back(path);
         kits.push_back(kit);
      }
      else if (ends_with_any(name, { ".iso.zip", ".sdcard.raw.zip", ".spk" }) || spooky_is_package(name) || spooky_is_godot_update(name))
         found.push_back(path);
      else if (spooky_is_pkg(name) && (spooky_pkg_zip_length(path) >= 0 || openpgp_is_passphrase_file(path) || spooky_pkg_is_gzip(path)))
         found.push_back(path);
#if VPMU_FAST
      else if (fast_is_update(name) && openpgp_is_passphrase_file(path))
         found.push_back(path);
#endif
      else if ((pb_is_update(path) && !pb_goes_with_another(path)) || (ends_with_i(name, ".gz") && pb_game_of_image(path)))
         found.push_back(path);
      else if (ends_with_i(name, ".7z"))
      {
         if (holds_image(path))
            found.push_back(path);
      }
      else if (ends_with_i(name, ".zip"))
      {
         if (zip_holds_image(path) || proc_game_of_zip(path))
            found.push_back(path);
#if VPMU_FAST
         else if (mpf_is_update(path))
            found.push_back(path);
#endif
      }
      else if (ends_with_any(name, { ".iso", ".img", ".bin", ".raw" }))
      {
         if (has_partition_table(path) || pb_game_of_image(path))
            found.push_back(path);
#if VPMU_FAST
         else if (ends_with_i(name, ".iso") && mpf_is_update(path))
            found.push_back(path);
#endif
      }
#if VPMU_FAST
      else if (ends_with_i(name, "-ptcl-img.gz.aa") && mpf_is_update(path))
         found.push_back(path);
#endif
   }
   for (const auto& entry : folders)
      if (!skipped_folder(entry.second))
         find_in(entry.second, found);
}

} // namespace

// The game's software in a folder and its subfolders, a folder's own files before its subfolders', each in name
// order: .iso.zip, .sdcard.raw.zip and .spk files; .iso, .img, .bin and .raw files that start with a partition table
// (a whole card or eMMC image, not a partition image or a game's own image.bin); a .7z whose largest file is such an
// image (or that can not be listed: its build says why); each Pedretti kit's files once for a folder, the build finding
// the others beside the one given; a Spooky Pinball game's package (its build takes Unity's installer from beside
// it, when it is there); a Pinball Brothers game's restore image (.iso, .img.gz) or update (.upd: its build takes the game it
// goes over from beside it); a Barrels of Fun game's update (VPMU_FAST; its
// build takes Godot's export templates from beside it); an MPF game's update (VPMU_FAST): a Clonezilla Live .iso, or the
// game partition's file of it, or a zip of its folder. Links to other folders and the system's hidden folders are not followed
std::vector<fs::path> Builder::find_software(const fs::path& folder)
{
   std::vector<fs::path> found;
   find_in(folder, found);
   return found;
}

std::string Builder::earlier_run(const fs::path& folder, const fs::path& out_dir)
{
   try
   {
      RunRecord r(folder, out_dir);
      if (!r.exists())
         return "";
      int n = 0;
      std::time_t last = 0;
      if (!r.summary(n, last) || n == 0)
         return "";
      std::string text = std::to_string(n) + (n == 1 ? " file was" : " files were") + " finished";
      if (last > 0)
      {
         std::tm tm {};
#ifdef _WIN32
         localtime_s(&tm, &last);
#else
         localtime_r(&last, &tm);
#endif
         char buf[32];
         std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
         text += std::string(", the last at ") + buf;
      }
      return text;
   }
   catch (const std::exception&)
   {
      return "";
   }
}

std::string Builder::tally() const
{
   return std::to_string(built) + (built == 1 ? " set" : " sets") + " built, " + std::to_string(skipped) + " skipped, "
      + std::to_string(failed) + (failed == 1 ? " file" : " files") + " not built.";
}

// Each game's software in a folder and its subfolders (find_software), one at a time, each by a builder of its own. A
// set the output folder holds is kept (the same game found twice, or a stopped run started again), a code version
// PinMAME has no set for is passed over, and a file that gives no set is noted and the next one read. What each file
// gave goes in the build's record (RunRecord) until the build ends; with continue_run, the files an earlier build that
// did not finish got through are not read again. Returns the output folder
std::string Builder::build_folder(const fs::path& folder_in, const fs::path& out_dir)
{
   std::error_code ec;
   const fs::path folder = fs::absolute(folder_in, ec);
   std::string prefix = u8(folder);
   if (prefix.empty() || (prefix.back() != '\\' && prefix.back() != '/'))
      prefix += static_cast<char>(fs::path::preferred_separator);
   say("Folder: " + u8(folder));
   stage("Looking for the game's software", -1);
   const std::vector<fs::path> found = find_software(folder);
   if (found.empty())
      throw BuildError("No game's software in " + u8(folder) + " or its subfolders.");
   say(std::to_string(found.size()) + (found.size() == 1 ? " file" : " files") + " to read, one at a time. The sets go to "
      + (place ? "their tables' folders, as your tables keep them (else " + u8(out_dir) + ")" : u8(out_dir)) + "; a set there already is kept.");
   std::vector<std::string> shown_as;
   for (const auto& path : found)
   {
      const std::string s = u8(path);
      shown_as.push_back(begins_with_i(s, prefix) ? s.substr(prefix.size()) : s);
   }
   RunRecord record(folder, out_dir);
   if (continue_run)
      record.load();
   else if (record.exists())
   {
      record.remove();
      say("An earlier build of this folder into this output folder did not finish; this one starts over.");
   }
   std::vector<const RunRecord::Entry*> earlier;
   int before = 0;
   for (size_t i = 0; i < found.size(); i++)
   {
      const RunRecord::Entry* was = record.finished(shown_as[i], found[i]);
      earlier.push_back(was);
      if (was)
         before++;
   }
   if (before > 0)
      say("Going on where the earlier build of this folder left off: " + std::to_string(before) + " of the " + std::to_string(found.size())
         + " files were finished then and are not read again.");
   else if (continue_run)
      say("No earlier build of this folder to go on from: every file is read.");
   results.clear();
   size_t finished = 0;
   bool unrecorded = false;
   auto report = [this]() {
      built = skipped = failed = 0;
      for (const auto& r : results)
         (r.kind == "built" ? built : r.kind == "skipped" ? skipped : failed)++;
      say("");
      say(tally());
      for (const char* kind : { "built", "skipped", "failed" })
      {
         bool head = false;
         for (const auto& r : results)
            if (r.kind == kind)
            {
               if (!head)
                  say(std::string(kind) == "built" ? "Built:" : std::string(kind) == "skipped" ? "Skipped:" : "Not built:");
               head = true;
               say("  " + r.file + ": " + r.text);
            }
      }
   };
   try
   {
      for (size_t i = 0; i < found.size(); i++)
      {
         check();
         const std::string& shown = shown_as[i];
         if (earlier[i])
         {
            results.push_back({ earlier[i]->kind, shown, earlier[i]->text + " (earlier build)" });
            finished++;
            continue;
         }
         const std::string count = "(" + std::to_string(i + 1) + " of " + std::to_string(found.size()) + ") ";
         say("");
         say("--- " + count + shown);
         Builder one;
         one.m_parent = this;
         one.keep_existing = true;
         one.known_sets_only = true;
         one.place = place;
         one.python_dir = python_dir;
         one.unity_dir = unity_dir;
         one.pinmame_dir = pinmame_dir;
         one.godot_dir = godot_dir;
         one.mpf_dir = mpf_dir;
         one.mpf_rows = mpf_rows;
         one.mpf_kit_rows = mpf_kit_rows;
         one.fast_rows = fast_rows;
         one.godot_rows = godot_rows;
         one.spooky_godot_rows = spooky_godot_rows;
         one.spike1_rows = spike1_rows;
         one.spike2_rows = spike2_rows;
         one.spike2_root_rows = spike2_root_rows;
         one.may_download = may_download;
         one.ask_key = ask_key;
         one.user_agent = user_agent;
         one.log = log;
         one.progress = [this, count](const std::string& s, double f) { stage(count + s, f); };
         std::string kind, text;
         try
         {
            text = name_of(path_u8(one.build({ found[i] }, out_dir)));
            kind = "built";
         }
         catch (const SetSkipped& x)
         {
            say(std::string("Skipped: ") + x.what());
            kind = "skipped";
            text = x.what();
         }
         catch (const Cancelled&)
         {
            if (!one.m_partial.empty())
               fs::remove(path_u8(one.m_partial), ec);
            throw;
         }
         catch (const std::exception& x)
         {
            say(std::string("Not built: ") + x.what());
            kind = "failed";
            text = x.what();
         }
         results.push_back({ kind, shown, text });
         finished++;
         if (!record.add(kind, shown, found[i], text) && !unrecorded)
         {
            unrecorded = true;
            say("(The build's record could not be written: stopped, this folder's build would start over.)");
         }
      }
   }
   catch (const Cancelled&)
   {
      summary = "Stopped. " + std::to_string(finished) + " of the " + std::to_string(found.size())
         + " files are finished; build this folder again to go on from there.";
      report();
      throw;
   }
   report();
   record.remove();
   summary = "Done. " + tally();
   stage("Done", 1);
   return u8(out_dir);
}

// ---------- the whole job

// The game's software: one file, a Pedretti kit's files, or one folder. Stopped, the build's unfinished zip goes
std::string Builder::build(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   try
   {
      return build_one(inputs, out_dir);
   }
   catch (const Cancelled&)
   {
      std::error_code ec;
      if (!m_partial.empty())
         fs::remove(path_u8(m_partial), ec);
      m_partial.clear();
      throw;
   }
}

// Stern's update package for a USB stick, zipped (the game code page's .spk.zip: a .spk in
// it, or the parts of one): no SD card image, and no set comes from it. The zip by its name, or by the file in it when
// its name is another (a browser's "(1)")
static void refuse_zipped_package(const fs::path& input)
{
   auto lower = [](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return s;
   };
   const std::string name = lower(name_of(input));
   if (!ends_with_i(name, ".zip"))
      return;
   std::string inside;
   if (!ends_with_i(name, ".spk.zip"))
   {
      try
      {
         inside = lower(ImageSource(input).entry_name);
      }
      catch (const std::exception&)
      {
         return;   // the build reads it again and says why
      }
      if (!ends_with_i(inside, ".spk") && inside.find(".spk.") == std::string::npos)
         return;
   }
   throw SetSkipped("This is a Stern game's update package (a .spk in a zip, for a USB stick), not its SD card image. A Stern "
                    "Spike 2 game's set comes from its SD card image: choose the .sdcard.raw.zip from Stern's SD card images page.");
}

std::string Builder::build_one(const std::vector<fs::path>& inputs, const fs::path& out_dir)
{
   std::error_code ec;
   if (inputs.empty())
      throw BuildError("Choose the game's software: a file, or a folder.");
   if (inputs.size() == 1 && fs::is_directory(inputs[0], ec))
      return build_folder(inputs[0], out_dir);
   // A Pedretti kit's files: a package says so by its name, or the card image by its own
   const PedrettiKit* kit = nullptr;
   std::string by;
   for (const auto& in : inputs)
   {
      const std::string name = name_of(in);
      if (!pedretti_is_package(name))
         continue;
      const PedrettiKit* its = pedretti_kit_of_package(name);
      if (kit && its != kit)
         throw BuildError(by + " and " + name + " are two games' packages, " + kit->name + "'s and " + its->name + "'s: choose one game's files.");
      kit = its;
      by = name;
   }
   for (const auto& in : inputs)
      if (!kit)
         kit = pedretti_kit_with(name_of(in));
   if (kit)
      return build_kit(*kit, inputs, out_dir);
   // Spooky Pinball's and American Pinball's games, on a system VPMU does not run them on: one line, and nothing read
   if (const std::string why = not_on_this_system(inputs); !why.empty())
   {
      if (known_sets_only)
         throw SetSkipped(why);
      throw BuildError(why);
   }
   // A Pinball Brothers game's update, over the game's set or its maker's restore image
   if (std::any_of(inputs.begin(), inputs.end(), [](const fs::path& in) { return pb_is_update(in); }))
      return build_pb_update(inputs, out_dir);
   // its set made already (shared, or from another computer)
   if (inputs.size() == 1)
      if (const PbGame* pb = pb_game_of_set(inputs[0]))
         return build_pb_set(*pb, inputs[0], out_dir);
   // A game's set made already (shared, downloaded, moved from another computer): where a build puts it, with what it
   // runs on (players_only: that alone)
   if (std::any_of(inputs.begin(), inputs.end(), [this](const fs::path& in) { return ends_with_i(name_of(in), ".zip") && made_set(in); }))
      return build_made_set(inputs, out_dir);
   // A P-ROC game (Spooky Pinball's, American Pinball's): its encrypted update (or that update already decrypted, as a
   // .zip), and Unity's installer if the user has it
   if (std::any_of(inputs.begin(), inputs.end(), [](const fs::path& in) {
          return (spooky_is_pkg(name_of(in)) && !openpgp_is_passphrase_file(in) && !spooky_pkg_is_gzip(in)) || (ends_with_i(name_of(in), ".zip") && proc_game_of_zip(in));
       }))
      return build_proc(inputs, out_dir);
#if VPMU_FAST
   // A Barrels of Fun game: its update, and Godot's export templates if the user has them
   if (std::any_of(inputs.begin(), inputs.end(), [](const fs::path& in) { return fast_is_update(name_of(in)) || godot_is_templates(name_of(in)); }))
      return build_fast(inputs, out_dir);
   // An MPF game (Haggis Pinball's, HEXA Pinball's): its update, a Clonezilla Live ISO image, or the game partition's file
   // of it, or a zip of its folder, and the files of what runs it if the user has them
   // (a Pinball Brothers game's restore image is a Clonezilla Live ISO image too: that one is its, below)
   if (std::any_of(inputs.begin(), inputs.end(), [this](const fs::path& in) { return !pb_game_of_image(in) && mpf_is_update(in, mpf_rows); }))
      return build_mpf(inputs, out_dir);
#endif
   // A Spooky Pinball game on Godot: its update, and Godot's export templates if the user has them
   if (std::any_of(inputs.begin(), inputs.end(), [](const fs::path& in) { return spooky_is_godot_update(name_of(in)); }))
      return build_spooky_godot(inputs, out_dir);
   // A Spooky Pinball game: its package, and Unity's installer if the user has it
   if (std::any_of(inputs.begin(), inputs.end(), [](const fs::path& in) {
          return spooky_is_package(name_of(in)) || unity_is_installer(name_of(in)) || (spooky_is_pkg(name_of(in)) && (openpgp_is_passphrase_file(in) || spooky_pkg_is_gzip(in)));
       }))
      return build_spooky(inputs, out_dir);
   if (inputs.size() != 1)
      throw BuildError("Choose one file - only FunHouse 2.0's, Whirlwind: Total Chaos's and Spooky Pinball's sets take several.");
   const fs::path& input = inputs[0];
   if (!fs::exists(input, ec))
      throw BuildError(u8(input) + " is not there.");
   refuse_zipped_package(input);
   if (spike2_is_download(u8(input)))
      return build_spike2(input, out_dir);
   // A Pinball Brothers game: the maker's restore image, by the backup in it or its disk
   if (const PbGame* pb = pb_game_of_image(input))
      return build_pb(*pb, input, out_dir);
   // A Chicago Gaming game by its name: the file's, or for a .7z or a .zip the card image's inside it
   std::vector<std::string> names { name_of(input) };
   if (ends_with_i(names[0], ".7z"))
   {
      m_listed = std::make_shared<ImageSource>(input);
      names.push_back(m_listed->entry_name);
   }
   else if (ends_with_i(names[0], ".zip"))
   {
      // a zip that cannot be read so far is read again by the build, which says why
      try
      {
         names.push_back(ImageSource(input).entry_name);
      }
      catch (const std::exception&)
      {
      }
   }
   for (const auto& name : names)
   {
      if (pulp_fiction_is_download(name))
         return build_cgc(pulp_fiction_codes, input, out_dir, false);
      if (cactus_canyon_is_download(name))
         return build_cactus_canyon(input, out_dir, false);
      if (const CgcGame* remake = wpc_remake_for_download(name))
         return build_cgc(*remake, input, out_dir, false);
   }
   return build_spike1(input, out_dir);
}

// The image to read: the .7z build() listed already, or the file opened now
std::shared_ptr<ImageSource> Builder::image_of(const fs::path& path)
{
   return m_listed && m_listed->file_path() == path ? m_listed : std::make_shared<ImageSource>(path);
}

} // namespace rombuild
