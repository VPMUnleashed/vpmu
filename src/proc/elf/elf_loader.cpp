// license:BSD-3-Clause

// VPMU's ELF host - the loader: maps the program and the libraries it needs as Linux's dynamic linker would.
//
// Each ELF file (a position-independent program or a shared library, x86-64) is mapped where Windows puts it (a
// program linked at fixed addresses, ET_EXEC, where it was linked),
// its relocations applied (relative, absolute, GOT and PLT slots bound at once, copies, thread-local module and
// offset), its stack guard reads patched (below), its pages given their protections, and its initialisers run,
// the libraries' before the program's. Symbols are looked up in load order: the program, then its libraries
// breadth first, ours among them where the image's would be (libc.so.6 and the others ours stands in for).
// Thread-local storage is the dynamic kind only (__tls_get_addr); the image's libraries use no other.
//
// The stack guard: GCC's code reads the guard at fs:[0x28] in each function that has one, and compares it on the
// way out. Windows gives a program no way to set fs's base, so each `mov/sub/xor/cmp r64, fs:[0x28]` (9 bytes) is
// made the same instruction with a constant (7 bytes) and a 2-byte nop: the comparison holds as it would.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

extern "C" void elf_enter(const void *entry, void *sp);

namespace elf_host {

namespace {

struct Ehdr { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct Phdr { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct Dyn { int64_t tag; uint64_t val; };
struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset, info; int64_t addend; };
struct link_map_t { uint64_t l_addr; const char *l_name; const Dyn *l_ld; link_map_t *l_next, *l_prev; };

enum { PT_LOAD = 1, PT_DYNAMIC = 2, PT_PHDR = 6, PT_TLS = 7, PT_GNU_EH_FRAME = 0x6474e550, PT_GNU_RELRO = 0x6474e552 };
enum { PF_X = 1, PF_W = 2, PF_R = 4 };
enum { DT_NEEDED = 1, DT_PLTRELSZ = 2, DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8,
	DT_INIT = 12, DT_FINI = 13, DT_SONAME = 14, DT_JMPREL = 23, DT_INIT_ARRAY = 25, DT_FINI_ARRAY = 26,
	DT_INIT_ARRAYSZ = 27, DT_FINI_ARRAYSZ = 28, DT_GNU_HASH = 0x6ffffef5, DT_VERSYM = 0x6ffffff0 };
enum { R_NONE = 0, R_64 = 1, R_COPY = 5, R_GLOB_DAT = 6, R_JUMP_SLOT = 7, R_RELATIVE = 8, R_DTPMOD64 = 16,
	R_DTPOFF64 = 17, R_TPOFF64 = 18, R_IRELATIVE = 37 };
enum { STB_WEAK = 2, STT_OBJECT = 1, STT_TLS = 6, STB_GNU_UNIQUE = 10 };

const uint64_t k_guard = 0x2f7a3c59;

} // namespace

struct module {
	std::string soname, path;
	bool provided = false;
	// ours
	std::unordered_map<std::string, void *> fns;
	std::string only_with;      // ours only for a program that needs this library (provide_for)
	// an ELF file's
	std::vector<uint8_t> file;
	uint8_t *mem = nullptr;     // the reservation
	uintptr_t base = 0;         // the load bias (vaddr 0)
	size_t span = 0;
	const Ehdr *eh = nullptr;
	std::vector<Phdr> ph;
	const Dyn *dyn = nullptr;
	const Sym *symtab = nullptr;
	const char *strtab = nullptr;
	const uint16_t *versym = nullptr;
	size_t nsyms = 0;
	std::unordered_map<std::string, uint32_t> defs; // name -> symbol index
	std::vector<std::string> needed;
	std::vector<module *> deps;
	uint64_t init = 0, init_array = 0, init_arraysz = 0;
	size_t tls_id = 0;
	const uint8_t *tls_image = nullptr;
	size_t tls_filesz = 0, tls_memsz = 0, tls_align = 1, tls_own_align = 1;
	void *eh_frame = nullptr;
	const Phdr *ph_mem = nullptr;
	link_map_t lm = {};
	bool relocated = false, inited = false;
	int guards = 0, fs_reads = 0;
};

namespace {

std::recursive_mutex g_lock;
std::deque<std::unique_ptr<module>> g_modules; // load order
std::unordered_map<std::string, module *> g_by_soname;
std::vector<module *> g_tls_modules; // by id - 1
module *g_program = nullptr;
std::vector<std::string> g_argv_store, g_envp_store;
std::vector<char *> g_argv, g_envp;
uint8_t g_zero_block[4096];

struct exit_fn { const void *fn; void *arg; };
std::vector<exit_fn> g_at_exit;

std::string lib_path(const std::string &name)
{
	if (name.find('/') != std::string::npos) return host_path(name);
	for (const char *dir : { "/lib/", "/usr/lib/", "/lib64/", "/usr/lib64/", "/usr/local/lib/" }) {
		const std::string h = host_path(std::string(dir) + name);
		if (!h.empty() && host_file(h)) return h;
	}
	return {};
}

bool read_file(const std::string &host, std::vector<uint8_t> &out) { return read_host(host, out); }

const char *sym_name(const module *m, const Sym &s) { return m->strtab + s.name; }

void index_symbols(module *m)
{
	for (size_t i = 1; i < m->nsyms; i++) {
		const Sym &s = m->symtab[i];
		const int bind = s.info >> 4;
		if (s.shndx == 0 || !(bind == 1 || bind == STB_WEAK || bind == STB_GNU_UNIQUE)) continue;
		const bool hidden = m->versym && (m->versym[i] & 0x8000);
		const std::string n = sym_name(m, s);
		auto it = m->defs.find(n);
		if (it == m->defs.end()) m->defs.emplace(n, uint32_t(i));
		else if (!hidden && (m->versym[it->second] & 0x8000)) it->second = uint32_t(i);
	}
}

size_t count_symbols(const module *m, const uint32_t *hash, const uint32_t *gnu)
{
	if (hash) return hash[1];
	if (gnu) {
		const uint32_t nb = gnu[0], symoff = gnu[1], bloom = gnu[2];
		const uint32_t *buckets = gnu + 4 + bloom * 2, *chain = buckets + nb;
		uint32_t last = 0;
		for (uint32_t b = 0; b < nb; b++) last = std::max(last, buckets[b]);
		if (last < symoff) return symoff;
		while (!(chain[last - symoff] & 1)) last++;
		return last + 1;
	}
	return 0;
}

// the protections each page gets once the module is ready: the union of the segments on it
void protect(module *m)
{
	std::map<uintptr_t, uint32_t> pages;
	for (const Phdr &p : m->ph) {
		if (p.type != PT_LOAD) continue;
		for (uintptr_t a = (m->base + p.vaddr) & ~uintptr_t(4095); a < m->base + p.vaddr + p.memsz; a += 4096) pages[a] |= p.flags;
	}
	for (const Phdr &p : m->ph) {
		if (p.type != PT_GNU_RELRO) continue;
		for (uintptr_t a = (m->base + p.vaddr) & ~uintptr_t(4095); a + 4096 <= m->base + p.vaddr + p.memsz; a += 4096)
			if (pages.count(a)) pages[a] &= ~uint32_t(PF_W);
	}
	for (auto &[a, f] : pages) {
		const DWORD prot = (f & PF_X) ? ((f & PF_W) ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ)
			: (f & PF_W) ? PAGE_READWRITE : PAGE_READONLY;
		DWORD old;
		VirtualProtect(reinterpret_cast<void *>(a), 4096, prot, &old);
	}
	FlushInstructionCache(GetCurrentProcess(), m->mem, m->span);
}

int patch_guards(module *m)
{
	int n = 0;
	for (const Phdr &p : m->ph) {
		if (p.type != PT_LOAD || !(p.flags & PF_X) || p.filesz < 9) continue;
		uint8_t *c = reinterpret_cast<uint8_t *>(m->base + p.vaddr);
		for (size_t i = 0; i + 9 <= p.filesz; i++) {
			if (c[i] != 0x64 || (c[i + 1] != 0x48 && c[i + 1] != 0x4C)) continue;
			const uint8_t op = c[i + 2], modrm = c[i + 3];
			if ((modrm & 0xC7) != 0x04 || c[i + 4] != 0x25 || c[i + 5] != 0x28 || c[i + 6] || c[i + 7] || c[i + 8]) continue;
			uint8_t ext;
			if (op == 0x8B) ext = 0xFF; // mov: C7 /0
			else if (op == 0x2B) ext = 5;
			else if (op == 0x33) ext = 6;
			else if (op == 0x3B) ext = 7;
			else continue;
			const int reg = ((modrm >> 3) & 7) | (c[i + 1] == 0x4C ? 8 : 0);
			c[i] = uint8_t(0x48 | (reg >= 8 ? 1 : 0));
			if (ext == 0xFF) { c[i + 1] = 0xC7; c[i + 2] = uint8_t(0xC0 | (reg & 7)); }
			else { c[i + 1] = 0x81; c[i + 2] = uint8_t(0xC0 | (ext << 3) | (reg & 7)); }
			const uint32_t g = uint32_t(k_guard);
			memcpy(c + i + 3, &g, 4);
			c[i + 7] = 0x66; c[i + 8] = 0x90;
			n++;
			i += 8;
		}
	}
	return n;
}

// A program's own thread-local variables (its executable's: a library asks for its own by __tls_get_addr): its code has
// them at fixed places below fs's base, `mov r64, fs:[-24]` and the like, and takes the base itself from fs:[0]. Each such
// place becomes a slot of Windows' own thread-local storage, which is as near (gs:[0x1480 + 8 * slot], an instruction of the
// same 9 bytes); the base's slot points past a block of the thread's own, made by thread_starts.
struct fs_place { int32_t at; DWORD slot; uint64_t first; };
std::vector<fs_place> g_fs_places;
size_t g_fs_block = 0;             // the block's size; 0: the program asks for no base
const module *g_fs_module = nullptr;

bool patch_fs(module *m, std::string &error)
{
	const int32_t lowest = -int32_t((m->tls_memsz + m->tls_own_align - 1) / m->tls_own_align * m->tls_own_align);
	for (const Phdr &p : m->ph) {
		if (p.type != PT_LOAD || !(p.flags & PF_X) || p.filesz < 9) continue;
		uint8_t *c = reinterpret_cast<uint8_t *>(m->base + p.vaddr);
		for (size_t i = 0; i + 9 <= p.filesz; i++) {
			if (c[i] != 0x64 || (c[i + 1] != 0x48 && c[i + 1] != 0x4C) || (c[i + 2] != 0x8B && c[i + 2] != 0x89)) continue;
			if ((c[i + 3] & 0xC7) != 0x04 || c[i + 4] != 0x25) continue;
			int32_t at;
			memcpy(&at, c + i + 5, 4);
			if (at > 0 || at < lowest || (at == 0 && c[i + 2] != 0x8B)) continue;
			auto f = std::find_if(g_fs_places.begin(), g_fs_places.end(), [&](const fs_place &x) { return x.at == at; });
			if (f == g_fs_places.end()) {
				const DWORD slot = TlsAlloc();
				if (slot >= 64) { error = m->soname + ": no slot left for its thread-local storage"; return false; }
				uint64_t first = 0;
				const size_t from = size_t(at - lowest);
				if (at && from + 8 <= m->tls_filesz) memcpy(&first, m->tls_image + from, 8);
				g_fs_places.push_back({ at, slot, first });
				f = std::prev(g_fs_places.end());
				if (!at) { g_fs_block = size_t(-lowest); g_fs_module = m; }
			}
			c[i] = 0x65;   // gs:
			const uint32_t to = 0x1480 + 8 * uint32_t(f->slot);
			memcpy(c + i + 5, &to, 4);
			m->fs_reads++;
			i += 8;
		}
	}
	return true;
}

module *map_elf(const std::string &soname, const std::string &host, std::string &error)
{
	auto m = std::make_unique<module>();
	m->soname = soname;
	m->path = host;
	if (!read_file(host, m->file)) { error = "cannot read " + host; return nullptr; }
	const uint8_t *f = m->file.data();
	if (m->file.size() < sizeof(Ehdr) || memcmp(f, "\x7f" "ELF\x02\x01", 6)) { error = host + " is not a 64-bit ELF file"; return nullptr; }
	m->eh = reinterpret_cast<const Ehdr *>(f);
	if (m->eh->machine != 62 || (m->eh->type != 3 && m->eh->type != 2)) { error = host + " is not an x86-64 program or library"; return nullptr; }
	uint64_t lo = ~uint64_t(0), hi = 0;
	for (int i = 0; i < m->eh->phnum; i++) {
		Phdr p;
		memcpy(&p, f + m->eh->phoff + i * m->eh->phentsize, sizeof p);
		m->ph.push_back(p);
		if (p.type == PT_LOAD) { lo = std::min(lo, p.vaddr & ~uint64_t(4095)); hi = std::max(hi, p.vaddr + p.memsz); }
	}
	m->span = size_t((hi - lo + 4095) & ~uint64_t(4095));
	if (m->eh->type == 2) {
		// A program linked at its addresses (ET_EXEC: Pinball Brothers' pinprog, 0x400000 and 0x8100000): its span
		// is reserved where it was linked (load bias 0) and only its segments' pages are committed, as its span can
		// hold a wide gap. Windows reserves on 64 KB boundaries and commits pages, so the span starts 64 KB down.
		const uint64_t rlo = lo & ~uint64_t(0xFFFF);
		m->mem = static_cast<uint8_t *>(VirtualAlloc(reinterpret_cast<void *>(rlo), size_t(hi - rlo), MEM_RESERVE, PAGE_READWRITE));
		if (m->mem != reinterpret_cast<uint8_t *>(rlo)) {
			if (m->mem) VirtualFree(m->mem, 0, MEM_RELEASE);
			char why[160];
			snprintf(why, sizeof why, " is linked at 0x%llx-0x%llx, and this process has that memory in use (%lu)",
				(unsigned long long)lo, (unsigned long long)hi, GetLastError());
			error = host + why;
			return nullptr;
		}
		m->span = size_t(hi - rlo);
		for (const Phdr &p : m->ph) {
			if (p.type != PT_LOAD) continue;
			const uint64_t a = p.vaddr & ~uint64_t(4095), b = (p.vaddr + p.memsz + 4095) & ~uint64_t(4095);
			if (!VirtualAlloc(reinterpret_cast<void *>(a), size_t(b - a), MEM_COMMIT, PAGE_READWRITE)) {
				error = "no memory for " + host;
				return nullptr;
			}
		}
		m->base = 0;
	} else {
		m->mem = static_cast<uint8_t *>(VirtualAlloc(nullptr, m->span, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
		if (!m->mem) { error = "no memory for " + host; return nullptr; }
		m->base = uintptr_t(m->mem) - lo;
	}
	for (const Phdr &p : m->ph) {
		if (p.type == PT_LOAD) memcpy(reinterpret_cast<void *>(m->base + p.vaddr), f + p.offset, size_t(p.filesz));
	}
	const uint32_t *hash = nullptr, *gnu = nullptr;
	for (const Phdr &p : m->ph) {
		if (p.type == PT_DYNAMIC) m->dyn = reinterpret_cast<const Dyn *>(m->base + p.vaddr);
		if (p.type == PT_PHDR) m->ph_mem = reinterpret_cast<const Phdr *>(m->base + p.vaddr);
		if (p.type == PT_GNU_EH_FRAME) m->eh_frame = reinterpret_cast<void *>(m->base + p.vaddr);
		if (p.type == PT_TLS) {
			m->tls_image = reinterpret_cast<const uint8_t *>(m->base + p.vaddr);
			m->tls_filesz = size_t(p.filesz);
			m->tls_memsz = size_t(p.memsz);
			m->tls_align = size_t(std::max<uint64_t>(p.align, 16));
			m->tls_own_align = size_t(std::max<uint64_t>(p.align, 1));
		}
	}
	if (!m->ph_mem) {
		auto *copy = new Phdr[m->ph.size()];
		std::copy(m->ph.begin(), m->ph.end(), copy);
		m->ph_mem = copy;
	}
	if (!m->dyn) { error = host + " has no dynamic section"; return nullptr; }
	std::vector<uint64_t> needed_offsets;
	for (const Dyn *d = m->dyn; d->tag; d++) {
		switch (d->tag) {
		case DT_NEEDED: needed_offsets.push_back(d->val); break;
		case DT_STRTAB: m->strtab = reinterpret_cast<const char *>(m->base + d->val); break;
		case DT_SYMTAB: m->symtab = reinterpret_cast<const Sym *>(m->base + d->val); break;
		case DT_HASH: hash = reinterpret_cast<const uint32_t *>(m->base + d->val); break;
		case DT_GNU_HASH: gnu = reinterpret_cast<const uint32_t *>(m->base + d->val); break;
		case DT_VERSYM: m->versym = reinterpret_cast<const uint16_t *>(m->base + d->val); break;
		case DT_INIT: m->init = d->val; break;
		case DT_INIT_ARRAY: m->init_array = d->val; break;
		case DT_INIT_ARRAYSZ: m->init_arraysz = d->val; break;
		}
	}
	for (uint64_t o : needed_offsets) m->needed.push_back(m->strtab + o);
	m->nsyms = count_symbols(m.get(), hash, gnu);
	index_symbols(m.get());
	if (m->tls_memsz) {
		g_tls_modules.push_back(m.get());
		m->tls_id = g_tls_modules.size();
	}
	m->lm.l_addr = m->base;
	m->lm.l_name = m->path.c_str();
	m->lm.l_ld = m->dyn;
	m->guards = patch_guards(m.get());
	if (m->tls_memsz && g_modules.end() == std::find_if(g_modules.begin(), g_modules.end(), [](auto &x) { return !x->provided; }) && !patch_fs(m.get(), error)) return nullptr;
	module *r = m.get();
	if (!g_modules.empty()) { r->lm.l_prev = &g_modules.back()->lm; g_modules.back()->lm.l_next = &r->lm; }
	g_modules.push_back(std::move(m));
	g_by_soname[soname] = r;
	log("[elf] %s: %s at %p, %zu KB, %zu symbols, %d stack guards%s", soname.c_str(), host.c_str(), r->mem,
		r->span >> 10, r->defs.size(), r->guards, r->tls_id ? ", thread-local storage" : "");
	return r;
}

module *provided_module(const std::string &soname)
{
	auto it = g_by_soname.find(soname);
	if (it != g_by_soname.end()) return it->second;
	auto m = std::make_unique<module>();
	m->soname = soname;
	m->path = soname;
	m->provided = true;
	module *r = m.get();
	g_modules.push_back(std::move(m));
	g_by_soname[soname] = r;
	return r;
}

std::unordered_set<std::string> g_ours; // sonames we stand in for

// a library and what it needs, breadth first; ours where we stand in
module *load_tree(const std::string &name, std::string &error, std::vector<module *> &added)
{
	auto it = g_by_soname.find(name);
	if (it != g_by_soname.end()) return it->second;
	std::deque<std::pair<std::string, module *>> todo;
	module *first = nullptr;
	todo.push_back({ name, nullptr });
	while (!todo.empty()) {
		auto [n, parent] = todo.front();
		todo.pop_front();
		module *m;
		auto found = g_by_soname.find(n);
		if (found != g_by_soname.end()) m = found->second;
		else if (g_ours.count(n)) m = provided_module(n);
		else {
			const std::string host = lib_path(n);
			if (host.empty()) { error = "no " + n + (parent ? " (for " + parent->soname + ")" : ""); return nullptr; }
			m = map_elf(n.find('/') != std::string::npos ? n.substr(n.rfind('/') + 1) : n, host, error);
			if (!m) return nullptr;
			added.push_back(m);
			for (const std::string &d : m->needed) todo.push_back({ d, m });
		}
		if (parent) parent->deps.push_back(m);
		if (!first) first = m;
	}
	return first;
}

struct found_sym { module *m = nullptr; const Sym *s = nullptr; void *addr = nullptr; };

found_sym lookup(const char *name, const module *skip)
{
	for (auto &mp : g_modules) {
		module *m = mp.get();
		if (m == skip) continue;
		if (m->provided) {
			auto it = m->fns.find(name);
			if (it != m->fns.end()) return { m, nullptr, it->second };
			continue;
		}
		auto it = m->defs.find(name);
		if (it == m->defs.end()) continue;
		const Sym &s = m->symtab[it->second];
		return { m, &s, (s.info & 0xf) == STT_TLS ? nullptr : reinterpret_cast<void *>(m->base + s.value) };
	}
	return {};
}

std::unordered_map<std::string, void *> g_missing;
std::unordered_map<std::string, void *> g_copies; // a variable the program copied into itself: where its copy is

uint64_t missing_called(const char *name)
{
	static bool go_on = getenv("VPMU_ELF_MISSING") && !strcmp(getenv("VPMU_ELF_MISSING"), "continue");
	if (!go_on) fatal("[elf] the program called %s, which the host does not have", name);
	log("[elf] the program called %s, which the host does not have: 0 returned", name);
	linux_errno() = L_ENOSYS;
	return 0;
}

void *missing(const std::string &name, bool data)
{
	if (data) { log("[elf] no data %s: a block of zeros", name.c_str()); return g_zero_block; }
	auto it = g_missing.find(name);
	if (it != g_missing.end()) return it->second;
	char *copy = _strdup(name.c_str());
	void *t = thunk_closure(reinterpret_cast<void *>(&missing_called), copy);
	g_missing[name] = t;
	return t;
}

bool relocate(module *m, std::string &error)
{
	auto apply = [&](const Rela *r, size_t count) -> bool {
		for (size_t i = 0; i < count; i++) {
			const uint32_t type = uint32_t(r[i].info), si = uint32_t(r[i].info >> 32);
			uint64_t *p = reinterpret_cast<uint64_t *>(m->base + r[i].offset);
			if (type == R_RELATIVE) { *p = m->base + r[i].addend; continue; }
			if (type == R_NONE) continue;
			if (type == R_IRELATIVE) { *p = call(reinterpret_cast<void *>(m->base + r[i].addend), {}); continue; }
			const Sym &s = m->symtab[si];
			const char *name = si ? sym_name(m, s) : "";
			found_sym f;
			if (si) {
				if (s.shndx && type != R_COPY) {
					f = { m, &s, (s.info & 0xf) == STT_TLS ? nullptr : reinterpret_cast<void *>(m->base + s.value) };
					// a symbol the module defines: still the first definition in load order wins (interposition)
					const found_sym g = lookup(name, nullptr);
					if (g.m && (g.addr || g.s)) f = g;
				} else {
					f = lookup(name, type == R_COPY ? m : nullptr);
				}
			}
			switch (type) {
			case R_64:
			case R_GLOB_DAT:
			case R_JUMP_SLOT: {
				void *a = f.addr;
				if (!f.m) {
					if ((s.info >> 4) == STB_WEAK) a = nullptr;
					else a = missing(name, (s.info & 0xf) == STT_OBJECT);
				}
				*p = uint64_t(a) + (type == R_64 ? r[i].addend : 0);
				break;
			}
			case R_COPY:
				if (!f.m || !f.addr) { error = std::string("nothing to copy for ") + name + " in " + m->soname; return false; }
				memcpy(p, f.addr, size_t(s.size));
				g_copies[name] = p; // from here the program's copy is the variable (copied_data)
				break;
			case R_DTPMOD64:
				*p = si ? (f.m ? f.m->tls_id : 0) : m->tls_id;
				break;
			case R_DTPOFF64:
				*p = (si && f.s ? f.s->value : 0) + r[i].addend;
				break;
			case R_TPOFF64:
				error = m->soname + " uses static thread-local storage (" + name + "), which the host does not have";
				return false;
			default:
				error = m->soname + ": relocation type " + std::to_string(type) + " for " + name;
				return false;
			}
		}
		return true;
	};
	const Rela *rela = nullptr, *jmprel = nullptr;
	size_t relasz = 0, pltsz = 0;
	for (const Dyn *d = m->dyn; d->tag; d++) {
		if (d->tag == DT_RELA) rela = reinterpret_cast<const Rela *>(m->base + d->val);
		else if (d->tag == DT_RELASZ) relasz = size_t(d->val);
		else if (d->tag == DT_JMPREL) jmprel = reinterpret_cast<const Rela *>(m->base + d->val);
		else if (d->tag == DT_PLTRELSZ) pltsz = size_t(d->val);
	}
	if (rela && !apply(rela, relasz / sizeof(Rela))) return false;
	if (jmprel && !apply(jmprel, pltsz / sizeof(Rela))) return false;
	m->relocated = true;
	protect(m);
	return true;
}

void run_init(module *m)
{
	if (m->inited || m->provided) return;
	m->inited = true;
	for (module *d : m->deps) run_init(d);
	if (m == g_program) return; // __libc_start_main runs the program's
	if (m->init) call(reinterpret_cast<void *>(m->base + m->init), { uint64_t(g_argv.size() - 1), uint64_t(g_argv.data()), uint64_t(g_envp.data()) });
	const uint64_t *a = reinterpret_cast<const uint64_t *>(m->base + m->init_array);
	for (size_t i = 0; m->init_array && i < m->init_arraysz / 8; i++)
		if (a[i] && a[i] != ~uint64_t(0)) call(reinterpret_cast<void *>(a[i]), { uint64_t(g_argv.size() - 1), uint64_t(g_argv.data()), uint64_t(g_envp.data()) });
}

// as Linux's loader: the libraries a module needs before it (the last loaded first), so a copy relocation of the
// program's copies data its library has relocated already
bool finish(std::vector<module *> &added, std::string &error)
{
	for (auto it = added.rbegin(); it != added.rend(); ++it)
		if (!(*it)->relocated && !relocate(*it, error)) return false;
	return true;
}

} // namespace

void provide(const char *soname, const fn_entry *fns, size_t n)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_ours.insert(soname);
	module *m = provided_module(soname);
	static const bool traced = getenv("VPMU_ELF_TRACE_CALLS") && *getenv("VPMU_ELF_TRACE_CALLS") && strcmp(getenv("VPMU_ELF_TRACE_CALLS"), "0");
	for (size_t i = 0; i < n; i++)
		m->fns[fns[i].name] = fns[i].sig ? thunk(fns[i].impl, fns[i].sig, traced ? fns[i].name : nullptr) : fns[i].impl;
}

void provide_for(const char *soname, const char *needed, const fn_entry *fns, size_t n)
{
	provide(soname, fns, n);
	std::lock_guard<std::recursive_mutex> l(g_lock);
	provided_module(soname)->only_with = needed;
}

void provide_data(const char *soname, const data_entry *d, size_t n)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_ours.insert(soname);
	module *m = provided_module(soname);
	for (size_t i = 0; i < n; i++) m->fns[d[i].name] = d[i].addr;
}

module *load_library(const std::string &name, std::string &error)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	std::vector<module *> added;
	const std::string base = name.find('/') != std::string::npos ? name.substr(name.rfind('/') + 1) : name;
	auto it = g_by_soname.find(base);
	if (it != g_by_soname.end()) return it->second;
	module *m = load_tree(name, error, added);
	if (!m || !finish(added, error)) return nullptr;
	run_init(m);
	return m;
}

void *copied_data(const char *name)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	auto it = g_copies.find(name);
	return it == g_copies.end() ? nullptr : it->second;
}

