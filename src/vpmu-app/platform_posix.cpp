// license:BSD-3-Clause

// VPMU app: Linux and macOS (macOS's own parts: platform_mac.mm)
#include "platform.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#include <sys/xattr.h>
#endif

extern char** environ;

namespace plat
{

const char* os_name() { return os == Os::MacOS ? "macOS" : "Linux"; }

std::string os_description()
{
   struct utsname u {};
   uname(&u);
   std::string s;
#ifdef __APPLE__
   std::string pv;
   read_file("/System/Library/CoreServices/SystemVersion.plist", pv);
   const size_t k = pv.find("<key>ProductVersion</key>");
   const size_t a = k == std::string::npos ? k : pv.find("<string>", k);
   const size_t b = a == std::string::npos ? a : pv.find("</string>", a);
   s = "macOS " + (b == std::string::npos ? std::string(u.release) : pv.substr(a + 8, b - a - 8));
#else
   std::string release;
   read_file("/etc/os-release", release);
   for (const std::string& line : split(release, '\n'))
      if (line.rfind("PRETTY_NAME=", 0) == 0)
      {
         std::string n = line.substr(12);
         if (n.size() >= 2 && n.front() == '"' && n.back() == '"')
            n = n.substr(1, n.size() - 2);
         s = n + ", ";
      }
   s = "Linux " + std::string(u.release) + (s.empty() ? "" : " (" + s.substr(0, s.size() - 2) + ")");
#endif
   return s + " " + cpu();
}

std::string cpu()
{
   struct utsname u {};
   uname(&u);
   const std::string m = u.machine;
   if (m == "x86_64" || m == "amd64")
      return "x64";
   return m;
}

fs::path exe_path()
{
#ifdef __APPLE__
   char buf[4096];
   uint32_t n = sizeof(buf);
   if (_NSGetExecutablePath(buf, &n) == 0)
   {
      std::error_code ec;
      const fs::path p = fs::canonical(buf, ec);
      return ec ? fs::path(buf) : p;
   }
   return {};
#else
   std::error_code ec;
   return fs::read_symlink("/proc/self/exe", ec);
#endif
}

fs::path home()
{
   if (const char* h = std::getenv("HOME"); h && *h)
      return h;
   if (const passwd* pw = getpwuid(getuid()))
      return pw->pw_dir;
   return {};
}

fs::path roaming() { return {}; }
fs::path local_appdata() { return {}; }

std::string user_name()
{
   if (const passwd* pw = getpwuid(getuid()))
      return pw->pw_name;
   return env("USER");
}

std::string env(const char* name)
{
   const char* v = std::getenv(name);
   return v ? v : "";
}

fs::path temp_dir()
{
   std::error_code ec;
   return fs::temp_directory_path(ec);
}

std::string reg_string(char, const std::string&, const std::string&, int) { return {}; }
bool file_version(const fs::path&, int[4]) { return false; }

std::vector<std::string> running_vpx()
{
   std::vector<std::string> out;
#ifdef __APPLE__
   std::vector<pid_t> pids(4096);
   const int n = proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
   for (int i = 0; i < n; i++)
   {
      char name[2 * MAXCOMLEN + 1] {};
      if (proc_name(pids[i], name, sizeof(name)) > 0 && starts_with_i(name, "VPinballX"))
      {
         char path[PROC_PIDPATHINFO_MAXSIZE] {};
         out.push_back(proc_pidpath(pids[i], path, sizeof(path)) > 0 ? path : name);
      }
   }
#else
   if (DIR* d = opendir("/proc"))
   {
      while (const dirent* e = readdir(d))
      {
         if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
         std::string comm;
         if (!read_file(std::string("/proc/") + e->d_name + "/comm", comm) || !starts_with_i(comm, "VPinballX"))
            continue;
         std::error_code ec;
         const fs::path exe = fs::read_symlink(std::string("/proc/") + e->d_name + "/exe", ec);
         out.push_back(ec ? trim(comm) : u8(exe));
      }
      closedir(d);
   }
#endif
   return out;
}

std::vector<fs::path> fixed_drives() { return {}; }

bool on_network(const fs::path&) { return false; }

std::vector<fs::path> shortcut_targets()
{
   std::vector<fs::path> out;
   for (const Shortcut& s : shortcuts())
      if (s.named_for_vpx)
         out.push_back(s.target);
   return out;
}

std::vector<Shortcut> shortcuts()
{
   std::vector<fs::path> files;
#ifndef __APPLE__
   // the applications menus' entries and the desktop's
   std::vector<fs::path> dirs;
   const std::string xdg = env("XDG_DATA_HOME");
   dirs.push_back((xdg.empty() ? home() / ".local" / "share" : path_u8(xdg)) / "applications");
   for (const std::string& d : split(env("XDG_DATA_DIRS").empty() ? std::string("/usr/local/share:/usr/share") : env("XDG_DATA_DIRS"), ':'))
      if (!d.empty())
         dirs.push_back(path_u8(d) / "applications");
   dirs.push_back(home() / "Desktop");
   for (const fs::path& dir : dirs)
      for (const fs::path& f : list_dir(dir, false))
      {
         const std::string n = lower(u8(f.filename()));
         if (n.size() >= 8 && n.substr(n.size() - 8) == ".desktop")
            files.push_back(f);
      }
#endif
   return shortcuts_in(files);
}

std::vector<Shortcut> shortcuts_in(const std::vector<fs::path>& files)
{
   // each .desktop entry: the program its Exec starts, and its arguments
   std::vector<Shortcut> out;
   for (const fs::path& f : files)
   {
      const std::string n = lower(u8(f.filename()));
      std::string text;
      if (!read_file(f, text) || text.size() > 65536)
         continue;
      std::string name, exec, path;
      bool entry = false;   // in [Desktop Entry] (an action's Exec is not the entry's)
      for (std::string line : split(text, '\n'))
      {
         if (!line.empty() && line.back() == '\r')
            line.pop_back();
         if (!line.empty() && line[0] == '[')
            entry = line == "[Desktop Entry]";
         else if (!entry)
            continue;
         else if (line.rfind("Name=", 0) == 0 && name.empty())
            name = lower(line.substr(5));
         else if (line.rfind("Exec=", 0) == 0 && exec.empty())
            exec = trim(line.substr(5));
         else if (line.rfind("Path=", 0) == 0 && path.empty())
            path = trim(line.substr(5));
      }
      if (exec.empty())
         continue;
      // the program: the first word of Exec (quoted or not), past "env VAR=value ..."; then its arguments, without
      // the field codes (%f, %U, ...) the menu fills in
      const std::vector<std::string> words = split_command_line(exec);
      size_t k = 0;
      if (k < words.size() && (words[k] == "env" || words[k] == "/usr/bin/env"))
         for (k++; k < words.size() && words[k].find('=') != std::string::npos; k++) {}
      if (k >= words.size() || words[k].empty() || words[k][0] != '/')
         continue;
      Shortcut s;
      s.link = f;
      s.target = path_u8(words[k]);
      for (size_t j = k + 1; j < words.size(); j++)
         if (!(words[j].size() == 2 && words[j][0] == '%'))
            s.args.push_back(words[j]);
      if (!path.empty())
         s.dir = path_u8(path);
      s.named_for_vpx = n.find("pinball") != std::string::npos || n.find("vpx") != std::string::npos
         || name.find("pinball") != std::string::npos || name.find("vpx") != std::string::npos;
      out.push_back(std::move(s));
   }
   return out;
}

std::vector<Started> running_vpx_commands()
{
   std::vector<Started> out;
#ifndef __APPLE__
   if (DIR* d = opendir("/proc"))
   {
      while (const dirent* e = readdir(d))
      {
         if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
         const std::string proc = std::string("/proc/") + e->d_name;
         std::string comm, cmdline;
         if (!read_file(proc + "/comm", comm) || !starts_with_i(comm, "VPinballX") || !read_file(proc + "/cmdline", cmdline))
            continue;
         Started s;
         for (const std::string& a : split(cmdline, '\0'))
            s.args.push_back(a);
         if (!s.args.empty() && s.args.back().empty())   // cmdline ends with a NUL
            s.args.pop_back();
         std::error_code ec;
         s.dir = fs::read_symlink(proc + "/cwd", ec);
         std::error_code ec2;
         if (const fs::path exe = fs::read_symlink(proc + "/exe", ec2); !ec2 && !s.args.empty())
            s.args[0] = u8(exe);
         out.push_back(std::move(s));
      }
      closedir(d);
   }
#endif
   return out;
}

bool spawn(const std::vector<std::string>& argv, bool wait, int* exit_code, std::string& error, const fs::path& log, bool)
{
   if (argv.empty())
      return false;
   std::vector<char*> args;
   for (const std::string& a : argv)
      args.push_back(const_cast<char*>(a.c_str()));
   args.push_back(nullptr);
   posix_spawn_file_actions_t actions;
   posix_spawn_file_actions_init(&actions);
   std::string log_path;
   if (!log.empty())
   {
      std::error_code ec;
      fs::create_directories(log.parent_path(), ec);
      log_path = u8(log);
      posix_spawn_file_actions_addopen(&actions, 1, log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
      posix_spawn_file_actions_adddup2(&actions, 1, 2);
   }
   pid_t pid = 0;
   const int rc = argv[0].find('/') == std::string::npos ? posix_spawnp(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ)
                                                          : posix_spawn(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ);
   posix_spawn_file_actions_destroy(&actions);
   if (rc != 0)
   {
      error = std::strerror(rc);
      return false;
   }
   if (wait)
   {
      int status = 0;
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
      if (exit_code)
         *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
   }
   else
   {
      // reaped when it ends, so that it leaves no zombie behind
      std::thread([pid] { int status = 0; while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {} }).detach();
   }
   return true;
}

void* lib_open(const fs::path& file, std::string& error)
{
   void* h = dlopen(u8(file).c_str(), RTLD_NOW | RTLD_LOCAL);
   if (!h)
   {
      const char* e = dlerror();
      error = e ? e : "dlopen failed";
   }
   return h;
}

void* lib_sym(void* lib, const char* name) { return lib ? dlsym(lib, name) : nullptr; }

void lib_close(void* lib)
{
   if (lib)
      dlclose(lib);
}

bool so_loads(const char* soname, std::string& error)
{
   void* h = dlopen(soname, RTLD_NOW | RTLD_LOCAL);
   if (!h)
   {
      const char* e = dlerror();
      error = e ? e : "not found";
      return false;
   }
   dlclose(h);
   return true;
}

#ifdef __APPLE__

bool h264_decoder(std::string& what)
{
   what = "macOS's VideoToolbox";
   return true;
}

bool quarantined(const fs::path& p)
{
   return getxattr(u8(p).c_str(), "com.apple.quarantine", nullptr, 0, 0, 0) >= 0;
}

bool unquarantine(const fs::path& p, std::string& error)
{
   if (removexattr(u8(p).c_str(), "com.apple.quarantine", 0) == 0 || errno == ENOATTR)
      return true;
   error = std::strerror(errno);
   return false;
}

#else

bool quarantined(const fs::path&) { return false; }
bool unquarantine(const fs::path&, std::string&) { return true; }

// FFmpeg's libavcodec as the library looks for it: the newest of 58 to 66 (FFmpeg 4 to 9) with an H.264 decoder
bool h264_decoder(std::string& what)
{
   std::string last;
   for (int major = 66; major >= 58; major--)
   {
      const std::string name = "libavcodec.so." + std::to_string(major);
      void* h = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (!h)
         continue;
      using FindFn = const void* (*)(const char*);
      const auto find = reinterpret_cast<FindFn>(dlsym(h, "avcodec_find_decoder_by_name"));
      const bool has = find && (find("h264") || find("libopenh264"));
      dlclose(h);
      if (has)
      {
         what = "FFmpeg's " + name;
         return true;
      }
      last = name + " has no H.264 decoder (a build without patented codecs)";
   }
   what = last.empty() ? "no FFmpeg libavcodec (58 to 66) is installed" : last;
   return false;
}

#endif

#ifndef __APPLE__

// libcurl, opened at run time: the app links no network library
namespace
{
struct Curl
{
   void* lib = nullptr;
   void* (*easy_init)() = nullptr;
   int (*easy_setopt)(void*, int, ...) = nullptr;
   int (*easy_perform)(void*) = nullptr;
   int (*easy_getinfo)(void*, int, ...) = nullptr;
   void (*easy_cleanup)(void*) = nullptr;
   const char* (*easy_strerror)(int) = nullptr;
   void* (*slist_append)(void*, const char*) = nullptr;
   void (*slist_free_all)(void*) = nullptr;
   bool ok = false;
};

const Curl& curl()
{
   static Curl c = [] {
      Curl c;
      for (const char* name : { "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so" })
         if ((c.lib = dlopen(name, RTLD_NOW | RTLD_LOCAL)))
            break;
      if (!c.lib)
         return c;
      c.easy_init = reinterpret_cast<void* (*)()>(dlsym(c.lib, "curl_easy_init"));
      c.easy_setopt = reinterpret_cast<int (*)(void*, int, ...)>(dlsym(c.lib, "curl_easy_setopt"));
      c.easy_perform = reinterpret_cast<int (*)(void*)>(dlsym(c.lib, "curl_easy_perform"));
      c.easy_getinfo = reinterpret_cast<int (*)(void*, int, ...)>(dlsym(c.lib, "curl_easy_getinfo"));
      c.easy_cleanup = reinterpret_cast<void (*)(void*)>(dlsym(c.lib, "curl_easy_cleanup"));
      c.easy_strerror = reinterpret_cast<const char* (*)(int)>(dlsym(c.lib, "curl_easy_strerror"));
      c.slist_append = reinterpret_cast<void* (*)(void*, const char*)>(dlsym(c.lib, "curl_slist_append"));
      c.slist_free_all = reinterpret_cast<void (*)(void*)>(dlsym(c.lib, "curl_slist_free_all"));
      c.ok = c.easy_init && c.easy_setopt && c.easy_perform && c.easy_getinfo && c.easy_cleanup && c.easy_strerror && c.slist_append && c.slist_free_all;
      return c;
   }();
   return c;
}

// libcurl's option numbers (stable across its versions)
constexpr int CURLOPT_WRITEDATA = 10001, CURLOPT_URL = 10002, CURLOPT_RANGE = 10007, CURLOPT_USERAGENT = 10018, CURLOPT_HTTPHEADER = 10023,
              CURLOPT_WRITEFUNCTION = 20011, CURLOPT_FOLLOWLOCATION = 52, CURLOPT_TIMEOUT = 13, CURLOPT_NOSIGNAL = 99,
              CURLOPT_CONNECTTIMEOUT = 78, CURLOPT_LOW_SPEED_LIMIT = 19, CURLOPT_LOW_SPEED_TIME = 20, CURLOPT_MAXREDIRS = 68,
              CURLOPT_PROTOCOLS = 181, CURLOPT_REDIR_PROTOCOLS = 182, CURLINFO_RESPONSE_CODE = 0x200002,
              CURLINFO_CONTENT_LENGTH_DOWNLOAD_T = 0x60000F;
constexpr long CURLPROTO_HTTPS = 1 << 1;

struct Fetch
{
   const Curl* c = nullptr;
   void* handle = nullptr;
   const std::function<bool(const char*, size_t)>* sink = nullptr;
   Transfer* transfer = nullptr;
   bool stopped = false;
};

size_t on_data(char* data, size_t size, size_t n, void* user)
{
   Fetch* f = static_cast<Fetch*>(user);
   const size_t bytes = size * n;
   if (f->transfer)
   {
      if (f->transfer->cancel)
      {
         f->stopped = true;
         return 0;
      }
      if (f->transfer->total == 0)
      {
         int64_t length = -1;
         if (f->c->easy_getinfo(f->handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == 0 && length > 0)
            f->transfer->total = static_cast<uint64_t>(length);
      }
      f->transfer->got += bytes;
   }
   if (!(*f->sink)(data, bytes))
   {
      f->stopped = true;
      return 0;
   }
   return bytes;
}
} // namespace

bool http_available() { return curl().ok; }

bool http_fetch(const std::string& url, const std::string& user_agent, const std::string& accept,
   const std::function<bool(const char*, size_t)>& sink, int& status, std::string& error, Transfer* transfer, int timeout,
   const std::string& range)
{
   status = 0;
   if (url.rfind("https://", 0) != 0)
   {
      error = "not an HTTPS address: " + url;
      return false;
   }
   const Curl& c = curl();
   if (!c.ok)
   {
      error = "libcurl is not installed";
      return false;
   }
   void* h = c.easy_init();
   if (!h)
   {
      error = "libcurl did not start";
      return false;
   }
   const std::string accept_line = "Accept: " + accept;
   void* headers = c.slist_append(nullptr, accept_line.c_str());
   Fetch f { &c, h, &sink, transfer };
   c.easy_setopt(h, CURLOPT_URL, url.c_str());
   c.easy_setopt(h, CURLOPT_USERAGENT, user_agent.c_str());
   c.easy_setopt(h, CURLOPT_HTTPHEADER, headers);
   if (!range.empty())
      c.easy_setopt(h, CURLOPT_RANGE, range.c_str());
   c.easy_setopt(h, CURLOPT_WRITEFUNCTION, &on_data);
   c.easy_setopt(h, CURLOPT_WRITEDATA, &f);
   // HTTPS only, redirects too (a release's file is served by GitHub's file host)
   c.easy_setopt(h, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
   c.easy_setopt(h, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
   c.easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
   c.easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
   c.easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 15L);
   if (timeout > 0)
      c.easy_setopt(h, CURLOPT_TIMEOUT, static_cast<long>(timeout));
   c.easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
   c.easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 30L);
   c.easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
   const int rc = c.easy_perform(h);
   long code = 0;
   c.easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
   status = static_cast<int>(code);
   if (rc != 0)
      error = f.stopped ? std::string("stopped") : std::string(c.easy_strerror(rc));
   c.easy_cleanup(h);
   c.slist_free_all(headers);
   return rc == 0;
}

#endif

void attach_console() {}
void hold_app_mutex() {}
void release_app_mutex() {}

} // namespace plat
