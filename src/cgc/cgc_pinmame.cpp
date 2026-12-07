// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - the PinMAME-facing side of the machine
//
// src/wpc/cgcpf.c is compiled as part of PinMAME and knows nothing about the subsystem's C++
// types; the functions below (cgc_public.h) are the whole contract between them. The machine's
// small files arrive as PinMAME ROM regions, which cgcpf.c passes in; the rest it maps from the
// ROM set itself (cgc_set), whose path cgcpf.c finds on PinMAME's ROM path.

#include "cgc_public.h"
#include "cgc_cc.h"
#include "cgc_cpu.h"
#include "cgc_fh2.h"
#include "cgc_fh2_sound.h"
#include "cgc_fh2_video.h"
#include "cgc_hle.h"
#include "cgc_linux.h"
#include "cgc_memory.h"
#include "cgc_set.h"
#include "cgc_wpc.h"
#include "cgc_wpc89.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {

struct machine
{
	explicit machine(bool armv8 = false) : cpu(memory, armv8), os(cpu, memory) {}
	cgc_set set; // first: its mappings outlive the machine that reads them
	cgc_memory memory;
	cgc_cpu cpu;
	cgc_linux os;
	std::unique_ptr<cgc_cc> cc; // Cactus Canyon's board: unhooked from os before either goes
	std::unique_ptr<cgc_wpc> wpc; // a WPC remake's board, the same way
	std::unique_ptr<cgc_fh2> fh2; // FunHouse 2.0's devices, the same way
	std::unique_ptr<cgc_fh2_video> video; // and its LCD panels, drawn by the host
	std::unique_ptr<cgc_fh2_sound> sound; // and its PinSound board
	cgc_hle hle;
	std::vector<uint8_t> hle_library;
	// FunHouse 2.0's WPC emulation board, which plays the 1990 game (FunHouse L-9) while the program
	// has it switched on
	cgc_wpc89 classic;
	uint32_t classic_frames = 0;       // its display refreshes handed to the program
	int classic_mirror = -1;           // lamp column 7 as the program was last told
	uint64_t classic_start_ns = 0;     // since when START is held with no game on, + 1 (0: it is not)
	bool classic_asked_out = false;    // the leave event went
	bool classic_told = false;         // "no ROM" is on the display
	uint64_t classic_sounds = 0;
	bool restart = false;              // the program ran its restart script
	~machine() { os.devices().set_title(nullptr); }
};

std::unique_ptr<machine> g_machine;
std::mutex g_machine_lock; // the machine coming and going (start, stop) against a memory read on another thread
bool g_log_all = false;
void (*g_log_sink)(const char *line);

void copy_text(const std::string &s, char *dst, unsigned size)
{
	if (!dst || !size) return;
	std::snprintf(dst, size, "%s", s.c_str());
}

// The switches closed while the machine is empty and shut: the optos with nothing in their beam
// (trough jam, the subway, its entry and popper, the case popper, the briefcase lock) and the coin
// door. The trough's optos (1-4) are left to the host: open while a ball blocks them
const int pf_rest[] = { 0, 5, 6, 7, 8, 9, 10, 28, 32, 33, 34, 35, 67 };

// ---- FunHouse 2.0's classic game
// The kit's WPC emulation board keeps the Williams ROM inside its firmware, which the kit's package
// ships as Intel HEX (update/fast/fh_e112_f201.hex, loaded at 0x60000000): 256 KB at 0x2F2C8, byte
// for byte PinMAME's funh_l9.rom. The board's battery RAM is a file among the program's own
const char *const CLASSIC_RAM = "/tmp/pinsound/fh_l9.ram";
constexpr uint32_t CLASSIC_ROM_SIZE = 0x40000, CLASSIC_ROM_CRC = 0xc8f90ff8, CLASSIC_ROM_AT = 0x2f2c8;

// The bytes an Intel HEX text loads, from its first data record's address on
std::vector<uint8_t> hex_image(const uint8_t *text, size_t size)
{
	std::vector<uint8_t> image;
	auto hex = [&](size_t at, int digits, uint32_t &v) {
		v = 0;
		for (int k = 0; k < digits; k++) {
			if (at + k >= size) return false;
			const uint8_t c = text[at + k];
			const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (d < 0) return false;
			v = v << 4 | uint32_t(d);
		}
		return true;
	};
	uint32_t upper = 0, base = 0;
	bool based = false;
	for (size_t i = 0; i < size; ) {
		if (text[i] != ':') { i++; continue; }
		uint32_t len, addr, type;
		if (!hex(i + 1, 2, len) || !hex(i + 3, 4, addr) || !hex(i + 7, 2, type)) break;
		const size_t data = i + 9;
		if (type == 0) {
			const uint32_t at = upper + addr;
			if (!based) { base = at; based = true; }
			if (at >= base && at - base + len <= (8u << 20)) {
				if (image.size() < at - base + len) image.resize(at - base + len, 0xff);
				for (uint32_t k = 0; k < len; k++) { uint32_t b; if (!hex(data + 2 * k, 2, b)) return image; image[at - base + k] = uint8_t(b); }
			}
		} else if (type == 4) { uint32_t hi; if (hex(data, 4, hi)) upper = hi << 16; }
		else if (type == 2) { uint32_t seg; if (hex(data, 4, seg)) upper = seg << 4; }
		else if (type == 1) break;
		i = data + 2 * len + 2;
	}
	return image;
}

// The Williams ROM in the board's firmware: where this firmware keeps it, or wherever its first
// line is found; either way only the ROM itself (by CRC) will do
bool classic_rom_in(const std::vector<uint8_t> &image, std::vector<uint8_t> &rom)
{
	auto is_rom = [&](size_t at) {
		return at + CLASSIC_ROM_SIZE <= image.size() && uint32_t(crc32(0L, image.data() + at, CLASSIC_ROM_SIZE)) == CLASSIC_ROM_CRC;
	};
	size_t at = CLASSIC_ROM_AT;
	if (!is_rom(at)) {
		static const char first[] = "0 Copyright (c) 1992, 1991, 1990 Williams";
		const size_t n = sizeof(first) - 1;
		for (at = 0; at + n <= image.size(); at++)
			if (!std::memcmp(image.data() + at, first, n) && is_rom(at)) break;
		if (at + n > image.size()) return false;
	}
	rom.assign(image.begin() + std::ptrdiff_t(at), image.begin() + std::ptrdiff_t(at + CLASSIC_ROM_SIZE));
	return true;
}

