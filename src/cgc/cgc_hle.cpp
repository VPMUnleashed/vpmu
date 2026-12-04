// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - functions the host provides. See cgc_hle.h

#include "cgc_hle.h"

#include <algorithm>
#include <cstring>

namespace {
uint32_t elf_hash(const std::string &name)
{
	uint32_t h = 0;
	for (unsigned char c : name) {
		h = (h << 4) + c;
		const uint32_t g = h & 0xf0000000u;
		if (g) h ^= g >> 24;
		h &= ~g;
	}
	return h;
}
} // anonymous namespace

void cgc_hle::add(const std::string &name, handler h)
{
	m_names.push_back(name);
	m_handlers.push_back(std::move(h));
	m_counts.push_back(0);
}

// A minimal ARM ET_DYN: one RWX segment (the dynamic linker relocates the dynamic section's pointers
// in place) holding the hash table, the dynamic symbols, their names, the stubs and the dynamic
// section. The symbols are unversioned: SDL2's are
std::vector<uint8_t> cgc_hle::build(const std::string &soname) const
{
	const uint32_t n = uint32_t(m_names.size());
	std::string strtab(1, '\0');
	auto add_str = [&](const std::string &s) { const uint32_t o = uint32_t(strtab.size()); strtab += s; strtab.push_back('\0'); return o; };
	const uint32_t soname_off = add_str(soname);
	std::vector<uint32_t> name_off(n);
	for (uint32_t i = 0; i < n; i++) name_off[i] = add_str(m_names[i]);

	auto align = [](uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); };
	const uint32_t nbucket = std::max<uint32_t>(1, n / 2 + 1);
	const uint32_t phnum = 3;
	constexpr uint32_t STUB_BYTES = 8;
	uint32_t off = 52 + 32 * phnum;
	const uint32_t hash_off = align(off, 4);  off = hash_off + 4 * (2 + nbucket + n + 1);
	const uint32_t sym_off = align(off, 4);   off = sym_off + 16 * (n + 1);
	const uint32_t str_off = align(off, 4);   off = str_off + uint32_t(strtab.size());
	const uint32_t text_off = align(off, 16); off = text_off + STUB_BYTES * n;
	const uint32_t dyn_off = align(off, 8);
	const uint32_t dyn_count = 7;
	const uint32_t size = dyn_off + 8 * dyn_count;

	std::vector<uint8_t> img(size, 0);
	auto w16 = [&](uint32_t o, uint16_t v) { std::memcpy(&img[o], &v, 2); };
	auto w32 = [&](uint32_t o, uint32_t v) { std::memcpy(&img[o], &v, 4); };

	const uint8_t ident[16] = { 0x7f, 'E', 'L', 'F', 1, 1, 1, 0 };
	std::memcpy(&img[0], ident, 16);
	w16(16, 3);            // ET_DYN
	w16(18, 40);           // EM_ARM
	w32(20, 1);
	w32(28, 52);           // e_phoff
	w32(36, 0x05000400);   // EABI 5, hard-float
	w16(40, 52); w16(42, 32); w16(44, uint16_t(phnum)); w16(46, 40);
	auto ph = [&](uint32_t i, uint32_t type, uint32_t offset, uint32_t filesz, uint32_t flags, uint32_t al) {
		const uint32_t o = 52 + 32 * i;
		w32(o, type); w32(o + 4, offset); w32(o + 8, offset); w32(o + 12, offset);
		w32(o + 16, filesz); w32(o + 20, filesz); w32(o + 24, flags); w32(o + 28, al);
	};
	ph(0, 1, 0, size, 7, 0x1000);              // PT_LOAD, RWX
	ph(1, 2, dyn_off, 8 * dyn_count, 6, 4);    // PT_DYNAMIC
	ph(2, 0x6474e551, 0, 0, 6, 16);            // PT_GNU_STACK

	w32(hash_off, nbucket);
	w32(hash_off + 4, n + 1);
	std::vector<uint32_t> bucket(nbucket, 0), chain(n + 1, 0);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t b = elf_hash(m_names[i]) % nbucket, idx = i + 1;
		chain[idx] = bucket[b];
		bucket[b] = idx;
	}
	for (uint32_t b = 0; b < nbucket; b++) w32(hash_off + 8 + 4 * b, bucket[b]);
	for (uint32_t c = 0; c <= n; c++) w32(hash_off + 8 + 4 * nbucket + 4 * c, chain[c]);

	for (uint32_t i = 0; i < n; i++) {
		const uint32_t o = sym_off + 16 * (i + 1), stub = text_off + STUB_BYTES * i;
		w32(o, name_off[i]);
		w32(o + 4, stub);
		w32(o + 8, STUB_BYTES);
		img[o + 12] = 0x12;    // STB_GLOBAL, STT_FUNC
		w16(o + 14, 1);        // any defined section (not SHN_ABS: the load bias applies)
		w32(stub, 0xef000000u | ((BASE + i) & 0xffffff)); // svc #(BASE + i)
		w32(stub + 4, 0xe12fff1eu);                       // bx  lr
	}
	std::memcpy(&img[str_off], strtab.data(), strtab.size());

	uint32_t d = dyn_off;
	auto dyn = [&](uint32_t tag, uint32_t val) { w32(d, tag); w32(d + 4, val); d += 8; };
	dyn(4, hash_off);                  // DT_HASH
	dyn(5, str_off);                   // DT_STRTAB
	dyn(6, sym_off);                   // DT_SYMTAB
	dyn(10, uint32_t(strtab.size()));  // DT_STRSZ
	dyn(11, 16);                       // DT_SYMENT
	dyn(14, soname_off);               // DT_SONAME
	dyn(0, 0);
	return img;
}

bool cgc_hle::dispatch(uint32_t comment, cgc_cpu &cpu, cgc_memory &mem)
{
	if (comment < BASE || comment - BASE >= m_handlers.size()) return false;
	const uint32_t i = comment - BASE;
	m_counts[i]++;
	call c(cpu, mem);
	m_handlers[i](c);
	return true;
}

uint32_t cgc_hle::call::arg(int i) const
{
	if (i < 4) return m_cpu.reg(i);
	uint32_t v = 0;
	m_mem.read32(m_cpu.reg(13) + 4 * uint32_t(i - 4), v); // the stub pushes nothing
	return v;
}

double cgc_hle::call::darg(int i) const
{
	const uint64_t bits = uint64_t(m_cpu.ext(2 * i)) | (uint64_t(m_cpu.ext(2 * i + 1)) << 32);
	double d;
	std::memcpy(&d, &bits, 8);
	return d;
}

std::string cgc_hle::call::str(int i) const
{
	std::string s;
	m_mem.read_string(arg(i), s);
	return s;
}
