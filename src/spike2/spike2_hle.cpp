// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the libraries the host provides. See spike2_hle.h

#include "spike2_hle.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

void spike2_hle_register_egl(spike2_hle &hle);
void spike2_hle_register_gst(spike2_hle &hle);
void spike2_hle_register_alsa(spike2_hle &hle);

namespace {

// Where the board keeps each library the host replaces; the stub answers to the soname in both
// library directories, so the dynamic linker finds it however it looks
struct provided { const char *soname; };
const provided PROVIDED[] = {
	{ "libEGL.so.1" }, { "libGLESv2.so.2" },
	{ "libgstreamer-0.10.so.0" }, { "libgstapp-0.10.so.0" }, { "libgstvideo-0.10.so.0" },
	{ "libasound.so.2" }, { "libglib-2.0.so.0" }, { "libgobject-2.0.so.0" },
};

// Functions a library exports though the program does not import them: the Vivante extensions
// the program asks eglGetProcAddress for
const char *const EXTRA_EXPORTS[][2] = {
	{ "libGLESv2.so.2", "glTexDirectVIV" },
	{ "libGLESv2.so.2", "glTexDirectVIVMap" },
	{ "libGLESv2.so.2", "glTexDirectMapVIV" },
	{ "libGLESv2.so.2", "glTexDirectInvalidateVIV" },
};

bool starts_with(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }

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

std::string hex(uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "0x%x", v); return b; }

} // anonymous namespace

// ---------------------------------------------------------------- the program's imports

std::vector<spike2_hle::import> spike2_hle::imports_of(const std::vector<uint8_t> &elf)
{
	std::vector<import> out;
	auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= elf.size()) std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= elf.size()) std::memcpy(&v, &elf[o], 4); return v; };
	if (elf.size() < 52) return out;
	const uint32_t shoff = u32(32);
	const uint16_t shentsize = u16(46), shnum = u16(48);
	auto sh = [&](uint32_t i, uint32_t field) { return u32(shoff + size_t(i) * shentsize + field); };
	uint32_t dynsym = 0, versym = 0, verneed = 0;
	for (uint32_t i = 1; i < shnum; i++) {
		const uint32_t type = sh(i, 4);
		if (type == 11) dynsym = i;            // SHT_DYNSYM
		else if (type == 0x6fffffff) versym = i;  // SHT_GNU_versym
		else if (type == 0x6ffffffe) verneed = i; // SHT_GNU_verneed
	}
	if (!dynsym) return out;
	const uint32_t symoff = sh(dynsym, 16), symsize = sh(dynsym, 20), stroff = sh(sh(dynsym, 24), 16);
	auto string_at = [&](uint32_t o) {
		std::string s;
		for (size_t p = size_t(stroff) + o; p < elf.size() && elf[p]; p++) s.push_back(char(elf[p]));
		return s;
	};
	// version index -> name, from the verneed entries
	std::map<uint16_t, std::string> versions;
	if (verneed) {
		uint32_t vn = sh(verneed, 16);
		for (uint32_t n = 0; n < sh(verneed, 28) && vn; n++) {
			const uint16_t cnt = u16(vn + 2);
			uint32_t aux = vn + u32(vn + 8);
			for (uint16_t a = 0; a < cnt; a++) {
				versions[u16(aux + 6) & 0x7fff] = string_at(u32(aux + 8));
				if (!u32(aux + 12)) break;
				aux += u32(aux + 12);
			}
			if (!u32(vn + 12)) break;
			vn += u32(vn + 12);
		}
	}
	for (uint32_t s = 1; s < symsize / 16; s++) {
		const size_t o = size_t(symoff) + size_t(s) * 16;
		if (u16(o + 14) != 0) continue; // defined here
		const std::string name = string_at(u32(o));
		if (name.empty()) continue;
		std::string version;
		if (versym) {
			auto it = versions.find(u16(sh(versym, 16) + size_t(s) * 2) & 0x7fff);
			if (it != versions.end()) version = it->second;
		}
		out.push_back({ name, version });
	}
	return out;
}

