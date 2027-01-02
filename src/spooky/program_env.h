// license:BSD-3-Clause

// Linux: what a launcher sets for VPX alone, and a game's own program must not be given. All that VPX starts has VPX's
// environment.
#pragma once
#ifndef _WIN32

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace program_env {

// GLIBC_TUNABLES without glibc.rtld.optional_static_tls: the C library takes that room out of the stack of every thread, and
// a thread made with a small stack then does not start. Unity's sound makes such threads: it has no sound device at all
// then, not even its silent one, and Evil Dead stops while it loads. A program that is not Unity's has no use for the room
// either: it is for a graphics driver loaded late into VPX. What else the variable says stays
inline void drop_static_tls(std::vector<std::string> &env)
{
	static const char name[] = "GLIBC_TUNABLES=", room[] = "glibc.rtld.optional_static_tls=";
	for (size_t i = 0; i < env.size(); i++) {
		if (env[i].rfind(name, 0) != 0) continue;
		std::string kept;
		bool dropped = false;
		for (size_t at = strlen(name); at <= env[i].size();) {
			size_t end = env[i].find(':', at);
			if (end == std::string::npos) end = env[i].size();
			const std::string one = env[i].substr(at, end - at);
			if (one.rfind(room, 0) == 0) dropped = true;
			else if (!one.empty()) kept += (kept.empty() ? "" : ":") + one;
			at = end + 1;
		}
		if (!dropped) continue;
		if (kept.empty()) env.erase(env.begin() + std::ptrdiff_t(i--));
		else env[i] = name + kept;
	}
}

} // namespace program_env

#endif
