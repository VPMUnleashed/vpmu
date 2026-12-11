// license:BSD-3-Clause

#include "update.h"

#include "checks.h"
#include "sha256.h"
#include "vpx.h"

#include <cstdlib>
#include <fstream>

namespace
{

constexpr const char* api_url = "https://api.github.com/repos/VPMUnleashed/vpmu/releases/latest";
constexpr const char* tag_url = "https://github.com/VPMUnleashed/vpmu/releases/tag/";
// a release's files are fetched from these addresses only (GitHub serves them from its file host by a redirect)
constexpr const char* download_url = "https://github.com/VPMUnleashed/vpmu/releases/download/";
constexpr const char* sums_name = "SHA256SUMS.txt";
constexpr uint64_t largest = 512ull << 20;   // no release of VPMU comes near it

std::string user_agent() { return std::string("VPMU/") + VPMU_VERSION; }

bool safe_name(const std::string& t, size_t longest)
{
   if (t.empty() || t.size() > longest || t[0] == '.')
      return false;
   for (const char c : t)
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_'))
         return false;
   return true;
}

bool is_hash(const std::string& h)
{
   if (h.size() != 64)
      return false;
   for (const char c : h)
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
         return false;
   return true;
}

std::string current_version()
{
#ifdef VPMU_UPDATE_TEST
   if (const std::string v = plat::env("VPMU_UPDATE_VERSION"); !v.empty())
      return v;
#endif
   return VPMU_VERSION;
}

#ifdef VPMU_UPDATE_TEST
// A test build (VPMU_UPDATE_TEST, never a release) reads a release from a folder instead of GitHub: release.json
// for the API's answer, and the release's files by name. VPMU_UPDATE_FROM names the folder
fs::path test_release()
{
   const std::string s = plat::env("VPMU_UPDATE_FROM");
   return s.empty() ? fs::path() : path_u8(s);
}
#endif

// One GET into memory, at most `limit` bytes
bool get_text(const std::string& url, const std::string& accept, std::string& body, int& status, std::string& error, size_t limit, int timeout)
{
   body.clear();
#ifdef VPMU_UPDATE_TEST
   if (const fs::path from = test_release(); !from.empty())
   {
      const std::string name = url == api_url ? "release.json" : url.substr(url.rfind('/') + 1);
      status = read_file(from / name, body) ? 200 : 404;
      return true;
   }
#endif
   bool too_big = false;
   const bool ok = plat::http_fetch(url, user_agent(), accept, [&](const char* p, size_t n) {
      if (body.size() + n > limit)
      {
         too_big = true;
         return false;
      }
      body.append(p, n);
      return true;
   }, status, error, nullptr, timeout);
   if (too_big)
      error = "the answer is too big";
   return ok;
}

// One GET into a file
bool get_file(const std::string& url, const fs::path& file, plat::Transfer& transfer, int& status, std::string& error)
{
   std::ofstream out(file, std::ios::binary | std::ios::trunc);
   if (!out)
   {
      error = u8(file) + " could not be written";
      return false;
   }
#ifdef VPMU_UPDATE_TEST
   if (const fs::path from = test_release(); !from.empty())
   {
      std::string data;
      status = read_file(from / url.substr(url.rfind('/') + 1), data) ? 200 : 404;
      transfer.total = data.size();
      transfer.got = data.size();
      out.write(data.data(), static_cast<std::streamsize>(data.size()));
      return !out.fail();
   }
#endif
   bool too_big = false, write_failed = false;
   bool ok = plat::http_fetch(url, user_agent(), "application/octet-stream", [&](const char* p, size_t n) {
      if (transfer.got > largest)
      {
         too_big = true;
         return false;
      }
      out.write(p, static_cast<std::streamsize>(n));
      write_failed = out.fail();
      return !write_failed;
   }, status, error, &transfer, 0);
   out.close();
   if (too_big)
      error = "the file is bigger than any VPMU release";
   else if (write_failed || out.fail())
      error = u8(file) + " could not be written (is the disk full?)";
   return ok && !too_big && !write_failed && !out.fail();
}

// The release's record of one of its files: its size, GitHub's SHA-256 of it ("sha256:<hex>", newer answers have
// it) and its download address; false if the release has no such file
bool find_asset(const std::string& json, const std::string& name, uint64_t& size, std::string& digest, std::string& url)
{
   for (size_t p = json.find("\"name\""); p != std::string::npos; p = json.find("\"name\"", p + 6))
   {
      if (json_string(json.substr(p, name.size() + 64), "name") != name)
         continue;
      // the file's other fields, up to its download address (the record's last field)
      const size_t end = json.find("\"browser_download_url\"", p);
      if (end == std::string::npos)
         return false;
      const std::string rec = json.substr(p, end - p);
      url = json_string(json.substr(end, 1024), "browser_download_url");
      size = 0;
      if (const size_t s = rec.find("\"size\""); s != std::string::npos)
      {
         size_t q = rec.find(':', s);
         if (q != std::string::npos)
            size = std::strtoull(rec.c_str() + q + 1, nullptr, 10);
      }
      digest.clear();
      if (const std::string d = json_string(rec, "digest"); d.rfind("sha256:", 0) == 0)
         digest = lower(d.substr(7));
      return true;
   }
   return false;
}

} // namespace