// Which provided library a symbol comes from, by the naming each library keeps to; "" for one
// the board's own libraries define
std::string spike2_hle::library_for(const std::string &s)
{
	if (starts_with(s, "egl") || (starts_with(s, "fb") && s.size() > 2 && std::isupper(static_cast<unsigned char>(s[2])))) return "libEGL.so.1";
	if (starts_with(s, "gl") && s.size() > 2 && std::isupper(static_cast<unsigned char>(s[2]))) return "libGLESv2.so.2";
	if (starts_with(s, "gst_app_")) return "libgstapp-0.10.so.0";
	if (starts_with(s, "gst_video_")) return "libgstvideo-0.10.so.0";
	if (starts_with(s, "gst_") || starts_with(s, "_gst_")) return "libgstreamer-0.10.so.0";
	if (starts_with(s, "snd_")) return "libasound.so.2";
	if (starts_with(s, "g_object_") || starts_with(s, "g_signal_") || starts_with(s, "g_type_") || starts_with(s, "g_value_") ||
		starts_with(s, "g_param_") || starts_with(s, "g_closure_")) return "libgobject-2.0.so.0";
	if (starts_with(s, "g_")) return "libglib-2.0.so.0";
	return "";
}

// ---------------------------------------------------------------- building a library

// A minimal ARM ET_DYN: one RWX segment (the dynamic linker relocates the dynamic section's
// pointers in place) holding a SysV hash table, the dynamic symbols, their names, the version
// tables when any symbol is versioned, the stubs and the dynamic section
std::vector<uint8_t> spike2_hle::build_library(const std::string &soname, const std::vector<std::pair<std::string, std::string>> &symbols,
	const std::vector<uint32_t> &comments, std::vector<uint32_t> &offsets, uint32_t &worker_offset)
{
	const uint32_t n = uint32_t(symbols.size());
	// names: the soname, the symbols, the versions
	std::string strtab(1, '\0');
	auto add_str = [&](const std::string &s) { const uint32_t o = uint32_t(strtab.size()); strtab += s; strtab.push_back('\0'); return o; };
	const uint32_t soname_off = add_str(soname);
	std::vector<uint32_t> name_off(n);
	for (uint32_t i = 0; i < n; i++) name_off[i] = add_str(symbols[i].first);
	std::vector<std::string> version_names;
	for (const auto &s : symbols)
		if (!s.second.empty() && std::find(version_names.begin(), version_names.end(), s.second) == version_names.end())
			version_names.push_back(s.second);
	std::vector<uint32_t> version_off;
	for (const auto &v : version_names) version_off.push_back(add_str(v));
	const bool versioned = !version_names.empty();

	auto align = [](uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); };
	const uint32_t nbucket = std::max<uint32_t>(1, n / 2 + 1);
	const uint32_t phnum = 3;
	uint32_t off = 52 + 32 * phnum;
	const uint32_t hash_off = align(off, 4);   off = hash_off + 4 * (2 + nbucket + n + 1);
	const uint32_t sym_off = align(off, 4);    off = sym_off + 16 * (n + 1);
	const uint32_t str_off = align(off, 4);    off = str_off + uint32_t(strtab.size());
	const uint32_t versym_off = align(off, 4); off = versym_off + (versioned ? 2 * (n + 1) : 0);
	const uint32_t verdef_off = align(off, 4); off = verdef_off + (versioned ? 28 * uint32_t(1 + version_names.size()) : 0);
	constexpr uint32_t STUB_BYTES = 40, WORKER_BYTES = 40;
	const uint32_t text_off = align(off, 16);  off = text_off + STUB_BYTES * n + WORKER_BYTES;
	const uint32_t dyn_off = align(off, 8);
	const uint32_t dyn_count = 6 + (versioned ? 3 : 0) + 1;
	const uint32_t size = dyn_off + 8 * dyn_count;

	std::vector<uint8_t> img(size, 0);
	auto w16 = [&](uint32_t o, uint16_t v) { std::memcpy(&img[o], &v, 2); };
	auto w32 = [&](uint32_t o, uint32_t v) { std::memcpy(&img[o], &v, 4); };

	// ELF header
	const uint8_t ident[16] = { 0x7f, 'E', 'L', 'F', 1, 1, 1, 0 };
	std::memcpy(&img[0], ident, 16);
	w16(16, 3);            // ET_DYN
	w16(18, 40);           // EM_ARM
	w32(20, 1);
	w32(28, 52);           // e_phoff
	w32(36, 0x05000400);   // EABI 5, hard-float
	w16(40, 52); w16(42, 32); w16(44, uint16_t(phnum)); w16(46, 40);
	// program headers: PT_LOAD, PT_DYNAMIC, PT_GNU_STACK
	auto ph = [&](uint32_t i, uint32_t type, uint32_t offset, uint32_t filesz, uint32_t flags, uint32_t al) {
		const uint32_t o = 52 + 32 * i;
		w32(o, type); w32(o + 4, offset); w32(o + 8, offset); w32(o + 12, offset);
		w32(o + 16, filesz); w32(o + 20, filesz); w32(o + 24, flags); w32(o + 28, al);
	};
	ph(0, 1, 0, size, 7, 0x1000);
	ph(1, 2, dyn_off, 8 * dyn_count, 6, 4);
	ph(2, 0x6474e551, 0, 0, 6, 16);

	// hash table
	w32(hash_off, nbucket);
	w32(hash_off + 4, n + 1);
	std::vector<uint32_t> bucket(nbucket, 0), chain(n + 1, 0);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t b = elf_hash(symbols[i].first) % nbucket, idx = i + 1;
		chain[idx] = bucket[b];
		bucket[b] = idx;
	}
	for (uint32_t b = 0; b < nbucket; b++) w32(hash_off + 8 + 4 * b, bucket[b]);
	for (uint32_t c = 0; c <= n; c++) w32(hash_off + 8 + 4 * nbucket + 4 * c, chain[c]);

	// symbols and stubs (see spike2_hle.h)
	offsets.assign(n, 0);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t o = sym_off + 16 * (i + 1), stub = text_off + STUB_BYTES * i;
		w32(o, name_off[i]);
		w32(o + 4, stub);
		w32(o + 8, STUB_BYTES);
		img[o + 12] = 0x12;    // STB_GLOBAL, STT_FUNC
		w16(o + 14, 1);        // any defined section
		const uint32_t code[] = {
			0xe92d4070u,                              // push {r4, r5, r6, lr}
			0xef000000u | (comments[i] & 0xffffff),   // svc  #function
			0xe35c0000u,                              // cmp  r12, #0          (loop)
			0x0a000003u,                              // beq  done
			0xe12fff3cu,                              // blx  r12
			0xef000000u | HLE_CONT,                   // svc  #HLE_CONT
			0xeafffffau,                              // b    loop
			0xe320f000u,                              // nop
			0xe8bd8070u,                              // pop  {r4, r5, r6, pc} (done)
			0xe320f000u,                              // nop
		};
		for (uint32_t k = 0; k < 10; k++) w32(stub + 4 * k, code[k]);
		offsets[i] = stub;
	}
	// the worker routine: void *worker(void *id) - asks the host what to call, calls it, again
	worker_offset = text_off + STUB_BYTES * n;
	const uint32_t worker[] = {
		0xe92d4010u,                // push {r4, lr}
		0xe1a04000u,                // mov  r4, r0
		0xe1a00004u,                // mov  r0, r4           (loop)
		0xef000000u | HLE_WORKER,   // svc  #HLE_WORKER
		0xe35c0000u,                // cmp  r12, #0
		0x0a000001u,                // beq  out
		0xe12fff3cu,                // blx  r12
		0xeafffff9u,                // b    loop
		0xe3a00000u,                // mov  r0, #0           (out)
		0xe8bd8010u,                // pop  {r4, pc}
	};
	for (uint32_t k = 0; k < 10; k++) w32(worker_offset + 4 * k, worker[k]);
	std::memcpy(&img[str_off], strtab.data(), strtab.size());

	// versions: definition 1 is the library itself, 2.. the version names
	if (versioned) {
		for (uint32_t i = 0; i < n; i++) {
			uint16_t ndx = 1;
			for (size_t v = 0; v < version_names.size(); v++) if (version_names[v] == symbols[i].second) ndx = uint16_t(2 + v);
			w16(versym_off + 2 * (i + 1), ndx);
		}
		const uint32_t count = uint32_t(1 + version_names.size());
		for (uint32_t d = 0; d < count; d++) {
			const uint32_t o = verdef_off + 28 * d;
			const std::string &name = d == 0 ? soname : version_names[d - 1];
			w16(o, 1);                                 // vd_version
			w16(o + 2, d == 0 ? 1 : 0);                // vd_flags: VER_FLG_BASE
			w16(o + 4, uint16_t(d + 1));               // vd_ndx
			w16(o + 6, 1);                             // vd_cnt
			w32(o + 8, elf_hash(name));
			w32(o + 12, 20);                           // vd_aux
			w32(o + 16, d + 1 < count ? 28 : 0);       // vd_next
			w32(o + 20, d == 0 ? soname_off : version_off[d - 1]); // vda_name
			w32(o + 24, 0);                            // vda_next
		}
	}

	// dynamic section
	uint32_t d = dyn_off;
	auto dyn = [&](uint32_t tag, uint32_t val) { w32(d, tag); w32(d + 4, val); d += 8; };
	dyn(4, hash_off);       // DT_HASH
	dyn(5, str_off);        // DT_STRTAB
	dyn(6, sym_off);        // DT_SYMTAB
	dyn(10, uint32_t(strtab.size())); // DT_STRSZ
	dyn(11, 16);            // DT_SYMENT
	dyn(14, soname_off);    // DT_SONAME
	if (versioned) {
		dyn(0x6ffffff0, versym_off);  // DT_VERSYM
		dyn(0x6ffffffc, verdef_off);  // DT_VERDEF
		dyn(0x6ffffffd, uint32_t(1 + version_names.size())); // DT_VERDEFNUM
	}
	dyn(0, 0);
	return img;
}

