// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the guest's 32-bit address space. See spike2_memory.h

#include "spike2_memory.h"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
constexpr uint64_t RESERVATION = 1ull << 32;

#if !defined(_WIN32)
// The host's memory page: 4 KiB on x64, 16 KiB on a Raspberry Pi 5's kernel and on Apple silicon, 64 KiB on some ARM64
// kernels. mprotect and mmap take whole host pages, so a guest page (4 KiB) is made accessible with the rest of its
// host page, and a host page goes back only once none of the guest pages in it is mapped (decommit)
size_t host_page()
{
	static const size_t size = [] { const long n = sysconf(_SC_PAGESIZE); return n > 4096 ? size_t(n) : size_t(4096); }();
	return size;
}

// [p, p + bytes) readable and writable, in whole host pages
bool host_rw(uint8_t *p, size_t bytes)
{
	const uintptr_t mask = host_page() - 1, from = uintptr_t(p) & ~mask, to = (uintptr_t(p) + bytes + mask) & ~mask;
	return mprotect(reinterpret_cast<void *>(from), to - from, PROT_READ | PROT_WRITE) == 0;
}

// Whole host pages as the reservation began: zero and inaccessible, their memory back with the host. A new mapping in
// their place gives that everywhere. madvise(MADV_DONTNEED) does only on Linux: on macOS the old bytes stay, and the
// game's C library, which takes new pages for zero, finds them in its heap and aborts
void host_drop(uint8_t *p, size_t bytes)
{
	if (!bytes) return;
	if (mmap(p, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED) return;
	if (host_rw(p, bytes)) std::memset(p, 0, bytes); // refused: zero at least
}
#endif
}