// The first "key": "value" of a JSON text, its escapes undone (ASCII ones: a tag needs no more)
std::string json_string(const std::string& json, const std::string& key)
{
   const std::string k = "\"" + key + "\"";
   size_t p = json.find(k);
   if (p == std::string::npos)
      return {};
   p += k.size();
   while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n'))
      p++;
   if (p >= json.size() || json[p] != ':')
      return {};
   p++;
   while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n'))
      p++;
   if (p >= json.size() || json[p] != '"')
      return {};
   std::string out;
   for (p++; p < json.size() && json[p] != '"'; p++)
   {
      if (json[p] != '\\')
      {
         out += json[p];
         continue;
      }
      if (++p >= json.size())
         return {};
      switch (json[p])
      {
      case 'n': out += '\n'; break;
      case 't': out += '\t'; break;
      case 'r': out += '\r'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'u':
      {
         if (p + 4 >= json.size())
            return {};
         const unsigned long c = std::strtoul(json.substr(p + 1, 4).c_str(), nullptr, 16);
         out += c < 0x80 ? static_cast<char>(c) : '?';
         p += 4;
         break;
      }
      default: out += json[p]; break;
      }
   }
   return out;
}

std::string listed_hash(const std::string& sums, const std::string& name)
{
   for (std::string line : split(sums, '\n'))
   {
      if (!line.empty() && line.back() == '\r')
         line.pop_back();
      if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*'))
         continue;
      if (line.substr(66) == name)
         return lower(line.substr(0, 64));
   }
   return {};
}

std::string update_asset_name(const std::string& tag)
{
   std::string system;
   if constexpr (plat::os == plat::Os::Windows)
      system = "windows-x64-setup.exe";
   else if constexpr (plat::os == plat::Os::MacOS)
      system = plat::cpu() == "x64" ? "macos-x64.tar.gz" : "macos-arm64.tar.gz";
   else
      system = plat::cpu() == "aarch64" ? "linux-aarch64.tar.gz" : "linux-x64.tar.gz";
   return "VPMU-" + tag + "-" + system;
}

fs::path update_dir() { return plat::temp_dir() / "VPMU-update"; }
fs::path update_log() { return plat::temp_dir() / "vpmu-update.log"; }