// ---------------------------------------------------------------- setup and calls

spike2_hle::spike2_hle(spike2_cpu &cpu, spike2_memory &mem) : m_cpu(cpu), m_mem(mem)
{
}

spike2_hle::~spike2_hle()
{
	spike2_hle_release_gst(*this);
	spike2_hle_release_gl(*this);
}

void spike2_hle::register_handlers()
{
	m_handlers.clear();
	spike2_hle_register_egl(*this);
	spike2_hle_register_gst(*this);
	spike2_hle_register_alsa(*this);
}

void spike2_hle::start(const config &cfg, const std::vector<uint8_t> &program)
{
	m_cfg = cfg;
	m_libs.clear();
	m_funcs.clear();
	m_by_name.clear();
	m_conts.clear();
	m_workers.clear();
	m_heap = m_heap_left = 0;
	read_plt(program);
	const std::vector<import> imports = imports_of(program);
	register_handlers();

	// symbols per library, imports first, then the extra exports
	std::map<std::string, std::vector<std::pair<std::string, std::string>>> per_lib;
	std::set<std::string> seen;
	for (const auto &imp : imports) {
		const std::string lib = library_for(imp.name);
		if (lib.empty() || !seen.insert(imp.name).second) continue;
		per_lib[lib].push_back({ imp.name, imp.version });
	}
	for (const auto &e : EXTRA_EXPORTS)
		if (seen.insert(e[1]).second) per_lib[e[0]].push_back({ e[1], "" });

	for (const auto &p : PROVIDED) {
		library lib;
		lib.soname = p.soname;
		lib.paths = { std::string("/lib/") + p.soname, std::string("/usr/lib/") + p.soname };
		const auto &syms = per_lib[p.soname];
		std::vector<uint32_t> comments, offsets;
		for (const auto &s : syms) {
			function f;
			f.name = s.first;
			f.library = m_libs.size();
			auto h = m_handlers.find(s.first);
			if (h != m_handlers.end()) f.fn = h->second;
			comments.push_back(HLE_BASE + uint32_t(m_funcs.size()));
			m_by_name[f.name] = m_funcs.size();
			m_funcs.push_back(std::move(f));
		}
		lib.image = build_library(lib.soname, syms, comments, offsets, lib.worker_offset);
		for (size_t i = 0; i < syms.size(); i++) m_funcs[comments[i] - HLE_BASE].offset = offsets[i];
		log("hle: " + lib.soname + " provided by the host, " + std::to_string(syms.size()) + " functions");
		m_libs.push_back(std::move(lib));
	}
}

