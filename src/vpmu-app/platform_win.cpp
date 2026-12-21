// license:BSD-3-Clause

// VPMU app: Windows
#include "platform.h"

#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <thread>

namespace
{

std::wstring wide(std::string_view s)
{
   if (s.empty())
      return {};
   const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
   std::wstring w(n, L'\0');
   MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
   return w;
}

std::string narrow(std::wstring_view w)
{
   if (w.empty())
      return {};
   const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
   std::string s(n, '\0');
   WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
   return s;
}

std::string last_error_text(DWORD code)
{
   wchar_t* buf = nullptr;
   FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
      reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
   std::string s = buf ? trim(narrow(buf)) : std::string();
   if (buf)
      LocalFree(buf);
   return s + " (" + std::to_string(code) + ")";
}

fs::path known_folder(REFKNOWNFOLDERID id)
{
   PWSTR p = nullptr;
   fs::path out;
   if (SHGetKnownFolderPath(id, 0, nullptr, &p) == S_OK)
      out = p;
   CoTaskMemFree(p);
   return out;
}

// One argument as the C runtime splits a command line (CommandLineToArgvW's rules)
std::wstring quote_arg(const std::wstring& a)
{
   if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos)
      return a;
   std::wstring q = L"\"";
   size_t backslashes = 0;
   for (const wchar_t c : a)
   {
      if (c == L'\\')
      {
         backslashes++;
         continue;
      }
      q.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
      backslashes = 0;
      q += c;
   }
   q.append(backslashes * 2, L'\\');
   return q + L"\"";
}

HANDLE app_mutex = nullptr;

} // namespace

namespace plat
{

const char* os_name() { return "Windows"; }

std::string os_description()
{
   // the real version (GetVersionEx answers with the manifest's): RtlGetVersion
   using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
   OSVERSIONINFOW v { sizeof(v) };
   if (const auto f = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))))
      f(&v);
   // Windows 11 still says 10.0: its builds start at 22000
   const bool eleven = v.dwMajorVersion == 10 && v.dwBuildNumber >= 22000;
   std::string s = std::string(eleven ? "Windows 11 (" : "Windows (") + std::to_string(v.dwMajorVersion) + "." + std::to_string(v.dwMinorVersion) + "."
      + std::to_string(v.dwBuildNumber) + ")";
   const std::string edition = reg_string('M', "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "EditionID");
   if (!edition.empty())
      s += " " + edition;
   return s + " " + cpu();
}

