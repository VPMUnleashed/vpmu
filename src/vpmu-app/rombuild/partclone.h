// license:BSD-3-Clause

// A partition's backup on a maker's installer image (the machine's root file
// system, as pinball-image/sda2.ext4-ptcl-img.zst): partclone's image of the partition (its format 0002, as
// partclone 0.3 writes it), packed with Zstandard. It is read front to back as the partition it was made of: the
// blocks its file system uses come from the image, the others read as zeros, and each run of blocks is checked
// against the CRC32 partclone keeps for it. Nothing is unpacked to disk: a pass decodes it anew. And Pinball Brothers'
// (a Clonezilla Live .iso, its backups raw partitions packed with gzip): where the file is on the image, how long the
// file system is
#pragma once

#include "source.h"

#include <array>
#include <functional>

namespace rombuild
{

// A file of a disk image, by its runs: each (where it starts in the file, where on the image, its length), from the
// image read front to back (`open` opens it anew when a run lies behind where it is). What no run covers reads as
// zeros
std::unique_ptr<Stream> open_runs(std::function<std::unique_ptr<ForwardReader>()> open, std::vector<std::array<int64_t, 3>> runs,
   int64_t length);

// Zstandard's frames, one after another (zstd's decoder, ext/zstd). `what` names the data in a message
std::unique_ptr<Stream> open_zstd(std::unique_ptr<Stream> in, const std::string& what);

// A file on an ISO 9660 image (a Clonezilla Live image: its backups in /home/partimag/<image>/): where its data starts
// and its length, by its path through the image's Joliet names (letter case aside). at = -1: the file is not an ISO 9660
// image with Joliet names, or has no such file (or one of several extents, 4 GB or more)
struct IsoExtent
{
   int64_t at = -1;
   int64_t length = 0;
};
IsoExtent iso_find(const fs::path& iso, const std::string& path);

// An ext2/3/4 file system's length, from the first 2048 bytes of its partition (its superblock); 0: none there
int64_t ext_length(const uint8_t* head, size_t n);

class PartcloneStream : public Stream
{
public:
   // Reads the image's header and its bitmap of used blocks: throws InvalidData for what is not a partclone image of
   // the format it reads, or is damaged
   PartcloneStream(std::unique_ptr<Stream> in, const std::string& what);
   size_t read(uint8_t* b, size_t n) override;
   int64_t length() const { return m_device; }               // the partition's
   const std::string& file_system() const { return m_fs; }   // partclone's name for it: "EXTFS"
   int64_t used_blocks() const { return m_used; }
   int block_size() const { return m_bs; }

private:
   bool used(int64_t block) const { return (m_bitmap[static_cast<size_t>(block >> 3)] >> (block & 7) & 1) != 0; }
   void take(uint8_t* b, size_t n);   // from the image: n bytes, all of them
   void blocks_read(const uint8_t* b, int64_t count);   // their CRC; each run's checked at its end
   void check_run();

   std::unique_ptr<Stream> m_in;
   std::string m_what, m_fs;
   int64_t m_device = 0, m_total = 0, m_used = 0;
   int m_bs = 0;
   bool m_crc = false, m_reseed = false;
   uint32_t m_per = 0;            // blocks a CRC covers
   std::vector<uint8_t> m_bitmap;  // a bit for each block
   int64_t m_pos = 0;             // in the partition
   int64_t m_taken = 0;           // used blocks read
   uint32_t m_in_run = 0;         // of them, since the last CRC
   uint32_t m_state = 0;          // partclone's CRC32: zlib's, its last inversion left out
   std::vector<uint8_t> m_block;  // a used block read in part
   int64_t m_held = -1;           // which block m_block holds
};

} // namespace rombuild