void *find_symbol(module *in, const char *name)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	if (!in) return lookup(name, nullptr).addr;
	std::deque<module *> todo = { in };
	std::unordered_set<module *> seen;
	while (!todo.empty()) {
		module *m = todo.front();
		todo.pop_front();
		if (!seen.insert(m).second) continue;
		if (m->provided) {
			auto it = m->fns.find(name);
			if (it != m->fns.end()) return it->second;
		} else {
			auto it = m->defs.find(name);
			if (it != m->defs.end()) return reinterpret_cast<void *>(m->base + m->symtab[it->second].value);
		}
		for (module *d : m->deps) todo.push_back(d);
	}
	return nullptr;
}

module *module_at(const void *addr)
{
	const uintptr_t a = uintptr_t(addr);
	for (auto &m : g_modules)
		if (!m->provided && a >= uintptr_t(m->mem) && a < uintptr_t(m->mem) + m->span) return m.get();
	return nullptr;
}

const char *module_name(module *m) { return m ? m->soname.c_str() : "?"; }
bool module_span(module *m, uint8_t **mem, size_t *span)
{
	if (!m || m->provided || !m->mem) return false;
	*mem = m->mem;
	*span = m->span;
	return true;
}
uintptr_t module_base(module *m) { return m ? m->base : 0; }

