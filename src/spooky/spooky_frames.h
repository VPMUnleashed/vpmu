// license:BSD-3-Clause

// PinMAME Spooky subsystem - the game's picture, from its process to PinMAME's screen.
//
// A Spooky game draws its LCD in a window of its own. The host (spooky_host, inside the game's process) takes
// each frame at the game's buffer swap and puts it in a block of shared memory that the library made and
// named (SPOOKY_HOST_FRAMES); the driver draws the newest one on PinMAME's screen, which goes to a table's
// displays as any PinMAME screen does. No screen capture: nothing outside the game's process is read.
//
// The block: a header, then two slots of slot_bytes each. The writer fills the slot that is not the newest,
// bracketing it with its sequence number (odd while it writes, even after), then names it the newest. The
// reader copies the newest slot and keeps the copy only if the slot's number was even and unchanged across
// it. At one frame in two slots, a reader has a whole frame's time before its slot is written again; a
// frame torn even so is dropped, and the screen keeps the one before.
//
// A frame is 32-bit pixels, B G R x in memory (0xxxRRGGBB as a little-endian word, PinMAME's own 32-bit
// colour), rows from the bottom when kBottomUp is set (as OpenGL reads them).
//
// Header-only, for the library and the host alike: Windows file mappings, POSIX shared memory elsewhere.

#ifndef INC_SPOOKY_FRAMES
#define INC_SPOOKY_FRAMES

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../vpmu_common/vpmu_block.h"
#else
#include "shm_leftovers.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace spooky_frames {

constexpr uint32_t kMagic = 0x52465053u;   // "SPFR"
constexpr uint32_t kVersion = 1;
constexpr uint32_t kBottomUp = 1;

struct Slot {
	std::atomic<uint32_t> seq;   // odd while the writer fills the slot
	uint32_t width, height;      // pixels
	uint32_t stride;             // bytes from one row to the next
	uint32_t flags;              // kBottomUp
	uint32_t pad[3];
};

struct Header {
	uint32_t magic, version;
	uint32_t slot_bytes;         // each slot's room for pixels
	uint32_t pad0;
	std::atomic<uint32_t> newest;   // the slot last filled, 0 or 1
	std::atomic<uint32_t> frames;   // frames written so far: a reader's "is there a new one"
	uint32_t pad1[2];
	Slot slot[2];
};
static_assert(std::atomic<uint32_t>::is_always_lock_free, "the block's counters must work across processes");

inline size_t data_offset() { return (sizeof(Header) + 63) & ~size_t(63); }
inline size_t block_size(uint32_t slot_bytes) { return data_offset() + 2 * size_t(slot_bytes); }
inline uint8_t *slot_data(Header *h, int i) { return reinterpret_cast<uint8_t *>(h) + data_offset() + size_t(i) * h->slot_bytes; }

// the block's name as the OS takes it, from the name the library hands the host
#ifdef _WIN32
inline std::wstring os_name(const std::string &name) { return L"Local\\" + std::wstring(name.begin(), name.end()); }
#else
inline std::string os_name(const std::string &name) { return "/" + name; }
#endif

// The block, mapped: made by the library (create), opened by the host (open)
class Mapping {
public:
	Mapping() = default;
	Mapping(const Mapping &) = delete;
	Mapping &operator=(const Mapping &) = delete;
	~Mapping() { close(); }

	Header *header() const { return m_header; }

