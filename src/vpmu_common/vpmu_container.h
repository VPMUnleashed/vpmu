// license:BSD-3-Clause

// Windows: the container VPMU starts a game's own programs in, as bubblewrap is on Linux (src/spooky/spooky_sandbox.h).
//
// The Unity players, Godot, Python and the ELF host run the makers' own code. Inside a Windows AppContainer (Windows 8 on;
// no administrator, no packaging) such a program, and whatever it starts, has
//   - of the user's files only the ones named: the set (read), the state folder (read and written), VPMU's players (read,
//     run). Windows' own files and registry are read-only, as for any Store app
//   - no network: no internet, no local network, and none of this computer's own ports but those made for it
//   - no other program of the user's: not its memory, its named objects, its windows' messages
// It still has the GPU, the sound, its own windows, and can look at the screen. In the job: no clipboard, no change of the
// display's settings, no log-off.
//
// How VPMU reaches it:
//   - The board's links stay TCP on 127.0.0.1. Windows lets a container's program reach a port only when the listener was
//     made in the same container, and it goes by the token the socket was made under. So VPMU makes the listeners under the
//     container's token (as_game): the game reaches them as before, and no other program of this computer's can.
//   - The shared blocks (pictures, sound) have an entry for the container in their access list, and are made among its names
//     (objects(), vpmu_block.h).
//   - A connect to a port nobody listens on yet is lost in a container: when the listener comes it is not taken, as outside,
//     but ends after 20 s. VPMU's listeners are there before the game. Where two programs of a game connect to each other,
//     our starters see to it (VPMU_CONTAINER: proc_host.py, vpmu_mpf.py, elf_files.cpp).
//   - Files: an entry for the container in the access list of the set and the state folder; VPMU's own folders carry one
//     entry for all games (a capability of ours), so they are marked once.
//
// It is off unless asked for (k_by_default): VPMU_SANDBOX=1 in the environment turns it on, 0 off. Off, nothing here makes,
// marks or changes anything, and the programs start as they did before there was a container.
//
// open() does all that can fail before the first socket is made. When it returns false the game starts as with it off, and
// the log says why.
//
// One game runs at a time in this process, so there is one container (vpmu_container::game()).
#pragma once
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include "vpmu_block.h"

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace vpmu_container {

constexpr bool k_by_default = false;   // with no VPMU_SANDBOX in the environment

// Windows' own, for whatever version the including file is set to
struct capabilities { PSID container; SID_AND_ATTRIBUTES *list; DWORD count, reserved; };
constexpr DWORD_PTR k_attribute_capabilities = 0x00020009;   // PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES
constexpr DWORD_PTR k_attribute_mitigation = 0x00020007;     // PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY
constexpr DWORD64 k_no_strict_handles = 0x02ull << 24;       // PROCESS_CREATION_MITIGATION_POLICY_STRICT_HANDLE_CHECKS_ALWAYS_OFF

// what a game's programs need of this computer's files
struct files {
	std::vector<std::wstring> shared;    // VPMU's own folders and files: read and run, by every game
	std::vector<std::wstring> listed;    // folders whose names may be read, not their files (VPMU's own)
	std::vector<std::wstring> read;      // the set (a zip or a folder)
	std::vector<std::wstring> write;     // the state folder
};

class container {
public:
	container() = default;
	container(const container &) = delete;
	container &operator=(const container &) = delete;
	~container() { close(); }

	static bool wanted()
	{
		wchar_t v[8];
		const DWORD k = GetEnvironmentVariableW(L"VPMU_SANDBOX", v, 8);
		return k == 1 && v[0] == L'1' ? true : k == 1 && v[0] == L'0' ? false : k_by_default;
	}

	bool is_open() const { return m_token != nullptr; }
	const std::wstring &name() const { return m_name; }

	// the container for a game, by its set's name; false with why: the game runs without one
	bool open(const std::string &set, const files &f, std::string &why)
	{
		close();
		if (!wanted()) { why = "it is turned off"; return false; }
		if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) { why = "Wine has no AppContainer"; return false; }
		m_name = L"vpmu.";
		for (const char c : set) m_name += iswalnum(wint_t(static_cast<unsigned char>(c))) || c == '_' || c == '-' ? wchar_t(c) : L'_';
		if (m_name.size() > 64) m_name.resize(64);
		if (!make(why) || !grant_all(f, why)) { close(); return false; }
		return true;
	}

	void close()
	{
		if (m_token) CloseHandle(m_token);
		m_token = nullptr;
		if (m_objects.access.lpSecurityDescriptor) LocalFree(m_objects.access.lpSecurityDescriptor);
		m_objects = {};
		if (m_sid) FreeSid(m_sid);
		m_sid = nullptr;
		if (m_shared) LocalFree(m_shared);
		m_shared = nullptr;
		m_name.clear();
	}

	// for the shared blocks the game opens (make_block); null without a container: as before
	block_place *objects() { return is_open() ? &m_objects : nullptr; }

	HANDLE token() const { return m_token; }

	// CreateProcessW for one of the game's programs. gets: the handles it inherits, no others; with any, and no container, a
	// program that got all there were before still does (all)
	BOOL start(const wchar_t *exe, wchar_t *cmd, DWORD flags, wchar_t *env, const wchar_t *cwd, const STARTUPINFOW &base,
		const std::vector<HANDLE> &gets, PROCESS_INFORMATION *pi, bool all = false)
	{
		if (!is_open() && all) {
			STARTUPINFOW as_before = base;
			return CreateProcessW(exe, cmd, nullptr, nullptr, !gets.empty(), flags, env, cwd, &as_before, pi);
		}
		STARTUPINFOEXW si {};
		si.StartupInfo = base;
		si.StartupInfo.cb = sizeof si;
		SID_AND_ATTRIBUTES ours { m_shared, SE_GROUP_ENABLED };
		capabilities caps { m_sid, &ours, 1, 0 };
		std::vector<HANDLE> handles = gets;
		const DWORD n = (is_open() ? 2 : 0) + (handles.empty() ? 0 : 1);
		if (!n) {
			si.StartupInfo.cb = sizeof si.StartupInfo;
			return CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, flags, env, cwd, &si.StartupInfo, pi);
		}
		SIZE_T size = 0;
		InitializeProcThreadAttributeList(nullptr, n, 0, &size);
		std::vector<unsigned char> room(size);
		si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.data());
		if (!InitializeProcThreadAttributeList(si.lpAttributeList, n, 0, &size)) return FALSE;
		BOOL ok = TRUE;
		if (is_open()) ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, k_attribute_capabilities, &caps, sizeof caps, nullptr, nullptr);
		if (ok && !handles.empty())
			ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), handles.size() * sizeof(HANDLE), nullptr, nullptr);
		// Windows ends a contained program that uses a handle that is none (0xC0000008); outside it only hears an error. A game
		// with such a slip goes on here as it does there. Not for what the program starts itself. Refused: as Windows has it
		DWORD64 policy = k_no_strict_handles;
		if (ok && is_open()) UpdateProcThreadAttribute(si.lpAttributeList, 0, k_attribute_mitigation, &policy, sizeof policy, nullptr, nullptr);
		std::vector<wchar_t> told;
		if (ok && is_open() && env) {
			make_local(env);
			const wchar_t *e = env;
			while (*e) e += wcslen(e) + 1;
			told.assign(const_cast<const wchar_t *>(env), e);
			const wchar_t in[] = L"VPMU_CONTAINER=1\0";   // for our own starters (a connect before its listener)
			told.insert(told.end(), in, in + sizeof in / sizeof in[0]);
			env = told.data();
		}
		if (ok) ok = CreateProcessW(exe, cmd, nullptr, nullptr, !handles.empty(), flags | EXTENDED_STARTUPINFO_PRESENT, env, cwd, &si.StartupInfo, pi);
		const DWORD e = GetLastError();
		DeleteProcThreadAttributeList(si.lpAttributeList);
		SetLastError(e);
		return ok;
	}

	// what the container leaves open and the job can close: the clipboard, the display's and the system's settings, log-off.
	// Before a process is put in the job; a Windows that refuses it leaves the job as it is
	void limit(HANDLE job) const
	{
		if (!is_open() || !job) return;
		JOBOBJECT_BASIC_UI_RESTRICTIONS ui { JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD | JOB_OBJECT_UILIMIT_DESKTOP
			| JOB_OBJECT_UILIMIT_DISPLAYSETTINGS | JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_GLOBALATOMS | JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS };
		SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui);
	}

	// a contained program's own LOCALAPPDATA and TEMP stay below folder (the state folder's), not in the user's profile
	void keep_local(std::vector<wchar_t> &env, const std::wstring &folder) const
	{
		if (!is_open()) return;
		CreateDirectoryW(folder.c_str(), nullptr);
		std::vector<wchar_t> out;
		for (const wchar_t *e = env.data(); *e; e += wcslen(e) + 1)
			if (_wcsnicmp(e, L"LOCALAPPDATA=", 13) != 0) out.insert(out.end(), e, e + wcslen(e) + 1);
		const std::wstring line = L"LOCALAPPDATA=" + folder;
		out.insert(out.end(), line.c_str(), line.c_str() + line.size() + 1);
		out.push_back(L'\0');
		env.swap(out);
	}