const char *nearest_symbol(module *m, const void *addr, void **sym_addr)
{
	const char *best = nullptr;
	uintptr_t best_at = 0;
	for (auto &[n, i] : m->defs) {
		const Sym &s = m->symtab[i];
		const uintptr_t at = m->base + s.value;
		if (at <= uintptr_t(addr) && at > best_at && (s.info & 0xf) != STT_TLS) { best = sym_name(m, s); best_at = at; }
	}
	if (sym_addr) *sym_addr = reinterpret_cast<void *>(best_at);
	return best;
}

bool module_eh(const void *pc, void **map_start, void **map_end, void **eh_frame, void **link_map)
{
	module *m = module_at(pc);
	if (!m) return false;
	*map_start = m->mem;
	*map_end = m->mem + m->span;
	*eh_frame = m->eh_frame;
	*link_map = &m->lm;
	return true;
}

int each_module(const void *callback, void *data)
{
	struct dl_phdr_info { uint64_t addr; const char *name; const Phdr *phdr; uint16_t phnum; uint64_t adds, subs; size_t tls_modid; void *tls_data; };
	std::vector<module *> list;
	{
		std::lock_guard<std::recursive_mutex> l(g_lock);
		for (auto &m : g_modules) if (!m->provided) list.push_back(m.get());
	}
	for (module *m : list) {
		dl_phdr_info info = { m->base, m == g_program ? "" : m->path.c_str(), m->ph_mem, uint16_t(m->ph.size()), list.size(), 0, m->tls_id, nullptr };
		const int r = int(call(callback, { uint64_t(&info), sizeof info, uint64_t(data) }));
		if (r) return r;
	}
	return 0;
}