void spike2_hle::mapped(const std::string &guest_path, uint32_t base)
{
	for (auto &lib : m_libs)
		for (const auto &p : lib.paths)
			if (p == guest_path && !lib.base) { lib.base = base; return; }
}

uint32_t spike2_hle::address_of(const std::string &name) const
{
	auto it = m_by_name.find(name);
	if (it == m_by_name.end()) return 0;
	const function &f = m_funcs[it->second];
	const uint32_t base = m_libs[f.library].base;
	return base ? base + f.offset : 0;
}

std::string spike2_hle::name_of(uint32_t comment) const
{
	if (comment == HLE_CONT) return "a call back into the game";
	if (comment == HLE_WORKER) return "a host worker";
	const uint32_t i = comment - HLE_BASE;
	return i < m_funcs.size() ? m_funcs[i].name : "hle #" + std::to_string(i);
}

bool spike2_hle::dispatch(uint32_t comment, call &c, std::string &note)
{
	m_cpu.set_reg(12, 0); // no call to make, unless the host function asks for one
	if (comment == HLE_CONT) {
		auto &stack = m_conts[c.tid()];
		if (stack.empty()) return false;
		continuation then = std::move(stack.back());
		stack.pop_back();
		then(c);
		if (c.retry() && !c.calling()) stack.push_back(std::move(then)); // it waits: it runs again then
		return true;
	}
	if (comment == HLE_WORKER) {
		const uint32_t id = m_cpu.reg(0);
		if (id >= m_workers.size() || !m_workers[id]) return true; // no such worker: the thread ends
		m_workers[id](c);
		if (!c.calling() && !c.retry()) m_workers[id] = nullptr;
		return true;
	}
	const uint32_t i = comment - HLE_BASE;
	if (i >= m_funcs.size()) return false;
	function &f = m_funcs[i];
	f.calls++;
	// the arguments as the caller passed them, and where from (the result overwrites r0)
	std::string args;
	if (m_cfg.trace || (!f.fn && f.calls == 1))
		args = "(" + hex(c.arg(0)) + ", " + hex(c.arg(1)) + ", " + hex(c.arg(2)) + ", " + hex(c.arg(3)) + ") from " + hex(m_cpu.reg(14));
	if (f.fn) {
		f.fn(c);
		if (m_cfg.trace) note = f.name + args + " = " + hex(m_cpu.reg(0));
	} else {
		c.ret(0);
		if (f.calls == 1 || m_cfg.trace) note = "hle: " + f.name + args + " has no host implementation; returns 0";
	}
	return true;
}