spike2_memory::spike2_memory()
	: m_table(std::make_unique<page_table>())
	, m_flags(PAGES, 0)
{
	m_table->fill(nullptr);
#if defined(_WIN32)
	m_base = static_cast<uint8_t *>(VirtualAlloc(nullptr, RESERVATION, MEM_RESERVE, PAGE_NOACCESS));
#else
	void *p = mmap(nullptr, RESERVATION, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	m_base = p == MAP_FAILED ? nullptr : static_cast<uint8_t *>(p);
#endif
}

spike2_memory::~spike2_memory()
{
	if (!m_base) return;
#if defined(_WIN32)
	VirtualFree(m_base, 0, MEM_RELEASE);
#else
	munmap(m_base, RESERVATION);
#endif
}

bool spike2_memory::commit(uint32_t first_page, uint32_t count, uint8_t prot)
{
	if (!m_base || !count) return count == 0;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	uint8_t *p = m_base + (uint64_t(first_page) << PAGE_BITS);
	const size_t bytes = size_t(count) << PAGE_BITS;
#if defined(_WIN32)
	if (!VirtualAlloc(p, bytes, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
	if (!host_rw(p, bytes)) return false;
#endif
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t page = first_page + i;
		if (m_flags[page] & MAPPED) std::memset(m_base + (uint64_t(page) << PAGE_BITS), 0, PAGE_SIZE);
		else m_mapped_pages++;
		m_flags[page] = MAPPED | prot;
		(*m_table)[page] = m_base + (uint64_t(page) << PAGE_BITS);
	}
	return true;
}

void spike2_memory::decommit(uint32_t first_page, uint32_t count)
{
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
#if !defined(_WIN32)
	uint8_t *drop = nullptr; // host pages to give back, those side by side in one go
	size_t drop_bytes = 0;
#endif
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t page = first_page + i;
		const uint8_t was = m_flags[page];
		if (!(was & MAPPED)) continue;
		uint8_t *p = m_base + (uint64_t(page) << PAGE_BITS);
		m_flags[page] = 0;
		(*m_table)[page] = nullptr;
		m_mapped_pages--;
#if defined(_WIN32)
		VirtualFree(p, PAGE_SIZE, MEM_DECOMMIT);
#else
		// its host page goes back (zero, inaccessible) once no guest page in it is mapped: on x64 that is this page
		// alone. Until then the page is zeroed here, as a page mapped again expects (a lazy page not filled is zero)
		const uint32_t per = uint32_t(host_page() >> PAGE_BITS), first = page & ~(per - 1);
		bool in_use = false;
		for (uint32_t j = first; j < first + per && !in_use; j++) in_use = (m_flags[j] & MAPPED) != 0;
		if (!in_use) {
			uint8_t *h = m_base + (uint64_t(first) << PAGE_BITS);
			if (h != drop + drop_bytes) {
				host_drop(drop, drop_bytes);
				drop = h;
				drop_bytes = 0;
			}
			drop_bytes += host_page();
		} else if (!(was & LAZY)) std::memset(p, 0, PAGE_SIZE);
#endif
	}
#if !defined(_WIN32)
	host_drop(drop, drop_bytes);
#endif
}

bool spike2_memory::fill(uint32_t first_page, uint32_t last_page)
{
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	// only the pages touched: the game reads one page of each asset's header at boot, and the
	// host's own read-ahead brings the neighbours of a page from disk anyway
	for (uint32_t p = first_page; p <= last_page; ) {
		if (!(m_flags[p] & LAZY)) { p++; continue; }
		uint32_t q = p;
		while (q <= last_page && (m_flags[q] & LAZY)) q++;
		uint8_t *dst = m_base + (uint64_t(p) << PAGE_BITS);
#if defined(_WIN32)
		if (!VirtualAlloc(dst, size_t(q - p) << PAGE_BITS, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
		if (!host_rw(dst, size_t(q - p) << PAGE_BITS)) return false;
#endif
		for (uint32_t i = p; i < q; i++) {
			uint8_t *page = m_base + (uint64_t(i) << PAGE_BITS);
			if (m_lazy_len[i]) std::memcpy(page, m_lazy_src[i], m_lazy_len[i]);
			m_lazy_read += m_lazy_len[i];
			m_flags[i] &= uint8_t(~LAZY);
			(*m_table)[i] = page;
		}
		p = q;
	}
	return true;
}

bool spike2_memory::range_free(uint32_t first_page, uint32_t count) const
{
	for (uint32_t i = 0; i < count; i++)
		if (m_flags[first_page + i] & MAPPED) return false;
	return true;
}

uint8_t *spike2_memory::host(uint32_t addr, uint32_t len, bool for_write)
{
	(void)for_write;
	if (!m_base) return nullptr;
	if (uint64_t(addr) + len > RESERVATION) return nullptr;
	if (len == 0) len = 1;
	const uint32_t first = addr >> PAGE_BITS, last = uint32_t((uint64_t(addr) + len - 1) >> PAGE_BITS);
	bool lazy = false, mirrored = false;
	for (uint32_t p = first; p <= last; p++) {
		if (!(m_flags[p] & MAPPED)) return nullptr;
		if (m_flags[p] & LAZY) lazy = true;
		if (m_flags[p] & MIRROR) mirrored = true;
	}
	if (lazy && !fill(first, last)) return nullptr;
	if (mirrored) return first == last ? (*m_table)[first] + (addr & (PAGE_SIZE - 1)) : nullptr;
	return m_base + addr;
}

// A copy over pages, for a range host() cannot give as one pointer
template <typename F> static bool by_page(uint32_t addr, uint32_t len, F copy)
{
	for (uint32_t done = 0; done < len; ) {
		const uint32_t at = addr + done, n = (std::min)(len - done, spike2_memory::PAGE_SIZE - (at & (spike2_memory::PAGE_SIZE - 1)));
		if (!copy(at, done, n)) return false;
		done += n;
	}
	return true;
}

bool spike2_memory::read(uint32_t addr, void *dst, uint32_t len)
{
	const uint8_t *p = host(addr, len, false);
	if (p) { std::memcpy(dst, p, len); return true; }
	if ((addr & (PAGE_SIZE - 1)) + len <= PAGE_SIZE) return false;
	return by_page(addr, len, [&](uint32_t at, uint32_t done, uint32_t n) {
		const uint8_t *q = host(at, n, false);
		if (q) std::memcpy(static_cast<uint8_t *>(dst) + done, q, n);
		return q != nullptr;
	});
}

bool spike2_memory::read_shared(uint32_t addr, void *dst, uint32_t len)
{
	if (!m_base || uint64_t(addr) + len > RESERVATION) return false;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	return by_page(addr, len, [&](uint32_t at, uint32_t done, uint32_t n) {
		const uint32_t p = at >> PAGE_BITS, off = at & (PAGE_SIZE - 1);
		const uint8_t f = m_flags[p];
		if (!(f & MAPPED)) return false;
		uint8_t *out = static_cast<uint8_t *>(dst) + done;
		if (const uint8_t *page = (*m_table)[p]) { std::memcpy(out, page + off, n); return true; }
		if (!(f & LAZY)) return false;
		// a lazy page not touched yet: its file's bytes, zero past them; nothing is filled
		const uint32_t have = m_lazy_len[p] > off ? (std::min)(n, uint32_t(m_lazy_len[p] - off)) : 0;
		if (have) std::memcpy(out, m_lazy_src[p] + off, have);
		std::memset(out + have, 0, n - have);
		return true;
	});
}

bool spike2_memory::write(uint32_t addr, const void *src, uint32_t len)
{
	uint8_t *p = host(addr, len);
	if (p) { std::memcpy(p, src, len); return true; }
	if ((addr & (PAGE_SIZE - 1)) + len <= PAGE_SIZE) return false;
	return by_page(addr, len, [&](uint32_t at, uint32_t done, uint32_t n) {
		uint8_t *q = host(at, n);
		if (q) std::memcpy(q, static_cast<const uint8_t *>(src) + done, n);
		return q != nullptr;
	});
}

bool spike2_memory::read_string(uint32_t addr, std::string &out, size_t limit)
{
	out.clear();
	for (size_t i = 0; i < limit; i++) {
		const uint8_t *p = host(uint32_t(addr + i), 1, false);
		if (!p) return false;
		const char c = char(*p);
		if (!c) return true;
		out.push_back(c);
	}
	return true;
}

void spike2_memory::set_brk_base(uint32_t base)
{
	m_brk_base = m_brk = (base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}

uint32_t spike2_memory::brk(uint32_t request)
{
	if (request == 0 || request < m_brk_base || request > MMAP_TOP) return m_brk;
	const uint32_t old_end = m_brk, new_end = (request + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
	if (new_end > old_end) {
		const uint32_t first = old_end >> PAGE_BITS, count = (new_end - old_end) >> PAGE_BITS;
		if (!range_free(first, count) || !commit(first, count, PROT_READ | PROT_WRITE)) return m_brk;
	} else if (new_end < old_end) {
		decommit(new_end >> PAGE_BITS, (old_end - new_end) >> PAGE_BITS);
		if (m_on_change) m_on_change(new_end, old_end - new_end);
	}
	m_brk = new_end;
	return request;
}

// Where `count` pages go: at addr, or, with addr 0, the address of the highest free run of them
// between the floor and the top; below MMAP_FLOOR only when nothing above it is free, and never
// closer than BRK_GAP to the brk heap. 0 when there is no room
uint32_t spike2_memory::place(uint32_t addr, uint32_t count)
{
	if (addr) {
		if (addr & (PAGE_SIZE - 1)) return 0;
		if (uint64_t(addr) + (uint64_t(count) << PAGE_BITS) > RESERVATION) return 0;
		return addr;
	}
	const uint32_t floors[2] = { MMAP_FLOOR >> PAGE_BITS, (std::min)(MMAP_FLOOR, m_brk + BRK_GAP) >> PAGE_BITS };
	for (const uint32_t floor : floors) {
		uint32_t end = MMAP_TOP >> PAGE_BITS; // one past the candidate run
		while (end >= floor + count) {
			uint32_t start = end - count, clash = 0;
			bool free = true;
			for (uint32_t p = end; p-- > start; )
				if (m_flags[p] & MAPPED) { free = false; clash = p; break; }
			if (free) return start << PAGE_BITS;
			end = clash; // the run must end below the mapped page
		}
	}
	return 0;
}

uint32_t spike2_memory::map(uint32_t addr, uint32_t length, uint8_t prot)
{
	if (!length) return 0;
	const uint32_t count = uint32_t((uint64_t(length) + PAGE_SIZE - 1) >> PAGE_BITS);
	const uint32_t where = place(addr, count);
	if (!where) return 0;
	if (addr && m_on_change) m_on_change(addr, count << PAGE_BITS);
	return commit(where >> PAGE_BITS, count, prot) ? where : 0;
}

uint32_t spike2_memory::map_lazy(uint32_t addr, uint32_t length, uint8_t prot, const uint8_t *data, size_t size)
{
	if (!length || (prot & PROT_WRITE)) return 0;
	const uint32_t count = uint32_t((uint64_t(length) + PAGE_SIZE - 1) >> PAGE_BITS);
	const uint32_t where = place(addr, count);
	if (!where) return 0;
	if (addr) {
		decommit(where >> PAGE_BITS, count); // what was there goes
		if (m_on_change) m_on_change(addr, count << PAGE_BITS);
	}
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	if (m_lazy_src.empty()) {
		m_lazy_src.assign(PAGES, nullptr);
		m_lazy_len.assign(PAGES, 0);
	}
	const uint32_t first = where >> PAGE_BITS;
	for (uint32_t i = 0; i < count; i++) {
		const uint64_t at = uint64_t(i) << PAGE_BITS;
		m_lazy_src[first + i] = at < size ? data + at : nullptr;
		m_lazy_len[first + i] = uint16_t(at < size ? (std::min<uint64_t>)(PAGE_SIZE, size - at) : 0);
		m_flags[first + i] = MAPPED | LAZY | prot;
		(*m_table)[first + i] = nullptr;
	}
	m_mapped_pages += count;
	return where;
}

void spike2_memory::unmap(uint32_t addr, uint32_t length)
{
	if (!length || (addr & (PAGE_SIZE - 1))) return;
	const uint32_t count = uint32_t((uint64_t(length) + PAGE_SIZE - 1) >> PAGE_BITS);
	if (uint64_t(addr >> PAGE_BITS) + count > PAGES) return;
	decommit(addr >> PAGE_BITS, count);
	if (m_on_change) m_on_change(addr, count << PAGE_BITS);
}

bool spike2_memory::mirror(uint32_t addr, uint32_t length, uint32_t source)
{
	if ((addr | source) & (PAGE_SIZE - 1)) return false;
	const uint32_t count = uint32_t((uint64_t(length) + PAGE_SIZE - 1) >> PAGE_BITS), first = addr >> PAGE_BITS, from = source >> PAGE_BITS;
	if (uint64_t(first) + count > PAGES || uint64_t(from) + count > PAGES) return false;
	for (uint32_t i = 0; i < count; i++)
		if (!(m_flags[first + i] & MAPPED) || (m_flags[from + i] & (MAPPED | LAZY)) != MAPPED) return false;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	for (uint32_t i = 0; i < count; i++) {
		(*m_table)[first + i] = (*m_table)[from + i];
		m_flags[first + i] |= MIRROR;
	}
	if (m_on_change) m_on_change(addr, count << PAGE_BITS);
	return true;
}

bool spike2_memory::protect(uint32_t addr, uint32_t length, uint8_t prot)
{
	const uint32_t count = uint32_t((uint64_t(length) + PAGE_SIZE - 1) >> PAGE_BITS);
	if (uint64_t(addr >> PAGE_BITS) + count > PAGES) return false;
	const uint32_t first = addr >> PAGE_BITS;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	for (uint32_t i = 0; i < count; i++) {
		uint8_t &f = m_flags[first + i];
		if (!(f & MAPPED)) return false;
		// a lazy page made writable is copied in first: writes go to the page, not the file
		if ((f & LAZY) && (prot & PROT_WRITE) && !fill(first + i, first + i)) return false;
		f = uint8_t(MAPPED | (f & (LAZY | MIRROR)) | prot);
	}
	return true;
}
