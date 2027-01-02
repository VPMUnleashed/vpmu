// license:BSD-3-Clause

// Linux: the shared memory a killed VPX left. A block (spooky_frames.h, proc_sound_ring.h) is unlinked by the library that
// made it, which a library whose process was killed cannot do, so its blocks stay in /dev/shm until the next boot. Their
// names say which process made them: once a run, before the first block is made, those whose process is gone are removed.
// A process's number says nothing by itself: a VPX in a container or a flatpak that shares /dev/shm has numbers of its
// own. So the name has the PID namespace too, and a block of another one, or of a version whose names lack it, is left.
#ifndef INC_SHM_LEFTOVERS
#define INC_SHM_LEFTOVERS
#ifdef __linux__

#include <dirent.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace shm_leftovers {

// this process's PID namespace; 0: the system does not say
inline unsigned long numbers()
{
	struct stat st;
	return stat("/proc/self/ns/pid", &st) == 0 ? static_cast<unsigned long>(st.st_ino) : 0;
}

// what a block's name has between what it is and its count: <namespace>_<pid>
inline std::string mine() { return std::to_string(numbers()) + "_" + std::to_string(getpid()); }

// the process of this namespace that a block's name carries; 0: none, or it is not one of VPMU's
inline long maker(const char *name, const std::string &here)
{
	for (const char *ours : { "vpmu_fast_frames_", "spooky_frames_", "proc_frames_", "proc_sound_" }) {
		const std::string start = ours + here + "_";
		if (strncmp(name, start.c_str(), start.size()) != 0) continue;
		char *end = nullptr;
		const long pid = strtol(name + start.size(), &end, 10);
		if (pid <= 0 || *end != '_' || !end[1] || end[1 + strspn(end + 1, "0123456789")]) return 0;
		return pid;
	}
	return 0;
}

inline void clear()
{
	static const bool once = [] {
		const unsigned long ns = numbers();
		if (!ns) return false;
		std::vector<std::string> left;
		if (DIR *d = opendir("/dev/shm")) {
			while (const dirent *e = readdir(d)) {
				const long pid = maker(e->d_name, std::to_string(ns));
				if (pid && kill(pid_t(pid), 0) != 0 && errno == ESRCH) left.push_back(e->d_name);
			}
			closedir(d);
		}
		for (const std::string &name : left) shm_unlink(("/" + name).c_str());   // another user's stays: not ours to remove
		return true;
	}();
	(void)once;
}

} // namespace shm_leftovers

#elif !defined(_WIN32)

#include <unistd.h>
#include <string>
namespace shm_leftovers {
inline std::string mine() { return std::to_string(getpid()); }
inline void clear() {}
}

#endif
#endif
