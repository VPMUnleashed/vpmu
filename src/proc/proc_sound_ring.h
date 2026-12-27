// license:BSD-3-Clause

// VPMU's P-ROC subsystem - a game program's sound for PinMAME's (Windows): one block of shared memory that VPMU
// makes (game_setup::sound) and names to the game's processes in VPMU_PROC_SOUND. It holds a ring of 44.1 kHz
// stereo 16-bit frames: the ELF host's /dev/dsp writes the program's mix into it, and VPMU reads it from PinMAME's
// sound thread (game::sound), so the game plays through PinMAME's sound (VPX's device and volume), not through this
// computer's default sound out. One process writes: the first to open /dev/dsp takes the ring (writer).

#ifndef INC_PROC_SOUND_RING
#define INC_PROC_SOUND_RING

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace vpmu_proc_sound {

constexpr uint32_t k_magic = 0x444e5356;   // "VSND"
constexpr uint32_t k_rate = 44100;
constexpr uint32_t k_frames = 1u << 16;     // the ring: about 1.5 s, far more than a writer keeps queued

struct header {
	std::atomic<uint32_t> magic;
	uint32_t frames;                 // the ring's size in frames, a power of two
	std::atomic<uint64_t> written;   // frames written, ever (the writer's)
	std::atomic<uint64_t> read;      // frames read, ever (VPMU's)
	std::atomic<uint32_t> writer;    // the writing process's id; 0: none
	uint32_t pad;
	// then frames * 2 int16_t: left, right
};
static_assert(sizeof(header) == 32, "proc_sound header");

class ring {
public:
	ring() = default;
	ring(const ring &) = delete;
	ring &operator=(const ring &) = delete;
	~ring() { close(); }

	bool create(const std::string &name)
	{
		close();
		const size_t size = sizeof(header) + size_t(k_frames) * 4;
		m_map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(size), name.c_str());
		if (!m_map) return false;
		if (!view(size)) return false;
		memset(m_view, 0, size);
		m_h->frames = k_frames;
		m_h->magic.store(k_magic, std::memory_order_release);
		return true;
	}

	bool open(const std::string &name)
	{
		close();
		m_map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
		if (!m_map || !view(0)) { close(); return false; }
		if (m_h->magic.load(std::memory_order_acquire) != k_magic || m_h->frames != k_frames) { close(); return false; }
		return true;
	}

	void close()
	{
		if (m_view) UnmapViewOfFile(m_view);
		if (m_map) CloseHandle(m_map);
		m_view = nullptr;
		m_map = nullptr;
		m_h = nullptr;
	}

	bool is_open() const { return m_h != nullptr; }

	// the writer's: take the ring for this process (false: another one writes), give it back. One that ended
	// without giving it back (a crash) does not keep it: the game that starts again after it plays into the ring
	bool claim()
	{
		if (!m_h) return false;
		const uint32_t me = GetCurrentProcessId();
		uint32_t was = 0;
		if (m_h->writer.compare_exchange_strong(was, me) || was == me) return true;
		HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, was);
		const bool ended = h ? WaitForSingleObject(h, 0) == WAIT_OBJECT_0 : GetLastError() == ERROR_INVALID_PARAMETER;
		if (h) CloseHandle(h);
		return ended && m_h->writer.compare_exchange_strong(was, me);
	}
	void release()
	{
		uint32_t me = GetCurrentProcessId();
		if (m_h) m_h->writer.compare_exchange_strong(me, 0);
	}

	// frames VPMU has read, ever
	uint64_t read_count() const { return m_h ? m_h->read.load(std::memory_order_acquire) : 0; }
	// frames written and not read yet
	uint64_t queued() const { return m_h ? m_h->written.load(std::memory_order_acquire) - m_h->read.load(std::memory_order_acquire) : 0; }

	// the writer's: up to n frames (interleaved left, right), at most what fits; the frames written
	size_t write(const int16_t *lr, size_t n)
	{
		if (!m_h) return 0;
		const uint64_t w = m_h->written.load(std::memory_order_relaxed);
		const uint64_t r = m_h->read.load(std::memory_order_acquire);
		n = std::min<size_t>(n, size_t(k_frames - (w - r)));
		int16_t *d = data();
		for (size_t i = 0; i < n; i++) {
			const size_t at = size_t((w + i) & (k_frames - 1)) * 2;
			d[at] = lr[2 * i];
			d[at + 1] = lr[2 * i + 1];
		}
		m_h->written.store(w + n, std::memory_order_release);
		return n;
	}

	// VPMU's: up to n frames into left and right; the rest of them silence. The frames that were there
	size_t read(int16_t *left, int16_t *right, size_t n)
	{
		if (!m_h) return 0;
		const uint64_t r = m_h->read.load(std::memory_order_relaxed);
		const uint64_t w = m_h->written.load(std::memory_order_acquire);
		const size_t k = std::min<size_t>(n, size_t(w - r));
		const int16_t *d = data();
		for (size_t i = 0; i < k; i++) {
			const size_t at = size_t((r + i) & (k_frames - 1)) * 2;
			left[i] = d[at];
			right[i] = d[at + 1];
		}
		if (k < n) {
			memset(left + k, 0, (n - k) * sizeof(int16_t));
			memset(right + k, 0, (n - k) * sizeof(int16_t));
		}
		m_h->read.store(r + k, std::memory_order_release);
		return k;
	}

private:
	bool view(size_t size)
	{
		m_view = MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, size);
		m_h = static_cast<header *>(m_view);
		return m_view != nullptr;
	}
	int16_t *data() const { return reinterpret_cast<int16_t *>(reinterpret_cast<uint8_t *>(m_view) + sizeof(header)); }

	HANDLE m_map = nullptr;
	void *m_view = nullptr;
	header *m_h = nullptr;
};

} // namespace vpmu_proc_sound

#endif // _WIN32
#endif