void *tls_get(uint64_t id, uint64_t offset)
{
	struct blocks {
		std::vector<uint8_t *> b;
		~blocks() { for (uint8_t *p : b) if (p) _aligned_free(p); }
	};
	thread_local blocks t;
	if (id == 0 || id > g_tls_modules.size()) fatal("[elf] thread-local storage of module %llu, which is not loaded", (unsigned long long)id);
	if (t.b.size() < id) t.b.resize(g_tls_modules.size());
	uint8_t *&blk = t.b[id - 1];
	if (!blk) {
		const module *m = g_tls_modules[id - 1];
		blk = static_cast<uint8_t *>(_aligned_malloc(m->tls_memsz, m->tls_align));
		memcpy(blk, m->tls_image, m->tls_filesz);
		memset(blk + m->tls_filesz, 0, m->tls_memsz - m->tls_filesz);
	}
	return blk + offset;
}

void thread_starts()
{
	for (const fs_place &f : g_fs_places) {
		if (f.at) { TlsSetValue(f.slot, reinterpret_cast<void *>(f.first)); continue; }
		// (not given back: the program has few threads, and they stay)
		uint8_t *b = static_cast<uint8_t *>(_aligned_malloc(g_fs_block + 64, 64));
		memset(b, 0, g_fs_block + 64);
		memcpy(b, g_fs_module->tls_image, std::min(g_fs_module->tls_filesz, g_fs_block));
		TlsSetValue(f.slot, b + g_fs_block);
	}
}