std::string cpu()
{
   USHORT process = 0, native = 0;
   using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
   if (const auto f = reinterpret_cast<IsWow64Process2Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"))))
      if (f(GetCurrentProcess(), &process, &native) && native == IMAGE_FILE_MACHINE_ARM64)
         return "ARM64 (x64 emulated)";
   return "x64";
}

fs::path exe_path()
{
   std::wstring buf(MAX_PATH, L'\0');
   for (;;)
   {
      const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
      if (n < buf.size())
      {
         buf.resize(n);
         return buf;
      }
      buf.resize(buf.size() * 2);
   }
}

fs::path home() { return known_folder(FOLDERID_Profile); }
fs::path roaming() { return known_folder(FOLDERID_RoamingAppData); }
fs::path local_appdata() { return known_folder(FOLDERID_LocalAppData); }

std::string user_name()
{
   wchar_t buf[256];
   DWORD n = 256;
   return GetUserNameW(buf, &n) ? narrow(buf) : env("USERNAME");
}

std::string env(const char* name)
{
   const std::wstring w = wide(name);
   const DWORD n = GetEnvironmentVariableW(w.c_str(), nullptr, 0);
   if (n == 0)
      return {};
   std::wstring v(n, L'\0');
   const DWORD got = GetEnvironmentVariableW(w.c_str(), v.data(), n);
   v.resize(got);
   return narrow(v);
}

fs::path temp_dir()
{
   std::error_code ec;
   return fs::temp_directory_path(ec);
}

std::string reg_string(char root, const std::string& key, const std::string& value, int view)
{
   const HKEY r = root == 'M' ? HKEY_LOCAL_MACHINE : root == 'C' ? HKEY_CLASSES_ROOT : HKEY_CURRENT_USER;
   DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
   if (view == 64)
      flags |= RRF_SUBKEY_WOW6464KEY;
   else if (view == 32)
      flags |= RRF_SUBKEY_WOW6432KEY;
   const std::wstring k = wide(key), v = wide(value);
   DWORD size = 0;
   if (RegGetValueW(r, k.c_str(), value.empty() ? nullptr : v.c_str(), flags, nullptr, nullptr, &size) != ERROR_SUCCESS || size == 0)
      return {};
   std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
   size = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
   if (RegGetValueW(r, k.c_str(), value.empty() ? nullptr : v.c_str(), flags, nullptr, buf.data(), &size) != ERROR_SUCCESS)
      return {};
   buf.resize(wcsnlen(buf.c_str(), buf.size()));
   return narrow(buf);
}

bool file_version(const fs::path& exe, int v[4])
{
   DWORD handle = 0;
   const DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &handle);
   if (size == 0)
      return false;
   std::vector<char> data(size);
   if (!GetFileVersionInfoW(exe.c_str(), 0, size, data.data()))
      return false;
   VS_FIXEDFILEINFO* info = nullptr;
   UINT len = 0;
   if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info)
      return false;
   v[0] = HIWORD(info->dwFileVersionMS);
   v[1] = LOWORD(info->dwFileVersionMS);
   v[2] = HIWORD(info->dwFileVersionLS);
   v[3] = LOWORD(info->dwFileVersionLS);
   return true;
}

std::vector<std::string> running_vpx()
{
   std::vector<std::string> out;
   const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
   if (snap == INVALID_HANDLE_VALUE)
      return out;
   PROCESSENTRY32W e { sizeof(e) };
   for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
   {
      const std::string name = narrow(e.szExeFile);
      if (!starts_with_i(name, "VPinballX"))
         continue;
      std::string what = name;
      if (const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID))
      {
         wchar_t buf[MAX_PATH * 2];
         DWORD n = static_cast<DWORD>(std::size(buf));
         if (QueryFullProcessImageNameW(p, 0, buf, &n))
            what = narrow(std::wstring_view(buf, n));
         CloseHandle(p);
      }
      out.push_back(what);
   }
   CloseHandle(snap);
   return out;
}

std::vector<fs::path> fixed_drives()
{
   std::vector<fs::path> out;
   const DWORD mask = GetLogicalDrives();
   for (int i = 0; i < 26; i++)
   {
      if (!(mask & (1u << i)))
         continue;
      const wchar_t root[] = { static_cast<wchar_t>(L'A' + i), L':', L'\\', 0 };
      if (GetDriveTypeW(root) == DRIVE_FIXED)
         out.emplace_back(root);
   }
   return out;
}

bool on_network(const fs::path& p)
{
   std::wstring s = p.wstring();
   std::replace(s.begin(), s.end(), L'/', L'\\');
   if (s.rfind(L"\\\\?\\", 0) == 0 || s.rfind(L"\\\\.\\", 0) == 0)   // the long form: \\?\C:\..., \\?\UNC\server\...
   {
      s.erase(0, 4);
      if (_wcsnicmp(s.c_str(), L"UNC\\", 4) == 0)
         return true;
   }
   else if (s.rfind(L"\\\\", 0) == 0)
      return true;
   if (s.size() < 2 || s[1] != L':')
      return false;
   const wchar_t root[] = { s[0], L':', L'\\', 0 };
   return GetDriveTypeW(root) == DRIVE_REMOTE;
}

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
   // the .lnk files on the desktops and in the Start menus (two folders down)
   std::vector<fs::path> links;
   std::function<void(const fs::path&, int)> collect = [&](const fs::path& dir, int depth) {
      std::error_code ec;
      for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
      {
         const fs::path p = it->path();
         if (it->is_directory(ec))
         {
            if (depth > 0)
               collect(p, depth - 1);
            continue;
         }
         const std::string n = lower(u8(p.filename()));
         if (n.size() > 4 && n.substr(n.size() - 4) == ".lnk" && links.size() < 4000)
            links.push_back(p);
      }
   };
   for (const KNOWNFOLDERID* id : { &FOLDERID_Desktop, &FOLDERID_PublicDesktop, &FOLDERID_Programs, &FOLDERID_CommonPrograms })
      if (const fs::path base = known_folder(*id); !base.empty())
         collect(base, 2);
   return shortcuts_in(links);
}

