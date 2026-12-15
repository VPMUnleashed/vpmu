// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the guest's 64-bit address space. See cgc_a64_memory.h

#include "cgc_a64_memory.h"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
// Address space with nothing behind it until committed; `commit_all` makes it demand-zero memory
// (the page table and flags: only the pages of them the guest's mappings touch become real)
void *reserve(uint64_t bytes, bool commit_all)
{
#if defined(_WIN32)
	return VirtualAlloc(nullptr, bytes, commit_all ? (MEM_RESERVE | MEM_COMMIT) : MEM_RESERVE, commit_all ? PAGE_READWRITE : PAGE_NOACCESS);
#else
	void *p = mmap(nullptr, bytes, commit_all ? (PROT_READ | PROT_WRITE) : PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	return p == MAP_FAILED ? nullptr : p;
#endif
}

void release(void *p, uint64_t bytes)
{
	if (!p) return;
#if defined(_WIN32)
	(void)bytes;
	VirtualFree(p, 0, MEM_RELEASE);
#else
	munmap(p, bytes);
#endif
}

#if !defined(_WIN32)
// The host's memory page, as in cgc_memory.cpp: 4 KiB on x64, 16 KiB on a Raspberry Pi 5's kernel and on Apple
// silicon, 64 KiB on some ARM64 kernels. mprotect and mmap take whole host pages, so a guest page (4 KiB) is made
// accessible with the rest of its host page, and a host page goes back only once none of the guest pages in it is
// mapped (decommit). A lazy page must not be readable before it is filled, so the lazy pages of a host page are
// filled together, as the first of its guest pages needs it: a host page is accessible exactly while a guest page
// in it is mapped and not lazy
size_t host_page()
{
	static const size_t size = [] { const long n = sysconf(_SC_PAGESIZE); return n > 4096 ? size_t(n) : size_t(4096); }();
	return size;
}

// The guest pages of one host page
uint64_t host_run() { return host_page() >> cgc_a64_memory::PAGE_BITS; }

// [p, p + bytes) readable and writable, in whole host pages
bool host_rw(uint8_t *p, size_t bytes)
{
	const uintptr_t mask = host_page() - 1, from = uintptr_t(p) & ~mask, to = (uintptr_t(p) + bytes + mask) & ~mask;
	return mprotect(reinterpret_cast<void *>(from), to - from, PROT_READ | PROT_WRITE) == 0;
}

// Whole host pages as the reservation began: zero and inaccessible, their memory back with the host. A new mapping
// gives that everywhere; madvise(MADV_DONTNEED) does only on Linux: on macOS the old bytes stay
void host_drop(uint8_t *p, size_t bytes)
{
	if (!bytes) return;
	if (mmap(p, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED) return;
	if (host_rw(p, bytes)) std::memset(p, 0, bytes); // refused: zero at least
}
#endif
}

// The host reads guest memory directly too, and a range it reads may be a lazy file mapping not yet
// touched. On Windows such a read faults on
// the uncommitted page; this handler fills the page from its file and lets the read go on
#if defined(_WIN32)
namespace {
cgc_a64_memory *g_lazy_owner = nullptr;
void *g_lazy_handler = nullptr;
}

long cgc_a64_memory::on_host_fault(void *info)
{
	auto *e = static_cast<EXCEPTION_POINTERS *>(info);
	if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !g_lazy_owner) return EXCEPTION_CONTINUE_SEARCH;
	cgc_a64_memory &m = *g_lazy_owner;
	const uint8_t *at = reinterpret_cast<const uint8_t *>(e->ExceptionRecord->ExceptionInformation[1]);
	if (at < m.m_base || at >= m.m_base + SPACE) return EXCEPTION_CONTINUE_SEARCH;
	const uint64_t page = uint64_t(at - m.m_base) >> PAGE_BITS;
	if (!(m.m_flags[page] & LAZY) || !m.fill(page, page)) return EXCEPTION_CONTINUE_SEARCH;
	return EXCEPTION_CONTINUE_EXECUTION;
}

void cgc_a64_memory::install_host_fault_handler() {}
#else
// POSIX: the same, from a SIGSEGV/SIGBUS handler. A JIT block's unaligned access that crosses into a
// lazy page faults there too (the page table holds the first page only). Anything else goes to the
// handler installed before this one - dynarmic's for its own code - else the default action
namespace {
cgc_a64_memory *g_lazy_owner = nullptr;
bool g_lazy_installed = false;
struct sigaction g_prev_segv, g_prev_bus;
}

