// license:BSD-3-Clause

// The ROM builder's inputs: a file read front to back (ForwardReader), and the disk image in a game's software
// (ImageSource): a file as it is, the largest entry of a zip (stored, Deflate, Deflate64) or of a .7z (LZMA, LZMA2).
// Nothing is unpacked to disk; a pass opens the input anew.
#pragma once

#include "common.h"   // u8(), path_u8(): paths to and from UTF-8

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace rombuild
{

// A build that stops with a message for the user
struct BuildError : std::runtime_error
{
   using std::runtime_error::runtime_error;
};
// A read past the end of what is there
struct EndOfStream : BuildError
{
   using BuildError::BuildError;
};
// Data that is not what its format says (a damaged gzip stream, ...)
struct InvalidData : BuildError
{
   using BuildError::BuildError;
};
// The build was stopped (Stop, the window closed)
struct Cancelled : std::exception
{
   const char* what() const noexcept override { return "Stopped."; }
};

std::string name_of(const fs::path& p);   // the file's name, UTF-8

// A file opened for reading, 64-bit offsets, UTF-8 paths everywhere
class File
{
public:
   File() = default;
   explicit File(const fs::path& p);   // throws BuildError when it can not be opened
   ~File();
   File(const File&) = delete;
   File& operator=(const File&) = delete;
   size_t read(void* b, size_t n);
   void seek(int64_t at);
   int64_t length() const { return m_length; }

private:
   void* m_f = nullptr;
   int64_t m_length = 0;
};

// What a ForwardReader reads from
class Stream
{
public:
   virtual ~Stream() = default;
   virtual size_t read(uint8_t* b, size_t n) = 0;   // 0 at the end
   virtual bool seekable() const { return false; }
   virtual void seek(int64_t /*at*/) {}
};

std::unique_ptr<Stream> open_file_stream(const fs::path& p, int64_t base = 0, int64_t length = -1);
// Bytes the build holds in memory (Unity's player, a part read from a server), read as a stream (seekable)
class MemoryStream : public Stream
{
public:
   explicit MemoryStream(std::shared_ptr<const std::vector<uint8_t>> b) : m_b(std::move(b)) { }
   size_t read(uint8_t* out, size_t n) override;
   bool seekable() const override { return true; }
   void seek(int64_t at) override { m_at = at > 0 ? static_cast<size_t>(at) : 0; }

private:
   std::shared_ptr<const std::vector<uint8_t>> m_b;
   size_t m_at = 0;
};
// zlib's raw Deflate (method 8) or gzip (one member) from the file's position on
std::unique_ptr<Stream> open_inflate(std::unique_ptr<File> f, bool gzip);
// the same from a stream (a decrypted one), from its position on
std::unique_ptr<Stream> open_inflate(std::unique_ptr<Stream> s, bool gzip);
// An .xz file in memory, unpacked: LZMA2 blocks alone, as Debian packs its packages' files. Its own checksums are not
// looked at (the caller knows the file by its SHA-256). InvalidData for anything else, or past `limit` bytes
std::vector<uint8_t> unxz(const uint8_t* d, size_t n, size_t limit);
// Deflate64 (zip method 9), through zlib's contrib/infback9 (inflate64.cpp)
std::unique_ptr<Stream> open_inflate64(std::unique_ptr<File> f);

// A partition as a Clonezilla image keeps it: partclone's image of it (its format 0002), which Clonezilla packs with
// gzip. Read front to back it is the partition's bytes: the blocks partclone kept (those its file system uses) out of
// its data, in order, the others as zeros. Its checksums (CRC-32, after every so many blocks it kept) are checked as the
// data passes; a seek forward costs nothing over blocks it did not keep
struct PartcloneHead
{
   std::string fs;              // partclone's name for the file system ("EXTFS": ext2, ext3, ext4)
   int64_t blocks = 0, used = 0;
   int block_size = 0;
   int checksum_size = 0;       // 4: CRC-32; 0: none
   uint32_t per_checksum = 0;   // the blocks a checksum covers
   bool reseed = false;         // each checksum starts anew
   int64_t length() const { return blocks * block_size; }
};
// The image's head, from its start; throws InvalidData when it is not an image this reads
PartcloneHead partclone_head(Stream& s);
// The partition's bytes, from the image's start
std::unique_ptr<Stream> open_partclone(std::unique_ptr<Stream> s);

// A Clonezilla image (savedisk) on a Clonezilla Live medium's ISO 9660 image, under home/partimag/: its folder, and
// for each partition it saved, the file that holds it (partclone, gzip) where it lies in the ISO image
struct ClonezillaPart
{
   std::string name;          // Clonezilla's for the partition: "sda3"
   std::string file;          // its file's name in the ISO image (none: the partition was not saved by partclone)
   int64_t at = 0, size = 0;  // where that file's data is in the ISO image, and its size
   bool split = false;        // saved in more pieces than one (.ab, ...), or in extents apart: this does not read it
};
struct ClonezillaImage
{
   std::string folder;        // the image's folder's name (an image of ISO 9660's short names cuts it short)
   std::vector<ClonezillaPart> parts;
};
// The Clonezilla images an ISO image holds: none when it is not an ISO 9660 image or holds none. Throws BuildError
// when it can not be read
std::vector<ClonezillaImage> clonezilla_images(const fs::path& iso);

class ForwardReader
{
public:
   explicit ForwardReader(std::unique_ptr<Stream> s);
   int64_t position = 0;
   void skip_to(int64_t offset);
   void read_exactly(uint8_t* b, size_t n);
   std::vector<uint8_t> read_at(int64_t offset, size_t n);

private:
   std::unique_ptr<Stream> m_stream;
   bool m_seekable;
   std::vector<uint8_t> m_scratch;
};

// A .7z's largest file: where its folder's packed data is, how it is coded, and where the file starts in it
struct SevenZipEntry
{
   std::string name;
   int64_t size = -1;
   int64_t offset = 0;          // in the folder's unpacked data
   int64_t pack_pos = 0;        // in the archive
   int64_t pack_size = 0;
   uint32_t method = 0;         // 0 copy, 0x21 LZMA2, 0x030101 LZMA
   std::vector<uint8_t> props;
   std::string unsupported;     // why this file can not be read here, if it can not
};

// The disk image as a stream read front to back; a pass opens it anew. In a zip or a .7z, the largest entry is
// the image. The zip is read here rather than through a zip library: some cards' zips (Supreme's) list offset and
// disk fields in their ZIP64 extra field that the header does not call for; only the fields the header marks
// 0xFFFFFFFF are taken from it
class ImageSource
{
public:
   explicit ImageSource(const fs::path& path);
   // An image that is made as it is read (a partition's backup, unpacked a pass at a time): its name, its length and
   // what opens it
   ImageSource(std::string name, int64_t size, std::function<std::unique_ptr<Stream>()> open);
   // A partition a Clonezilla image keeps (partclone, gzip: open_partclone) in `size` bytes at `at` of the file (in
   // an ISO image, or the image's own file); `name`: the partition's. Its length: the partition's
   ImageSource(const fs::path& path, int64_t at, int64_t size, const std::string& name);
   std::unique_ptr<ForwardReader> open() const;
   const fs::path& file_path() const { return m_path; }
   int64_t length = 0;
   std::string entry_name;
   PartcloneHead partclone;   // a Clonezilla image's partition: its head

private:
   fs::path m_path;
   bool m_zipped = false, m_7z = false, m_partclone = false;
   int64_t m_packed = 0;    // a Clonezilla image's partition: its gzip's size
   int64_t m_data_at = 0;   // where the zip entry's data starts
   int m_method = 0;        // the zip entry's: 0 stored, 8 Deflate, 9 Deflate64
   SevenZipEntry m_7z_entry;
   std::function<std::unique_ptr<Stream>()> m_open;
};

uint32_t crc32_update(uint32_t crc, const uint8_t* b, size_t n);

} // namespace rombuild