bool image_has(const std::string &soname) { return !lib_path(soname).empty(); }

void at_exit(const void *fn, void *arg, void *)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_at_exit.push_back({ fn, arg });
}

[[noreturn]] void exit_program(int status)
{
	static std::atomic<bool> once{ false };
	if (!once.exchange(true)) {
		std::vector<exit_fn> list;
		{
			std::lock_guard<std::recursive_mutex> l(g_lock);
			list.swap(g_at_exit);
		}
		for (auto it = list.rbegin(); it != list.rend(); ++it) call(it->fn, { uint64_t(it->arg) });
	}
	flush_all_files();
	log("[elf] the program ended: %d", status);
	TerminateProcess(GetCurrentProcess(), UINT(status));
	for (;;) Sleep(1000);
}

// std::cout and its kind: GCC up to 12 has every program that uses them construct them (its own std::ios_base::Init), GCC 13
// on leaves it to the library, whose libstdc++ does so as it loads. A program of the second kind on a set whose libstdc++ is
// of the first would write through a stream never constructed (Predator's vidprog, its first line): for it the library's own
// constructor, which counts its callers, so one more does nothing where the streams are up already
void construct_iostreams(const module *p)
{
	const char *const ctor = "_ZNSt8ios_base4InitC1Ev";
	for (size_t i = 1; i < p->nsyms; i++)
		if (!strcmp(sym_name(p, p->symtab[i]), ctor)) return;   // it does so itself
	static uint8_t init[16];
	if (void *fn = find_symbol(nullptr, ctor)) call(fn, { uint64_t(init) });
}