long cgc_a64_memory::on_host_fault(void *info)
{
	if (!g_lazy_owner) return 0;
	cgc_a64_memory &m = *g_lazy_owner;
	const uint8_t *at = static_cast<const uint8_t *>(static_cast<siginfo_t *>(info)->si_addr);
	if (at < m.m_base || at >= m.m_base + SPACE) return 0;
	const uint64_t page = uint64_t(at - m.m_base) >> PAGE_BITS;
	return (m.m_flags[page] & LAZY) && m.fill(page, page) ? 1 : 0;
}

void cgc_a64_memory::install_host_fault_handler()
{
	if (g_lazy_installed) return;
	g_lazy_installed = true;
	struct sigaction sa;
	std::memset(&sa, 0, sizeof(sa));
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
	sigemptyset(&sa.sa_mask);
	sa.sa_sigaction = [](int sig, siginfo_t *info, void *ctx) {
		if (on_host_fault(info)) return;
		struct sigaction &prev = sig == SIGSEGV ? g_prev_segv : g_prev_bus;
		if (prev.sa_flags & SA_SIGINFO) { if (prev.sa_sigaction) { prev.sa_sigaction(sig, info, ctx); return; } }
		else if (prev.sa_handler == SIG_IGN) return;
		else if (prev.sa_handler != SIG_DFL) { prev.sa_handler(sig); return; }
		signal(sig, SIG_DFL); // the access faults again, with the default action
	};
	sigaction(SIGSEGV, &sa, &g_prev_segv);
	sigaction(SIGBUS, &sa, &g_prev_bus);
}
#endif

cgc_a64_memory::cgc_a64_memory()
{
	m_base = static_cast<uint8_t *>(reserve(SPACE, false));
	m_table = static_cast<uint8_t **>(reserve(PAGES * sizeof(uint8_t *), true));
	m_flags = static_cast<uint8_t *>(reserve(PAGES, true));
	g_lazy_owner = this;
#if defined(_WIN32)
	if (!g_lazy_handler)
		g_lazy_handler = AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS *e) -> LONG { return cgc_a64_memory::on_host_fault(e); });
#endif
}

cgc_a64_memory::~cgc_a64_memory()
{
	if (g_lazy_owner == this) g_lazy_owner = nullptr;
	release(m_base, SPACE);
	release(m_table, PAGES * sizeof(uint8_t *));
	release(m_flags, PAGES);
}

