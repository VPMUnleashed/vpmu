// license:BSD-3-Clause

#include "update.h"

#include "checks.h"
#include "platform.h"

#include <cstdlib>

namespace
{

constexpr const char* api_url = "https://api.github.com/repos/VPMUnleashed/vpmu/releases/latest";
constexpr const char* tag_url = "https://github.com/VPMUnleashed/vpmu/releases/tag/";

bool safe_tag(const std::string& t)
{
   if (t.empty() || t.size() > 40)
      return false;
   for (const char c : t)
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_'))
         return false;
   return true;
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

UpdateResult check_for_update()
{
   UpdateResult r;
   if (!plat::http_available())
   {
      r.no_http = true;
      r.url = releases_url;
      r.error = "this system has no libcurl to ask GitHub with";
      return r;
   }
   std::string body;
   int status = 0;
   if (!plat::http_get(api_url, std::string("VPMU/") + VPMU_VERSION, body, status, r.error))
      return r;
   if (status != 200)
   {
      r.error = "GitHub answered " + std::to_string(status);
      return r;
   }
   const std::string tag = json_string(body, "tag_name");
   if (!safe_tag(tag))
   {
      r.error = "GitHub's answer names no release";
      return r;
   }
   r.ok = true;
   r.latest = (tag[0] == 'v' || tag[0] == 'V') ? tag.substr(1) : tag;
   r.newer = compare_versions(r.latest, VPMU_VERSION) > 0;
   r.url = tag_url + tag;
   return r;
}