void classic_save(machine &m)
{
	if (!m.classic.on()) return;
	if (auto f = m.os.vfs().open_write(CLASSIC_RAM, true)) f->assign(m.classic.ram(), m.classic.ram() + cgc_wpc89::RAM_SIZE);
}

// After the program ran for ns: the board runs as long while it is switched on, and tells the
// program what it shows
void classic_tick(machine &m, uint64_t ns)
{
	cgc_fh2 &fh2 = *m.fh2;
	if (!fh2.emulation_on()) {
		if (m.classic.on()) { classic_save(m); m.classic.power_off(); }
		return;
	}
	if (!m.classic.loaded()) { // a set from before the classic game: its ROM is not there
		if (!m.classic_told) {
			m.classic_told = true;
			uint16_t masks[32];
			cgc_fh2::emu_text("CLASSIC ROM IS", "NOT IN THIS SET", masks);
			fh2.emu_display(masks);
		}
		return;
	}
	if (!m.classic.on()) {
		std::vector<uint8_t> ram;
		m.os.read_file(CLASSIC_RAM, ram);
		m.classic.power_on(ram.data(), ram.size());
		m.classic_frames = 0;
		m.classic_mirror = -1;
		m.classic_start_ns = 0;
		m.classic_asked_out = false;
		if (g_log_sink) g_log_sink(ram.size() == cgc_wpc89::RAM_SIZE ? "the classic game's board is on, with its battery RAM" : "the classic game's board is on: a new machine");
	}
	m.classic.run(ns);
	if (m.classic.frames() != m.classic_frames) { m.classic_frames = m.classic.frames(); fh2.emu_display(m.classic.display()); }
	const int mirror = m.classic.lamp_column(6); // 71, 74-78: the Mystery Mirror, on the mini panel
	if (mirror != m.classic_mirror) { m.classic_mirror = mirror; fh2.emu_event(0x29, 0x00, 0x06, uint8_t(mirror)); }
	// START held five seconds with no game on: back to the select screen (the kit's manual)
	if (m.classic.switch_active(13) && !m.classic.flipper_relay()) {
		if (!m.classic_start_ns) m.classic_start_ns = m.classic.now_ns() + 1;
		else if (!m.classic_asked_out && m.classic.now_ns() + 1 - m.classic_start_ns >= 5000000000ull) {
			m.classic_asked_out = true;
			fh2.emu_event(0x30, 0x00, 0x00, 0x00);
		}
	} else m.classic_start_ns = 0;
}

// what FunHouse 2.0 was started with, for its restart
std::vector<cgc_file> g_fh2_files;
std::string g_fh2_set;

} // anonymous namespace