private:
	std::wstring m_name;
	PSID m_sid = nullptr, m_shared = nullptr;   // the container's; the capability VPMU's own files are marked with
	HANDLE m_token = nullptr;                   // the container's, to make sockets under
	block_place m_objects;

	static std::string error_text(const char *what, DWORD e) { return std::string(what) + " (error " + std::to_string(e) + ")"; }

	bool make(std::string &why)
	{
		using create_fn = HRESULT(WINAPI *)(PCWSTR, PCWSTR, PCWSTR, SID_AND_ATTRIBUTES *, DWORD, PSID *);
		using derive_fn = HRESULT(WINAPI *)(PCWSTR, PSID *);
		using names_fn = BOOL(WINAPI *)(HANDLE, PSID, ULONG, LPWSTR, PULONG);
		using capability_fn = BOOL(WINAPI *)(LPCWSTR, PSID **, DWORD *, PSID **, DWORD *);
		const HMODULE userenv = LoadLibraryExW(L"userenv.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), base = GetModuleHandleW(L"kernelbase.dll");
		const auto create = userenv ? reinterpret_cast<create_fn>(GetProcAddress(userenv, "CreateAppContainerProfile")) : nullptr;
		const auto derive = userenv ? reinterpret_cast<derive_fn>(GetProcAddress(userenv, "DeriveAppContainerSidFromAppContainerName")) : nullptr;
		const auto capability = base ? reinterpret_cast<capability_fn>(GetProcAddress(base, "DeriveCapabilitySidsFromName")) : nullptr;
		const auto names = base ? reinterpret_cast<names_fn>(GetProcAddress(base, "GetAppContainerNamedObjectPath")) : nullptr;
		if (!create || !derive || !capability || !names) { why = "this Windows has no AppContainer for programs (Windows 10 on has)"; return false; }
		// the profile: a folder and a few registry values of this user's, made once (CreateProcess needs them)
		HRESULT hr = create(m_name.c_str(), m_name.c_str(), L"A game VPMU runs apart from this computer's files and network", nullptr, 0, &m_sid);
		if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) hr = derive(m_name.c_str(), &m_sid);
		if (FAILED(hr) || !m_sid) { why = error_text("its profile cannot be made", DWORD(hr)); return false; }
		PSID *groups = nullptr, *sids = nullptr;
		DWORD group_count = 0, count = 0;
		if (capability(L"vpmuSharedFiles", &groups, &group_count, &sids, &count) && count) {
			const DWORD size = GetLengthSid(sids[0]);
			m_shared = LocalAlloc(LMEM_FIXED, size);
			if (m_shared) CopySid(size, m_shared, sids[0]);
		}
		for (DWORD i = 0; i < group_count; i++) LocalFree(groups[i]);
		for (DWORD i = 0; i < count; i++) LocalFree(sids[i]);
		LocalFree(groups);
		LocalFree(sids);
		if (!m_shared) { why = "no name for VPMU's own files in it"; return false; }
		// the shared blocks: this user, the system and the container
		std::wstring sddl = L"D:P(A;;GA;;;SY)";
		for (const std::wstring &s : { user(), text(m_sid) }) {
			if (s.empty()) { why = "this user's name in Windows cannot be read"; return false; }
			sddl += L"(A;;GA;;;" + s + L")";
		}
		wchar_t folder[256];
		ULONG length = 0;
		if (!names(nullptr, m_sid, 256, folder, &length)) { why = error_text("its names for the shared blocks cannot be had", GetLastError()); return false; }
		m_objects.folder = folder;
		m_objects.access.nLength = sizeof m_objects.access;
		if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &m_objects.access.lpSecurityDescriptor, nullptr)) {
			why = error_text("no access list for the shared blocks", GetLastError());
			return false;
		}
		return take_token(why);
	}

	static std::wstring text(PSID sid)
	{
		wchar_t *s = nullptr;
		if (!sid || !ConvertSidToStringSidW(sid, &s)) return std::wstring();
		const std::wstring t = s;
		LocalFree(s);
		return t;
	}

	static std::wstring user()
	{
		HANDLE t = nullptr;
		if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return std::wstring();
		unsigned char buf[256];
		DWORD n = 0;
		const BOOL ok = GetTokenInformation(t, TokenUser, buf, sizeof buf, &n);
		CloseHandle(t);
		return ok ? text(reinterpret_cast<TOKEN_USER *>(buf)->User.Sid) : std::wstring();
	}

	// the container's token: that of a Windows program started in it and ended before it runs
	bool take_token(std::string &why)
	{
		wchar_t dir[MAX_PATH];
		const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
		const std::wstring exe = std::wstring(dir, n) + L"\\cmd.exe";
		std::wstring cmd = L"cmd.exe";
		STARTUPINFOW si {};
		si.cb = sizeof si;
		PROCESS_INFORMATION pi {};
		m_token = INVALID_HANDLE_VALUE;   // open, for start
		const BOOL ok = start(exe.c_str(), &cmd[0], CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, dir, si, {}, &pi);
		const DWORD e = GetLastError();
		m_token = nullptr;
		if (!ok) { why = error_text("no program starts in it", e); return false; }
		HANDLE own = nullptr;
		if (OpenProcessToken(pi.hProcess, TOKEN_DUPLICATE | TOKEN_QUERY, &own)) {
			if (!DuplicateTokenEx(own, TOKEN_IMPERSONATE | TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &m_token)) m_token = nullptr;
			CloseHandle(own);
		}
		const DWORD e2 = GetLastError();
		TerminateProcess(pi.hProcess, 0);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		if (!m_token) why = error_text("its token cannot be had", e2);
		return m_token != nullptr;
	}

	// --- files
	static bool there(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

	bool grant_all(const files &f, std::string &why) const
	{
		const DWORD rx = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, rw = rx | FILE_GENERIC_WRITE | DELETE | FILE_DELETE_CHILD;
		for (const std::wstring &p : f.shared) if (there(p) && !grant(p, m_shared, rx, true, why)) return false;
		for (const std::wstring &p : f.listed) if (there(p) && !grant(p, m_shared, rx, false, why)) return false;
		for (const std::wstring &p : f.read) if (there(p) && !grant(p, m_sid, rx, true, why)) return false;
		for (const std::wstring &p : f.write) if (!grant(p, m_sid, rw, true, why)) return false;
		return true;
	}

	static std::string narrow(const std::wstring &w)
	{
		const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
		std::string s(size_t(n), '\0');
		if (n) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
		return s;
	}

	// an entry for sid in the path's access list, unless it is there; below: for what is in a folder too. What was moved into
	// a marked folder keeps the list it had (an update's players, a state folder put back): a folder's own entries are looked
	// at as well, one level down
	static bool grant(const std::wstring &path, PSID sid, DWORD mask, bool below, std::string &why, bool look = true)
	{
		wchar_t root[MAX_PATH] = L"";
		DWORD flags = 0;
		if (GetVolumePathNameW(path.c_str(), root, MAX_PATH)) {
			if (GetDriveTypeW(root) == DRIVE_REMOTE) { why = narrow(path) + " is on another computer, which it cannot reach"; return false; }
			// a drive without access lists (exFAT, FAT32): nothing to add, and nothing there is closed to it
			if (GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) && !(flags & FILE_PERSISTENT_ACLS)) return true;
		}
		const DWORD at = GetFileAttributesW(path.c_str());
		const BYTE inherit = below && at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY) ? CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE : 0;
		PSECURITY_DESCRIPTOR sd = nullptr;
		PACL old = nullptr, now = nullptr;
		DWORD e = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old, nullptr, &sd);
		if (e == ERROR_SUCCESS && !has(old, sid, mask, inherit)) {
			EXPLICIT_ACCESSW entry {};
			entry.grfAccessPermissions = mask;
			entry.grfAccessMode = GRANT_ACCESS;
			entry.grfInheritance = inherit;
			entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
			entry.Trustee.ptstrName = static_cast<LPWSTR>(sid);
			e = SetEntriesInAclW(1, &entry, old, &now);
			if (e == ERROR_SUCCESS) e = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, now, nullptr);
			if (now) LocalFree(now);
		}
		if (sd) LocalFree(sd);
		if (e != ERROR_SUCCESS) { why = error_text(("it cannot be let into " + narrow(path)).c_str(), e); return false; }
		if (!inherit || !look) return true;
		WIN32_FIND_DATAW f;
		const HANDLE h = FindFirstFileW((path + L"\\*").c_str(), &f);
		if (h == INVALID_HANDLE_VALUE) return true;
		bool ok = true;
		do {
			if (wcscmp(f.cFileName, L".") != 0 && wcscmp(f.cFileName, L"..") != 0) ok = grant(path + L"\\" + f.cFileName, sid, mask, true, why, false);
		} while (ok && FindNextFileW(h, &f));
		FindClose(h);
		return ok;
	}

	static bool has(PACL acl, PSID sid, DWORD mask, BYTE inherit)
	{
		if (!acl) return true;   // no access list: open to all
		for (DWORD i = 0; i < acl->AceCount; i++) {
			void *p = nullptr;
			if (!GetAce(acl, i, &p)) continue;
			const auto *ace = static_cast<const ACCESS_ALLOWED_ACE *>(p);
			if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || (ace->Header.AceFlags & INHERIT_ONLY_ACE)) continue;
			if ((ace->Mask & mask) == mask && (ace->Header.AceFlags & inherit) == inherit && EqualSid(const_cast<DWORD *>(&ace->SidStart), sid)) return true;
		}
		return false;
	}

	// Windows puts a contained program's LOCALAPPDATA at <LOCALAPPDATA>\Packages\<its name>\AC and its TEMP and TMP in Temp
	// there, whatever the environment said: the folders, below the one we name
	void make_local(const wchar_t *env) const
	{
		for (const wchar_t *e = env; *e; e += wcslen(e) + 1) {
			if (_wcsnicmp(e, L"LOCALAPPDATA=", 13) != 0) continue;
			std::wstring p = e + 13;
			for (const std::wstring &d : { std::wstring(L"Packages"), m_name, std::wstring(L"AC"), std::wstring(L"Temp") }) {
				p += L"\\" + d;
				CreateDirectoryW(p.c_str(), nullptr);
			}
		}
	}
};

