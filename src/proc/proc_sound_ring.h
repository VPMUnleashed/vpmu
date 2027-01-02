// license:BSD-3-Clause

// A game program's sound for PinMAME's (Windows and Linux): one block of shared memory that VPMU makes and names to the
// game's process (P-ROC's game_setup::sound in VPMU_PROC_SOUND, and Spooky's and FAST's own). It holds a ring of 44.1 kHz
// stereo 16-bit frames: the program's mix is written into it, by the ELF host's /dev/dsp or by the sound device VPMU
// puts in the program's way (proc_sound_out.h), and VPMU reads it from PinMAME's sound thread, so the game plays
// through PinMAME's sound (VPX's device and volume), not through this computer's default sound out. One process
// writes: the first that opens its sound takes the ring (writer). On Linux the block is POSIX shared memory (shm_open),
// written by the /dev/dsp of a Linux program run natively (src/proc/host/proc_native_linux.cpp), and the writer is known
// by the number VPMU gives its start (VPMU_PROC_SOUND_AS).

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
#include "../vpmu_common/vpmu_block.h"
#elif defined(__linux__)
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdlib>
#endif

#if defined(_WIN32) || defined(__linux__)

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
	std::atomic<uint32_t> writer;    // the writing process's id (Linux: the number VPMU gave its start); 0: none
	std::atomic<uint32_t> volume;    // the volume the writer plays at, in percent, + 1; 0: it has not said
	// then frames * 2 int16_t: left, right
};
static_assert(sizeof(header) == 32, "proc_sound header");

class ring {
public:
	ring() = default;
	ring(const ring &) = delete;
	ring &operator=(const ring &) = delete;
	~ring() { close(); }

	// access: on Windows a game's place for it when the game runs in a container (vpmu_block.h), else null
	bool create(const std::string &name, void *access = nullptr)
	{
		close();
		const size_t size = sizeof(header) + size_t(k_frames) * 4;
#ifdef _WIN32
		m_map = vpmu_container::make_block(access, name, size);
		if (!m_map) return false;
		if (!view(size)) return false;
#else
		(void)access;
		const std::string path = "/" + name;
		const int fd = shm_open(path.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
		if (fd < 0) return false;
		const bool sized = ftruncate(fd, off_t(size)) == 0;
		if (sized) map(fd, size);
		::close(fd);
		if (!m_view) { shm_unlink(path.c_str()); return false; }
		m_unlink = path;
#endif
		memset(m_view, 0, size);
		m_h->frames = k_frames;
		m_h->magic.store(k_magic, std::memory_order_release);
		return true;
	}

	bool open(const std::string &name)
	{
		close();
#ifdef _WIN32
		m_map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
		if (!m_map || !view(0)) { close(); return false; }
#else
		const int fd = shm_open(("/" + name).c_str(), O_RDWR, 0600);
		if (fd < 0) return false;
		const off_t end = lseek(fd, 0, SEEK_END);
		if (end >= off_t(sizeof(header) + size_t(k_frames) * 4)) map(fd, size_t(end));
		::close(fd);
		if (!m_view) return false;
#endif
		if (m_h->magic.load(std::memory_order_acquire) != k_magic || m_h->frames != k_frames) { close(); return false; }
		return true;
	}

	void close()
	{
#ifdef _WIN32
		if (m_view) UnmapViewOfFile(m_view);
		if (m_map) CloseHandle(m_map);
		m_map = nullptr;
#else
		if (m_view) munmap(m_view, m_size);
		if (!m_unlink.empty()) shm_unlink(m_unlink.c_str());
		m_unlink.clear();
		m_size = 0;
#endif
		m_view = nullptr;
		m_h = nullptr;
	}

	bool is_open() const { return m_h != nullptr; }

	// the writer's: take the ring for this process (false: another one writes), give it back. One that ended
	// without giving it back (a crash) does not keep it: the game that starts again after it plays into the ring
	bool claim()
	{
		if (!m_h) return false;
		const uint32_t me = self();
		uint32_t was = 0;
		if (m_h->writer.compare_exchange_strong(was, me) || was == me) return true;
#ifndef _WIN32
		return false;   // VPMU sees its programs end, and frees the ring for them (ended)
#else
		HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, was);
		const bool ended = h ? WaitForSingleObject(h, 0) == WAIT_OBJECT_0 : GetLastError() == ERROR_INVALID_PARAMETER;
		if (h) CloseHandle(h);
		return ended && m_h->writer.compare_exchange_strong(was, me);
#endif
	}
	void release()
	{
		uint32_t me = self();
		if (m_h) m_h->writer.compare_exchange_strong(me, 0);
	}
#ifndef _WIN32
	// VPMU's: the program of that number (VPMU_PROC_SOUND_AS) is gone; the ring is free if it was its writer
	void ended(uint32_t who)
	{
		if (m_h && who) m_h->writer.compare_exchange_strong(who, 0);
	}
#endif

	// the volume the writer plays at, in percent; -1: it has not said
	int volume() const { return m_h ? int(m_h->volume.load(std::memory_order_acquire)) - 1 : -1; }
	void set_volume(int percent) { if (m_h) m_h->volume.store(uint32_t(percent + 1), std::memory_order_release); }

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
#ifdef _WIN32
	static uint32_t self() { return GetCurrentProcessId(); }
	bool view(size_t size)
	{
		m_view = MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, size);
		m_h = static_cast<header *>(m_view);
		return m_view != nullptr;
	}
	HANDLE m_map = nullptr;
#else
	// the number VPMU gave this program's start. Not its process id: each program is in a sandbox of its own, with
	// process ids of its own, so two of them may have the same
	static uint32_t self()
	{
		const char *as = getenv("VPMU_PROC_SOUND_AS");
		const unsigned long n = as ? strtoul(as, nullptr, 10) : 0;
		return n ? uint32_t(n) : uint32_t(getpid());
	}
	void map(int fd, size_t size)
	{
		void *p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) return;
		m_view = p;
		m_size = size;
		m_h = static_cast<header *>(m_view);
	}
	size_t m_size = 0;
	std::string m_unlink;   // the block's name, made here: gone with it
#endif
	int16_t *data() const { return reinterpret_cast<int16_t *>(reinterpret_cast<uint8_t *>(m_view) + sizeof(header)); }

	void *m_view = nullptr;
	header *m_h = nullptr;
};

} // namespace vpmu_proc_sound

#endif // _WIN32 || __linux__
#endif
