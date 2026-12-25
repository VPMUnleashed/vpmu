// license:BSD-3-Clause

// Unity's player for Windows out of Unity's installer (unity.h). The installer is an NSIS installer: a Windows
// program, then at a 512-byte boundary NSIS's first header (flags, 0xDEADBEEF, "NullsoftInst", the header's length,
// the length of all that follows), then blocks, each a 32-bit length (the top bit: LZMA-packed) and its bytes. The
// first block is the header: a table of blocks (pages, sections, entries, strings, ...), then the entries - the
// install script, an opcode and its parameters each - and the strings, UTF-16 with codes for $INSTDIR and the like
// (NSIS 3: 1 to 4, each with a 16-bit number after it; the older Unicode NSIS: 0xE000 to 0xE003).
// A file the script writes is an EW_EXTRACTFILE entry: its name, and where its block is among the blocks after the
// header. SetOutPath is EW_CREATEDIR with its second parameter 1. Unity's installers have been built with more
// parameters per entry and with the header's block further on as they grew past 2 GB; both are found, not assumed:
// the entries' size is where the strings start over how many there are, and the header block is the one that
// unpacks to the header's length. The script writes its folders below variables of its own ($_OUTDIR for a folder
// written whole), so a file is known by the end of its path: .../Variations/<player>/... and
// .../MonoBleedingEdge/lib/mono/unityjit-win32/<name>.

#include "unity.h"

#include "builder.h"
#include "platform.h"

extern "C" {
#include "Bra.h"
#include "LzmaDec.h"
}

#include <algorithm>
#include <cstring>
#include <map>