inline container &game()
{
	static container c;
	return c;
}

// The game's container, before its links are made: set and zip as the subsystem has them (a path each; either may be empty
// or not there), state its folder, library VPMU's, shared what its engine needs in there. The line for the log; game() says
// whether there is one
inline std::string enter(const std::wstring &set, const std::wstring &zip, const std::wstring &state, const std::wstring &library,
	const std::vector<std::wstring> &shared)
{
	const auto bare = [](std::wstring p) {
		const size_t k = p.find_last_of(L"\\/");
		if (k != std::wstring::npos) p.erase(0, k + 1);
		if (p.size() > 4 && _wcsicmp(p.c_str() + p.size() - 4, L".zip") == 0) p.resize(p.size() - 4);
		std::string s;
		for (const wchar_t c : p) s += c < 128 ? char(c) : '_';
		return s;
	};
	if (!container::wanted()) return "the game runs as this user's other programs do (VPMU_SANDBOX=1 runs it apart from this computer's files and network)";
	const char *const before = "the game runs as this user's other programs do, not apart from this computer: ";
	if (state.empty()) return std::string(before) + "it has no state folder";
	for (size_t k = state.find_first_of(L"\\/", 3); k != std::wstring::npos; k = state.find_first_of(L"\\/", k + 1))
		CreateDirectoryW(state.substr(0, k).c_str(), nullptr);
	CreateDirectoryW(state.c_str(), nullptr);
	files f;
	for (const std::wstring &n : shared) f.shared.push_back(library + L"\\" + n);
	f.listed.push_back(library);
	for (const std::wstring &p : { zip, set }) if (!p.empty()) f.read.push_back(p);
	f.write.push_back(state);
	std::string why;
	const ULONGLONG t0 = GetTickCount64();
	if (!game().open(bare(zip.empty() ? set : zip), f, why)) return before + why;
	return "the game runs apart from this computer: of its files only the set, the state folder and VPMU's players, and no network "
		"(Windows' AppContainer " + bare(game().name()) + ", ready in " + std::to_string(GetTickCount64() - t0) + " ms)";
}

