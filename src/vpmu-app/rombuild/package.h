// license:BSD-3-Clause

// Zips read without unpacking them - a zip inside an encrypted package, a Python wheel, a runtime's zip - and
// Spooky Pinball's encrypted update packages (.pkg): its P-ROC games' and its Unity games' on the PinHeck board.
#pragma once

#include "source.h"

#include <array>
#include <functional>

namespace rombuild
{

// A key or passphrase as the user typed or pasted it, without what a copy from a page, a mail or a text file brings along
// around it: spaces, a line's end, a byte order mark, one pair of quotes
std::string bare_key(std::string typed);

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
// Whether a .pkg is a Unity game's package as it is, a gzipped tar (Texas Chainsaw Massacre's, on the Warden board),
// not a P-ROC game's update
bool spooky_pkg_is_gzip(const fs::path& p);

// ---------- Files encrypted with a passphrase (OpenPGP)

// A file gpg encrypted with a passphrase alone: an OpenPGP message (RFC 4880) that holds one file, encrypted with
// AES-256 in OpenPGP's CFB mode under a key the iterated and salted S2K makes of the passphrase with SHA-256, SHA-512
// or SHA-1, with its integrity packet (SEIPD). Spooky Pinball's PinHeck games' updates (.pkg, a gzipped tar inside) are such files. The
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

// ---------- Files signed with a key and not encrypted (OpenPGP)

// A file gpg signed and left as it is: an OpenPGP message of the signature's packets, the file in a literal packet,
// then the signature. Spooky Pinball's Beetlejuice updates (.beetlejuice, a gzipped tar inside) are such files. The
// signature is not checked: what the file holds is checked as it is read (a gzip's CRC).
//
// Whether the file is such a message (signature packets, then the literal packet)
bool openpgp_is_signed_file(const fs::path& p);
// The file it holds, as it is read, front to back. Throws BuildError when it is not such a message
std::unique_ptr<Stream> open_openpgp_signed(const fs::path& p);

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

// ---------- Godot: a game's pack, the engine

// n bytes at `at` of a file (a program in the zip being written, Godot's export templates on a server)
using ReadAt = std::function<std::vector<uint8_t>(int64_t at, size_t n)>;
// A Godot pack at the end of a file of `length` bytes (a game's program, as Godot's export writes one): the file's last
// 12 bytes are the pack's size and "GDPC", and the pack's header there says its format and the Godot version it is of
struct GodotPack
{
   int64_t at = -1;       // where it starts in the file; -1: the file ends with no pack
   uint32_t format = 0;   // the pack's format: 2 (Godot 4.0 to 4.4), 3 (4.5 on)
   std::string version;   // "4.4.1"
   uint32_t flags = 0;    // 1: its directory encrypted; 2: its files' places counted from the pack's start
};
GodotPack godot_pack_at_end(const ReadAt& read, int64_t length);
// Why Godot of `version` does not open the pack where it lies in another file (a set); empty: it does
std::string godot_pack_problem(const GodotPack& pack, const std::string& version);
// The pack at a place known beforehand, whatever ends the file; `at` stays -1 when there is none
GodotPack godot_pack_at(const ReadAt& read, int64_t at);

// A pack only its maker's own build of Godot opens (Barrels of Fun's, from Dune on): "GBOF" where Godot writes "GDPC", and
// its directory encrypted as Godot encrypts one - the count of files, then the directory's MD5, length and IV, and the
// directory, AES-256 in CFB mode, to a whole block. The files themselves are as they are. The key is the user's: VPMU has
// none; the build uses it and keeps it nowhere. Unlocked: the header as Godot writes it for a directory that is not
// encrypted, and the directory so, in as many bytes: every file stays where it is
struct GodotUnlocked
{
   int64_t directory_at = 0;   // from the pack's start (the header goes there)
   std::vector<uint8_t> header, directory;
};
constexpr size_t godot_locked_header = 40;   // the bytes of the pack's header this needs
// How far from the pack's start the directory is, by its header. Throws BuildError when it is not such a pack (format 3,
// its files' places counted from its start)
int64_t godot_locked_directory(const std::vector<uint8_t>& header);
// The bytes the directory takes there, by its first 44. Throws BuildError when they are not such a directory's
size_t godot_locked_size(const std::vector<uint8_t>& start);
// Unlocked with the key: throws WrongKey when it does not open the directory
GodotUnlocked godot_unlock(const std::vector<uint8_t>& header, const std::vector<uint8_t>& directory, const std::array<uint8_t, 32>& key);
// The key as the user typed or pasted it: 64 hex digits (spaces, commas and 0x between them allowed). Throws WrongKey
extern const char* const godot_pack_key_format;
std::array<uint8_t, 32> godot_pack_key(const std::string& typed);

// The 12 bytes that end a file in which such a pack starts at `pack_at`, they themselves at `trailer_at`: Godot opens the
// file as its pack by them (its pack's size, and "GDPC")
std::vector<uint8_t> godot_pack_trailer(int64_t pack_at, int64_t trailer_at);
// Why Godot of `version` does not open the pack from a copy of its directory elsewhere (godot_pack_directory_moved);
// empty: it does. A pack of format 2 whose directory is not encrypted
std::string godot_pack_copy_problem(const GodotPack& pack, const std::string& version);
// A copy of the directory of the pack at the end of a file of `length` bytes (`read`) - its header and every file's
// entry, as they lie - with its files' base moved by `move`: a pack whose files' places count from the start of the file
// holding it (Godot 4.1's, flags without 2) opens from that copy when the file lies `move` bytes into another (a set)
// and the other file's trailer points at the copy, each file read where it lies. Throws InvalidData on a directory that
// is not as Godot writes one, or whose files are not all within the file
std::vector<uint8_t> godot_pack_directory_moved(const ReadAt& read, const GodotPack& pack, int64_t length, int64_t move);
// Godot's release build for Windows out of the export templates (`read`), where the engine's row says it is: its local
// header read, then the header and the data at once, inflated, checked against the row's size, CRC-32 and SHA-256.
// Throws BuildError when they are not those
struct GodotEngine;
std::vector<uint8_t> godot_release_build(const ReadAt& read, const GodotEngine& engine);

} // namespace rombuild
