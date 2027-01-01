// license:BSD-3-Clause

// VPMU's FAST subsystem on Linux: the process of a game made with Godot (see fast_linux.h)

#include "fast_linux.h"

#ifdef __linux__

#include "../spooky/program_env.h"
#include "../spooky/spooky_sandbox.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

extern char **environ;

namespace fast_linux {

namespace fs = std::filesystem;

namespace {

// the folder of this library, where vpmu_fast_gd.so, libspooky_host.so and godot/ are: whole, as the sandbox binds it
std::string library_folder()
{
	Dl_info di {};
	if (!dladdr(reinterpret_cast<void *>(&library_folder), &di) || !di.dli_fname) return std::string();
	std::error_code ec;
	const fs::path whole = fs::canonical(di.dli_fname, ec);
	return (ec ? fs::absolute(di.dli_fname, ec) : whole).parent_path().string();
}

bool make_dirs(const std::string &folder)
{
	std::error_code ec;
	fs::create_directories(folder, ec);
	return fs::is_directory(folder, ec);
}

// a file written whole, unless it already holds just that
bool write_file(const std::string &path, const std::string &text)
{
	{
		std::ifstream in(path, std::ios::binary);
		if (in && std::string(std::istreambuf_iterator<char>(in), {}) == text) return true;
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(text.data(), std::streamsize(text.size()));
	out.close();
	return bool(out);
}

// this process's environment with ours set over it, and no other setting of ours in it but SPOOKY_HOST_WINDOW (show: the
// game's window stays in sight)
std::vector<std::string> environment(const std::vector<std::pair<std::string, std::string>> &set)
{
	std::vector<std::string> out;
	for (char **e = environ; e && *e; e++) {
		const std::string line = *e, name = line.substr(0, line.find('='));
		bool ours = name.rfind("VPMU_FAST_", 0) == 0 || (name.rfind("SPOOKY_HOST_", 0) == 0 && name != "SPOOKY_HOST_WINDOW");
		for (const auto &kv : set) ours = ours || kv.first == name;
		if (!ours) out.push_back(line);
	}
	for (const auto &kv : set)
		if (!kv.second.empty()) out.push_back(kv.first + "=" + kv.second);
	program_env::drop_static_tls(out);
	return out;
}

std::vector<char *> pointers(const std::vector<std::string> &strings)
{
	std::vector<char *> p;
	for (const std::string &s : strings) p.push_back(const_cast<char *>(s.c_str()));
	p.push_back(nullptr);
	return p;
}

} // namespace

// the settings the game starts with before its first boot (fast_public.h's first), in the engine's folder of the
// game's files (user://, below XDG_DATA_HOME). True: written; nothing when the game has run, or has none
static bool first_settings(const std::string &first, const std::string &state, std::string &name)
{
	const size_t eq = first.find('='), slash = first.find('/');
	if (eq == std::string::npos || slash == std::string::npos || slash > eq) return false;
	const std::string folder = state + "/godot/app_userdata/" + first.substr(0, slash);
	std::error_code ec;
	if (fs::exists(folder, ec)) return false;   // they are the player's
	name = first.substr(slash + 1, eq - slash - 1);
	return make_dirs(folder) && write_file(folder + "/" + name, first.substr(eq + 1));
}

bool game::is_file(const std::string &path)
{
	struct stat st;
	return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool game::start(const setup &s, std::string &error)
{
	m_setup = s;
	m_screen = godot_screen::choice();
	if (!s.frames.empty() && !godot_screen::choose(m_screen, error)) { stop(); return false; }
	return start(error);
}

bool game::start_in_window(std::string &reason)
{
	if (!m_pid || !ended() || !godot_screen::in_window_now(m_screen, WIFSIGNALED(m_status) || WEXITSTATUS(m_status) != 0, reason)) return false;
	m_log("%s: it starts once more, in a window", reason.c_str());
	return start(reason);
}

bool game::start(std::string &error)
{
	const setup &s = m_setup;
	stop();
	const std::string lib = library_folder(), engine = godot_screen::engine(lib, s.version, error);
	const std::string extension = lib + "/vpmu_fast_gd.so", shim = lib + "/libspooky_host.so";
	if (engine.empty()) return false;
	for (const std::string &needed : { extension, shim })
		if (!is_file(needed)) { error = needed.substr(lib.size() + 1) + " is not beside the library"; return false; }
	const bool sandboxed = spooky_sandbox::wanted();
	const std::string bwrap = sandboxed ? spooky_sandbox::find_on_path("bwrap") : std::string();
	if (sandboxed && bwrap.empty()) { error = "install bubblewrap: the game runs only inside it, and its program (bwrap) is not on the PATH"; return false; }
	// Godot reads an override.cfg beside the pack it opens and beside itself over the game's own settings
	for (const std::string &beside : { s.pack, engine }) {
		const std::string dir = beside.substr(0, beside.find_last_of('/') + 1);
		if (is_file(dir + "override.cfg")) m_log("note: %s holds override.cfg, which Godot reads over the game's own settings", dir.c_str());
	}

	// the folder the engine starts in: the extension, named in .godot/extension_list.cfg, and nothing else
	const std::string work = s.state + "/vpmu", folder = work + "/game", home = work + "/home";
	for (const std::string &d : { folder + "/.godot", work + "/temp", work + "/config", home })
		if (!make_dirs(d)) { error = "the game's state folder cannot be made: " + d; return false; }
	std::error_code ec;
	fs::copy_file(extension, folder + "/vpmu_fast_gd.so", fs::copy_options::overwrite_existing, ec);
	if (ec || !write_file(folder + "/.godot/extension_list.cfg", "res://vpmu_fast.gdextension\n")
		|| !write_file(folder + "/vpmu_fast.gdextension",
			"[configuration]\n\nentry_symbol = \"vpmu_fast_gd_init\"\ncompatibility_minimum = \"4.1\"\n\n"
			"[libraries]\n\nlinux.x86_64 = \"res://vpmu_fast_gd.so\"\n")) {
		error = "the game's folder cannot be written: " + folder;
		return false;
	}
	fs::remove(work + "/vpmu_fast_gd.log", ec);
	std::string made;
	if (first_settings(s.first, s.state, made)) m_log("the game starts with a %s of VPMU's: what it names is on, all else as the game has it", made.c_str());

	// the lifeline: the game holds the read end, and the shim ends the game's process group when ours closes
	int life[2];
	if (pipe2(life, O_CLOEXEC) != 0) { error = "no pipe for the game's lifeline"; return false; }

	// what the engine alone is given: the shim must not load into bubblewrap itself
	std::vector<std::pair<std::string, std::string>> for_engine = {
		{ "LD_PRELOAD", shim },
		{ "SPOOKY_HOST_LOG", work + "/engine_host.log" },
		{ "SPOOKY_HOST_LIFELINE", std::to_string(life[0]) },
	};
	// the extension takes the pictures; without a block for them the window is the only place they are seen
	spooky_sandbox::paths box;
	if (!s.frames.empty()) {
		godot_screen::apply(m_screen, s.width, s.height, for_engine, box);
		m_log("the game draws %s, %dx%d (%s)", m_screen.window ? "in a window out of sight" : "without a window", s.width, s.height, m_screen.why.c_str());
	}
	std::vector<std::pair<std::string, std::string>> set = {
		{ "LD_PRELOAD", std::string() },
		{ "VPMU_FAST_LINKS", s.links },
		{ "VPMU_FAST_TOKEN", s.token },
		{ "VPMU_FAST_GD_LOG", work + "/vpmu_fast_gd.log" },
		{ "VPMU_FAST_FRAMES", s.frames },
		{ "VPMU_FAST_FRAMES_HZ", "60" },   // PinMAME shows 60 a second, and each costs the game's render thread some ms
		// what the game writes (user://) goes below the state folder, as with APPDATA on Windows
		{ "XDG_DATA_HOME", s.state },
		{ "XDG_CONFIG_HOME", work + "/config" },
		{ "XDG_CACHE_HOME", work + "/temp" },
		{ "TMPDIR", work + "/temp" },
	};
	if (const char *read = getenv("VPMU_FAST_READ")) for_engine.push_back({ "VPMU_FAST_READ", read });   // the game's picture (gd/fast_serial_gd.cpp)
	if (!s.frames.empty()) godot_screen::hide_displays(m_screen, set);
	std::vector<std::string> args;
	if (sandboxed) {
		box.ro = { s.pack, lib };
		box.rw = { s.state };
		box.home = home;
		box.chdir = folder;
		box.setenv = for_engine;
		args = spooky_sandbox::args(bwrap, box);
	} else {
		m_log("SPOOKY_SANDBOX=0: the game runs raw, outside bubblewrap");
		set.erase(set.begin());
		set.insert(set.end(), for_engine.begin(), for_engine.end());
	}
	const size_t engine_at = args.size();
	// X11, also on a Wayland desktop (XWayland): Wayland lets no program place its window
	args.push_back(engine);
	for (const std::string &a : godot_screen::arguments(s.width, s.height)) args.push_back(a);
	args.insert(args.end(), { "--path", folder, "--main-pack", s.pack });
	const bool ok = launch(sandboxed ? bwrap : engine, args, engine_at, environment(set), folder, work + "/godot.log", life[0], error);
	close(life[0]);
	if (ok) m_lifeline = life[1];
	else close(life[1]);
	return ok;
}

bool game::launch(const std::string &program, const std::vector<std::string> &args, size_t engine_at, const std::vector<std::string> &env,
	const std::string &folder, const std::string &output, int lifeline, std::string &error)
{
	// the child makes only system calls between fork and exec: all it needs is made here
	const std::vector<char *> argv = pointers(args), envp = pointers(env);
	const int nothing = open("/dev/null", O_RDWR | O_CLOEXEC), file = open(output.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	const int out = file >= 0 ? file : nothing;
	const pid_t pid = fork();
	if (pid == 0) {
		setpgid(0, 0);
		if (nothing >= 0) dup2(nothing, 0);
		if (out >= 0) { dup2(out, 1); dup2(out, 2); }
		fcntl(lifeline, F_SETFD, 0);
		if (chdir(folder.c_str()) != 0) _exit(126);
		execve(program.c_str(), argv.data(), envp.data());
		_exit(127);
	}
	const int why = errno;
	if (file >= 0) close(file);
	if (nothing >= 0) close(nothing);
	if (pid < 0) { error = std::string("the game does not start (") + strerror(why) + ")"; return false; }
	setpgid(pid, pid);   // here too, so that it holds before the group is signalled
	{
		std::lock_guard<std::mutex> lk(m_mu);
		m_pid = pid;
		m_ended = false;
		m_status = 0;
	}
	m_output = output;
	std::string cmd;
	for (size_t i = engine_at; i < args.size(); i++) cmd += " " + args[i];
	m_log("the game runs%s: process %ld,%s", engine_at ? " in bubblewrap" : "", long(pid), cmd.c_str());
	return true;
}

bool game::ended()
{
	std::lock_guard<std::mutex> lk(m_mu);
	if (!m_pid || m_ended) return true;
	int st = 0;
	const pid_t r = waitpid(m_pid, &st, WNOHANG);
	if (r == 0 || (r < 0 && errno != ECHILD)) return false;
	m_ended = true;
	m_status = r > 0 ? st : 0;
	return true;
}

bool game::pause(bool on)
{
	std::lock_guard<std::mutex> lk(m_mu);
	return m_pid && !m_ended && kill(-m_pid, on ? SIGSTOP : SIGCONT) == 0;
}

void game::stop()
{
	const auto ends_in = [this](int ms) {
		for (; !ended() && ms > 0; ms -= 20) usleep(20000);
		return ended();
	};
	if (!ended()) {
		kill(-m_pid, SIGTERM);
		if (!ends_in(3000)) {
			m_log("the game did not close: stopped");
			kill(-m_pid, SIGKILL);
			ends_in(2000);
		}
	}
	// whatever is left of it, the shim ends when the lifeline closes
	if (m_lifeline >= 0) close(m_lifeline);
	m_lifeline = -1;
	std::lock_guard<std::mutex> lk(m_mu);
	m_pid = 0;
	m_ended = false;
}

bool game::alive(std::string &reason)
{
	if (!m_pid) { reason = "not started"; return false; }
	if (!ended()) return true;
	if (WIFSIGNALED(m_status)) reason = "the game's process ended (signal " + std::to_string(WTERMSIG(m_status)) + ")";
	else reason = "the game's process ended (exit code " + std::to_string(WEXITSTATUS(m_status)) + ")";
	// an error end that bubblewrap or the shim explains is told as they do, short enough for the table's display
	if (!WIFSIGNALED(m_status) && WEXITSTATUS(m_status) != 0) {
		const std::string why = godot_screen::why_ended(m_output);
		if (!why.empty()) reason = why;
	}
	return false;
}

} // namespace fast_linux

#endif // __linux__
