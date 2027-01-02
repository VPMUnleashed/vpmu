// license:BSD-3-Clause

// The ROM builder's own pieces, shared by engine.cpp (reads, file systems, the zip, a folder's build) and
// machines.cpp (each machine's set)
#pragma once

#include "builder.h"

#include <array>
#include <cstdio>
#include <unordered_set>

namespace rombuild
{

inline uint32_t U32(const Bytes& d, size_t o) { return d[o] | d[o + 1] << 8 | d[o + 2] << 16 | static_cast<uint32_t>(d[o + 3]) << 24; }
inline uint16_t U16(const Bytes& d, size_t o) { return static_cast<uint16_t>(d[o] | d[o + 1] << 8); }

// A disk image that is a file of another one (a Chicago Gaming game's card holds the machine's eMMC image as a
// file): the file's runs, each where it starts in the file, where on the image that holds it, and how long. What
// no run covers reads as zeros. A file system in the nested image counts its offsets in the file; they are turned
// into the image's here
struct Nest
{
   int64_t length = 0;
   std::vector<std::array<int64_t, 3>> runs;
   // the pieces of the image a part of the file lies in: each one's place on the image, where it falls in the
   // part, and its length
   template <class F> void each(int64_t offset, int64_t len, F piece) const
   {
      for (const auto& r : runs)
      {
         const int64_t from = std::max(offset, r[0]), to = std::min(offset + len, r[0] + r[2]);
         if (from < to)
            piece(r[1] + (from - r[0]), from - offset, to - from);
      }
   }
   // a file's blocks (0: a hole), counted from part_start, as runs
   static std::shared_ptr<Nest> of(const std::vector<uint32_t>& blocks, int64_t part_start, int block_size, int64_t size);
};

struct Partition
{
   int64_t start = 0;
   int block_size = 0;
   uint32_t first_data_block = 0, inodes_per_group = 0, blocks_per_group = 0, groups = 0;
   int inode_size = 0, desc_size = 32;
   bool file_type = false, group_csum = false;
   Bytes gdt;
   std::shared_ptr<Nest> nest;
};

// A file of the set, in the input numbered `input`: on an image, its file system blocks (each block_size bytes,
// counted from part_start); in a package, one stored run at `source`
struct FoundFile
{
   std::string name;
   int64_t size = 0;
   std::vector<uint32_t> blocks;
   bool mapped = false;   // blocks known
   int64_t source = -1, data_offset = 0;
   uint32_t crc = 0;
   int input = 0;
   int64_t part_start = 0;
   int block_size = 0;
   int64_t changed = 0;   // when it was last written, in seconds since 1970, where the file system says it
   std::shared_ptr<Nest> nest;
};
// The bytes before a file's data in a set's zip (write_zip): its local header, with its name, and for a file of 4 GB
// and more the ZIP64 field with its sizes
inline int64_t zip_header_size(const FoundFile& f)
{
   return 30 + static_cast<int64_t>(f.name.size()) + (f.size >= 0xFFFFFFFFLL ? 20 : 0);
}

struct DirList
{
   std::vector<std::pair<std::string, uint32_t>> entries;
   std::vector<uint8_t> types;
};

// A Spike 2 game folder found on the card (an MPF game's on its disk): the partition it is on, its place in that
// partition's root directory, and under it every regular file and folder, by its path from the folder (a folder's
// ending in '/')
struct Tree
{
   std::shared_ptr<Partition> part;
   int at = 0;
   std::string name;
   std::vector<std::shared_ptr<FoundFile>> files;
   std::vector<std::string> folders;
   std::vector<std::string> links;
   std::unordered_set<uint32_t> seen;
};

// A file's blocks being gathered (map_blocks)
struct MapState
{
   std::shared_ptr<Partition> p;
   int64_t count = 0;
   std::vector<uint32_t> blocks;
   int per = 0;
   int outstanding = 1;
   bool lenient = false;
   std::function<void(std::vector<uint32_t>&)> done;
};

// No game of the machine the build looked for: the caller may look for another
struct NoGame : BuildError
{
   using BuildError::BuildError;
};

int64_t size_of(const Bytes& inode);
// The order os.walk lists a folder's files in (a directory's own files by name, then its subdirectories by name)
bool walk_less(const std::string& a, const std::string& b);

// The zip being written: positioned writes and reads, 64-bit
class OutFile
{
public:
   explicit OutFile(const fs::path& p, bool exclusive = false);   // created (or emptied unless exclusive)
   ~OutFile();
   void set_length(int64_t n);
   void write_at(int64_t at, const void* b, size_t n);
   void write(const void* b, size_t n);   // where the last write or read ended
   size_t read_at(int64_t at, void* b, size_t n);
   void close();

private:
   void seek(int64_t at);
   std::FILE* m_f = nullptr;
};

std::string hex8(uint32_t v);

} // namespace rombuild