uint32_t spike2_hle::alloc(uint32_t size, uint32_t align)
{
	if (!size) size = 1;
	constexpr uint32_t CHUNK = 1u << 20;
	uint32_t pad = (align - (m_heap & (align - 1))) & (align - 1);
	if (!m_heap || m_heap_left < size + pad) {
		const uint32_t len = std::max(CHUNK, (size + align + spike2_memory::PAGE_SIZE - 1) & ~(spike2_memory::PAGE_SIZE - 1));
		m_heap = m_mem.map(0, len, spike2_memory::PROT_READ | spike2_memory::PROT_WRITE);
		if (!m_heap) { m_heap_left = 0; return 0; }
		m_heap_left = len;
		pad = 0;
	}
	const uint32_t p = m_heap + pad;
	m_heap += pad + size;
	m_heap_left -= pad + size;
	return p;
}

uint32_t spike2_hle::alloc_string(const std::string &s)
{
	const uint32_t p = alloc(uint32_t(s.size() + 1), 4);
	if (p) m_mem.write(p, s.c_str(), uint32_t(s.size() + 1));
	return p;
}

uint32_t spike2_hle::call::arg(int i) const
{
	if (i < 4) return m_cpu.reg(i);
	return stack32(4 * uint32_t(i - 4));
}

uint32_t spike2_hle::call::stack32(uint32_t offset) const
{
	uint32_t v = 0;
	m_mem.read32(m_cpu.reg(13) + STUB_FRAME + offset, v);
	return v;
}