extern "C" {

void cgc_pinmame_set_log(void (*sink)(const char *line))
{
	g_log_sink = sink;
}

void cgc_pinmame_stop(void)
{
	const std::lock_guard<std::mutex> lock(g_machine_lock);
	if (g_machine && g_machine->cc && g_log_all) std::fprintf(stderr, "[cc] %s\n", g_machine->cc->summary().c_str());
	if (g_machine && g_machine->wpc && g_log_all) std::fprintf(stderr, "[wpc] %s\n", g_machine->wpc->summary().c_str());
	g_machine.reset();
}

unsigned cgc_pinmame_read_memory(unsigned address, unsigned char *buffer, unsigned size)
{
	const std::lock_guard<std::mutex> lock(g_machine_lock);
	return buffer && size && g_machine && g_machine->memory.read_shared(address, buffer, size) ? size : 0;
}

int cgc_pinmame_running(char *reason, unsigned reason_size)
{
	if (!g_machine) { copy_text("not started", reason, reason_size); return 0; }
	if (g_machine->os.state() == cgc_linux::status::running) return 1;
	copy_text(g_machine->os.stop_reason(), reason, reason_size);
	return 0;
}

// ---------------------------------------------------------------- Pulp Fiction

int pf_pinmame_start(const cgc_file *files, unsigned count, const char *set,
                     const unsigned char *fram, unsigned fram_size, char *error, unsigned error_size)
{
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	g_log_all = std::getenv("CGC_LOG") != nullptr; // CGC_LOG=1: the subsystem's whole log on stderr
	auto m = std::make_unique<machine>();
	if (!m->memory.ok()) { copy_text("the host would not reserve the guest's 4 GB address space", error, error_size); return 0; }

	cgc_linux::config cfg;
	std::set<std::string> loaded;
	for (unsigned i = 0; i < count; i++)
		if (files[i].name && files[i].data && files[i].path && *files[i].path) {
			cfg.files.push_back({ files[i].path, files[i].data, size_t(files[i].size) });
			loaded.insert(cfg.files.back().path);
		}
	// the rest from the set, mapped: the sound banks, read as the game reads them
	if (set && *set) {
		std::string reason;
		if (!m->set.open(set, reason)) { copy_text(reason, error, error_size); return 0; }
		for (const cgc_set::entry &e : m->set.entries()) {
			if (e.name.rfind("root/", 0) != 0) continue;
			const std::string path = e.name.substr(4);
			if (!loaded.count(path)) cfg.files.push_back({ path, e.data, e.size, e.resolve });
		}
	}
	cfg.executable = "/home/ubuntu/pin/pin";
	cfg.cwd = "/home/ubuntu/pin"; // the start-up script runs it from its folder
	cfg.environment = { "HOME=/home/ubuntu", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin", "TERM=linux", "SHELL=/bin/sh", "USER=root" };
	cfg.clock_hz = CGC_CPU_HZ;
	cfg.sleep_slack_ns = 80000; // the frame loop's 930 us sleep must come out at a millisecond (cgc_linux.h)
	cfg.log = [](const std::string &line) {
		const bool stop = line.rfind("stop:", 0) == 0;
		if (g_log_all || stop) std::fprintf(stderr, "[pf] %s\n", line.c_str());
		const bool start = line.rfind("start:", 0) == 0;
		if (g_log_sink && (g_log_all || stop || start)) g_log_sink(line.c_str());
	};
	// PF_GAMELOG=<level>: the game's own logs on stderr as it writes them, a line at a time: /tmp/z4.log
	// ("z4: ", what the program does, more of it the higher the level) and /tmp/score.log ("score: ").
	// The level goes to the program as its first argument, which the machine never passes it;
	// PF_GAMELOG=default leaves it out
	if (const char *level = std::getenv("PF_GAMELOG")) {
		if (*level && std::strcmp(level, "default") != 0) cfg.arguments = { level };
		cfg.copy_out_files = { "/tmp/z4.log", "/tmp/score.log" };
		cfg.copy_out = [](const std::string &path, const uint8_t *data, size_t size) {
			static std::map<std::string, std::string> pending; // each file's line so far
			std::string &line = pending[path];
			const char *prefix = path == "/tmp/z4.log" ? "z4" : "score";
			for (size_t i = 0; i < size; i++) {
				if (data[i] == '\n') {
					std::fprintf(stderr, "%s: %s\n", prefix, line.c_str());
					line.clear();
				} else if (data[i] != '\r') line.push_back(char(data[i]));
			}
		};
	}
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine = std::move(m);
	}
	std::string reason;
	if (!g_machine->os.start(cfg, reason)) {
		if (g_log_sink) g_log_sink(("the game program does not start: " + reason).c_str());
		copy_text(reason, error, error_size);
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
		return 0;
	}
	cgc_devices &d = g_machine->os.devices();
	d.pf_set_models(true, false, false);
	if (fram && fram_size == PF_FRAM_SIZE) std::memcpy(d.pf_fram().data(), fram, PF_FRAM_SIZE);
	for (int i : pf_rest) d.pf_set_switch_index(i, true);
	return 1;
}

// Pulp Fiction's game state for a memory map (PinmameSetMemMap), which names fixed addresses. The
// program (1.02) keeps a game's ball, its player up and that player's score in a block it allocates
// as a game starts, not at the same address from one start of the program to the next. So a few
// words are answered at PF_STATE, in the program's first page, which a Linux program never has
// mapped, from where the program has them:
//   +0x00  1 while no game is on, else 0: from the program's state word (0x4503b4: 0 starting,
//          1 attract mode, 2 a game, 3 the service menu, 4 a ball search, as after START with balls
//          missing or on leaving the service menu)
//   +0x04  the ball in play, from 1 (the block's first word, from 0; the block's pointer is at
//          0x4503b8); 0 while no game is on
//   +0x08  the player up, from 1 (the block's second word, from 0); 0 while no game is on
//   +0x10  the four players' scores. The player up's is in the block (+0x1c3c); the program keeps the
//          others' in a record for each player (the first's score at 0x451c28, 0x17f8 bytes a
//          record), where a game's scores stay once it is over
// The rest a map wants is at fixed addresses: the players in the game (0x456c24; it keeps the last
// game's count once that is over), and the program's copies of its FRAM with the credits, high
// scores and settings. Other pointers to the block (0x468970, 0x4687e0) point elsewhere for a
// second or two as a ball ends.
namespace {

constexpr uint32_t PF_STATE = 0x1000, PF_STATE_SIZE = 0x20;
constexpr uint32_t PF_GAME_STATE = 0x4503b4, PF_GAME_STATE_GAME = 2;
constexpr uint32_t PF_GAME_BLOCK = 0x4503b8, PF_GAME_SCORE = 0x1c3c, PF_PLAYERS = 0x456c24;
constexpr uint32_t PF_PLAYER_SCORE = 0x451c28, PF_PLAYER_SIZE = 0x17f8;

void pf_state(cgc_memory &mem, uint32_t *state)
{
	std::memset(state, 0, PF_STATE_SIZE);
	uint32_t program_state = 0, block = 0, players = 0, ball = 0, up = 0;
	mem.read_shared(PF_GAME_STATE, &program_state, 4);
	mem.read_shared(PF_GAME_BLOCK, &block, 4);
	const bool game = program_state == PF_GAME_STATE_GAME && block && mem.read_shared(block, &ball, 4)
		&& mem.read_shared(block + 4, &up, 4) && up < 4;
	if (game) mem.read_shared(PF_PLAYERS, &players, 4);
	state[0] = program_state == PF_GAME_STATE_GAME ? 0 : 1;
	state[1] = game ? ball + 1 : 0;
	state[2] = game ? up + 1 : 0;
	for (uint32_t n = 0; n < 4; n++) {
		if (game && n >= players) continue; // not in this game
		const uint32_t at = game && n == up ? block + PF_GAME_SCORE : PF_PLAYER_SCORE + n * PF_PLAYER_SIZE;
		mem.read_shared(at, &state[4 + n], 4);
	}
}

} // anonymous namespace

unsigned pf_pinmame_read_memory(unsigned address, unsigned char *buffer, unsigned size)
{
	const std::lock_guard<std::mutex> lock(g_machine_lock);
	if (!buffer || !size || !g_machine) return 0;
	if (address >= PF_STATE && uint64_t(address) + size <= PF_STATE + PF_STATE_SIZE) {
		uint32_t state[PF_STATE_SIZE / 4];
		pf_state(g_machine->memory, state);
		std::memcpy(buffer, reinterpret_cast<const unsigned char *>(state) + (address - PF_STATE), size);
		return size;
	}
	return g_machine->memory.read_shared(address, buffer, size) ? size : 0;
}

int pf_pinmame_run(int cycles)
{
	// the program waits on the PRU's done bit for well under a millisecond: answer between slices
	constexpr int SLICE = CGC_CPU_HZ / 50000; // 20 us
	for (int left = cycles; g_machine && left > 0 && g_machine->os.state() == cgc_linux::status::running;) {
		const int n = left < SLICE ? left : SLICE;
		g_machine->os.run(n);
		g_machine->os.devices().pf_poll(g_machine->os.now_ns());
		left -= n;
	}
	return cycles;
}

unsigned pf_pinmame_fram(unsigned char *dst, unsigned capacity)
{
	if (!g_machine) return 0;
	const std::vector<uint8_t> &fram = g_machine->os.devices().pf_fram();
	if (dst && fram.size() <= capacity) std::memcpy(dst, fram.data(), fram.size());
	return unsigned(fram.size());
}

const char *pf_pinmame_switch_name(int index)
{
	static std::string names[PF_SWITCHES];
	if (index < 0 || index >= PF_SWITCHES) return "";
	if (g_machine) names[index] = g_machine->os.devices().pf_switch_name(index);
	return names[index].c_str();
}

int pf_pinmame_switch_closed(int index)
{
	return g_machine && g_machine->os.devices().pf_switch_index_closed(index) ? 1 : 0;
}

void pf_pinmame_set_switch(int index, int closed)
{
	if (g_machine && index >= 0 && index < PF_SWITCHES) g_machine->os.devices().pf_set_switch_index(index, closed != 0);
}

void pf_pinmame_outputs(unsigned char *image, unsigned char *bbox, unsigned char *pwm)
{
	if (!g_machine) {
		if (image) std::memset(image, 0, 39);
		if (bbox) std::memset(bbox, 0, 3);
		if (pwm) std::memset(pwm, 0, 5 * 16);
		return;
	}
	const cgc_devices &d = g_machine->os.devices();
	if (image) std::memcpy(image, d.pf_outputs(), 39);
	if (bbox) std::memcpy(bbox, d.pf_bbox(), 3);
	if (pwm) for (int p = 0; p < 5; p++) std::memcpy(pwm + 16 * p, d.pf_pwm(p), 16);
}

void pf_pinmame_lamp_levels(unsigned char *levels)
{
	for (int n = 0; n < cgc_devices::PF_LAMP_LEVELS; n++)
		levels[n] = g_machine ? g_machine->os.devices().pf_lamp_level(n) : 0;
}

void pf_pinmame_digits(int display, unsigned *segments)
{
	const uint32_t *digits = g_machine ? g_machine->os.devices().pf_digits(display) : nullptr;
	for (int k = 0; k < 7; k++) segments[k] = digits ? digits[k] : 0;
}

int pf_pinmame_briefcase(void)
{
	return g_machine ? g_machine->os.devices().pf_briefcase_position() : -1;
}

unsigned pf_pinmame_audio_rate(void)
{
	return g_machine ? g_machine->os.devices().pf_audio_rate() : 48000;
}

unsigned pf_pinmame_audio(short *dst, unsigned frames)
{
	return g_machine && dst ? unsigned(g_machine->os.devices().pf_audio_take(dst, frames)) : 0;
}

// ---------------------------------------------------------------- Cactus Canyon

namespace {

// The set's files: the ones PinMAME loaded as ROMs, then the rest mapped from the set itself
bool add_set_files(machine &m, cgc_linux::config &cfg, const cgc_file *files, unsigned count, const char *set, std::string &error)
{
	std::set<std::string> loaded;
	for (unsigned i = 0; i < count; i++)
		if (files[i].name && files[i].data && files[i].path && *files[i].path) {
			cfg.files.push_back({ files[i].path, files[i].data, size_t(files[i].size) });
			loaded.insert(cfg.files.back().path);
		}
	if (set && *set) {
		if (!m.set.open(set, error)) return false;
		for (const cgc_set::entry &e : m.set.entries()) {
			if (e.name.rfind("root/", 0) != 0) continue;
			const std::string path = e.name.substr(4);
			if (!loaded.count(path)) cfg.files.push_back({ path, e.data, e.size, e.resolve });
		}
	}
	return true;
}

// The game's own logs, a line at a time, on stderr with a prefix each
void copy_out_lines(const std::string &path, const uint8_t *data, size_t size, const char *prefix)
{
	static std::map<std::string, std::string> pending; // each file's line so far
	std::string &line = pending[path];
	for (size_t i = 0; i < size; i++) {
		if (data[i] == '\n') {
			std::fprintf(stderr, "%s: %s\n", prefix, line.c_str());
			line.clear();
		} else if (data[i] != '\r') line.push_back(char(data[i]));
	}
}

} // anonymous namespace

int cc_pinmame_start(const cgc_file *files, unsigned count, const char *set,
                     const unsigned char *fram, unsigned fram_size, char *error, unsigned error_size)
{
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	g_log_all = std::getenv("CGC_LOG") != nullptr;
	auto m = std::make_unique<machine>();
	if (!m->memory.ok()) { copy_text("the host would not reserve the guest's 4 GB address space", error, error_size); return 0; }

	cgc_linux::config cfg;
	std::string reason;
	if (!add_set_files(*m, cfg, files, count, set, reason)) { copy_text(reason, error, error_size); return 0; }
	// service.sh: cd /home/debian/pin, LD_LIBRARY_PATH=./lib, nice -n -20 ./pin (1.1.6 and 1.1.7, on CGC
	// OS: cd /opt/pin, chrt -f 99 ./pin). SDL's audio goes to OSS (/dev/dsp), the one sound device modelled
	cfg.executable = "/home/debian/pin/pin";
	cfg.cwd = "/home/debian/pin";
	for (unsigned i = 0; i < count; i++)
		if (files[i].path && !std::strcmp(files[i].path, "/opt/pin/pin")) { cfg.executable = "/opt/pin/pin"; cfg.cwd = "/opt/pin"; }
	cfg.environment = { "HOME=/root", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin", "TERM=linux", "SHELL=/bin/sh",
		"USER=root", "LD_LIBRARY_PATH=./lib:", "SDL_AUDIODRIVER=dsp" };
	cfg.clock_hz = CGC_CPU_HZ;
	cfg.sleep_slack_ns = 80000; // Linux's timer slack and wake-up latency, as for Pulp Fiction
	cfg.log = [](const std::string &line) {
		const bool stop = line.rfind("stop:", 0) == 0;
		if (g_log_all || stop) std::fprintf(stderr, "[cc] %s\n", line.c_str());
		const bool start = line.rfind("start:", 0) == 0;
		if (g_log_sink && (g_log_all || stop || start)) g_log_sink(line.c_str());
	};
	// CC_GAMELOG=<level>: the game's own log, /tmp/z5.log, on stderr as it writes it ("z5: "). The
	// level goes to the program as its first argument (z5_main: zerr_powerup's level), which the
	// machine never passes it; CC_GAMELOG=default leaves it out
	if (const char *level = std::getenv("CC_GAMELOG")) {
		if (*level && std::strcmp(level, "default") != 0) cfg.arguments = { level };
		cfg.copy_out_files = { "/tmp/z5.log" };
		cfg.copy_out = [](const std::string &path, const uint8_t *data, size_t size) { copy_out_lines(path, data, size, "z5"); };
	}
	m->cc = std::make_unique<cgc_cc>(cfg.log, [mem = &m->memory](uint32_t addr, void *dst, uint32_t len) { return mem->read(addr, dst, len); },
		[mem = &m->memory](uint32_t addr, const void *src, uint32_t len) { return mem->write(addr, src, len); });
	if (fram && fram_size == CC_FRAM_SIZE) std::memcpy(m->cc->fram().data(), fram, CC_FRAM_SIZE);
	m->os.devices().set_title(m->cc.get());
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine = std::move(m);
	}
	if (!g_machine->os.start(cfg, reason)) {
		if (g_log_sink) g_log_sink(("the game program does not start: " + reason).c_str());
		copy_text(reason, error, error_size);
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
		return 0;
	}
	return 1;
}

