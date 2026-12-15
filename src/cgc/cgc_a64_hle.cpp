// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the libraries the host provides to a 64-bit game. See cgc_a64_hle.h

#include "cgc_a64_hle.h"

#include <algorithm>
#include <cstdio>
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

std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof(b), "0x%llx", (unsigned long long)v); return b; }

} // anonymous namespace

// ---------------------------------------------------------------- a library's exports

std::vector<cgc_a64_hle::export_symbol> cgc_a64_hle::exports_of(const std::vector<uint8_t> &elf)
{
	std::vector<export_symbol> out;
	auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= elf.size()) std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= elf.size()) std::memcpy(&v, &elf[o], 4); return v; };
	auto u64 = [&](size_t o) { uint64_t v = 0; if (o + 8 <= elf.size()) std::memcpy(&v, &elf[o], 8); return v; };
	if (elf.size() < 64 || std::memcmp(elf.data(), "\x7f" "ELF", 4) || elf[4] != 2) return out;
	const uint64_t shoff = u64(40);
	const uint16_t shentsize = u16(58), shnum = u16(60);
	auto sh32 = [&](uint32_t i, uint32_t field) { return u32(size_t(shoff) + size_t(i) * shentsize + field); };
	auto sh64 = [&](uint32_t i, uint32_t field) { return u64(size_t(shoff) + size_t(i) * shentsize + field); };
	uint32_t dynsym = 0, versym = 0, verdef = 0;
	for (uint32_t i = 1; i < shnum; i++) {
		const uint32_t type = sh32(i, 4);
		if (type == 11) dynsym = i;
		else if (type == 0x6fffffff) versym = i;
		else if (type == 0x6ffffffd) verdef = i;
	}
	if (!dynsym) return out;
	const uint64_t symoff = sh64(dynsym, 24), symsize = sh64(dynsym, 32), stroff = sh64(sh32(dynsym, 40), 24);
	auto string_at = [&](uint32_t o) {
		std::string s;
		for (size_t p = size_t(stroff) + o; p < elf.size() && elf[p]; p++) s.push_back(char(elf[p]));
		return s;
	};
	std::map<uint16_t, std::string> versions; // index -> name; index 1 is the library itself
	if (verdef) {
		uint64_t vd = sh64(verdef, 24);
		for (uint32_t n = 0; n < sh32(verdef, 44) + 64 && vd; n++) {
			const uint16_t flags = u16(vd + 2), ndx = u16(vd + 4);
			if (!(flags & 1)) versions[ndx] = string_at(u32(vd + u32(vd + 12)));
			if (!u32(vd + 16)) break;
			vd += u32(vd + 16);
		}
	}
	for (uint64_t s = 1; s < symsize / 24; s++) {
		const size_t o = size_t(symoff + s * 24);
		const uint8_t info = elf[o + 4];
		const uint16_t shndx = u16(o + 6);
		const uint8_t bind = info >> 4, type = info & 0xf;
		if (shndx == 0 || shndx == 0xfff1 || (bind != 1 && bind != 2) || (type != 1 && type != 2)) continue;
		export_symbol e;
		e.name = string_at(u32(o));
		if (e.name.empty()) continue;
		e.object = type == 1;
		e.value = u64(o + 8);
		e.size = u64(o + 16);
		if (versym) {
			const uint16_t v = u16(size_t(sh64(versym, 24) + s * 2));
			if (v & 0x8000) continue; // hidden: not the default version
			auto it = versions.find(v & 0x7fff);
			if (it != versions.end()) e.version = it->second;
		}
		out.push_back(e);
	}
	return out;
}

// ---------------------------------------------------------------- building a library