	// access: on Windows a game's place for it when the game runs in a container (vpmu_block.h), else null
	bool create(const std::string &name, uint32_t slot_bytes, void *access = nullptr) {
		close();
		const size_t size = block_size(slot_bytes);
#ifdef _WIN32
		m_handle = vpmu_container::make_block(access, name, size);
		if (!m_handle) return false;
		void *p = MapViewOfFile(m_handle, FILE_MAP_ALL_ACCESS, 0, 0, size);
#else
		(void)access;
		shm_leftovers::clear();
		m_name = os_name(name);
		m_owner = true;
		const int fd = shm_open(m_name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
		if (fd < 0) return false;
		void *p = ftruncate(fd, off_t(size)) == 0 ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
		::close(fd);
		if (p == MAP_FAILED) p = nullptr;
#endif
		if (!p) { close(); return false; }
		m_size = size;
		m_header = static_cast<Header *>(p);
		memset(p, 0, data_offset());
		m_header->slot_bytes = slot_bytes;
		m_header->version = kVersion;
		std::atomic_thread_fence(std::memory_order_release);
		m_header->magic = kMagic;
		return true;
	}

	bool open(const std::string &name) {
		close();
#ifdef _WIN32
		m_handle = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, os_name(name).c_str());
		if (!m_handle) return false;
		void *p = MapViewOfFile(m_handle, FILE_MAP_ALL_ACCESS, 0, 0, 0);
		if (p) {
			MEMORY_BASIC_INFORMATION mi {};
			VirtualQuery(p, &mi, sizeof mi);
			m_size = mi.RegionSize;
		}
#else
		const int fd = shm_open(os_name(name).c_str(), O_RDWR, 0600);
		if (fd < 0) return false;
		const off_t end = lseek(fd, 0, SEEK_END);
		void *p = end > 0 ? mmap(nullptr, size_t(end), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
		::close(fd);
		if (p == MAP_FAILED) p = nullptr;
		else m_size = size_t(end);
#endif
		if (!p) { close(); return false; }
		m_header = static_cast<Header *>(p);
		if (m_size < data_offset() || m_header->magic != kMagic || m_header->version != kVersion
			|| m_size < block_size(m_header->slot_bytes)) {
			close();
			return false;
		}
		return true;
	}

	void close() {
#ifdef _WIN32
		if (m_header) UnmapViewOfFile(m_header);
		if (m_handle) CloseHandle(m_handle);
		m_handle = nullptr;
#else
		if (m_header) munmap(m_header, m_size);
		if (m_owner && !m_name.empty()) shm_unlink(m_name.c_str());
		m_owner = false;
		m_name.clear();
#endif
		m_header = nullptr;
		m_size = 0;
	}

private:
	Header *m_header = nullptr;
	size_t m_size = 0;
#ifdef _WIN32
	HANDLE m_handle = nullptr;
#else
	std::string m_name;
	bool m_owner = false;
#endif
};

// The writer's side: room for a frame of width x height at stride, or nullptr when it does not fit; then
// commit() once the pixels are in
class Writer {
public:
	explicit Writer(Header *h) : m_h(h) {}
	uint8_t *begin(uint32_t width, uint32_t height, uint32_t stride, uint32_t flags) {
		if (!m_h || uint64_t(stride) * height > m_h->slot_bytes || stride < width * 4) return nullptr;
		m_slot = 1 - int(m_h->newest.load(std::memory_order_acquire) & 1);
		Slot &s = m_h->slot[m_slot];
		s.seq.fetch_add(1, std::memory_order_acq_rel);     // odd: being written
		std::atomic_thread_fence(std::memory_order_release);
		s.width = width;
		s.height = height;
		s.stride = stride;
		s.flags = flags;
		return slot_data(m_h, m_slot);
	}
	void commit() {
		Slot &s = m_h->slot[m_slot];
		std::atomic_thread_fence(std::memory_order_release);
		s.seq.fetch_add(1, std::memory_order_acq_rel);     // even: whole
		m_h->newest.store(uint32_t(m_slot), std::memory_order_release);
		m_h->frames.fetch_add(1, std::memory_order_acq_rel);
	}
private:
	Header *m_h;
	int m_slot = 0;
};

// A writer that ended, perhaps in the middle of a frame, before another one starts: no slot is left half written
inline void writer_gone(Header *h) {
	if (!h) return;
	for (Slot &s : h->slot) if (s.seq.load(std::memory_order_acquire) & 1) s.seq.fetch_add(1, std::memory_order_acq_rel);
}

// The reader's side: the newest frame, scaled (nearest pixel) to dst's width x height, top row first, as
// 32-bit pixels; dst_pitch in pixels. 1: a new frame is in dst; 0: none new since `seen` (dst untouched);
// -1: none yet, or this one was torn (dst may be partly written: the caller keeps its last good frame
// elsewhere if it needs one)
inline int read_newest(Header *h, uint32_t &seen, uint32_t *dst, int dst_pitch, int width, int height) {
	if (!h) return -1;
	const uint32_t frames = h->frames.load(std::memory_order_acquire);
	if (frames == 0) return -1;
	if (frames == seen) return 0;
	const int i = int(h->newest.load(std::memory_order_acquire) & 1);
	Slot &s = h->slot[i];
	const uint32_t seq = s.seq.load(std::memory_order_acquire);
	if (seq & 1) return 0;   // the writer is on it: next time
	std::atomic_thread_fence(std::memory_order_acquire);
	const uint32_t sw = s.width, sh = s.height, stride = s.stride, flags = s.flags;
	if (!sw || !sh || uint64_t(stride) * sh > h->slot_bytes) return -1;
	const uint8_t *src = slot_data(h, i);
	// scaled: each column's source column worked out once a frame, not with a division a pixel
	thread_local std::vector<uint32_t> cols;
	if (sw != uint32_t(width)) {
		cols.resize(size_t(width));
		for (int x = 0; x < width; x++) cols[size_t(x)] = uint32_t(uint64_t(x) * sw / uint32_t(width));
	}
	for (int y = 0; y < height; y++) {
		uint32_t sy = uint32_t(uint64_t(y) * sh / uint32_t(height));
		if (flags & kBottomUp) sy = sh - 1 - sy;
		const uint32_t *row = reinterpret_cast<const uint32_t *>(src + size_t(sy) * stride);
		uint32_t *out = dst + size_t(y) * size_t(dst_pitch);
		if (sw == uint32_t(width)) memcpy(out, row, size_t(width) * 4);
		else for (int x = 0; x < width; x++) out[x] = row[cols[size_t(x)]];
	}
	std::atomic_thread_fence(std::memory_order_acquire);
	if (s.seq.load(std::memory_order_acquire) != seq) return -1;   // written over while read: dropped
	seen = frames;
	return 1;
}

} // namespace spooky_frames

#endif