// What the containers left in this user's Windows, for an uninstall: each vpmu.<set> has a profile (a small folder below
// %LOCALAPPDATA%\Packages and a few registry values). The count removed. The entries in the access lists stay: they name
// containers that no longer are
inline int forget_all()
{
	const wchar_t *const at = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings";
	using delete_fn = HRESULT(WINAPI *)(PCWSTR);
	const HMODULE userenv = LoadLibraryExW(L"userenv.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	const auto drop = userenv ? reinterpret_cast<delete_fn>(GetProcAddress(userenv, "DeleteAppContainerProfile")) : nullptr;
	HKEY key = nullptr;
	if (!drop || RegOpenKeyExW(HKEY_CURRENT_USER, at, 0, KEY_READ, &key) != ERROR_SUCCESS) return 0;
	std::vector<std::wstring> names;
	wchar_t sid[256], name[128];
	for (DWORD i = 0, n = 256; RegEnumKeyExW(key, i, sid, &n, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; i++, n = 256) {
		DWORD size = sizeof name;
		if (RegGetValueW(key, sid, L"Moniker", RRF_RT_REG_SZ, nullptr, name, &size) == ERROR_SUCCESS && _wcsnicmp(name, L"vpmu.", 5) == 0) names.push_back(name);
	}
	RegCloseKey(key);
	int count = 0;
	for (const std::wstring &n : names) count += SUCCEEDED(drop(n.c_str()));
	return count;
}

// while it lives, this thread makes its sockets as the game's container would; nothing without one
class as_game {
public:
	as_game() : m_on(game().is_open() && SetThreadToken(nullptr, game().token())) {}
	~as_game() { if (m_on) SetThreadToken(nullptr, nullptr); }
	as_game(const as_game &) = delete;
	as_game &operator=(const as_game &) = delete;
private:
	bool m_on;
};

} // namespace vpmu_container

#endif // _WIN32