// A minimal AArch64 ET_DYN: one RWX segment holding a SysV hash table, the dynamic symbols, their
// names, the version tables when any symbol is versioned, the stubs, room for the data symbols and
// the dynamic section
std::vector<uint8_t> cgc_a64_hle::build_library(const std::string &soname, const std::vector<export_symbol> &symbols,
	const std::vector<uint32_t> &imms, std::vector<uint64_t> &offsets)
{
	const uint32_t n = uint32_t(symbols.size());
	std::string strtab(1, '\0');
	auto add_str = [&](const std::string &s) { const uint32_t o = uint32_t(strtab.size()); strtab += s; strtab.push_back('\0'); return o; };
	const uint32_t soname_off = add_str(soname);
	std::vector<uint32_t> name_off(n);
	for (uint32_t i = 0; i < n; i++) name_off[i] = add_str(symbols[i].name);
	std::vector<std::string> version_names;
	for (const auto &s : symbols)
		if (!s.version.empty() && std::find(version_names.begin(), version_names.end(), s.version) == version_names.end())
			version_names.push_back(s.version);
	std::vector<uint32_t> version_off;
	for (const auto &v : version_names) version_off.push_back(add_str(v));
	const bool versioned = !version_names.empty();

	auto align = [](uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); };
	const uint32_t nbucket = std::max<uint32_t>(1, n / 2 + 1);
	const uint32_t phnum = 3;
	constexpr uint64_t STUB_BYTES = 40;
	uint64_t data_bytes = 0;
	for (const auto &s : symbols) if (s.object) data_bytes += align(std::max<uint64_t>(s.size, 8), 16);
	uint64_t off = 64 + 56 * phnum;
	const uint64_t hash_off = align(off, 8);   off = hash_off + 4 * (2 + nbucket + n + 1);
	const uint64_t sym_off = align(off, 8);    off = sym_off + 24 * (n + 1);
	const uint64_t str_off = align(off, 8);    off = str_off + strtab.size();
	const uint64_t versym_off = align(off, 8); off = versym_off + (versioned ? 2 * (n + 1) : 0);
	const uint64_t verdef_off = align(off, 8); off = verdef_off + (versioned ? 28 * (1 + version_names.size()) : 0);
	const uint64_t text_off = align(off, 16);  off = text_off + STUB_BYTES * n;
	const uint64_t data_off = align(off, 16);  off = data_off + data_bytes;
	const uint64_t dyn_off = align(off, 16);
	const uint32_t dyn_count = 6 + (versioned ? 3 : 0) + 1;
	const uint64_t size = dyn_off + 16 * dyn_count;

	std::vector<uint8_t> img(size_t(size), 0);
	auto w16 = [&](uint64_t o, uint16_t v) { std::memcpy(&img[size_t(o)], &v, 2); };
	auto w32 = [&](uint64_t o, uint32_t v) { std::memcpy(&img[size_t(o)], &v, 4); };
	auto w64 = [&](uint64_t o, uint64_t v) { std::memcpy(&img[size_t(o)], &v, 8); };

	const uint8_t ident[16] = { 0x7f, 'E', 'L', 'F', 2, 1, 1, 0 };
	std::memcpy(&img[0], ident, 16);
	w16(16, 3);            // ET_DYN
	w16(18, 183);          // EM_AARCH64
	w32(20, 1);
	w64(32, 64);           // e_phoff
	w16(52, 64); w16(54, 56); w16(56, uint16_t(phnum)); w16(58, 64);
	auto ph = [&](uint32_t i, uint32_t type, uint32_t flags, uint64_t offset, uint64_t filesz, uint64_t al) {
		const uint64_t o = 64 + 56 * i;
		w32(o, type); w32(o + 4, flags); w64(o + 8, offset); w64(o + 16, offset); w64(o + 24, offset);
		w64(o + 32, filesz); w64(o + 40, filesz); w64(o + 48, al);
	};
	ph(0, 1, 7, 0, size, 0x1000);
	ph(1, 2, 6, dyn_off, 16 * dyn_count, 8);
	ph(2, 0x6474e551, 6, 0, 0, 16);

	w32(hash_off, nbucket);
	w32(hash_off + 4, n + 1);
	std::vector<uint32_t> bucket(nbucket, 0), chain(n + 1, 0);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t b = elf_hash(symbols[i].name) % nbucket, idx = i + 1;
		chain[idx] = bucket[b];
		bucket[b] = idx;
	}
	for (uint32_t b = 0; b < nbucket; b++) w32(hash_off + 8 + 4 * b, bucket[b]);
	for (uint32_t c = 0; c <= n; c++) w32(hash_off + 8 + 4 * nbucket + 4 * c, chain[c]);

	offsets.assign(n, 0);
	uint64_t data_next = data_off;
	for (uint32_t i = 0; i < n; i++) {
		const uint64_t o = sym_off + 24 * (i + 1);
		w32(o, name_off[i]);
		w16(o + 6, 1); // any defined section
		if (symbols[i].object) {
			img[size_t(o + 4)] = 0x11; // STB_GLOBAL, STT_OBJECT
			w64(o + 8, data_next);
			w64(o + 16, symbols[i].size);
			offsets[i] = data_next;
			data_next += align(std::max<uint64_t>(symbols[i].size, 8), 16);
			continue;
		}
		const uint64_t stub = text_off + STUB_BYTES * i;
		img[size_t(o + 4)] = 0x12; // STB_GLOBAL, STT_FUNC
		w64(o + 8, stub);
		w64(o + 16, STUB_BYTES);
		const uint32_t code[] = {
			0xa9bf7bfdu,                         // stp  x29, x30, [sp, #-16]!
			0x910003fdu,                         // mov  x29, sp
			0xd4000001u | (imms[i] << 5),        // svc  #function
			0xb4000000u | (4u << 5) | 16,        // cbz  x16, done            (loop)
			0xd63f0200u,                         // blr  x16
			0xd4000001u | (HLE_CONT << 5),       // svc  #HLE_CONT
			0x14000000u | (0x3ffffffu & uint32_t(-3)), // b loop
			0xa8c17bfdu,                         // ldp  x29, x30, [sp], #16   (done)
			0xd65f03c0u,                         // ret
			0xd503201fu,                         // nop
		};
		for (uint32_t k = 0; k < 10; k++) w32(stub + 4 * k, code[k]);
		offsets[i] = stub;
	}
	std::memcpy(&img[size_t(str_off)], strtab.data(), strtab.size());

	if (versioned) {
		for (uint32_t i = 0; i < n; i++) {
			uint16_t ndx = 1;
			for (size_t v = 0; v < version_names.size(); v++) if (version_names[v] == symbols[i].version) ndx = uint16_t(2 + v);
			w16(versym_off + 2 * (i + 1), ndx);
		}
		const uint32_t count = uint32_t(1 + version_names.size());
		for (uint32_t d = 0; d < count; d++) {
			const uint64_t o = verdef_off + 28 * d;
			const std::string &name = d == 0 ? soname : version_names[d - 1];
			w16(o, 1);
			w16(o + 2, d == 0 ? 1 : 0);
			w16(o + 4, uint16_t(d + 1));
			w16(o + 6, 1);
			w32(o + 8, elf_hash(name));
			w32(o + 12, 20);
			w32(o + 16, d + 1 < count ? 28 : 0);
			w32(o + 20, d == 0 ? soname_off : version_off[d - 1]);
			w32(o + 24, 0);
		}
	}

	uint64_t d = dyn_off;
	auto dyn = [&](uint64_t tag, uint64_t val) { w64(d, tag); w64(d + 8, val); d += 16; };
	dyn(4, hash_off);
	dyn(5, str_off);
	dyn(6, sym_off);
	dyn(10, strtab.size());
	dyn(11, 24);
	dyn(14, soname_off);
	if (versioned) {
		dyn(0x6ffffff0, versym_off);
		dyn(0x6ffffffc, verdef_off);
		dyn(0x6ffffffd, 1 + version_names.size());
	}
	dyn(0, 0);
	return img;
}