int cc_pinmame_run(int cycles)
{
	// the board is the program's own I/O (memory-mapped): nothing to answer between slices
	constexpr int SLICE = CGC_CPU_HZ / 1000; // 1 ms
	for (int left = cycles; g_machine && left > 0 && g_machine->os.state() == cgc_linux::status::running;) {
		const int n = left < SLICE ? left : SLICE;
		g_machine->os.run(n);
		left -= n;
	}
	return cycles;
}

unsigned cc_pinmame_fram(unsigned char *dst, unsigned capacity)
{
	if (!g_machine || !g_machine->cc) return 0;
	const std::vector<uint8_t> &fram = g_machine->cc->fram();
	if (dst && fram.size() <= capacity) std::memcpy(dst, fram.data(), fram.size());
	return unsigned(fram.size());
}

int cc_pinmame_adjustment(int n)
{
	if (!g_machine || !g_machine->cc || n < 0) return -1;
	const std::vector<uint8_t> &fram = g_machine->cc->fram();
	const size_t at = 0xC00 + 2 * size_t(n);
	return at + 1 < fram.size() ? fram[at] | fram[at + 1] << 8 : -1;
}

void cc_pinmame_set_switch(int no, int closed)
{
	if (g_machine && g_machine->cc) g_machine->cc->set_switch(no, closed != 0);
}