uint64_t spike2_hle::call::stack64(uint32_t offset) const
{
	return uint64_t(stack32(offset)) | (uint64_t(stack32(offset + 4)) << 32);
}

double spike2_hle::call::darg(int i) const
{
	const uint64_t bits = uint64_t(m_cpu.ext(2 * i)) | (uint64_t(m_cpu.ext(2 * i + 1)) << 32);
	double d;
	std::memcpy(&d, &bits, 8);
	return d;
}

void spike2_hle::call::set_call(uint32_t fn, const std::vector<uint32_t> &args)
{
	for (size_t k = 0; k < args.size() && k < 4; k++) m_cpu.set_reg(int(k), args[k]);
	m_cpu.set_reg(12, fn);
	m_calling = true;
}

void spike2_hle::call::call_guest(uint32_t fn, const std::vector<uint32_t> &args, continuation then)
{
	set_call(fn, args);
	m_hle.m_conts[m_tid].push_back(std::move(then));
}

void spike2_hle::call::worker_call(uint32_t fn, const std::vector<uint32_t> &args)
{
	set_call(fn, args);
}

uint32_t spike2_hle::add_worker(std::function<void (call &)> next)
{
	m_workers.push_back(std::move(next));
	return uint32_t(m_workers.size() - 1);
}

uint32_t spike2_hle::worker_entry() const
{
	for (const library &lib : m_libs)
		if (lib.base) return lib.base + lib.worker_offset;
	return 0;
}

uint32_t spike2_hle::plt(const std::string &name) const
{
	auto it = m_plt.find(name);
	return it == m_plt.end() ? 0 : it->second;
}

// The program's PLT: after a 20-byte header, an entry per .rel.plt relocation, in its order (12
// bytes, or 16 with a Thumb entry stub in front)
void spike2_hle::read_plt(const std::vector<uint8_t> &elf)
{
	m_plt.clear();
	auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= elf.size()) std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= elf.size()) std::memcpy(&v, &elf[o], 4); return v; };
	if (elf.size() < 52) return;
	const uint32_t shoff = u32(32);
	const uint16_t shentsize = u16(46), shnum = u16(48), shstrndx = u16(50);
	auto sh = [&](uint32_t i, uint32_t field) { return u32(shoff + size_t(i) * shentsize + field); };
	const uint32_t names = sh(shstrndx, 16);
	auto sec_name = [&](uint32_t i) {
		std::string s;
		for (size_t p = size_t(names) + sh(i, 0); p < elf.size() && elf[p]; p++) s.push_back(char(elf[p]));
		return s;
	};
	uint32_t plt = 0, plt_size = 0, rel = 0, rel_size = 0, dynsym = 0, dynstr = 0;
	for (uint32_t i = 1; i < shnum; i++) {
		const std::string n = sec_name(i);
		if (n == ".plt") { plt = sh(i, 12); plt_size = sh(i, 20); }
		else if (n == ".rel.plt") { rel = sh(i, 16); rel_size = sh(i, 20); dynsym = sh(sh(i, 24), 16); dynstr = sh(sh(sh(i, 24), 24), 16); }
	}
	const uint32_t count = rel_size / 8;
	if (!plt || !count || plt_size <= 20) return;
	const uint32_t entry = (plt_size - 20) / count, skip = entry == 16 ? 4 : 0;
	for (uint32_t k = 0; k < count; k++) {
		const uint32_t sym = u32(rel + 8 * k + 4) >> 8;
		std::string n;
		for (size_t p = size_t(dynstr) + u32(dynsym + 16 * sym); p < elf.size() && elf[p]; p++) n.push_back(char(elf[p]));
		if (!n.empty()) m_plt[n] = plt + 20 + entry * k + skip;
	}
}

float spike2_hle::call::farg(int i) const
{
	const uint32_t bits = m_cpu.ext(i);
	float f;
	std::memcpy(&f, &bits, 4);
	return f;
}

void spike2_hle::call::retf(float v)
{
	uint32_t bits;
	std::memcpy(&bits, &v, 4);
	m_cpu.set_ext(0, bits);
}

std::string spike2_hle::call::str(int i) const
{
	std::string s;
	const uint32_t p = arg(i);
	if (p) m_mem.read_string(p, s);
	return s;
}