// ---------------------------------------------------------------- setup and calls

cgc_a64_hle::cgc_a64_hle(cgc_a64_cpu &cpu, cgc_a64_memory &mem) : m_cpu(cpu), m_mem(mem)
{
}

void cgc_a64_hle::start(const config &cfg)
{
	m_cfg = cfg;
	m_libs.clear();
	m_funcs.clear();
	m_by_name.clear();
	m_conts.clear();
	m_loaded.clear();
	m_exports.clear();
	m_heap = m_heap_left = 0;

	for (const stand_in &in : m_cfg.stand_ins) {
		library lib;
		lib.soname = in.soname;
		lib.path = in.path;
		std::vector<export_symbol> syms;
		std::vector<uint32_t> imms;
		for (const auto &f : in.functions) {
			function fn;
			fn.name = f.first;
			fn.library = m_libs.size();
			fn.fn = f.second;
			imms.push_back(HLE_BASE + uint32_t(m_funcs.size()));
			export_symbol s;
			s.name = f.first;
			syms.push_back(s);
			m_by_name[fn.name] = m_funcs.size();
			m_funcs.push_back(std::move(fn));
		}
		std::vector<uint64_t> offsets;
		lib.image = build_library(lib.soname, syms, imms, offsets);
		for (size_t i = 0; i < syms.size(); i++) m_funcs[imms[i] - HLE_BASE].offset = offsets[i];
		log("hle: " + lib.soname + " provided by the host, " + std::to_string(syms.size()) + " functions");
		m_libs.push_back(std::move(lib));
	}
}

void cgc_a64_hle::mapped(const std::string &guest_path, uint64_t base)
{
	m_loaded[guest_path] = base;
	for (auto &lib : m_libs)
		if (lib.path == guest_path && !lib.base) lib.base = base;
}

uint64_t cgc_a64_hle::guest_function(const std::string &path, const std::string &name)
{
	const auto base = m_loaded.find(path);
	if (base == m_loaded.end()) return 0;
	auto it = m_exports.find(path);
	if (it == m_exports.end()) {
		std::vector<uint8_t> elf;
		if (m_cfg.read_file) m_cfg.read_file(path, elf);
		it = m_exports.emplace(path, exports_of(elf)).first;
	}
	for (const export_symbol &s : it->second)
		if (s.name == name && !s.object) return base->second + s.value;
	return 0;
}