int cc_pinmame_switch_closed(int no)
{
	return g_machine && g_machine->cc && g_machine->cc->switch_closed(no) ? 1 : 0;
}

void cc_pinmame_outputs(unsigned char *pic, unsigned char *cabinet)
{
	const cgc_cc *cc = g_machine ? g_machine->cc.get() : nullptr;
	if (pic) { if (cc) std::memcpy(pic, cc->pic_packet(), CC_PIC_PACKET); else std::memset(pic, 0, CC_PIC_PACKET); }
	if (cabinet) { if (cc) std::memcpy(cabinet, cc->cabinet_outputs(), 2); else std::memset(cabinet, 0, 2); }
}

void cc_pinmame_output_history(unsigned *history)
{
	const cgc_cc *cc = g_machine ? g_machine->cc.get() : nullptr;
	for (int n = 0; n < CC_OUTPUTS; n++) history[n] = cc ? cc->history(n) : 0;
}

void cc_pinmame_rgb(unsigned char *rgb)
{
	const cgc_cc *cc = g_machine ? g_machine->cc.get() : nullptr;
	for (int n = 0; n < CC_RGB_CHANNELS; n++) rgb[n] = cc ? cc->rgb(n) : 0;
}

int cc_pinmame_command(int cmd)
{
	return g_machine && g_machine->cc ? g_machine->cc->command_arg(cmd) : -1;
}

void cc_pinmame_j118(unsigned char *rgb)
{
	for (int c = 0; c < 3; c++) rgb[c] = g_machine && g_machine->cc ? g_machine->cc->j118(c) : 0;
}

void cc_pinmame_saloon(unsigned char *state)
{
	std::memset(state, 0, CC_SALOON_STATE);
	if (!g_machine || !g_machine->cc) return;
	const cgc_cc::saloon_state &s = g_machine->cc->saloon();
	state[0] = s.present ? 1 : 0;
	state[1] = s.position;
	state[2] = s.status;
	state[3] = s.command;
	std::memcpy(state + 4, s.lamps, cgc_cc::SALOON_LAMPS);
}

unsigned cc_pinmame_display(unsigned char *rgba, unsigned *width, unsigned *height)
{
	if (!g_machine) return 0;
	cgc_devices &d = g_machine->os.devices();
	const unsigned shown = unsigned(d.pf_drm_shown());
	if (!rgba || !shown) return shown;
	static std::vector<uint8_t> frame;
	uint32_t w = 0, h = 0;
	if (!d.pf_drm_frame(frame, w, h)) return 0;
	if (width && height && *width && *height && (w != *width || h != *height)) { *width = w; *height = h; return 0; }
	std::memcpy(rgba, frame.data(), frame.size());
	if (width) *width = w;
	if (height) *height = h;
	return shown;
}

unsigned cc_pinmame_audio_rate(void)
{
	return g_machine ? g_machine->os.devices().pf_audio_rate() : 48000;
}

unsigned cc_pinmame_audio(short *dst, unsigned frames)
{
	return g_machine && dst ? unsigned(g_machine->os.devices().pf_audio_take(dst, frames)) : 0;
}

// ---------------------------------------------------------------- the WPC remakes (emumm)