std::vector<Shortcut> shortcuts_in(const std::vector<fs::path>& links)
{
   std::vector<Shortcut> out;
   if (links.empty())
      return out;
   // read with the shell's own shortcut object, on a thread of its own (COM is set up per thread). Only what the
   // shortcut holds is read: it is not resolved (a target on a server that is off is not asked for)
   std::thread([&] {
      const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      IShellLinkW* link = nullptr;
      if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link))) && link)
      {
         IPersistFile* file = nullptr;
         if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file))) && file)
         {
            std::vector<wchar_t> args(32768);
            for (const fs::path& l : links)
            {
               wchar_t target[MAX_PATH * 2] {}, dir[MAX_PATH * 2] {};
               if (FAILED(file->Load(l.c_str(), STGM_READ)) || FAILED(link->GetPath(target, static_cast<int>(std::size(target)), nullptr, 0)) || !*target)
                  continue;
               Shortcut s;
               s.link = l;
               s.target = target;
               args[0] = 0;
               if (SUCCEEDED(link->GetArguments(args.data(), static_cast<int>(args.size()))))
                  s.args = split_command_line(narrow(args.data()));
               if (SUCCEEDED(link->GetWorkingDirectory(dir, static_cast<int>(std::size(dir)))) && *dir)
                  s.dir = dir;
               const std::string n = lower(u8(l.filename()));
               s.named_for_vpx = n.find("pinball") != std::string::npos || n.find("vpx") != std::string::npos;
               out.push_back(std::move(s));
            }
            file->Release();
         }
         link->Release();
      }
      if (SUCCEEDED(init))
         CoUninitialize();
   }).join();
   return out;
}

std::vector<Started> running_vpx_commands()
{
   // a process's command line: NtQueryInformationProcess's ProcessCommandLineInformation (Windows 8.1 and up), which
   // the limited query right reads for the user's own processes
   struct UnicodeText
   {
      USHORT length, maximum;
      PWSTR buffer;
   };
   using Query = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
   constexpr ULONG command_line_information = 60;
   std::vector<Started> out;
   const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
   const Query query = ntdll ? reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationProcess"))) : nullptr;
   if (!query)
      return out;
   const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
   if (snap == INVALID_HANDLE_VALUE)
      return out;
   PROCESSENTRY32W e { sizeof(e) };
   for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
   {
      if (!starts_with_i(narrow(e.szExeFile), "VPinballX"))
         continue;
      const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
      if (!p)
         continue;
      std::vector<unsigned char> buf(65536 + sizeof(UnicodeText));
      ULONG got = 0;
      if (query(p, command_line_information, buf.data(), static_cast<ULONG>(buf.size()), &got) >= 0)
      {
         const UnicodeText* t = reinterpret_cast<const UnicodeText*>(buf.data());
         if (t->buffer && t->length)
         {
            Started s;
            s.args = split_command_line(narrow(std::wstring_view(t->buffer, t->length / sizeof(wchar_t))));
            wchar_t exe[MAX_PATH * 2];
            DWORD n = static_cast<DWORD>(std::size(exe));
            if (!s.args.empty() && QueryFullProcessImageNameW(p, 0, exe, &n))
               s.args[0] = narrow(std::wstring_view(exe, n));
            out.push_back(std::move(s));
         }
      }
      CloseHandle(p);
   }
   CloseHandle(snap);
   return out;
}

