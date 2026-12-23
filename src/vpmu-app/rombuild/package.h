// license:BSD-3-Clause

// Zips read without unpacking them - a zip inside an encrypted package, a Python wheel, a runtime's zip - and
// Spooky Pinball's encrypted update packages (.pkg): its P-ROC games' and its Unity games' on the PinHeck board.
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

// ---------- Files encrypted with a passphrase (OpenPGP)

// A file gpg encrypted with a passphrase alone: an OpenPGP message (RFC 4880) that holds one file, encrypted with
// AES-256 in OpenPGP's CFB mode under a key the iterated and salted S2K makes of the passphrase with SHA-256 or SHA-1,
// with its integrity packet (SEIPD). Spooky Pinball's PinHeck games' updates (.pkg, a gzipped tar inside) are such files. The
// passphrase is the user's: VPMU has none; the build uses it and keeps it nowhere. The file's 2-byte check tells a
// wrong passphrase; the SHA-1 at its end is not read: what the file holds is checked as it is read (a gzip's CRC).
//
// A key or passphrase given that does not open the file (asked for again)
struct WrongKey : BuildError
{
   using BuildError::BuildError;
};
extern const char* const openpgp_passphrase_format;   // what a passphrase is, for the question
// Whether the file starts as such a message (a passphrase's session key packet)
bool openpgp_is_passphrase_file(const fs::path& p);
// Why VPMU can not open it with a passphrase (another cipher, a public key's message, no integrity packet); empty: it
// can, given the right one
std::string openpgp_unreadable(const fs::path& p);
// The file it holds, decrypted as it is read, front to back. Throws WrongKey when the passphrase does not open it,
// BuildError for a message VPMU does not read (openpgp_unreadable) or that holds no plain file (a compressed one)
std::unique_ptr<Stream> open_openpgp(const fs::path& p, const std::string& passphrase);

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