int wpc_pinmame_start(const cgc_wpc_title *title, const cgc_file *files, unsigned count, const char *set,
                      const unsigned char *fram, unsigned fram_size, char *error, unsigned error_size)
{
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	if (!title || !title->program) { copy_text("no title", error, error_size); return 0; }
	g_log_all = std::getenv("CGC_LOG") != nullptr;
	auto m = std::make_unique<machine>();
	if (!m->memory.ok()) { copy_text("the host would not reserve the guest's 4 GB address space", error, error_size); return 0; }

	cgc_linux::config cfg;
	std::string reason;
	if (!add_set_files(*m, cfg, files, count, set, reason)) { copy_text(reason, error, error_size); return 0; }
	// service.sh: cd /home/debian/emumm, gpio.sh, spi.sh, LD_LIBRARY_PATH=./lib, nice -n -20 ./emumm.
	// SDL's audio goes to OSS (/dev/dsp), the one sound device modelled
	const std::string program = title->program;
	cfg.executable = program;
	cfg.cwd = program.substr(0, program.rfind('/'));
	cfg.environment = { "HOME=/root", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin", "TERM=linux", "SHELL=/bin/sh",
		"USER=root", "LD_LIBRARY_PATH=./lib:", "SDL_AUDIODRIVER=dsp" };
	cfg.clock_hz = CGC_CPU_HZ;
	cfg.sleep_slack_ns = 80000; // Linux's timer slack and wake-up latency, as for Pulp Fiction
	cfg.log = [](const std::string &line) {
		const bool stop = line.rfind("stop:", 0) == 0;
		if (g_log_all || stop) std::fprintf(stderr, "[wpc] %s\n", line.c_str());
		const bool start = line.rfind("start:", 0) == 0;
		if (g_log_sink && (g_log_all || stop || start)) g_log_sink(line.c_str());
	};
	// WPC_GAMELOG=<level>: the game's own log, /tmp/z4.log, on stderr as it writes it ("z4: "), the
	// level the program's first argument (WPC_GAMELOG=default leaves it out)
	if (const char *level = std::getenv("WPC_GAMELOG")) {
		if (*level && std::strcmp(level, "default") != 0) cfg.arguments = { level };
		cfg.copy_out_files = { "/tmp/z4.log" };
		cfg.copy_out = [](const std::string &path, const uint8_t *data, size_t size) { copy_out_lines(path, data, size, "z4"); };
	}
	cgc_wpc_build build;
	build.format = title->map_format ? cgc_wpc_build::MAP_SAM : cgc_wpc_build::MAP_INT;
	build.pic_data = title->pic_data;
	build.pic_switch_first = title->pic_switch_first;
	build.pic_first = title->pic_first;
	build.pic_map = title->pic_map;
	build.pic_map_count = title->pic_map_count;
	build.map_pointers = title->map_pointers;
	build.cabinet_map = title->cabinet_map;
	build.system_map = title->system_map;
	build.system_map_count = title->system_map_count;
	build.entry_size = title->entry_size ? title->entry_size : 8;
	build.cp_key = title->cp_key;
	m->wpc = std::make_unique<cgc_wpc>(build, cfg.log, [mem = &m->memory](uint32_t addr, void *dst, uint32_t len) { return mem->read(addr, dst, len); });
	if (fram && fram_size == WPC_REMAKE_FRAM_SIZE) std::memcpy(m->wpc->fram().data(), fram, WPC_REMAKE_FRAM_SIZE);
	m->os.devices().set_title(m->wpc.get());
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine = std::move(m);
	}
	if (!g_machine->os.start(cfg, reason)) {
		if (g_log_sink) g_log_sink(("the game program does not start: " + reason).c_str());
		copy_text(reason, error, error_size);
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
		return 0;
	}
	return 1;
}

int wpc_pinmame_run(int cycles)
{
	return cc_pinmame_run(cycles); // the board is memory-mapped: the same 1 ms slices
}

unsigned wpc_pinmame_fram(unsigned char *dst, unsigned capacity)
{
	if (!g_machine || !g_machine->wpc) return 0;
	const std::vector<uint8_t> &fram = g_machine->wpc->fram();
	if (dst && fram.size() <= capacity) std::memcpy(dst, fram.data(), fram.size());
	return unsigned(fram.size());
}

void wpc_pinmame_set_switches(const unsigned char *matrix, const unsigned char *system)
{
	if (g_machine && g_machine->wpc && matrix && system) g_machine->wpc->set_switches(matrix, system);
}

void wpc_pinmame_outputs(unsigned char *pic, unsigned char *cabinet)
{
	const cgc_wpc *wpc = g_machine ? g_machine->wpc.get() : nullptr;
	if (pic) { if (wpc) std::memcpy(pic, wpc->pic_packet(), WPC_REMAKE_PIC_PACKET); else std::memset(pic, 0, WPC_REMAKE_PIC_PACKET); }
	if (cabinet) { if (wpc) std::memcpy(cabinet, wpc->cabinet_outputs(), 2); else std::memset(cabinet, 0, 2); }
}

unsigned wpc_pinmame_display(unsigned char *rgba, unsigned *width, unsigned *height)
{
	return cc_pinmame_display(rgba, width, height); // the machine's DRM picture, whichever title
}

unsigned wpc_pinmame_audio_rate(void)
{
	return cc_pinmame_audio_rate();
}

unsigned wpc_pinmame_audio(short *dst, unsigned frames)
{
	return cc_pinmame_audio(dst, frames);
}

} // extern "C"

// ---------------------------------------------------------------- FunHouse 2.0

namespace {
// the Pi 4 (BCM2711, Cortex-A72) under its 32-bit 5.10 kernel, as /proc/cpuinfo has it
std::string pi4_cpuinfo(int cpus)
{
	std::string s;
	for (int n = 0; n < cpus; n++)
		s += "processor\t: " + std::to_string(n) + "\nmodel name\t: ARMv7 Processor rev 3 (v7l)\nBogoMIPS\t: 108.00\n"
			"Features\t: half thumb fastmult vfp edsp neon vfpv3 tls vfpv4 idiva idivt vfpd32 lpae evtstrm crc32\n"
			"CPU implementer\t: 0x41\nCPU architecture: 7\nCPU variant\t: 0x0\nCPU part\t: 0xd08\nCPU revision\t: 3\n\n";
	return s + "Hardware\t: BCM2711\nRevision\t: c03111\nSerial\t\t: 100000000000000\nModel\t\t: Raspberry Pi 4 Model B Rev 1.1\n";
}
} // anonymous namespace