namespace rombuild
{

namespace
{

using Bytes = std::vector<uint8_t>;

uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

// ---------- the sources

class LocalRange : public RangeSource
{
public:
   explicit LocalRange(const fs::path& p) : m_path(p), m_file(p) { }
   int64_t length() const override { return m_file.length(); }
   Bytes read(int64_t at, size_t n) override
   {
      if (at < 0 || at + static_cast<int64_t>(n) > m_file.length())
         throw EndOfStream(name_of(m_path) + " ends early. Is the file complete?");
      Bytes b(n);
      m_file.seek(at);
      size_t got = 0;
      while (got < n)
      {
         const size_t k = m_file.read(b.data() + got, n - got);
         if (k == 0)
            throw EndOfStream(name_of(m_path) + " ends early. Is the file complete?");
         got += k;
      }
      return b;
   }
   std::string where() const override { return u8(m_path); }

private:
   fs::path m_path;
   File m_file;
};

class HttpsRange : public RangeSource
{
public:
   HttpsRange(std::string url, std::string agent, std::function<void()> check, RangeServer whose)
      : m_url(std::move(url)), m_agent(std::move(agent)), m_check(std::move(check)), m_whose(std::move(whose)) { }
   int64_t length() const override { return -1; }   // not asked: the file's own header says it (Unity's), or its maker's row (Godot's)
   Bytes read(int64_t at, size_t n) override
   {
      Bytes b;
      b.reserve(n);
      if (m_check)
         m_check();
      for (int attempt = 1;; attempt++)
      {
         b.clear();
         plat::Transfer transfer;
         int status = 0;
         std::string error;
         const std::string range = std::to_string(at) + "-" + std::to_string(at + static_cast<int64_t>(n) - 1);
         bool stopped = false;
         const bool ok = plat::http_fetch(m_url, m_agent, "application/octet-stream", [&](const char* p, size_t k) {
            if (m_check)
            {
               try
               {
                  m_check();
               }
               catch (const Cancelled&)
               {
                  stopped = true;
                  return false;
               }
            }
            if (b.size() + k > n)
               return false;   // more than asked: a server that ignores ranges
            b.insert(b.end(), p, p + k);
            return true;
         }, status, error, &transfer, 120, range);
         if (stopped)
            throw Cancelled();
         m_fetched += static_cast<int64_t>(b.size());
         if (ok && status == 206 && b.size() == n)
            return b;
         const RangeServer& w = m_whose;
         if (ok && status == 200)
            throw BuildError(w.server + " sent the whole " + w.what + " instead of a part of it: VPMU reads only the parts it needs. "
               "Download " + file_name_of(m_url) + " yourself from " + w.maker + " and give it to the ROM builder with " + w.with + ".");
         if (status == 404 || status == 403)
            throw BuildError(w.server + " does not have " + file_name_of(m_url) + " (HTTP " + std::to_string(status) + ").");
         if (attempt == 3)
            throw BuildError(w.maker + "'s " + w.what + " could not be read from " + w.server + ": "
               + (error.empty() ? "HTTP " + std::to_string(status) : error) + ".");
      }
   }
   int64_t fetched() const override { return m_fetched; }
   std::string where() const override { return m_url; }

private:
   std::string m_url, m_agent;
   std::function<void()> m_check;
   RangeServer m_whose;
   int64_t m_fetched = 0;
};

// ---------- NSIS

constexpr int EW_CREATEDIR = 11, EW_EXTRACTFILE = 20;
enum { NB_PAGES, NB_SECTIONS, NB_ENTRIES, NB_STRINGS, NB_LANGTABLES, NB_CTLCOLORS, NB_BGFONT, NB_DATA, BLOCKS_NUM };

void* lz_alloc(ISzAllocPtr, size_t size) { return std::malloc(size); }
void lz_free(ISzAllocPtr, void* p) { std::free(p); }
const ISzAlloc g_alloc { lz_alloc, lz_free };

// An NSIS LZMA block: its five properties' bytes and the packed data (NSIS writes the end mark); before them, in
// installers made with the x86 filter, a byte that says whether it was used for this block. Up to `limit` bytes
// out; empty when it is not LZMA
Bytes unlzma(const uint8_t* in, size_t n, size_t limit)
{
   size_t at = 0;
   bool x86 = false;
   if (n > 6 && (in[0] == 0 || in[0] == 1) && in[1] == 0x5D)
   {
      x86 = in[0] == 1;
      at = 1;
   }
   if (n < at + LZMA_PROPS_SIZE + 1 || in[at] >= 9 * 5 * 5)
      return {};
   CLzmaDec dec;
   LzmaDec_Construct(&dec);
   if (LzmaDec_Allocate(&dec, in + at, LZMA_PROPS_SIZE, &g_alloc) != SZ_OK)
      return {};
   LzmaDec_Init(&dec);
   Bytes out(std::min<size_t>(limit, 1 << 20));
   size_t done = 0, pos = at + LZMA_PROPS_SIZE;
   bool ok = true;
   for (;;)
   {
      if (done == out.size())
      {
         if (out.size() >= limit)
            break;
         out.resize(std::min<size_t>(limit, out.size() * 2));
      }
      SizeT out_n = out.size() - done, in_n = n - pos;
      ELzmaStatus status;
      const SRes r = LzmaDec_DecodeToBuf(&dec, out.data() + done, &out_n, in + pos, &in_n, LZMA_FINISH_ANY, &status);
      done += out_n;
      pos += in_n;
      if (r != SZ_OK)
      {
         ok = false;
         break;
      }
      if (status == LZMA_STATUS_FINISHED_WITH_MARK || (out_n == 0 && in_n == 0))
         break;
   }
   LzmaDec_Free(&dec, &g_alloc);
   if (!ok)
      return {};
   out.resize(done);
   if (x86 && !out.empty())
   {
      UInt32 state = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
      z7_BranchConvSt_X86_Dec(out.data(), out.size(), 0, &state);
   }
   return out;
}

// NSIS's codes in a Unicode installer's strings: NSIS 3's, and the older Unicode NSIS's; the variables' names
enum class Code { None, Skip, Var, Shell, Lang };
const char* const var_names[] = { "INSTDIR", "OUTDIR", "EXEDIR", "LANGUAGE", "TEMP", "PLUGINSDIR", "EXEPATH", "EXEFILE",
   "HWNDPARENT", "_CLICK", "_OUTDIR" };

std::string var_name(unsigned v)
{
   return v < 10 ? "$" + std::to_string(v) : v < 20 ? "$R" + std::to_string(v - 10) : v == 20 ? std::string("$CMDLINE")
      : v - 21 < 11 ? std::string("$") + var_names[v - 21] : "$" + std::to_string(v);
}

struct Installer
{
   RangeSource& src;
   int64_t first = -1;            // the first header
   uint32_t header_length = 0;
   int64_t length = 0;            // the whole installer
   int64_t blocks_at = -1;        // where the blocks after the header start: the files' offsets count from there
   Bytes header;
   bool unicode = true;
   int stride = 0;
   uint32_t entries_at = 0, entries = 0, strings_at = 0;

   explicit Installer(RangeSource& s) : src(s) { }