bool cgc_a64_memory::commit(uint64_t first_page, uint64_t count, uint8_t prot)
{
	if (!m_base || !count) return count == 0;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	uint8_t *p = m_base + (first_page << PAGE_BITS);
	const size_t bytes = size_t(count) << PAGE_BITS;
#if defined(_WIN32)
	if (!VirtualAlloc(p, bytes, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
	if (!host_rw(p, bytes)) return false;
#endif
	forget_lazy(first_page, count);
	for (uint64_t i = 0; i < count; i++) {
		const uint64_t page = first_page + i;
		if (m_flags[page] & MAPPED) std::memset(m_base + (page << PAGE_BITS), 0, PAGE_SIZE);
		else m_mapped_pages++;
		m_flags[page] = MAPPED | prot;
		m_table[page] = m_base + (page << PAGE_BITS);
	}
#if !defined(_WIN32)
	// the lazy pages beside them, in the host pages that are accessible now
	if (host_run() > 1 && (!fill(first_page, first_page) || !fill(first_page + count - 1, first_page + count - 1))) return false;
#endif
	return true;
}

void cgc_a64_memory::decommit(uint64_t first_page, uint64_t count)
{
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	forget_lazy(first_page, count);
#if !defined(_WIN32)
	uint8_t *drop = nullptr; // host pages to give back, those side by side in one go
	size_t drop_bytes = 0;
#endif
	for (uint64_t i = 0; i < count; i++) {
		const uint64_t page = first_page + i;
		const uint8_t was = m_flags[page];
		if (!(was & MAPPED)) continue;
		uint8_t *p = m_base + (page << PAGE_BITS);
		m_flags[page] = 0;
		m_table[page] = nullptr;
		m_mapped_pages--;
#if defined(_WIN32)
		VirtualFree(p, PAGE_SIZE, MEM_DECOMMIT);
#else
		// its host page goes back once no guest page in it is mapped: with 4 KiB pages that is this page alone.
		// Until then the page is zeroed here, as a page mapped again expects (a lazy page not filled is zero)
		const uint64_t per = host_run(), first = page & ~(per - 1);
		bool in_use = false;
		for (uint64_t j = first; j < first + per && !in_use; j++) in_use = (m_flags[j] & MAPPED) != 0;
		if (!in_use) {
			uint8_t *h = m_base + (first << PAGE_BITS);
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

// Drops the lazy records of [first_page, first_page + count): a run that overlaps is cut, keeping
// the parts outside
void cgc_a64_memory::forget_lazy(uint64_t first_page, uint64_t count)
{
	if (m_lazy.empty()) return;
	const uint64_t end = first_page + count;
	auto it = m_lazy.upper_bound(first_page);
	if (it != m_lazy.begin()) --it;
	while (it != m_lazy.end() && it->first < end) {
		const uint64_t run_first = it->first, run_end = run_first + it->second.pages;
		if (run_end <= first_page) { ++it; continue; }
		const lazy_run run = it->second;
		it = m_lazy.erase(it);
		if (run_first < first_page) {
			const uint64_t keep = first_page - run_first;
			m_lazy[run_first] = { keep, run.data, (std::min<uint64_t>)(run.size, keep << PAGE_BITS) };
		}
		if (run_end > end) {
			const uint64_t skip = (end - run_first) << PAGE_BITS;
			m_lazy[end] = { run_end - end, run.data + (std::min<uint64_t>)(skip, run.size), run.size > skip ? run.size - skip : 0 };
			it = m_lazy.upper_bound(end);
		}
	}
}

bool cgc_a64_memory::lazy_source(uint64_t page, const uint8_t *&src, size_t &len) const
{
	auto it = m_lazy.upper_bound(page);
	if (it == m_lazy.begin()) return false;
	--it;
	if (page >= it->first + it->second.pages) return false;
	const uint64_t at = (page - it->first) << PAGE_BITS;
	src = at < it->second.size ? it->second.data + at : nullptr;
	len = at < it->second.size ? size_t((std::min<uint64_t>)(PAGE_SIZE, it->second.size - at)) : 0;
	return true;
}

bool cgc_a64_memory::fill(uint64_t first_page, uint64_t last_page)
{
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
#if !defined(_WIN32)
	first_page &= ~(host_run() - 1); // whole host pages: they become accessible as a whole
	last_page |= host_run() - 1;
#endif
	for (uint64_t p = first_page; p <= last_page; ) {
		if (!(m_flags[p] & LAZY)) { p++; continue; }
		uint64_t q = p;
		while (q <= last_page && (m_flags[q] & LAZY)) q++;
		uint8_t *dst = m_base + (p << PAGE_BITS);
#if defined(_WIN32)
		if (!VirtualAlloc(dst, size_t(q - p) << PAGE_BITS, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
		if (!host_rw(dst, size_t(q - p) << PAGE_BITS)) return false;
#endif
		for (uint64_t i = p; i < q; i++) {
			uint8_t *page = m_base + (i << PAGE_BITS);
			const uint8_t *src = nullptr;
			size_t len = 0;
			if (lazy_source(i, src, len) && len) std::memcpy(page, src, len);
			m_lazy_read += len;
			m_flags[i] &= uint8_t(~LAZY);
			m_table[i] = page;
		}
		p = q;
	}
	return true;
}

uint8_t *cgc_a64_memory::host(uint64_t addr, uint64_t len, bool for_write)
{
	(void)for_write;
	if (!m_base) return nullptr;
	if (len == 0) len = 1;
	if (addr >= SPACE || len > SPACE - addr) return nullptr;
	const uint64_t first = addr >> PAGE_BITS, last = (addr + len - 1) >> PAGE_BITS;
	bool lazy = false, mirrored = false;
	for (uint64_t p = first; p <= last; p++) {
		const uint8_t f = m_flags[p];
		if (!(f & MAPPED)) return nullptr;
		if (f & LAZY) lazy = true;
		if (f & MIRROR) mirrored = true;
	}
	if (lazy && !fill(first, last)) return nullptr;
	if (mirrored) return first == last ? m_table[first] + (addr & (PAGE_SIZE - 1)) : nullptr;
	return m_base + addr;
}

// A copy over pages, for a range host() cannot give as one pointer
template <typename F> static bool by_page(uint64_t addr, uint64_t len, F copy)
{
	for (uint64_t done = 0; done < len; ) {
		const uint64_t at = addr + done, n = (std::min)(len - done, cgc_a64_memory::PAGE_SIZE - (at & (cgc_a64_memory::PAGE_SIZE - 1)));
		if (!copy(at, done, n)) return false;
		done += n;
	}
	return true;
}

bool cgc_a64_memory::read(uint64_t addr, void *dst, uint64_t len)
{
	const uint8_t *p = host(addr, len, false);
	if (p) { std::memcpy(dst, p, len); return true; }
	if ((addr & (PAGE_SIZE - 1)) + len <= PAGE_SIZE) return false;
	return by_page(addr, len, [&](uint64_t at, uint64_t done, uint64_t n) {
		const uint8_t *q = host(at, n, false);
		if (q) std::memcpy(static_cast<uint8_t *>(dst) + done, q, n);
		return q != nullptr;
	});
}

bool cgc_a64_memory::read_shared(uint64_t addr, void *dst, uint64_t len)
{
	if (!m_base || addr >= SPACE || len > SPACE - addr) return false;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	return by_page(addr, len, [&](uint64_t at, uint64_t done, uint64_t n) {
		const uint64_t p = at >> PAGE_BITS, off = at & (PAGE_SIZE - 1);
		const uint8_t f = m_flags[p];
		if (!(f & MAPPED)) return false;
		uint8_t *out = static_cast<uint8_t *>(dst) + done;
		if (const uint8_t *page = m_table[p]) { std::memcpy(out, page + off, n); return true; }
		if (!(f & LAZY)) return false;
		const uint8_t *src = nullptr;
		size_t have_len = 0;
		lazy_source(p, src, have_len);
		const uint64_t have = have_len > off ? (std::min<uint64_t>)(n, have_len - off) : 0;
		if (have) std::memcpy(out, src + off, have);
		std::memset(out + have, 0, n - have);
		return true;
	});
}

bool cgc_a64_memory::write(uint64_t addr, const void *src, uint64_t len)
{
	uint8_t *p = host(addr, len);
	if (p) { std::memcpy(p, src, len); return true; }
	if ((addr & (PAGE_SIZE - 1)) + len <= PAGE_SIZE) return false;
	return by_page(addr, len, [&](uint64_t at, uint64_t done, uint64_t n) {
		uint8_t *q = host(at, n);
		if (q) std::memcpy(q, static_cast<const uint8_t *>(src) + done, n);
		return q != nullptr;
	});
}

bool cgc_a64_memory::read_string(uint64_t addr, std::string &out, size_t limit)
{
	out.clear();
	for (size_t i = 0; i < limit; i++) {
		const uint8_t *p = host(addr + i, 1, false);
		if (!p) return false;
		const char c = char(*p);
		if (!c) return true;
		out.push_back(c);
	}
	return true;
}

void cgc_a64_memory::set_brk_base(uint64_t base)
{
	m_brk_base = m_brk = (base + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}

uint64_t cgc_a64_memory::brk(uint64_t request)
{
	if (request == 0 || request < m_brk_base || request > MMAP_TOP) return m_brk;
	const uint64_t old_end = m_brk, new_end = (request + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
	if (new_end > old_end) {
		const uint64_t first = old_end >> PAGE_BITS, count = (new_end - old_end) >> PAGE_BITS;
		for (uint64_t i = 0; i < count; i++)
			if (m_flags[first + i] & MAPPED) return m_brk;
		if (!commit(first, count, PROT_READ | PROT_WRITE)) return m_brk;
	} else if (new_end < old_end) {
		decommit(new_end >> PAGE_BITS, (old_end - new_end) >> PAGE_BITS);
		if (m_on_change) m_on_change(new_end, old_end - new_end);
	}
	m_brk = new_end;
	return request;
}

// Where `count` pages go: at addr, or, with addr 0, the address of the highest free run of them
// below MMAP_TOP and at least BRK_GAP above the brk heap. 0 when there is no room
uint64_t cgc_a64_memory::place(uint64_t addr, uint64_t count)
{
	if (addr) {
		if (addr & (PAGE_SIZE - 1)) return 0;
		if (addr >= SPACE || (count << PAGE_BITS) > SPACE - addr) return 0;
		return addr;
	}
	const uint64_t floor = (m_brk + BRK_GAP) >> PAGE_BITS;
	uint64_t end = MMAP_TOP >> PAGE_BITS; // one past the candidate run
	while (end >= floor + count) {
		const uint64_t start = end - count;
		uint64_t clash = 0;
		bool free = true;
		for (uint64_t p = end; p-- > start; )
			if (m_flags[p] & MAPPED) { free = false; clash = p; break; }
		if (free) return start << PAGE_BITS;
		end = clash; // the run must end below the mapped page
	}
	return 0;
}

uint64_t cgc_a64_memory::map(uint64_t addr, uint64_t length, uint8_t prot)
{
	if (!length) return 0;
	const uint64_t count = (length + PAGE_SIZE - 1) >> PAGE_BITS;
	const uint64_t where = place(addr, count);
	if (!where) return 0;
	if (addr && m_on_change) m_on_change(addr, count << PAGE_BITS);
	return commit(where >> PAGE_BITS, count, prot) ? where : 0;
}

uint64_t cgc_a64_memory::map_lazy(uint64_t addr, uint64_t length, uint8_t prot, const uint8_t *data, size_t size)
{
	if (!length || (prot & PROT_WRITE)) return 0;
	const uint64_t count = (length + PAGE_SIZE - 1) >> PAGE_BITS;
	const uint64_t where = place(addr, count);
	if (!where) return 0;
	if (addr) {
		decommit(where >> PAGE_BITS, count); // what was there goes
		if (m_on_change) m_on_change(addr, count << PAGE_BITS);
	}
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	const uint64_t first = where >> PAGE_BITS;
	forget_lazy(first, count);
	m_lazy[first] = { count, data, size };
	for (uint64_t i = 0; i < count; i++) {
		m_flags[first + i] = MAPPED | LAZY | prot;
		m_table[first + i] = nullptr;
	}
	m_mapped_pages += count;
#if !defined(_WIN32)
	// at its ends it may share a host page that is accessible already: those are filled now
	if (const uint64_t per = host_run(); per > 1)
		for (const uint64_t edge : { first, first + count - 1 }) {
			const uint64_t from = edge & ~(per - 1);
			bool open = false;
			for (uint64_t j = from; j < from + per && !open; j++) open = (m_flags[j] & (MAPPED | LAZY)) == MAPPED;
			if (open && !fill(edge, edge)) return 0;
		}
#endif
	return where;
}

void cgc_a64_memory::unmap(uint64_t addr, uint64_t length)
{
	if (!length || (addr & (PAGE_SIZE - 1))) return;
	const uint64_t count = (length + PAGE_SIZE - 1) >> PAGE_BITS;
	if ((addr >> PAGE_BITS) + count > PAGES) return;
	decommit(addr >> PAGE_BITS, count);
	if (m_on_change) m_on_change(addr, count << PAGE_BITS);
}

bool cgc_a64_memory::mirror(uint64_t addr, uint64_t length, uint64_t source)
{
	if ((addr | source) & (PAGE_SIZE - 1)) return false;
	const uint64_t count = (length + PAGE_SIZE - 1) >> PAGE_BITS, first = addr >> PAGE_BITS, from = source >> PAGE_BITS;
	if (first + count > PAGES || from + count > PAGES) return false;
	for (uint64_t i = 0; i < count; i++)
		if (!(m_flags[first + i] & MAPPED) || (m_flags[from + i] & (MAPPED | LAZY)) != MAPPED) return false;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	for (uint64_t i = 0; i < count; i++) {
		m_table[first + i] = m_table[from + i];
		m_flags[first + i] |= MIRROR;
	}
	if (m_on_change) m_on_change(addr, count << PAGE_BITS);
	return true;
}

bool cgc_a64_memory::protect(uint64_t addr, uint64_t length, uint8_t prot)
{
	const uint64_t count = (length + PAGE_SIZE - 1) >> PAGE_BITS;
	if ((addr >> PAGE_BITS) + count > PAGES) return false;
	const uint64_t first = addr >> PAGE_BITS;
	const std::lock_guard<std::recursive_mutex> lock(m_shared_lock);
	for (uint64_t i = 0; i < count; i++) {
		uint8_t &f = m_flags[first + i];
		if (!(f & MAPPED)) return false;
		// a lazy page made writable is copied in first: writes go to the page, not the file
		if ((f & LAZY) && (prot & PROT_WRITE) && !fill(first + i, first + i)) return false;
		f = uint8_t(MAPPED | (f & (LAZY | MIRROR)) | prot);
	}
	return true;
}