extern "C" {

int fh2_pinmame_start(const cgc_file *files, unsigned count, const char *set,
                      const unsigned char *nv, unsigned nv_size, char *error, unsigned error_size)
{
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	g_log_all = std::getenv("CGC_LOG") != nullptr;
	{ // kept for the program's restart (it leaves the classic game that way)
		const std::vector<cgc_file> kept(files, files + (files ? count : 0));
		const std::string kept_set = set ? set : "";
		g_fh2_files = kept;
		g_fh2_set = kept_set;
		files = g_fh2_files.empty() ? nullptr : g_fh2_files.data();
		set = g_fh2_set.c_str();
	}
	auto m = std::make_unique<machine>(true); // ARMv8-A AArch32
	if (!m->memory.ok()) { copy_text("the host would not reserve the guest's 4 GB address space", error, error_size); return 0; }

	cgc_linux::config cfg;
	std::string reason;
	if (!add_set_files(*m, cfg, files, count, set, reason)) { copy_text(reason, error, error_size); return 0; }
	// the classic game: the Williams ROM out of the emulation board's firmware, as the kit ships it
	for (const auto &f : cfg.files) {
		if (f.path.rfind("/update/fast/", 0) != 0 || f.path.size() < 5 || f.path.compare(f.path.size() - 4, 4, ".hex") != 0) continue;
		const uint8_t *data = f.resolve ? f.resolve(f.data) : f.data;
		std::vector<uint8_t> rom;
		if (data && classic_rom_in(hex_image(data, f.size), rom) && m->classic.load(rom.data(), rom.size())) {
			if (g_log_sink) g_log_sink(("the classic game: FunHouse L-9, from " + f.path).c_str());
			break;
		}
		if (g_log_sink) g_log_sink(("no FunHouse L-9 ROM in " + f.path).c_str());
	}
	if (!m->classic.loaded() && g_log_sink) g_log_sink("the set has no classic game (update/fast/*.hex): Original on the select screen will say so");
	// run.sh: rsync pinball/* to /opt, then cd /opt/ && ./pinterface. No display server: SDL's dummy
	// video driver, and no SDL audio (the sound is PinSound's)
	cfg.executable = "/opt/pinterface";
	cfg.cwd = "/opt";
	cfg.environment = { "HOME=/root", "PATH=/usr/bin:/usr/sbin:/bin:/sbin", "TERM=linux", "SHELL=/bin/sh", "USER=root",
		"SDL_VIDEODRIVER=dummy", "SDL_AUDIODRIVER=dummy" };
	cfg.clock_hz = CGC_CPU_HZ;
	// the Pi 4: half thumb fastmult vfp edsp neon vfpv3 tls vfpv4 idiva idivt vfpd32 lpae evtstrm
	cfg.hwcap = 0x2 | 0x4 | 0x10 | 0x40 | 0x80 | 0x1000 | 0x2000 | 0x8000 | 0x10000 | 0x20000 | 0x40000 | 0x80000 | 0x100000 | 0x200000;
	cfg.uname_release = "5.10.92-v7l+";
	cfg.uname_node = "buildroot";
	cfg.nprocs = 4;
	cfg.cpuinfo = pi4_cpuinfo(cfg.nprocs);
	cfg.sockets = true; // the PinSound XL daemon, on 127.0.0.1:2222
	// the clips: the game opens the Pi's hardware decoder (V4L2 M2M) by name, which fails here, and its
	// fallback opens FFmpeg's software one but never gets a frame from it. FFmpeg's own decoder, asked
	// for in the first place, decodes them on the emulated CPU
	cfg.program_strings = { { "h264_v4l2m2m", "h264" } };
	// the LCD panels: SDL's renderer calls are the host's, from a library preloaded before SDL
	machine *raw = m.get();
	m->video = std::make_unique<cgc_fh2_video>(m->memory, [raw](const std::string &path, std::vector<uint8_t> &bytes) { return raw->os.read_file(path, bytes); });
	m->video->add_functions(m->hle);
	// the classic game's display loop draws as fast as the panels take frames (Rudy's Nightmare
	// paces itself, 25 a second): a present waits for the next 60 Hz blank while the board is on
	m->video->presented = [raw]() {
		if (!raw->fh2 || !raw->fh2->emulation_on()) return;
		const uint64_t frame = 16666667;
		raw->os.sleep_caller_until((raw->os.now_ns() / frame + 1) * frame);
	};
	// system(): the program has no shell here. It stops the sound daemon and runs its own restart
	// script (after the classic game, or START held five seconds): the restart is ours to do
	m->hle.add("system", [raw](cgc_hle::call &c) {
		const std::string command = c.arg(0) ? c.str(0) : std::string();
		if (g_log_sink) g_log_sink(("the program runs: " + command).c_str());
		if (command.find("S90pinball restart") != std::string::npos) raw->restart = true;
		c.ret(0);
	});
	m->hle_library = m->hle.build("libcgc_fh2.so");
	cfg.files.push_back({ "/usr/lib/libcgc_fh2.so", m->hle_library.data(), m->hle_library.size() });
	cfg.environment.push_back("LD_PRELOAD=/usr/lib/libcgc_fh2.so");
	cfg.hle = [raw](uint32_t comment) { return raw->hle.dispatch(comment, raw->cpu, raw->memory); };
	cfg.census = std::getenv("CGC_CENSUS") != nullptr;
	cfg.log = [](const std::string &line) {
		const bool stop = line.rfind("stop:", 0) == 0;
		if (g_log_all || stop) std::fprintf(stderr, "[fh2] %s\n", line.c_str());
		const bool start = line.rfind("start:", 0) == 0;
		if (g_log_sink && (g_log_all || stop || start)) g_log_sink(line.c_str());
	};

	// the FAST board answers ID: with one of the serials the program allowlists: the first it carries
	std::string identity;
	for (const auto &f : cfg.files)
		if (f.path == cfg.executable) {
			const uint8_t *data = f.resolve ? f.resolve(f.data) : f.data;
			if (data) identity = cgc_fh2::identity_in(data, f.size);
		}
	if (identity.empty()) { copy_text("no FAST board identity in " + cfg.executable, error, error_size); return 0; }
	m->fh2 = std::make_unique<cgc_fh2>(m->memory);
	m->fh2->set_identity(identity);
	m->fh2->set_log(cfg.log);
	m->video->log = cfg.log;
	// the sound packs, on the USB stick at /mnt as on the machine: the kit's own and the classic
	// game's. The cues the game names reach the board, and so do the bytes the classic ROM writes
	// to its sound board (the board plays them once the game has made it a WPC89 one)
	m->sound = std::make_unique<cgc_fh2_sound>();
	m->sound->log = cfg.log;
	for (const auto &f : cfg.files) {
		if (f.path.rfind("/mnt/", 0) != 0 || f.path.size() < 12 || f.path.compare(f.path.size() - 7, 7, ".pspack") != 0) continue;
		const uint8_t *data = f.resolve ? f.resolve(f.data) : f.data;
		std::string why;
		if (data && m->sound->open_pack(data, f.size, why)) continue;
		if (g_log_sink) g_log_sink(("sound pack " + f.path + ": " + why).c_str());
	}
	cgc_fh2_sound *sound = m->sound.get();
	m->fh2->on_sound = [sound](const std::string &line) { sound->command(line); };
	m->classic.on_sound = [raw, sound](uint8_t command) {
		if (g_log_all && raw->classic_sounds < 400) std::fprintf(stderr, "[fh2] classic sound %02x\n", command);
		raw->classic_sounds++;
		sound->wpc(command);
	};
	m->os.devices().set_title(m->fh2.get());

	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine = std::move(m);
	}
	if (!g_machine->os.start(cfg, reason)) {
		if (g_log_sink) g_log_sink(("the game program does not start: " + reason).c_str());
		copy_text(reason, error, error_size);
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
		return 0;
	}
	// the EEPROM: one file an adjustment under /tmp/pinsound/eeprom, which the game creates without
	// its parent. A new machine has the game's own defaults, the kit's: the game-select screen
	// (adjustment 45, ENABLE 1.0, on) and Original picked on it
	cgc_vfs &vfs = g_machine->os.vfs();
	if (nv && nv_size && !vfs.load(nv, nv_size) && g_log_sink) g_log_sink("the NVRAM is not FunHouse 2.0's: a new machine");
	vfs.make_directory("/tmp/pinsound");
	vfs.make_directory("/tmp/pinsound/eeprom");
	return 1;
}