bool spawn(const std::vector<std::string>& argv, bool wait, int* exit_code, std::string& error, const fs::path& log, bool hidden)
{
   if (argv.empty())
      return false;
   std::wstring cmd;
   for (const std::string& a : argv)
      cmd += (cmd.empty() ? L"" : L" ") + quote_arg(wide(a));
   STARTUPINFOW si { sizeof(si) };
   PROCESS_INFORMATION pi {};
   HANDLE out = INVALID_HANDLE_VALUE;
   if (!log.empty())
   {
      SECURITY_ATTRIBUTES sa { sizeof(sa), nullptr, TRUE };
      std::error_code ec;
      fs::create_directories(log.parent_path(), ec);
      out = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (out != INVALID_HANDLE_VALUE)
      {
         si.dwFlags |= STARTF_USESTDHANDLES;
         si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
         si.hStdOutput = out;
         si.hStdError = out;
      }
   }
   const fs::path program = path_u8(argv[0]);
   const fs::path dir = program.parent_path();
   const BOOL ok = CreateProcessW(program.c_str(), cmd.data(), nullptr, nullptr, out != INVALID_HANDLE_VALUE, (hidden ? CREATE_NO_WINDOW : 0) | CREATE_UNICODE_ENVIRONMENT,
      nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi);
   if (out != INVALID_HANDLE_VALUE)
      CloseHandle(out);
   if (!ok)
   {
      error = last_error_text(GetLastError());
      return false;
   }
   CloseHandle(pi.hThread);
   if (wait)
   {
      WaitForSingleObject(pi.hProcess, INFINITE);
      DWORD code = 0;
      GetExitCodeProcess(pi.hProcess, &code);
      if (exit_code)
         *exit_code = static_cast<int>(code);
   }
   CloseHandle(pi.hProcess);
   return true;
}

void* lib_open(const fs::path& file, std::string& error)
{
   // the library's folder is searched for what it loads (ANGLE's DLLs beside it), as when VPX loads it
   HMODULE h = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
   if (!h)
   {
      const DWORD code = GetLastError();
      error = last_error_text(code);
      if (code == ERROR_MOD_NOT_FOUND)
         error += ": a DLL it needs is missing (the Microsoft Visual C++ runtime, x64?)";
   }
   return h;
}

void* lib_sym(void* lib, const char* name)
{
   return lib ? reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name)) : nullptr;
}

void lib_close(void* lib)
{
   if (lib)
      FreeLibrary(static_cast<HMODULE>(lib));
}

