// Linux: the sandbox VPMU starts a game's own programs in.
//
// Spooky's Unity players and a P-ROC game's display and Python run inside bubblewrap (bwrap), not raw. The shim
// (libspooky_host.so) and proc_host.py stop the programs a game starts and map /game, but neither is a boundary:
// any other path and direct system calls pass. bwrap gives the program its own mount namespace:
//   - the system read-only (/usr, /etc, /sys), a fresh /dev with only the GPU's nodes, an empty /tmp and /run
//   - /dev/shm, where the frame block is (spooky_frames.h)
//   - only the sockets of the window system and the sound server
//   - a $HOME of its own (the state folder's vpmu/home: the real home stays hidden)
//   - of the user's files only the ones named (read-only, or read-write: the state folder)
// Also its own PID and IPC namespaces. The network is shared: the board's link is TCP on 127.0.0.1.
// No --new-session: the program must stay in the process group VPMU signals (pause, end). No --die-with-parent:
// it fires when the thread that forked exits, not the process; the lifeline ends the game.
// SPOOKY_SANDBOX=0 (or VPMU_SANDBOX=0) runs the programs raw; without bwrap they do not start.
#pragma once
#ifndef _WIN32

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace spooky_sandbox {

// a program on the PATH, or "" when there is none
inline std::string find_on_path(const char *name)
{
	const char *path = getenv("PATH");
	std::string dirs = path && *path ? path : "/usr/local/bin:/usr/bin:/bin";
	for (size_t at = 0; at <= dirs.size();) {
		size_t end = dirs.find(':', at);
		if (end == std::string::npos) end = dirs.size();
		const std::string f = dirs.substr(at, end - at) + "/" + name;
		if (end > at && access(f.c_str(), X_OK) == 0) return f;
		at = end + 1;
	}
	return std::string();
}

inline bool wanted()
{
	for (const char *n : { "SPOOKY_SANDBOX", "VPMU_SANDBOX" }) {
		const char *v = getenv(n);
		if (v && v[0] == '0') return false;
	}
	return true;
}

struct paths {
	std::vector<std::string> ro;   // the user's files the program reads (the set, the shim, VPMU's folder)
	std::vector<std::string> rw;   // and writes (the state folder); bound after ro, so one may lie inside the set
	std::string home;              // its $HOME (made by the caller)
	std::string chdir;             // where it starts
	bool desktop = true;           // the sockets of the window system and the sound server; false for a program that uses neither
	bool x11 = true, wayland = true;   // with desktop: of the window system, only these
	std::vector<std::pair<std::string, std::string>> system;   // folders of the caller's as the system's (/opt, /var); the user's files may lie below them
	std::vector<std::pair<std::string, std::string>> setenv;   // set inside, not in bwrap's own environment
};

// bwrap's arguments up to (not including) the program it runs. The host name stays this computer's: an X display's key
// (XAUTHORITY) is often made out to it, and under another name the display refuses the program
inline std::vector<std::string> args(const std::string &bwrap, const paths &p)
{
	std::vector<std::string> a = { bwrap, "--unshare-pid", "--unshare-ipc", "--unshare-cgroup-try" };
	auto add = [&a](std::initializer_list<std::string> l) { a.insert(a.end(), l); };
	std::error_code ec;

	// the system, read-only; merged-/usr systems' /bin, /lib... are links into /usr
	add({ "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc", "--ro-bind", "/sys", "/sys" });
	for (const char *d : { "/bin", "/sbin", "/lib", "/lib32", "/lib64", "/libx32" }) {
		if (std::filesystem::is_symlink(d, ec)) add({ "--symlink", std::filesystem::read_symlink(d, ec).string(), d });
		else if (std::filesystem::is_directory(d, ec)) add({ "--ro-bind", d, d });
	}
	add({ "--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--tmpfs", "/run" });

	// the GPU: Mesa's DRM nodes, NVIDIA's own, and WSL's: under WSL there is no /dev/dri, Mesa's d3d12 driver
	// reaches the GPU through /dev/dxg, and its libraries (/usr/lib/wsl, mounted there) come in with /usr above
	if (std::filesystem::exists("/dev/dri", ec)) add({ "--dev-bind", "/dev/dri", "/dev/dri" });
	if (std::filesystem::exists("/dev/dxg", ec)) add({ "--dev-bind", "/dev/dxg", "/dev/dxg" });
	for (std::filesystem::directory_iterator i("/dev", ec), end; !ec && i != end; i.increment(ec)) {
		const std::string n = i->path().filename().string();
		if (n.rfind("nvidia", 0) == 0) add({ "--dev-bind", i->path().string(), i->path().string() });
	}
	// the frame block (spooky_frames.h, shm_open): shared memory is /dev/shm
	add({ "--bind", "/dev/shm", "/dev/shm" });

	// the window system and the sound server: only their sockets
	const bool x11 = p.desktop && p.x11;
	if (x11) add({ "--ro-bind-try", "/tmp/.X11-unix", "/tmp/.X11-unix" });
	const char *xauth = getenv("XAUTHORITY");
	const char *real_home = getenv("HOME");
	const std::string xa = xauth && *xauth ? xauth : (real_home ? std::string(real_home) + "/.Xauthority" : std::string());
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (p.desktop && rt && *rt) {
		std::string r = rt;
		while (r.size() > 1 && r.back() == '/') r.pop_back();   // WSLg's ends in one
		add({ "--dir", r, "--chmod", "0700", r });
		const char *wl = getenv("WAYLAND_DISPLAY");
		const std::string w = wl && *wl ? (wl[0] == '/' ? std::string(wl) : r + "/" + wl) : r + "/wayland-0";
		if (p.wayland) add({ "--bind-try", w, w });
		add({ "--bind-try", r + "/pulse/native", r + "/pulse/native",
			"--bind-try", r + "/pipewire-0", r + "/pipewire-0" });
	}
	// a sound server named by PULSE_SERVER, as WSLg names its own (unix:/mnt/wslg/PulseServer): its socket
	const char *ps = getenv("PULSE_SERVER");
	if (p.desktop && ps && *ps) {
		std::string s(ps, strcspn(ps, " "));
		if (s.rfind("unix:", 0) == 0) s.erase(0, 5);
		if (!s.empty() && s[0] == '/') add({ "--bind-try", s, s });
	}

	for (const auto &f : p.system) add({ "--bind", f.first, f.second });
	// a home of its own, then the user's files the program needs (after it: they may lie below the real home)
	if (real_home && *real_home && !p.home.empty()) add({ "--bind", p.home, real_home });
	struct stat st;
	if (x11 && !xa.empty() && stat(xa.c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) add({ "--ro-bind", xa, xa });
	for (const std::string &f : p.ro) add({ "--ro-bind", f, f });
	for (const std::string &f : p.rw) add({ "--bind", f, f });

	for (const auto &kv : p.setenv) add({ "--setenv", kv.first, kv.second });
	if (!p.chdir.empty()) add({ "--chdir", p.chdir });
	return a;
}

} // namespace spooky_sandbox

#endif