int fh2_pinmame_run(int cycles)
{
	if (!g_machine || g_machine->os.state() != cgc_linux::status::running) return cycles;
	const uint64_t before = g_machine->os.now_ns();
	g_machine->os.run(cycles);
	if (g_machine->fh2) classic_tick(*g_machine, g_machine->os.now_ns() - before);
	if (g_machine->restart) {
		// the program's restart script: the same machine again, with what it wrote (its EEPROM, the
		// classic game's RAM) and the switches as they stand - back at the select screen
		classic_save(*g_machine);
		const std::vector<uint8_t> nv = g_machine->os.vfs().save();
		std::vector<bool> closed(FH2_SWITCHES + 1, false);
		for (int r = 1; r <= FH2_SWITCHES; r++) closed[size_t(r)] = g_machine->fh2 && g_machine->fh2->switch_closed(r);
		const std::vector<cgc_file> files = g_fh2_files;
		const std::string set = g_fh2_set;
		char error[256] = "";
		if (g_log_sink) g_log_sink("the program restarts");
		if (fh2_pinmame_start(files.empty() ? nullptr : files.data(), unsigned(files.size()), set.c_str(), nv.data(), unsigned(nv.size()), error, sizeof(error))) {
			for (int r = 1; r <= FH2_SWITCHES; r++)
				if (closed[size_t(r)]) g_machine->fh2->set_switch(r, true, 0);
		} else if (g_log_sink) g_log_sink(error);
	}
	return cycles;
}

int fh2_pinmame_classic(void)
{
	return g_machine && g_machine->classic.on() ? 1 : 0;
}

void fh2_pinmame_classic_switch(int no, int active)
{
	if (g_machine) g_machine->classic.set_switch(no, active != 0);
}

void fh2_pinmame_classic_cabinet(int bits)
{
	if (g_machine) g_machine->classic.set_cabinet(uint8_t(bits));
}

int fh2_pinmame_classic_solenoid(int no)
{
	return g_machine && g_machine->classic.on() && g_machine->classic.solenoid(no) ? 1 : 0;
}

int fh2_pinmame_classic_lamps(int column)
{
	return g_machine && g_machine->classic.on() ? g_machine->classic.lamp_column(column) : 0;
}

int fh2_pinmame_classic_gi(int n)
{
	return g_machine && g_machine->classic.on() ? g_machine->classic.gi(n) : 0;
}

int fh2_pinmame_classic_flippers(void)
{
	return g_machine && g_machine->classic.on() && g_machine->classic.flipper_relay() ? 1 : 0;
}

unsigned fh2_pinmame_nvram(unsigned char *dst, unsigned capacity)
{
	if (!g_machine) return 0;
	classic_save(*g_machine);
	const std::vector<uint8_t> block = g_machine->os.vfs().save();
	if (dst && block.size() <= capacity) std::memcpy(dst, block.data(), block.size());
	return unsigned(block.size());
}

void fh2_pinmame_set_switch(int roster, int closed)
{
	if (g_machine && g_machine->fh2) g_machine->fh2->set_switch(roster, closed != 0, g_machine->os.now_ns());
}

int fh2_pinmame_switch_closed(int roster)
{
	return g_machine && g_machine->fh2 && g_machine->fh2->switch_closed(roster) ? 1 : 0;
}

int fh2_pinmame_driver(int n)
{
	if (!g_machine || !g_machine->fh2) return 0;
	const bool pulsed = g_machine->fh2->take_pulses(n) != 0;
	return g_machine->fh2->driver_on(n, g_machine->os.now_ns()) || pulsed ? 1 : 0;
}

int fh2_pinmame_lamp(int n)
{
	return g_machine && g_machine->fh2 && g_machine->fh2->lamp_on(n) ? 1 : 0;
}

int fh2_pinmame_gi(int n)
{
	return g_machine && g_machine->fh2 ? g_machine->fh2->gi_level(n) : 0;
}

unsigned fh2_pinmame_watchdogs(void)
{
	return g_machine && g_machine->fh2 ? unsigned(g_machine->fh2->watchdogs()) : 0;
}

void fh2_pinmame_audio(short *dst, unsigned frames)
{
	if (g_machine && g_machine->sound) g_machine->sound->mix(dst, frames);
	else std::memset(dst, 0, size_t(frames) * 4);
}

unsigned fh2_pinmame_display(int display, unsigned char *rgba, unsigned *width, unsigned *height)
{
	uint32_t w = 0, h = 0;
	uint64_t frames = 0;
	const uint32_t *px = g_machine && g_machine->video ? g_machine->video->shown(display, w, h, frames) : nullptr;
	if (width) *width = w;
	if (height) *height = h;
	if (px && rgba)
		for (size_t i = 0, n = size_t(w) * h; i < n; i++) {
			const uint32_t p = px[i];
			rgba[4 * i] = uint8_t(p >> 16); rgba[4 * i + 1] = uint8_t(p >> 8); rgba[4 * i + 2] = uint8_t(p); rgba[4 * i + 3] = 255;
		}
	return unsigned(frames);
}

} // extern "C"