bool http_available() { return true; }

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
   std::wstring u = wide(url);
   URL_COMPONENTS c { sizeof(c) };
   wchar_t host[256] {}, path[2048] {};
   c.lpszHostName = host;
   c.dwHostNameLength = static_cast<DWORD>(std::size(host));
   c.lpszUrlPath = path;
   c.dwUrlPathLength = static_cast<DWORD>(std::size(path));
   if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c) || c.nScheme != INTERNET_SCHEME_HTTPS)
   {
      error = "not an HTTPS address: " + url;
      return false;
   }
   const HINTERNET session = WinHttpOpen(wide(user_agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
   if (!session)
   {
      error = last_error_text(GetLastError());
      return false;
   }
   const int wait = (timeout > 0 ? timeout : 30) * 1000;
   WinHttpSetTimeouts(session, 10000, 10000, 15000, wait);
   // redirects (a release's file is served by GitHub's file host) are followed, never from HTTPS to HTTP
   DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
   WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
   bool ok = false;
   if (const HINTERNET connect = WinHttpConnect(session, host, c.nPort, 0))
   {
      if (const HINTERNET req = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE))
      {
         // no cookies, no credentials: the User-Agent and Accept headers are all that goes with it
         DWORD opt = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
         WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &opt, sizeof(opt));
         std::wstring headers = L"Accept: " + wide(accept) + L"\r\n";
         if (!range.empty())
            headers += L"Range: bytes=" + wide(range) + L"\r\n";
         if (WinHttpSendRequest(req, headers.c_str(), static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr))
         {
            DWORD code = 0, size = sizeof(code);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
            status = static_cast<int>(code);
            // where it ended up, after the redirects: HTTPS still
            wchar_t final_url[4096] {};
            DWORD len = sizeof(final_url);
            const bool secure = WinHttpQueryOption(req, WINHTTP_OPTION_URL, final_url, &len) && std::wstring_view(final_url).rfind(L"https://", 0) == 0;
            DWORD length = 0;
            size = sizeof(length);
            if (transfer && WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX))
               transfer->total = length;
            if (!secure)
               error = "the answer did not come over HTTPS";
            else
            {
               ok = true;
               std::string chunk;
               for (;;)
               {
                  if (transfer && transfer->cancel)
                  {
                     error = "stopped";
                     ok = false;
                     break;
                  }
                  DWORD avail = 0;
                  if (!WinHttpQueryDataAvailable(req, &avail))
                  {
                     error = last_error_text(GetLastError());
                     ok = false;
                     break;
                  }
                  if (avail == 0)
                     break;
                  chunk.resize(avail);
                  DWORD got = 0;
                  if (!WinHttpReadData(req, chunk.data(), avail, &got))
                  {
                     error = last_error_text(GetLastError());
                     ok = false;
                     break;
                  }
                  if (got == 0)
                     break;
                  if (transfer)
                     transfer->got += got;
                  if (!sink(chunk.data(), got))
                  {
                     if (error.empty())
                        error = "stopped";
                     ok = false;
                     break;
                  }
               }
            }
         }
         else
            error = last_error_text(GetLastError());
         WinHttpCloseHandle(req);
      }
      else
         error = last_error_text(GetLastError());
      WinHttpCloseHandle(connect);
   }
   else
      error = last_error_text(GetLastError());
   WinHttpCloseHandle(session);
   return ok;
}

bool h264_decoder(std::string& what)
{
   const char* const n_edition = "an \"N\" edition of Windows needs Microsoft's Media Feature Pack (Settings > Apps > Optional features)";
   HMODULE mf = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
   if (!mf)
   {
      what = std::string("Windows has no Media Foundation (mfplat.dll): ") + n_edition;
      return false;
   }
   FreeLibrary(mf);
   // Media Foundation's H.264 decoder (msmpeg2vdec.dll), made the way the library makes it; on a thread of its own,
   // as COM is set up per thread
   bool ok = false;
   HRESULT made = E_FAIL;
   std::thread([&] {
      const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      static const CLSID decoder = { 0x62CE7E72, 0x4C71, 0x4D20, { 0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D } };
      IUnknown* t = nullptr;
      made = CoCreateInstance(decoder, nullptr, CLSCTX_INPROC_SERVER, IID_IUnknown, reinterpret_cast<void**>(&t));
      if (SUCCEEDED(made) && t)
      {
         ok = true;
         t->Release();
      }
      if (SUCCEEDED(init))
         CoUninitialize();
   }).join();
   if (ok)
      what = "Windows' Media Foundation H.264 decoder";
   else
   {
      char hex[16];
      std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(made));
      what = std::string("Windows has no H.264 decoder (") + hex + "): " + n_edition;
   }
   return ok;
}

bool so_loads(const char*, std::string&) { return true; }
bool quarantined(const fs::path&) { return false; }
bool unquarantine(const fs::path&, std::string&) { return true; }

void attach_console()
{
   const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
   if (out != nullptr && out != INVALID_HANDLE_VALUE)
      return; // redirected to a file or a pipe: printf goes there already
   if (AttachConsole(ATTACH_PARENT_PROCESS))
   {
      FILE* f = nullptr;
      freopen_s(&f, "CONOUT$", "w", stdout);
      freopen_s(&f, "CONOUT$", "w", stderr);
      SetConsoleOutputCP(CP_UTF8);
   }
}

void hold_app_mutex()
{
   if (!app_mutex)
      app_mutex = CreateMutexW(nullptr, FALSE, L"VPMUnleashed.VPMU.App");
}

void release_app_mutex()
{
   if (app_mutex)
      CloseHandle(app_mutex);
   app_mutex = nullptr;
}

} // namespace plat
