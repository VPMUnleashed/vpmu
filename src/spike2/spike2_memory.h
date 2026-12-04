// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the guest's 32-bit address space
//
// A Spike 2 game is a dynamically linked Linux user-mode program, so the guest sees what the
// kernel would give it: the program image, the shared libraries the dynamic linker maps, the brk
// heap, anonymous and file mappings, the stack, and the 0xffff0000 helper page. All of it lives in
// one host reservation of 4 GB, so a guest address is an offset into it and a range of guest
// memory is a plain host pointer. Pages are committed as the guest maps them; the CPU reaches
// them through a page table (see spike2_cpu.h), so an access to a page that is not mapped comes
// back to the host as a fault instead of touching the reservation.
//
// A large read-only file mapping is lazy, as the kernel's is: its pages are mapped but not in the
// page table, and the first access to one - the CPU's, through its fault path, or the host's,
// through host() - copies that part of the file in (Deadpool maps its 1.6 GB image.bin at boot
// and reads a little of it at a time).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class spike2_memory
{
public:
	static constexpr uint32_t PAGE_SIZE   = 0x1000;
	static constexpr uint32_t PAGE_BITS   = 12;
	static constexpr uint32_t PAGES       = 1u << (32 - PAGE_BITS);
	// The stack below the 3 GB user/kernel split, as an ARM kernel lays it out
	static constexpr uint32_t STACK_TOP   = 0xbf000000;
	static constexpr uint32_t STACK_SIZE  = 0x00800000;
	// mmap() hands out space top-down from here, as the kernel does below the stack gap
	static constexpr uint32_t MMAP_TOP    = 0xb6000000;
	// ... down to here, and when that is full on down to BRK_GAP above the brk heap, which grows up
	// from the program image until it meets a mapping, as on Linux (Deadpool maps over 1.8 GB)
	static constexpr uint32_t MMAP_FLOOR  = 0x40000000;
	static constexpr uint32_t BRK_GAP     = 0x02000000;
	static constexpr uint32_t KUSER_BASE  = 0xffff0000;

	enum : uint8_t { PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4, MIRROR = 0x20, LAZY = 0x40, MAPPED = 0x80 };

	using page_table = std::array<uint8_t *, PAGES>;

	spike2_memory();
	~spike2_memory();
	spike2_memory(const spike2_memory &) = delete;
	spike2_memory &operator=(const spike2_memory &) = delete;

	// False when the host would not reserve the 4 GB
	bool ok() const { return m_base != nullptr; }
	page_table &pages() { return *m_table; }
	// Called with a range whose contents changed under the CPU (unmapped, remapped, written by the
	// host): compiled code from it must go
	void on_change(std::function<void (uint32_t, uint32_t)> f) { m_on_change = std::move(f); }

	// Host address of [addr, addr + len) when every page in it is mapped, else null - and null for a
	// range over several pages that touches a mirror (see mirror()): read() and write() do those
	uint8_t *host(uint32_t addr, uint32_t len, bool for_write = true);
	bool is_mapped(uint32_t addr) const { return m_flags[addr >> PAGE_BITS] & MAPPED; }

	bool read(uint32_t addr, void *dst, uint32_t len);
	// The same as read() for a reader on another thread (a host reading the game's variables:
	// PinMAME's memory maps) while the CPU runs: it copies from the pages as the page table shows
	// them, a lazy page not yet touched from its file's bytes (it fills nothing), under a lock
	// that the calls changing what is mapped take too. False when a page is not mapped
	bool read_shared(uint32_t addr, void *dst, uint32_t len);
	bool write(uint32_t addr, const void *src, uint32_t len);
	bool read32(uint32_t addr, uint32_t &value) { return read(addr, &value, 4); }
	bool write32(uint32_t addr, uint32_t value) { return write(addr, &value, 4); }
	bool write64(uint32_t addr, uint64_t value) { return write(addr, &value, 8); }
	// A NUL-terminated guest string of at most `limit` bytes
	bool read_string(uint32_t addr, std::string &out, size_t limit = 4096);

	// brk heap, growing up from the end of the program image
	void set_brk_base(uint32_t base);
	uint32_t brk(uint32_t request);

	// Maps zero-filled pages: at addr (replacing what was there), or, with addr 0, in the highest
	// free range of the mmap area. Returns the address, 0 when there is no room
	uint32_t map(uint32_t addr, uint32_t length, uint8_t prot);
	// The same, for a read-only mapping of `size` bytes of a file at `data` (which outlives it): the
	// pages fill from it as they are first touched
	uint32_t map_lazy(uint32_t addr, uint32_t length, uint8_t prot, const uint8_t *data, size_t size);
	void unmap(uint32_t addr, uint32_t length);
	// Makes the mapped pages at addr show the mapped pages at source: one memory at two addresses, as
	// two shared mappings of a file are (the game's message ring maps its file twice, end to end). The
	// CPU reaches pages through the page table, so only that and host() need to know
	bool mirror(uint32_t addr, uint32_t length, uint32_t source);
	// Records the protection; the guest is trusted not to rely on a fault
	bool protect(uint32_t addr, uint32_t length, uint8_t prot);

	uint64_t mapped_bytes() const { return uint64_t(m_mapped_pages) * PAGE_SIZE; }
	// How much of lazy mappings has been copied in
	uint64_t lazy_bytes_read() const { return m_lazy_read; }
	// The host memory the guest holds: its mapped pages but the lazy ones not touched yet
	uint64_t committed_bytes() const
	{
		uint64_t n = 0;
		for (uint8_t f : m_flags) if ((f & (MAPPED | LAZY)) == MAPPED) n++;
		return n * PAGE_SIZE;
	}
	// Runs of mapped pages whose protection has all of `prot`, in address order (for the harness);
	// lazy pages not yet touched are left out
	template <typename F> void for_each_range(uint8_t prot, F f)
	{
		for (uint32_t p = 0; p < PAGES; ) {
			if ((m_flags[p] & (MAPPED | LAZY)) == MAPPED && (m_flags[p] & prot) == prot) {
				uint32_t q = p;
				while (q < PAGES && (m_flags[q] & (MAPPED | LAZY)) == MAPPED && (m_flags[q] & prot) == prot) q++;
				f(p << PAGE_BITS, (q - p) << PAGE_BITS, m_base + (uint64_t(p) << PAGE_BITS));
				p = q;
			} else p++;
		}
	}

private:
	uint8_t *m_base = nullptr;
	std::unique_ptr<page_table> m_table;
	std::vector<uint8_t> m_flags;
	uint32_t m_mapped_pages = 0;
	uint32_t m_brk_base = 0, m_brk = 0;
	std::function<void (uint32_t, uint32_t)> m_on_change;
	// a lazy page's part of its file: where it starts and how many bytes (the rest is zero)
	std::vector<const uint8_t *> m_lazy_src;
	std::vector<uint16_t> m_lazy_len;
	uint64_t m_lazy_read = 0;
	// read_shared() against the calls that change pages, flags and the page table (commit,
	// decommit, fill, mirror, map_lazy, protect): those run on the machine's thread, a reader on its own
	std::recursive_mutex m_shared_lock; // protect() fills under it

	uint32_t place(uint32_t addr, uint32_t count);
	bool commit(uint32_t first_page, uint32_t count, uint8_t prot);
	// Copies in the lazy pages of [first_page, last_page]
	bool fill(uint32_t first_page, uint32_t last_page);
	void decommit(uint32_t first_page, uint32_t count);
	bool range_free(uint32_t first_page, uint32_t count) const;
};
