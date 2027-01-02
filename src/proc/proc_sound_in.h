// license:BSD-3-Clause

// VPMU - what a game's program plays, as PinMAME's sound takes it: a ring (proc_sound_ring.h) made for it, whose name the
// program is given (proc_sound_out.h fills it), and read at PinMAME's pace. Windows.

#ifndef INC_PROC_SOUND_IN
#define INC_PROC_SOUND_IN

#ifdef _WIN32

#include "proc_sound_ring.h"
#include "../vpmu_common/vpmu_container.h"

#include <cstdio>
#include <mutex>
#include <vector>

namespace vpmu_proc_sound {

class input {
public:
	// a new ring; its name, empty when there is none: the program then plays on this computer's sound out
	std::string make(const char *what)
	{
		static std::atomic<unsigned> made { 0 };
		const std::string name = std::string(what) + "_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(++made);
		std::lock_guard<std::mutex> l(m_mu);
		m_played = m_silent = 0;
		return m_ring.create(name, vpmu_container::game().objects()) ? name : std::string();
	}

	// this many frames, into left and right or added to what is there; false without a ring
	bool read(int16_t *left, int16_t *right, int frames, bool add)
	{
		std::lock_guard<std::mutex> lk(m_mu);
		if (!m_ring.is_open() || frames <= 0) return false;
		const size_t n = size_t(frames);
		int16_t *l = left, *r = right;
		if (add) {
			m_l.resize(n);
			m_r.resize(n);
			l = m_l.data();
			r = m_r.data();
		}
		const size_t got = m_ring.read(l, r, n);
		m_played += got;
		if (m_played) m_silent += n - got;
		for (size_t i = 0; add && i < got; i++) {
			left[i] = int16_t(std::clamp(int(left[i]) + l[i], -32768, 32767));
			right[i] = int16_t(std::clamp(int(right[i]) + r[i], -32768, 32767));
		}
		return true;
	}

	// the ring gone; how it went, in a line, empty when nothing was played
	std::string close()
	{
		std::lock_guard<std::mutex> l(m_mu);
		char line[160] = "";
		if (m_played) snprintf(line, sizeof line, "the game's sound: %.1f s played, %.2f s of silence where it had none ready", double(m_played) / k_rate, double(m_silent) / k_rate);
		m_played = m_silent = 0;
		m_ring.close();
		return line;
	}

private:
	std::mutex m_mu;
	ring m_ring;
	uint64_t m_played = 0, m_silent = 0;     // frames taken; frames asked for that were not there, once it played
	std::vector<int16_t> m_l, m_r;
};

} // namespace vpmu_proc_sound

#endif // _WIN32
#endif