UpdateResult check_for_update()
{
   UpdateResult r;
   bool http = plat::http_available();
#ifdef VPMU_UPDATE_TEST
   http = http || !test_release().empty();
#endif
   if (!http)
   {
      r.no_http = true;
      r.url = releases_url;
      r.error = "this system has no libcurl to ask GitHub with";
      return r;
   }
   std::string body;
   int status = 0;
   if (!get_text(api_url, "application/vnd.github+json", body, status, r.error, 4u << 20, 20))
      return r;
   if (status != 200)
   {
      r.error = "GitHub answered " + std::to_string(status);
      return r;
   }
   const std::string tag = json_string(body, "tag_name");
   if (!safe_name(tag, 40))
   {
      r.error = "GitHub's answer names no release";
      return r;
   }
   r.ok = true;
   r.tag = tag;
   r.latest = (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag;
   r.newer = compare_versions(r.latest, current_version()) > 0;
   r.url = tag_url + tag;
   // its file for this system, fetched from the release's own address only, and its list of SHA-256s
   const std::string name = update_asset_name(tag);
   uint64_t size = 0, sums_size = 0;
   std::string digest, url, sums_digest, sums_url;
   if (safe_name(name, 120) && find_asset(body, name, size, digest, url) && url == download_url + tag + "/" + name
      && find_asset(body, sums_name, sums_size, sums_digest, sums_url))
   {
      r.asset = name;
      r.asset_size = size;
      r.asset_digest = is_hash(digest) ? digest : std::string();
   }
   return r;
}

bool download_update(const UpdateResult& u, plat::Transfer& transfer, fs::path& file, std::string& error)
{
   if (!u.ok || !safe_name(u.tag, 40) || u.asset != update_asset_name(u.tag))
   {
      error = "the release has no VPMU for this system";
      return false;
   }
   const std::string base = download_url + u.tag + "/";
   const fs::path dir = update_dir();
   std::error_code ec;
   fs::remove_all(dir, ec);
   fs::create_directories(dir, ec);
   if (ec)
   {
      error = u8(dir) + " could not be made: " + ec.message();
      return false;
   }
   // the release's list of its files' SHA-256s first
   std::string sums;
   int status = 0;
   if (!get_text(base + sums_name, "application/octet-stream", sums, status, error, 1u << 20, 60))
   {
      error = "SHA256SUMS.txt did not download: " + error;
      return false;
   }
   if (status != 200)
   {
      error = "SHA256SUMS.txt did not download: GitHub answered " + std::to_string(status);
      return false;
   }
   const std::string want = listed_hash(sums, u.asset);
   if (!is_hash(want))
   {
      error = "the release's SHA256SUMS.txt does not list " + u.asset;
      return false;
   }
   if (!u.asset_digest.empty() && u.asset_digest != want)
   {
      error = "GitHub's record of " + u.asset + " and the release's SHA256SUMS.txt do not agree: nothing is run";
      return false;
   }
   // the file, then its SHA-256
   file = dir / path_u8(u.asset);
   if (!get_file(base + u.asset, file, transfer, status, error))
   {
      fs::remove(file, ec);
      if (error.empty())
         error = "the download stopped";
      return false;
   }
   if (status != 200)
   {
      fs::remove(file, ec);
      error = u.asset + " did not download: GitHub answered " + std::to_string(status);
      return false;
   }
   const std::string got = sha256_file(file);
   if (got != want)
   {
      fs::remove(file, ec);
      error = u.asset + " is not the file its release lists (SHA-256 " + (got.empty() ? std::string("not read") : got) + ", the list's " + want
         + "): it was removed, and nothing is run";
      return false;
   }
   return true;
}

std::vector<std::string> update_command(const Vpx& x, const fs::path& file, bool from_window, std::string& error)
{
   std::vector<std::string> cmd;
   if constexpr (plat::os == plat::Os::Windows)
   {
      cmd = { u8(file), "/NORESTART", "/LOG=" + u8(update_log()) };
      if (from_window)
      {
         cmd.push_back("/SILENT");
         cmd.push_back("/REOPEN=1");
      }
      else
      {
         cmd.push_back("/VERYSILENT");
         cmd.push_back("/SUPPRESSMSGBOXES");
      }
      // VPMU's own folder, when this app is the one its setup installed there
      const fs::path here = plat::exe_path().parent_path();
      if (!x.setup.file.empty() && x.setup.file.parent_path() == here)
         cmd.push_back("/DIR=" + u8(here));
      if (!x.user.empty())
         cmd.push_back("/VPXUSER=" + u8(x.user));
      if (!x.app.empty())
         cmd.push_back("/VPXAPP=" + u8(x.app));
      return cmd;
   }
   // Linux, macOS: the package unpacked beside it, and its install.sh
   const fs::path dir = update_dir() / "package";
   std::error_code ec;
   fs::remove_all(dir, ec);
   fs::create_directories(dir, ec);
   int code = 0;
   std::string why;
   if (!plat::spawn({ "tar", "-xzf", u8(file), "-C", u8(dir) }, true, &code, why) || code != 0)
   {
      error = "the package could not be unpacked" + (why.empty() ? std::string() : ": " + why);
      return {};
   }
   fs::path top;
   if (is_file(dir / "install.sh"))
      top = dir;
   else
      for (const fs::path& d : list_dir(dir, true))
         if (is_file(d / "install.sh"))
            top = d;
   if (top.empty())
   {
      error = "the package has no install.sh";
      return {};
   }
   cmd = { "/bin/sh", u8(top / "install.sh"), "--yes" };
   if (!x.user.empty())
   {
      cmd.push_back("--vpx-user");
      cmd.push_back(u8(x.user));
   }
   if (!x.app.empty())
   {
      cmd.push_back("--vpx-app");
      cmd.push_back(u8(x.app));
   }
   return cmd;
}