// __libc_start_main(main, argc, argv, init, fini, rtld_fini, stack_end)
int libc_start_main(const void *main_fn, int argc, char **argv, const void *, const void *, const void *, void *)
{
	module *p = g_program;
	char **envp = argv + argc + 1;
	construct_iostreams(p);
	if (p->init) call(reinterpret_cast<void *>(p->base + p->init), { uint64_t(argc), uint64_t(argv), uint64_t(envp) });
	const uint64_t *a = reinterpret_cast<const uint64_t *>(p->base + p->init_array);
	for (size_t i = 0; p->init_array && i < p->init_arraysz / 8; i++)
		if (a[i] && a[i] != ~uint64_t(0)) call(reinterpret_cast<void *>(a[i]), { uint64_t(argc), uint64_t(argv), uint64_t(envp) });
	log("[elf] main");
	const int r = int(call(main_fn, { uint64_t(argc), uint64_t(argv), uint64_t(envp) }));
	exit_program(r);
}

int run_program(const std::string &path, const std::vector<std::string> &args, std::string &error)
{
	std::vector<module *> added;
	{
		std::lock_guard<std::recursive_mutex> l(g_lock);
		module *p = load_tree(path, error, added);
		if (!p) return -1;
		g_program = p;
		// ours for one library's callers only, for a program without it: not ours (pinprog's SDL 1.2 has SDL2's names)
		for (auto &m : g_modules) {
			if (!m->provided || m->only_with.empty() || g_by_soname.count(m->only_with)) continue;
			log("[elf] %s: not for this program (it has no %s)", m->soname.c_str(), m->only_with.c_str());
			m->fns.clear();
		}
		if (!finish(added, error)) return -1;
	}
	thread_starts();
	g_argv_store = args;
	for (std::string &s : g_argv_store) g_argv.push_back(s.data());
	g_argv.push_back(nullptr);
	g_envp_store = program_environment();
	for (std::string &s : g_envp_store) g_envp.push_back(s.data());
	g_envp.push_back(nullptr);
	*program_environ_slot() = g_envp.data();
	size_t guards = 0;
	for (module *m : added) guards += m->guards;
	log("[elf] %zu files mapped, %zu stack guards patched; the libraries' initialisers", added.size(), guards);
	run_init(g_program);

	// Linux's first stack: argc, argv, 0, envp, 0, auxv (page size, 16 random bytes, the end)
	static uint8_t random16[16];
	for (auto &b : random16) b = uint8_t(rand());
	std::vector<uint64_t> st;
	st.push_back(g_argv.size() - 1);
	for (char *a : g_argv) st.push_back(uint64_t(a));
	for (char *e : g_envp) st.push_back(uint64_t(e));
	for (uint64_t v : { 6ull, 4096ull, 25ull, uint64_t(random16), 0ull, 0ull }) st.push_back(v);
	uint64_t *sp = static_cast<uint64_t *>(_alloca(st.size() * 8 + 64));
	sp = reinterpret_cast<uint64_t *>((uintptr_t(sp) + 15) & ~uintptr_t(15));
	memcpy(sp, st.data(), st.size() * 8);
	log("[elf] the program's entry");
	zero_stack_below();
	elf_enter(reinterpret_cast<void *>(g_program->base + g_program->eh->entry), sp);
	return 0;
}

} // namespace elf_host