uint64_t cgc_a64_hle::address_of(const std::string &name) const
{
	auto it = m_by_name.find(name);
	if (it == m_by_name.end()) return 0;
	const function &f = m_funcs[it->second];
	const uint64_t base = m_libs[f.library].base;
	return base ? base + f.offset : 0;
}

std::string cgc_a64_hle::name_of(uint32_t imm) const
{
	if (imm == HLE_CONT) return "a call back into the game";
	const uint32_t i = imm - HLE_BASE;
	return i < m_funcs.size() ? m_funcs[i].name : "hle #" + std::to_string(i);
}

bool cgc_a64_hle::dispatch(uint32_t imm, call &c, std::string &note)
{
	m_cpu.set_reg(16, 0); // no call to make, unless the host function asks for one
	if (imm == HLE_CONT) {
		auto &stack = m_conts[c.tid()];
		if (stack.empty()) return false;
		continuation then = std::move(stack.back());
		stack.pop_back();
		then(c);
		if (c.retry() && !c.calling()) stack.push_back(std::move(then));
		return true;
	}
	const uint32_t i = imm - HLE_BASE;
	if (i >= m_funcs.size()) return false;
	function &f = m_funcs[i];
	f.calls++;
	const std::string args = m_cfg.trace || !f.fn ? "(" + hex(c.x(0)) + ", " + hex(c.x(1)) + ", " + hex(c.x(2)) + ", " + hex(c.x(3)) + ") from " + hex(m_cpu.reg(30)) : std::string();
	if (f.fn) {
		f.fn(c);
		if (m_cfg.trace) note = f.name + args + " = " + hex(m_cpu.reg(0));
	} else {
		c.ret(0);
		if (f.calls == 1 || m_cfg.trace) note = "hle: " + f.name + args + " has no host implementation; returns 0";
	}
	return true;
}

uint64_t cgc_a64_hle::alloc(uint64_t size, uint64_t align)
{
	if (!size) size = 1;
	constexpr uint64_t CHUNK = 1u << 20;
	uint64_t pad = (align - (m_heap & (align - 1))) & (align - 1);
	if (!m_heap || m_heap_left < size + pad) {
		const uint64_t len = std::max(CHUNK, (size + align + cgc_a64_memory::PAGE_SIZE - 1) & ~(cgc_a64_memory::PAGE_SIZE - 1));
		m_heap = m_mem.map(0, len, cgc_a64_memory::PROT_READ | cgc_a64_memory::PROT_WRITE);
		if (!m_heap) { m_heap_left = 0; return 0; }
		m_heap_left = len;
		pad = 0;
	}
	const uint64_t p = m_heap + pad;
	m_heap += pad + size;
	m_heap_left -= pad + size;
	return p;
}

uint64_t cgc_a64_hle::alloc_string(const std::string &s)
{
	const uint64_t p = alloc(s.size() + 1, 8);
	if (p) m_mem.write(p, s.c_str(), s.size() + 1);
	return p;
}

uint64_t cgc_a64_hle::call::x(int i) const { return m_cpu.reg(i); }

uint64_t cgc_a64_hle::call::stack(int slot) const
{
	uint64_t v = 0;
	m_mem.get(m_cpu.sp() + STUB_FRAME + 8 * uint64_t(slot), v);
	return v;
}

float cgc_a64_hle::call::vf(int i) const
{
	const uint32_t bits = uint32_t(m_cpu.vlow(i));
	float f;
	std::memcpy(&f, &bits, 4);
	return f;
}

void cgc_a64_hle::call::retf(float v)
{
	uint32_t bits;
	std::memcpy(&bits, &v, 4);
	m_cpu.set_vlow(0, bits);
}

std::string cgc_a64_hle::call::str(int i) const
{
	std::string s;
	const uint64_t p = x(i);
	if (p) m_mem.read_string(p, s);
	return s;
}

void *cgc_a64_hle::call::ptr(uint64_t addr) const
{
	return addr ? m_mem.host(addr, 1) : nullptr;
}

void cgc_a64_hle::call::call_guest(uint64_t fn, const std::vector<uint64_t> &args, continuation then)
{
	for (size_t k = 0; k < args.size() && k < 8; k++) m_cpu.set_reg(int(k), args[k]);
	m_cpu.set_reg(16, fn);
	m_calling = true;
	m_hle.m_conts[m_tid].push_back(std::move(then));
}
