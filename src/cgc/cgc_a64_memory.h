// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the guest's 64-bit address space
//
// A 64-bit game is a dynamically linked AArch64 Linux user-mode program (a position-independent
// executable), so the guest sees what the kernel would give it: the program image, the shared
// libraries the dynamic linker maps, the brk heap, anonymous and file mappings and the stack. All
// of it lives in one host reservation of 2^36 bytes (64 GB, address space only), so a guest address
// is an offset into it and a range of guest memory is a plain host pointer. The kernel picks every
// address the guest gets (mmap, brk, the stack, where the program and its interpreter load), so a
// 36-bit space is all the program ever sees.
//
// Pages are committed as the guest maps them; the CPU reaches them through dynarmic's page table
// (see cgc_a64_cpu.h), so an access to a page that is not mapped comes back to the host as a fault
// instead of touching the reservation. A large read-only file mapping is lazy, as the kernel's is:
// its pages are mapped but not in the page table, and the first access to one - the CPU's, through
// its fault path, or the host's, through host() - copies that part of the file in.
//
// cgc_memory is the 32-bit games' space; here addresses are 64-bit, the page table and the flags are
// allocated untouched (demand-zero) and the lazy mappings are kept per mapping.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

class cgc_a64_memory
{
public:
	static constexpr uint64_t PAGE_SIZE   = 0x1000;
	static constexpr unsigned PAGE_BITS   = 12;
	static constexpr unsigned SPACE_BITS  = 36;
	static constexpr uint64_t SPACE       = 1ull << SPACE_BITS;
	static constexpr uint64_t PAGES       = SPACE >> PAGE_BITS;
	// Where a position-independent program loads, its brk heap growing up after it
	static constexpr uint64_t PROGRAM_BASE = 0x0010000000ull;
	// The stack at the top of the space
	static constexpr uint64_t STACK_TOP   = 0x0ff0000000ull;
	static constexpr uint64_t STACK_SIZE  = 0x0000800000ull;
	// mmap() hands out space top-down from here (the interpreter goes first, so highest) ...
	static constexpr uint64_t MMAP_TOP    = 0x0fe0000000ull;
	// ... down to BRK_GAP above the brk heap
	static constexpr uint64_t BRK_GAP     = 0x0040000000ull;

	enum : uint8_t { PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4, MIRROR = 0x20, LAZY = 0x40, MAPPED = 0x80 };

	cgc_a64_memory();
	~cgc_a64_memory();
	cgc_a64_memory(const cgc_a64_memory &) = delete;
	cgc_a64_memory &operator=(const cgc_a64_memory &) = delete;

	// False when the host would not reserve the space
	bool ok() const { return m_base != nullptr && m_table != nullptr && m_flags != nullptr; }
	// dynarmic's page table: one host pointer per guest page, null when not reachable directly
	void **page_table() { return reinterpret_cast<void **>(m_table); }
	// Called with a range whose contents changed under the CPU (unmapped, remapped, written by the
	// host): compiled code from it must go
	void on_change(std::function<void (uint64_t, uint64_t)> f) { m_on_change = std::move(f); }

	// Host address of [addr, addr + len) when every page in it is mapped, else null - and null for a
	// range over several pages that touches a mirror (see mirror()): read() and write() do those
	uint8_t *host(uint64_t addr, uint64_t len, bool for_write = true);
	bool is_mapped(uint64_t addr) const { return addr < SPACE && (m_flags[addr >> PAGE_BITS] & MAPPED); }
	uint8_t flags(uint64_t addr) const { return addr < SPACE ? m_flags[addr >> PAGE_BITS] : 0; }

	bool read(uint64_t addr, void *dst, uint64_t len);
	// read() for a reader on another thread while the CPU runs: copies from the pages as the page
	// table shows them, a lazy page not yet touched from its file's bytes (it fills nothing)
	bool read_shared(uint64_t addr, void *dst, uint64_t len);
	bool write(uint64_t addr, const void *src, uint64_t len);
	template <typename T> bool get(uint64_t addr, T &value) { return read(addr, &value, sizeof(T)); }
	template <typename T> bool put(uint64_t addr, T value) { return write(addr, &value, sizeof(T)); }
	// A NUL-terminated guest string of at most `limit` bytes
	bool read_string(uint64_t addr, std::string &out, size_t limit = 4096);

	// brk heap, growing up from the end of the program image
	void set_brk_base(uint64_t base);
	uint64_t brk(uint64_t request);
	uint64_t brk_end() const { return m_brk; }

	// Maps zero-filled pages: at addr (replacing what was there), or, with addr 0, in the highest
	// free range of the mmap area. Returns the address, 0 when there is no room
	uint64_t map(uint64_t addr, uint64_t length, uint8_t prot);
	// The same, for a read-only mapping of `size` bytes of a file at `data` (which outlives it): the
	// pages fill from it as they are first touched
	uint64_t map_lazy(uint64_t addr, uint64_t length, uint8_t prot, const uint8_t *data, size_t size);
	void unmap(uint64_t addr, uint64_t length);
	// Makes the mapped pages at addr show the mapped pages at source: one memory at two addresses
	bool mirror(uint64_t addr, uint64_t length, uint64_t source);
	// Records the protection; the guest is trusted not to rely on a fault
	bool protect(uint64_t addr, uint64_t length, uint8_t prot);

	uint64_t mapped_bytes() const { return m_mapped_pages * PAGE_SIZE; }
	uint64_t lazy_bytes_read() const { return m_lazy_read; }

private:
	uint8_t *m_base = nullptr;   // the reservation
	uint8_t **m_table = nullptr; // PAGES host pointers
	uint8_t *m_flags = nullptr;  // PAGES flag bytes
	uint64_t m_mapped_pages = 0;
	uint64_t m_brk_base = 0, m_brk = 0;
	std::function<void (uint64_t, uint64_t)> m_on_change;
	// lazy mappings by first page: how many pages, the file bytes behind the first and their count
	struct lazy_run { uint64_t pages; const uint8_t *data; size_t size; };
	std::map<uint64_t, lazy_run> m_lazy;
	uint64_t m_lazy_read = 0;
	std::recursive_mutex m_shared_lock;

	static long on_host_fault(void *info); // a host read of a lazy page not yet touched (Windows: EXCEPTION_POINTERS; POSIX: siginfo_t, 1 = filled)
public:
	// POSIX: the SIGSEGV/SIGBUS handler that fills lazy pages, ahead of the one installed before it (dynarmic's,
	// which it then passes the rest to) - so called once a JIT exists. Windows: the constructor's handler does it
	static void install_host_fault_handler();
private:

	uint64_t place(uint64_t addr, uint64_t count);
	bool commit(uint64_t first_page, uint64_t count, uint8_t prot);
	bool fill(uint64_t first_page, uint64_t last_page);
	void decommit(uint64_t first_page, uint64_t count);
	void forget_lazy(uint64_t first_page, uint64_t count);
	bool lazy_source(uint64_t page, const uint8_t *&src, size_t &len) const;
};
