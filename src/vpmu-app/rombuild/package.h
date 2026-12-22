// license:BSD-3-Clause

// Zips read without unpacking them - a zip inside an encrypted package, a Python wheel, a runtime's zip - and
// Spooky Pinball's encrypted update packages (.pkg).
#pragma once

#include "source.h"

#include <array>
#include <functional>

namespace rombuild
{

// ---------- Spooky Pinball's .pkg

// The update the cabinet's own update program takes from a USB stick: the zip's length (8 bytes, little-endian),
// a 16-byte IV, then the zip, AES-256-CBC encrypted and padded with spaces to a whole block. The key is the
// cabinet's; VPMU has none. The user types it; the build uses it and keeps it nowhere.
//
// The zip's length when the file has that shape (its length agrees with its header), else -1
int64_t spooky_pkg_zip_length(const fs::path& p);
// The key as the user typed or pasted it: 32 characters, taken as they are, or 64 hex digits (spaces, commas and 0x
// between them allowed). What a copy brings along around it is left out: spaces, a line's end, quotes. Throws BuildError
extern const char* const spooky_pkg_key_format;
std::array<uint8_t, 32> spooky_pkg_key(const std::string& typed);
// A Spike 1 game's LCD videos' key, as PinMAME reads it from <set>.txt beside the set: 32 hex digits, allowed the
// same. Returns the digits alone; empty when it is not one
extern const char* const video_key_format;
std::string video_key_digits(const std::string& typed);
// The zip, decrypted where it is read (seekable). Throws BuildError when the key does not open the package
std::unique_ptr<Stream> open_spooky_pkg(const fs::path& p, const std::array<uint8_t, 32>& key);

// ---------- zips

struct ZipMember
{
   std::string name;   // as the zip has it, '/'-separated
   int64_t size = 0, packed = 0, header_at = 0;
   uint16_t method = 0;   // 0 stored, 8 Deflate
   uint32_t crc = 0;
};

// A seekable stream's n bytes at `at`; throws EndOfStream when it has fewer
std::vector<uint8_t> read_stream_at(Stream& s, int64_t at, size_t n);
// A zip's files (not its folders), from its central directory, zip64 too; `length` is the zip's, `what` names it
// in messages. Throws BuildError for a damaged zip, or for a file stored with a method other than 0 or 8, or
// encrypted
std::vector<ZipMember> list_zip(Stream& zip, int64_t length, const std::string& what);
// The files' contents, one after another in the order given, each from its local header on, and each checked
// against its CRC (InvalidData): a stream read front to back. `open` opens the zip anew, seekable; check() is
// called between reads (Cancelled stops it)
std::unique_ptr<Stream> open_zip_members(std::function<std::unique_ptr<Stream>()> open, std::vector<ZipMember> members, const std::string& what,
   std::function<void()> check);
// One file of a zip, whole, in memory (a small one: a manifest, a wheel's RECORD)
std::vector<uint8_t> read_zip_member(std::function<std::unique_ptr<Stream>()> open, const ZipMember& member, const std::string& what);

} // namespace rombuild