   // A string of the strings block, $-variables written out ($INSTDIR, $0 ...)
   std::string text(uint32_t index) const
   {
      std::string s;
      if (unicode)
      {
         auto put = [&s](unsigned c) {
            if (c < 0x80)
               s += static_cast<char>(c);
            else if (c < 0x800)
            {
               s += static_cast<char>(0xC0 | c >> 6);
               s += static_cast<char>(0x80 | (c & 0x3F));
            }
            else
            {
               s += static_cast<char>(0xE0 | c >> 12);
               s += static_cast<char>(0x80 | (c >> 6 & 0x3F));
               s += static_cast<char>(0x80 | (c & 0x3F));
            }
         };
         size_t at = strings_at + static_cast<size_t>(index) * 2;
         while (at + 1 < header.size())
         {
            const uint16_t c = static_cast<uint16_t>(header[at] | header[at + 1] << 8);
            at += 2;
            if (c == 0)
               break;
            // NSIS 3: LANG 1, SHELL 2, VAR 3, SKIP 4, the number after it 7 bits in each byte; older: 0xE000 SKIP ...
            Code code = Code::None;
            if (c >= 1 && c <= 4)
               code = c == 1 ? Code::Lang : c == 2 ? Code::Shell : c == 3 ? Code::Var : Code::Skip;
            else if (c >= 0xE000 && c <= 0xE003)
               code = c == 0xE000 ? Code::Skip : c == 0xE001 ? Code::Var : c == 0xE002 ? Code::Shell : Code::Lang;
            if (code != Code::None && at + 1 < header.size())
            {
               const unsigned w = header[at] | header[at + 1] << 8;
               at += 2;
               const unsigned v = c <= 4 ? (w & 0x7F) | ((w >> 8) & 0x7F) << 7 : w & 0x7FFF;
               if (code == Code::Var)
                  s += var_name(v);
               else if (code == Code::Skip)
                  put(c <= 4 ? w : (v & 0x7F));   // NSIS 3: the character itself
               else
                  s += code == Code::Shell ? "$SHELL?" : "$LANG?";
               continue;
            }
            put(c);
         }
      }
      else
         for (size_t at = strings_at + index; at < header.size() && header[at] != 0; at++)
            s += static_cast<char>(header[at]);
      return s;
   }

   uint32_t param(uint32_t entry, int k) const
   {
      return le32(&header[entries_at + static_cast<size_t>(entry) * static_cast<size_t>(stride) + 4 + static_cast<size_t>(k) * 4]);
   }
   uint32_t opcode(uint32_t entry) const { return le32(&header[entries_at + static_cast<size_t>(entry) * static_cast<size_t>(stride)]); }

   // A block after the header: its 32-bit length and bytes, unpacked when packed
   Bytes block(uint32_t offset, size_t limit)
   {
      const int64_t at = blocks_at + offset;
      Bytes head = src.read(at, 4);
      const uint32_t n = le32(head.data());
      const uint32_t size = n & 0x7FFFFFFF;
      if (size > (256u << 20))
         throw BuildError("Unity's installer is not laid out as VPMU reads it (a file's block is " + std::to_string(size) + " bytes).");
      Bytes data = src.read(at + 4, size);
      if ((n & 0x80000000) == 0)
         return data;   // stored
      Bytes out = unlzma(data.data(), data.size(), limit);
      if (out.empty() && size > 0)
         throw BuildError("A file in Unity's installer could not be unpacked (it is not LZMA as VPMU reads it).");
      return out;
   }
};

// The first header, at a 512-byte boundary in the installer's first 16 MB
void find_first(Installer& in, const std::function<void()>& check)
{
   const int64_t step = 1 << 20;
   for (int64_t at = 0; at < (16 << 20); at += step)
   {
      check();
      const Bytes b = in.src.read(at, static_cast<size_t>(step));
      for (size_t i = 0; i + 28 <= b.size(); i += 512)
         if (le32(&b[i + 4]) == 0xDEADBEEF && std::memcmp(&b[i + 8], "NullsoftInst", 12) == 0)
         {
            in.first = at + static_cast<int64_t>(i);
            in.header_length = le32(&b[i + 20]);
            in.length = in.first + le32(&b[i + 24]);
            return;
         }
   }
   throw BuildError("This is not Unity's installer: it is no NSIS installer.");
}

// The header block: where the first header ends, or a few words further on (installers past 2 GB)
void read_header(Installer& in)
{
   const Bytes near = in.src.read(in.first + 28, 64);
   for (int skip = 0; skip <= 32; skip += 4)
   {
      const uint32_t n = le32(&near[static_cast<size_t>(skip)]);
      const uint32_t size = n & 0x7FFFFFFF;
      if ((n & 0x80000000) == 0 || size < 16 || size > (64u << 20))
         continue;
      const int64_t at = in.first + 28 + skip;
      const Bytes packed = in.src.read(at + 4, size);
      Bytes h = unlzma(packed.data(), packed.size(), in.header_length);
      if (h.size() != in.header_length)
         continue;
      in.header = std::move(h);
      in.blocks_at = at;   // tried against the files below: here, or past the header's block
      return;
   }
   throw BuildError("Unity's installer is not laid out as VPMU reads it (its header).");
}

// The table of blocks: entries and strings; the entries' size from where the strings start
void read_tables(Installer& in)
{
   const Bytes& h = in.header;
   if (h.size() < 4 + BLOCKS_NUM * 8)
      throw BuildError("Unity's installer's header is too short.");
   in.entries_at = le32(&h[4 + NB_ENTRIES * 8]);
   in.entries = le32(&h[4 + NB_ENTRIES * 8 + 4]);
   in.strings_at = le32(&h[4 + NB_STRINGS * 8]);
   if (in.entries == 0 || in.strings_at <= in.entries_at || in.strings_at > h.size())
      throw BuildError("Unity's installer's header is not laid out as VPMU reads it.");
   const uint32_t span = in.strings_at - in.entries_at;
   if (span % in.entries != 0 || span / in.entries < 28 || span / in.entries > 64 || (span / in.entries) % 4 != 0)
      throw BuildError("Unity's installer's entries are not laid out as VPMU reads them.");
   in.stride = static_cast<int>(span / in.entries);
   // Unicode: the strings are UTF-16 (the first string after the empty one has a zero high byte)
   in.unicode = in.strings_at + 4 <= h.size() && h[in.strings_at + 1] == 0 && (in.strings_at + 3 >= h.size() || h[in.strings_at + 3] == 0);
}

std::string lower(std::string s)
{
   for (char& c : s)
      if (c >= 'A' && c <= 'Z')
         c = static_cast<char>(c - 'A' + 'a');
   return s;
}

// The path the script writes a file to, '/'-separated, its variables as they are ($_OUTDIR/...)
std::string script_path(const std::string& dir, const std::string& name)
{
   const std::string p = name.find(":\\") == 1 || name.rfind("$", 0) == 0 ? name : dir + "\\" + name;
   std::string out;
   for (char c : p)
      out += c == '\\' ? '/' : c;
   return out;
}

bool ends_with_text(const std::string& s, const std::string& end)
{
   return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

} // namespace

std::unique_ptr<RangeSource> open_local_range(const fs::path& path) { return std::make_unique<LocalRange>(path); }

std::unique_ptr<RangeSource> open_https_range(const std::string& url, const std::string& user_agent, std::function<void()> check,
   const RangeServer& whose)
{
   return std::make_unique<HttpsRange>(url, user_agent, std::move(check), whose);
}

std::string unity_installer_name(const std::string& version) { return "UnitySetup64-" + version + ".exe"; }

std::string unity_installer_url(const std::string& version, const std::string& changeset)
{
   return "https://download.unity3d.com/download_unity/" + changeset + "/Windows64EditorInstaller/" + unity_installer_name(version);
}

bool unity_is_installer(const std::string& name)
{
   return begins_with_i(name, "UnitySetup64-") && ends_with_i(name, ".exe");
}

std::vector<PlayerFile> unity_player(RangeSource& source, const UnityPlayerRequest& rq)
{
   auto say = [&rq](const std::string& s) { if (rq.log) rq.log(s); };
   auto stage = [&rq](const std::string& s, double f) { if (rq.progress) rq.progress(s, f); };
   const auto check = rq.check ? rq.check : [] { };
   Installer in(source);
   stage("Reading Unity's installer", -1);
   find_first(in, check);
   read_header(in);
   read_tables(in);
   say("Unity's installer: " + std::to_string(in.length >> 20) + " MB; its script " + std::to_string(in.entries) + " steps of "
      + std::to_string(in.stride) + " bytes" + (in.unicode ? "" : " (not Unicode)"));

   // Every file the script writes, by its path: the first entry that writes it
   std::map<std::string, uint32_t> where;   // lower-case path -> its block's offset
   std::map<std::string, std::string> spelled;
   std::string outdir = "$INSTDIR";
   for (uint32_t e = 0; e < in.entries; e++)
   {
      const uint32_t op = in.opcode(e);
      if (op == EW_CREATEDIR && in.param(e, 1) == 1)
         outdir = in.text(in.param(e, 0));
      else if (op == EW_EXTRACTFILE)
      {
         const std::string path = script_path(outdir, in.text(in.param(e, 1)));
         const std::string key = lower(path);
         if (where.emplace(key, in.param(e, 2)).second)
            spelled[key] = path;
      }
   }
   if (where.empty())
      throw BuildError("Unity's installer's script writes no files that VPMU can find.");

   // The player: the Windows player that is no development build and runs Mono, by the names Unity has used for it
   const std::string engines = "/windowsstandalonesupport/variations/";
   std::string variation, variation_name;
   for (const char* v : { "win64_player_nondevelopment_mono", "win64_nondevelopment_mono" })
   {
      const std::string end = engines + v + "/unityplayer.dll";
      for (const auto& entry : where)
         if (ends_with_text(entry.first, end))
         {
            variation = entry.first.substr(0, entry.first.size() - std::strlen("unityplayer.dll"));
            variation_name = v;
            break;
         }
      if (!variation.empty())
         break;
   }
   if (variation.empty())
      throw BuildError("Unity's installer holds no Windows player for Mono (Variations/win64_player_nondevelopment_mono). Is it Unity's "
         "installer of the Windows editor?");
   struct Want
   {
      std::string to;
      uint32_t offset;
   };
   std::vector<Want> wanted;
   for (const auto& [key, offset] : where)
   {
      if (key == variation + "unityplayer.dll")
         wanted.push_back({ "UnityPlayer.dll", offset });
      else if (key.rfind(variation + "monobleedingedge/", 0) == 0)
         wanted.push_back({ spelled[key].substr(variation.size()), offset });
   }
   // The Windows base class library, of the names the game's main_Data/Managed has: the editor's own Mono's (the
   // shortest path, should the script write one twice)
   const std::string bcl = "/monobleedingedge/lib/mono/unityjit-win32/";
   int managed = 0;
   for (const std::string& name : rq.managed)
   {
      const std::string end = bcl + lower(name);
      auto it = where.end();
      for (auto at = where.begin(); at != where.end(); ++at)
         if (ends_with_text(at->first, end) && at->first.rfind(variation, 0) != 0 && (it == where.end() || at->first.size() < it->first.size()))
            it = at;
      if (it == where.end())
         continue;
      wanted.push_back({ "Managed/" + name, it->second });
      managed++;
   }
   // Where the files' blocks start: right after the header's block, or with it
   {
      const Bytes head = in.src.read(in.blocks_at, 4);
      const int64_t after = in.blocks_at + 4 + (le32(head.data()) & 0x7FFFFFFF);
      const uint32_t probe = wanted.front().offset;
      auto looks = [&in, probe](int64_t base) {
         const Bytes b = in.src.read(base + probe, 8);
         const uint32_t n = le32(b.data());
         return (n & 0x80000000) != 0 && (b[4] == 0x5D || ((b[4] == 0 || b[4] == 1) && b[5] == 0x5D));
      };
      if (looks(after))
         in.blocks_at = after;
      else if (!looks(in.blocks_at))
         throw BuildError("Unity's installer is not laid out as VPMU reads it (where its files are).");
   }

   std::sort(wanted.begin(), wanted.end(), [](const Want& a, const Want& b) { return a.offset < b.offset; });
   std::vector<PlayerFile> files;
   for (size_t i = 0; i < wanted.size(); i++)
   {
      check();
      stage("Taking Unity's player", static_cast<double>(i) / static_cast<double>(wanted.size()));
      PlayerFile f;
      f.path = wanted[i].to;
      f.data = in.block(wanted[i].offset, 512u << 20);
      files.push_back(std::move(f));
   }
   say("Unity's player for Windows: " + std::to_string(files.size()) + " files (" + variation_name + ", " + std::to_string(managed) + " of the base class library for Windows)"
      + (source.fetched() > 0 ? "; " + std::to_string((source.fetched() + (1 << 19)) >> 20) + " MB came from Unity's server" : ""));
   return files;
}

} // namespace rombuild
