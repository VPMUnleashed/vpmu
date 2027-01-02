// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the PinMAME-facing side of the machine
//
// src/wpc/spike2.c is compiled as part of PinMAME and knows nothing about the subsystem's C++
// types; the functions below (spike2_public.h) are the whole contract between them. The machine's
// small files arrive as PinMAME ROM regions, which spike2.c passes in; the rest it maps from the
// ROM set itself (spike2_set), whose path spike2.c finds on PinMAME's ROM path.

#include "spike2_public.h"
#include "spike2_cpu.h"
#include "spike2_linux.h"
#include "spike2_memory.h"
#include "spike2_paths.h"
#include "spike2_saves.h"
#include "spike2_set.h"
#include "spike2_tv_stills.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#else
#include <dlfcn.h>
#endif

namespace {

// A set can carry a program that chooses the code, and its list of codes: it runs before the game, writes the index of
// the code chosen (a line) and exits; the game then runs with that code. A set keeps code N > 0 under code<N>/: the
// files that are not the first code's
const char MENU_PROGRAM[] = "/usr/local/codeselect/codeselect";
const char MENU_CONF[] = "/usr/local/codeselect/images.conf";
const char MENU_CHOICE[] = "/var/volatile/codeselect.choice";
const char MENU_LAST[] = "/data/codeselect.last"; // its last choice, kept with the NVRAM
// Nothing pressed this long while it runs (its countdown turned off, or it hangs): VPMU ends it and starts the code it
// would have, its last choice or the list's default. SPIKE2_CHOOSER_IDLE=<seconds>: another limit, for tests
const uint64_t CHOOSER_IDLE_NS = 60ull * 1000000000ull;

struct machine
{
	std::shared_ptr<spike2_set> set = std::make_shared<spike2_set>(); // first: its mappings outlive the machine that reads them
	spike2_memory memory;
	spike2_cpu cpu{ memory };
	spike2_linux os{ cpu, memory };
	std::vector<uint8_t> lcd = std::vector<uint8_t>(size_t(SPIKE2_LCD_WIDTH) * SPIKE2_LCD_HEIGHT * 4, 0);
	unsigned lcd_frames = 0;
	std::vector<uint8_t> mini = std::vector<uint8_t>(size_t(SPIKE2_MINI_WIDTH) * SPIKE2_MINI_HEIGHT * 4, 0);
	unsigned mini_frames = 0;
	// While the program that chooses the code runs: the game's start, made once it has chosen, and the other codes'
	// own files
	bool menu = false;
	spike2_linux::config game;
	std::map<unsigned, std::vector<spike2_linux::memory_file>> codes;
	// A game that program started: the program's own start, to go back to it when BACK is held that long on the coin
	// door (its list's back_hold=; 0: never), and since when it is held
	bool from_menu = false;
	spike2_linux::config menu_start;
	unsigned back_hold_ms = 0;
	uint64_t back_since_ns = 0;
	const spike2_devices::switch_info *back = nullptr; // the coin door's BACK, once found
	uint64_t last_input_ns = 0; // while the program that chooses the code runs: when a switch last changed
	// Each code's own settings and scores, in a set with such a program (null in the others), and the code that runs
	std::shared_ptr<spike2_saves> saves;
	unsigned code = 0;
};

std::unique_ptr<machine> g_machine;
std::mutex g_machine_lock; // the machine coming and going (start, stop) against spike2_pinmame_read_memory() on another thread
bool g_log_all = false;
unsigned g_video_ahead = 2;
uint64_t g_run_ns = 0;

void copy_text(const std::string &s, char *dst, unsigned size)
{
	if (!dst || !size) return;
	std::snprintf(dst, size, "%s", s.c_str());
}

// Where ANGLE's libEGL and libGLESv2 are, as UTF-8: SPIKE2_ANGLE, else beside this library
std::string angle_directory()
{
	const std::string named = spike2_paths::from_environment("SPIKE2_ANGLE");
	if (!named.empty()) return named;
#ifdef _WIN32
	HMODULE self = nullptr;
	wchar_t path[MAX_PATH];
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&angle_directory), &self) && GetModuleFileNameW(self, path, MAX_PATH)) {
		std::wstring w(path);
		const size_t cut = w.find_last_of(L"\\/");
		if (cut != std::wstring::npos) w.resize(cut);
		char narrow[MAX_PATH * 3];
		if (WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, narrow, sizeof(narrow), nullptr, nullptr) > 0) return narrow;
	}
#else
	Dl_info info;
	if (dladdr(reinterpret_cast<void *>(&angle_directory), &info) && info.dli_fname) {
		std::string path(info.dli_fname);
		const size_t cut = path.find_last_of('/');
		if (cut != std::string::npos) return path.substr(0, cut);
	}
#endif
	return std::string();
}

spike2_devices *devices() { return g_machine ? &g_machine->os.devices() : nullptr; }
uint64_t now_ns() { return g_machine ? g_machine->os.now_ns() : 0; }

} // anonymous namespace

extern "C" {

static void (*g_log_sink)(const char *line);
static unsigned g_lcd_width = SPIKE2_LCD_WIDTH, g_lcd_height = SPIKE2_LCD_HEIGHT;
static unsigned g_mini_width = SPIKE2_MINI_WIDTH, g_mini_height = SPIKE2_MINI_HEIGHT;
static std::string g_model; // the cabinet record's model when the NVRAM has none
static std::vector<std::pair<std::string, uint16_t>> g_coil_numbers; // for a program with no table of them

void spike2_pinmame_set_model(const char *code)
{
	g_model = code ? code : "";
}

void spike2_pinmame_set_coil_numbers(const spike2_coil_number *numbers, unsigned count)
{
	g_coil_numbers.clear();
	for (unsigned i = 0; numbers && i < count; i++)
		if (numbers[i].name && numbers[i].number > 0 && numbers[i].number < 0x10000) g_coil_numbers.emplace_back(numbers[i].name, uint16_t(numbers[i].number));
}

void spike2_pinmame_set_lcd(unsigned width, unsigned height)
{
	if (width && height && width <= SPIKE2_LCD_WIDTH && height <= SPIKE2_LCD_HEIGHT) {
		g_lcd_width = width;
		g_lcd_height = height;
	}
}

void spike2_pinmame_set_mini(unsigned width, unsigned height)
{
	const bool fits = width && height && width <= SPIKE2_TOPPER_WIDTH && height <= SPIKE2_TOPPER_HEIGHT;
	g_mini_width = fits ? width : SPIKE2_MINI_WIDTH;
	g_mini_height = fits ? height : SPIKE2_MINI_HEIGHT;
}

void spike2_pinmame_set_log(void (*sink)(const char *line))
{
	g_log_sink = sink;
}

static std::vector<uint8_t> g_blocks; // the list for the next start

void spike2_pinmame_set_blocks(const unsigned char *data, unsigned size)
{
	g_blocks.clear();
	if (data && size) g_blocks.assign(data, data + size);
}

unsigned spike2_pinmame_blocks(unsigned char *dst, unsigned capacity)
{
	if (!g_machine) return 0;
	// while the program that chooses the code runs, the game's list waiting for the game
	const std::vector<uint8_t> block = g_machine->menu ? g_blocks : g_machine->cpu.blocks();
	if (dst && block.size() <= capacity) std::memcpy(dst, block.data(), block.size());
	return unsigned(block.size());
}

int spike2_pinmame_blocks_settled(void)
{
	return g_machine && !g_machine->menu && g_machine->cpu.warm_settled() ? 1 : 0;
}

// The subsystem's log: on stderr with SPIKE2_LOG=1 (a stop, the video decoder and the display in any case), and
// PinMAME's log gets how the machine came up
static void machine_log(const std::string &line)
{
	const bool video = line.rfind("video:", 0) == 0;
	const bool stop = line.rfind("stop:", 0) == 0 || line.rfind("nvram:", 0) == 0 || line.rfind("gl:", 0) == 0 || line.rfind("codes:", 0) == 0 || video;
	if (g_log_all || stop) std::fprintf(stderr, "[spike2] %s\n", line.c_str());
	const bool start = line.rfind("start:", 0) == 0 || line.rfind("devices: tables", 0) == 0 || line.rfind("node bus: boards", 0) == 0 || line.rfind("codes:", 0) == 0 || video;
	if (g_log_sink && (g_log_all || stop || start)) g_log_sink(line.c_str());
}

// The LCD and the board's other display: every frame shown, kept in the machine for the driver
static void wire_display(machine *raw, spike2_linux::config &cfg)
{
	raw->lcd.resize(size_t(g_lcd_width) * g_lcd_height * 4, 0);
	cfg.display.lcd_storage = raw->lcd;
	cfg.display.bgra = true; // b,g,r,x: the 32-bit screen's own words (wpc/spike2.c)
	cfg.display.width = g_lcd_width;
	cfg.display.height = g_lcd_height;
	cfg.display.gl_dir = angle_directory();
	cfg.display.want_frame = [](uint64_t, uint64_t) { return true; };
	cfg.display.on_frame = [raw](const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w != g_lcd_width || h != g_lcd_height) return;
		if (rgba != raw->lcd.data()) std::memcpy(raw->lcd.data(), rgba, raw->lcd.size());
		if (!raw->lcd_frames++ && g_log_sink) g_log_sink(raw->menu ? "lcd: the first picture of the program that chooses the code" : "lcd: the game's first picture");
	};
	raw->mini.resize(size_t(g_mini_width) * g_mini_height * 4, 0);
	cfg.display.second_width = g_mini_width;
	cfg.display.second_height = g_mini_height;
	cfg.display.on_second_frame = [raw](const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w != g_mini_width || h != g_mini_height) return;
		std::memcpy(raw->mini.data(), rgba, raw->mini.size());
		if (!raw->mini_frames++ && g_log_sink) g_log_sink("lcd: the game's first picture on its other display");
	};
}

// Starts the machine `m` holds with cfg: it becomes g_machine. False with the reason when the program does not start
static bool start_machine(std::unique_ptr<machine> m, spike2_linux::config &cfg, char *error, unsigned error_size)
{
	machine *raw = m.get();
	wire_display(raw, cfg);
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine = std::move(m);
	}
	if (!raw->menu) { // the list of blocks is the game's: while the program that chooses the code runs it waits
		raw->cpu.set_blocks(g_blocks.data(), g_blocks.size());
		g_blocks.clear();
		g_blocks.shrink_to_fit();
	}
	std::string reason;
	if (!raw->os.start(cfg, reason)) {
		if (g_log_sink) g_log_sink(((raw->menu ? "the program that chooses the code does not start: " : "the game program does not start: ") + reason).c_str());
		copy_text(reason, error, error_size);
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
		return false;
	}
	return true;
}

// The list of codes (images.conf)
static std::string conf_text(const spike2_linux::config &cfg)
{
	for (const auto &f : cfg.files)
		if (f.path == MENU_CONF)
			if (const uint8_t *data = f.resolve ? f.resolve(f.data) : f.data) return std::string(reinterpret_cast<const char *>(data), f.size);
	return std::string();
}

// A setting of the list of codes (images.conf: <key>=<value>), false when it has none
static bool conf_value(const spike2_linux::config &cfg, const std::string &key, std::string &value)
{
	for (const auto &f : cfg.files) {
		if (f.path != MENU_CONF) continue;
		const uint8_t *data = f.resolve ? f.resolve(f.data) : f.data;
		if (!data) break;
		const std::string text(reinterpret_cast<const char *>(data), f.size);
		for (size_t at = 0; at < text.size();) {
			size_t end = text.find('\n', at);
			if (end == std::string::npos) end = text.size();
			std::string line = text.substr(at, end - at);
			at = end + 1;
			const size_t first = line.find_first_not_of(" \t");
			if (first == std::string::npos || line.compare(first, key.size(), key) != 0) continue;
			const size_t eq = line.find_first_not_of(" \t", first + key.size());
			if (eq == std::string::npos || line[eq] != '=') continue;
			value = line.substr(eq + 1);
			while (!value.empty() && (value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) value.pop_back();
			return true;
		}
	}
	return false;
}

// How long BACK is held in a game to bring the program that chooses the code back: its list's back_hold= (seconds),
// 3 s when it gives none, 0 when it says 0
static unsigned back_hold_ms(const spike2_linux::config &cfg)
{
	std::string v;
	if (!conf_value(cfg, "back_hold", v)) return 3000;
	const double seconds = std::atof(v.c_str());
	return seconds > 0 && seconds < 60 ? unsigned(seconds * 1000) : 0;
}

// The first number of a line of text, -1 if it has none
static int first_number(const std::string &text)
{
	size_t at = text.find_first_not_of(" \t");
	if (at == std::string::npos || !std::isdigit(static_cast<unsigned char>(text[at]))) return -1;
	int n = 0;
	while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) && n < 100000) n = n * 10 + (text[at++] - '0');
	return n;
}

// What the table holds closed or open now, to give the next machine (its boards start at their power-on state)
using held_switches = std::vector<std::pair<std::pair<uint8_t, uint8_t>, bool>>;
static void switches_held(machine &m, held_switches &held)
{
	held.clear();
	for (const auto &s : m.os.devices().switches())
		held.push_back({ { s.node, s.position }, m.os.devices().switch_closed(s.node, s.position) });
}
static void hold_switches(const held_switches &held)
{
	spike2_devices &d = g_machine->os.devices();
	for (const auto &h : held)
		if (d.switch_closed(h.first.first, h.first.second) != h.second)
			d.set_switch(h.first.first, h.first.second, h.second, g_machine->os.now_ns());
}

int spike2_pinmame_start(const char *game, unsigned boards, const spike2_file *files, unsigned count, const char *set,
                         const unsigned char *nvram, unsigned nvram_size, char *error, unsigned error_size)
{
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	g_log_all = std::getenv("SPIKE2_LOG") != nullptr; // SPIKE2_LOG=1: the subsystem's whole log on stderr
	auto m = std::make_unique<machine>();
	if (!m->memory.ok()) { copy_text("the host would not reserve the guest's 4 GB address space", error, error_size); return 0; }

	spike2_linux::config cfg;
	const std::string folder = game ? game : "", dir = "/games/" + folder;
	std::set<std::string> loaded; // the ROMs' guest paths: the set does not give them again
	for (unsigned i = 0; i < count; i++)
		if (files[i].name && files[i].data) {
			cfg.files.push_back({ files[i].path && *files[i].path ? std::string(files[i].path) : dir + "/" + files[i].name,
				files[i].data, size_t(files[i].size) });
			loaded.insert(cfg.files.back().path);
		}
	// the rest from the set, mapped: read when the game reads it. code<N>/<path in the game folder>: code N of a set
	// with a program that chooses the code, its files that are not the first code's; code<N>,<M>/<path>: a file codes
	// N and M share
	if (set && *set) {
		std::string reason;
		if (!m->set->open(set, reason)) { copy_text(reason, error, error_size); return 0; }
		for (const spike2_set::entry &e : m->set->entries()) {
			std::vector<unsigned> codes;
			size_t at = 4;
			if (e.name.rfind("code", 0) == 0) {
				for (;;) {
					unsigned code = 0;
					const size_t from = at;
					while (at < e.name.size() && std::isdigit(static_cast<unsigned char>(e.name[at]))) code = code * 10 + unsigned(e.name[at++] - '0');
					if (at == from || !code || at >= e.name.size()) { codes.clear(); break; }
					codes.push_back(code);
					if (e.name[at] == ',') { at++; continue; }
					if (e.name[at] != '/' || at + 1 >= e.name.size()) codes.clear();
					break;
				}
			}
			if (!codes.empty()) {
				for (const unsigned code : codes) m->codes[code].push_back({ dir + "/" + e.name.substr(at + 1), e.data, e.size, e.resolve });
				continue;
			}
			const std::string path = spike2_set::guest_path(e.name, folder);
			if (!loaded.count(path)) cfg.files.push_back({ path, e.data, e.size, e.resolve });
		}
	}
	cfg.executable = dir + "/game";
	cfg.environment = { "HOME=/home/root", "PATH=/usr/local/bin:/usr/bin:/bin:/usr/local/sbin:/usr/sbin:/sbin", "TERM=linux", "SHELL=/bin/sh", "USER=root" };
	cfg.clock_hz = SPIKE2_CPU_HZ;
	cfg.fitted_boards = boards;
	cfg.cabinet_model = g_model;
	cfg.coil_numbers = g_coil_numbers;
	// SPIKE2_HOOKS=1d0ca4,1d0d20 (hex): each call of those functions of the game in the log (with
	// SPIKE2_LOG=1), r0-r3 and its likely callers - spike2boot's --hook, for bring-up
	if (const char *v = std::getenv("SPIKE2_HOOKS"))
		for (const char *p = v; *p;) {
			char *end = nullptr;
			const unsigned long at = std::strtoul(p, &end, 16);
			if (end == p) break;
			cfg.hooks.push_back(uint32_t(at));
			p = *end ? end + 1 : end;
		}
	// SPIKE2_DATE=YYYY-MM-DD[THH:MM[:SS]] (UTC): the guest's clock starts there, not at the host's -
	// spike2boot's --date, for tests (lptest) only
	if (const char *v = std::getenv("SPIKE2_DATE"))
		if (*v && !spike2_linux::parse_utc(v, cfg.wall_start_ns)) std::fprintf(stderr, "[spike2] SPIKE2_DATE wants YYYY-MM-DD[THH:MM[:SS]], not '%s': the host's clock\n", v);
	if (nvram && nvram_size) cfg.nvram.assign(nvram, nvram + nvram_size);
	cfg.log = machine_log;
	// VPMU_VIDEO_AHEAD=<0-8>: so many pictures of a clip decoded ahead on its own thread, 0: on the machine's
	cfg.video_ahead = g_video_ahead;
	if (const char *v = std::getenv("VPMU_VIDEO_AHEAD"); v && std::isdigit(static_cast<unsigned char>(*v)))
		cfg.video_ahead = unsigned((std::min)(8ul, std::strtoul(v, nullptr, 10)));

	// A program that chooses the code, when the set has one and its list of codes: it runs first, reading the flippers
	// and START through the game's boards, and the game starts when it has chosen (start_after_menu). It does not
	// start: the first code. SPIKE2_MENU=0: straight to the first code
	bool program = false, conf = false;
	for (const auto &f : cfg.files) {
		program = program || f.path == MENU_PROGRAM;
		conf = conf || f.path == MENU_CONF;
	}
	if (program && conf) { // each code has its own save (spike2_saves.h)
		m->saves = std::make_shared<spike2_saves>(spike2_saves::titles_of(conf_text(cfg)), cfg.nvram.data(), cfg.nvram.size());
		cfg.nvram = m->saves->of(0);
	}
	const char *menu_env = std::getenv("SPIKE2_MENU");
	if (program && conf && !(menu_env && *menu_env == '0')) {
		m->menu = true;
		m->game = cfg;
		cfg.executable = MENU_PROGRAM;
		cfg.tables_program = dir + "/game";
		cfg.hooks.clear(); // they are the game's addresses
		cfg.nvram = m->saves->of_menu();
		m->back_hold_ms = back_hold_ms(cfg);
		m->menu_start = cfg;
		machine_log("codes: the set's program that chooses the code runs first (" + std::to_string(m->codes.size() + 1) + " codes)");
		const std::shared_ptr<spike2_set> kept = m->set;
		const std::shared_ptr<spike2_saves> saves = m->saves;
		spike2_linux::config game_cfg = m->game;
		if (start_machine(std::move(m), cfg, error, error_size)) return 1;
		machine_log(std::string("codes: the program that chooses the code does not start (") + error + "): the first code");
		auto first = std::make_unique<machine>();
		first->set = kept;
		first->saves = saves;
		if (error && error_size) *error = 0;
		return start_machine(std::move(first), game_cfg, error, error_size) ? 1 : 0;
	}
	return start_machine(std::move(m), cfg, error, error_size) ? 1 : 0;
}

// The program that chooses the code has ended: the game starts with the code it chose - its index, the first line of
// the choice file. No choice, or one the set does not hold: the first code. The game starts with that code's own save, with
// the program's last choice (under /data) in it, and the switches the table holds go on to it
static void start_after_menu(int forced = -1, const std::string &why = std::string())
{
	machine &old = *g_machine;
	unsigned code = 0;
	bool chose = false;
	for (const auto &f : old.os.written_files())
		if (f.first == MENU_CHOICE) {
			for (uint8_t c : f.second) {
				if (c == '\n') break;
				if (std::isdigit(c)) { code = code * 10 + unsigned(c - '0'); chose = true; }
			}
		}
	if (forced >= 0) {
		code = unsigned(forced);
		if (code && !old.codes.count(code)) code = 0;
		machine_log("codes: nothing pressed for " + std::to_string(int((old.os.now_ns() - old.last_input_ns) / 1000000000ull)) +
			" s while the program that chooses the code runs: code " + std::to_string(code) + " (" + why + ")");
	} else if (old.os.state() != spike2_linux::status::exited)
		machine_log("codes: the program that chooses the code stopped (" + old.os.stop_reason() + "): the first code");
	else if (!chose)
		machine_log("codes: the program that chooses the code chose none: the first code");
	else if (code && !old.codes.count(code)) {
		machine_log("codes: code " + std::to_string(code) + " chosen, which the set does not hold: the first code");
		code = 0;
	} else
		machine_log("codes: code " + std::to_string(code) + " chosen");

	auto m = std::make_unique<machine>();
	m->set = old.set;
	m->from_menu = true;
	m->game = old.game;
	m->codes = old.codes;
	m->menu_start = old.menu_start;
	m->back_hold_ms = old.back_hold_ms;
	m->saves = old.saves;
	m->code = code;
	spike2_linux::config cfg = old.game;
	m->saves->keep_menu(old.os.nvram());
	cfg.nvram = m->saves->of(code);
	if (code) {
		std::map<std::string, size_t> at;
		for (size_t i = 0; i < cfg.files.size(); i++) at[cfg.files[i].path] = i;
		for (const auto &f : old.codes.at(code)) {
			const auto it = at.find(f.path);
			if (it != at.end()) cfg.files[it->second] = f;
			else cfg.files.push_back(f);
		}
	}
	held_switches held;
	switches_held(old, held);
	m->lcd = std::move(old.lcd); // the last picture stays up until the game's first
	m->lcd_frames = old.lcd_frames;
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset(); // the chooser's machine, its display and sound with it
	}
	char error[256] = "";
	if (!start_machine(std::move(m), cfg, error, sizeof(error))) {
		machine_log(std::string("stop: the game program does not start after the code was chosen: ") + error);
		return;
	}
	hold_switches(held);
}

// BACK held in a game the program that chooses the code started: the game powers down as at power-off (its NVRAM
// committed) and that program starts again with it, as at power-on
static void back_to_menu()
{
	machine &old = *g_machine;
	char held_for[16];
	std::snprintf(held_for, sizeof(held_for), "%.1f", old.back_hold_ms / 1000.0);
	machine_log(std::string("codes: BACK held ") + held_for + " s in the game: back to the program that chooses the code");
	old.os.power_down(5000ull * 1000000ull, SPIKE2_CPU_HZ / 1000);
	g_blocks = old.cpu.blocks(); // the game's list, for its next start
	auto m = std::make_unique<machine>();
	m->set = old.set;
	m->menu = true;
	m->game = old.game;
	m->codes = old.codes;
	m->menu_start = old.menu_start;
	m->back_hold_ms = old.back_hold_ms;
	m->saves = old.saves;
	spike2_linux::config cfg = old.menu_start;
	m->saves->keep(old.code, old.os.nvram());
	cfg.nvram = m->saves->of_menu();
	held_switches held;
	switches_held(old, held);
	m->lcd = std::move(old.lcd);
	m->lcd_frames = old.lcd_frames;
	{
		const std::lock_guard<std::mutex> lock(g_machine_lock);
		g_machine.reset();
	}
	char error[256] = "";
	if (!start_machine(std::move(m), cfg, error, sizeof(error))) {
		machine_log(std::string("stop: the program that chooses the code does not start again: ") + error);
		return;
	}
	hold_switches(held);
}

// Watches the program that chooses the code: nothing pressed for CHOOSER_IDLE_NS, and the code it would have starts
static void watch_chooser()
{
	machine &m = *g_machine;
	const uint64_t now = m.os.now_ns();
	if (!m.last_input_ns) { m.last_input_ns = now | 1; return; }
	static const uint64_t limit = [] {
		const char *v = std::getenv("SPIKE2_CHOOSER_IDLE");
		const double s = v && *v ? std::atof(v) : 0;
		return s > 0 ? uint64_t(s * 1e9) : CHOOSER_IDLE_NS;
	}();
	if (now - m.last_input_ns < limit) return;
	int code = -1;
	std::string why;
	for (const auto &f : m.os.written_files())
		if (f.first == MENU_LAST) {
			code = first_number(std::string(f.second.begin(), f.second.end()));
			why = "its last choice";
		}
	std::string v;
	if (code < 0 && conf_value(m.game, "default", v) && (code = first_number(v)) >= 0) why = "the list's default";
	if (code < 0) { code = 0; why = "the first"; }
	start_after_menu(code, why);
}

// Watches BACK in a game the program that chooses the code started
static void watch_back()
{
	machine &m = *g_machine;
	if (!m.from_menu || !m.back_hold_ms || m.os.state() != spike2_linux::status::running) return;
	if (!m.back) m.back = m.os.devices().find_switch("Service Back");
	if (!m.back || !m.os.devices().switch_closed(m.back->node, m.back->position)) { m.back_since_ns = 0; return; }
	const uint64_t now = m.os.now_ns();
	if (!m.back_since_ns) m.back_since_ns = now | 1;
	else if (now - m.back_since_ns >= uint64_t(m.back_hold_ms) * 1000000ull) back_to_menu();
}

static void tv_forget(void);

void spike2_pinmame_stop(void)
{
	tv_forget();
	const std::lock_guard<std::mutex> lock(g_machine_lock);
	g_machine.reset();
}

int spike2_pinmame_running(char *reason, unsigned reason_size)
{
	if (g_machine && g_machine->menu && g_machine->os.state() != spike2_linux::status::running) start_after_menu();
	if (!g_machine) { copy_text("not started", reason, reason_size); return 0; }
	if (g_machine->os.state() == spike2_linux::status::running) return 1;
	copy_text(g_machine->os.stop_reason(), reason, reason_size);
	return 0;
}

void spike2_pinmame_set_video_ahead(unsigned pictures) { g_video_ahead = pictures; }

void spike2_pinmame_work(unsigned long long *run_ns, unsigned long long *pictures_ns)
{
	if (run_ns) *run_ns = g_run_ns;
	if (pictures_ns) *pictures_ns = spike2_hle_gst_picture_ns();
}

int spike2_pinmame_run(int cycles)
{
	const auto began = std::chrono::steady_clock::now();
	if (g_machine && cycles > 0 && g_machine->os.state() == spike2_linux::status::running)
		g_machine->os.run(cycles);
	if (g_machine && g_machine->menu && g_machine->os.state() != spike2_linux::status::running) start_after_menu();
	else if (g_machine && g_machine->menu) watch_chooser();
	else if (g_machine) watch_back();
	g_run_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count());
	return cycles;
}

unsigned spike2_pinmame_read_memory(unsigned address, unsigned char *buffer, unsigned size)
{
	const std::lock_guard<std::mutex> lock(g_machine_lock);
	return buffer && size && g_machine && g_machine->memory.read_shared(address, buffer, size) ? size : 0;
}

unsigned spike2_pinmame_nvram(unsigned char *dst, unsigned capacity)
{
	if (!g_machine) return 0;
	std::vector<uint8_t> block = g_machine->os.nvram();
	if (g_machine->saves) {
		if (g_machine->menu) g_machine->saves->keep_menu(block);
		else g_machine->saves->keep(g_machine->code, block);
		block = g_machine->saves->file();
	}
	if (dst && block.size() <= capacity) std::memcpy(dst, block.data(), block.size());
	return unsigned(block.size());
}

int spike2_pinmame_power_down(unsigned max_ms)
{
	// (the program that chooses the code keeps nothing in memory: its choice is written when it is made)
	if (!g_machine || g_machine->menu || g_machine->os.state() != spike2_linux::status::running) return 0;
	return g_machine->os.power_down(uint64_t(max_ms) * 1000000ull, SPIKE2_CPU_HZ / 1000) ? 1 : 0;
}

int spike2_pinmame_switch(unsigned index, int *number, int *closed_at_rest, const char **name)
{
	const spike2_devices *d = devices();
	if (!d || index >= d->switches().size()) return 0;
	const auto &s = d->switches()[index];
	if (number) *number = s.number;
	if (closed_at_rest) *closed_at_rest = d->switch_closed(s.node, s.position);
	if (name) *name = s.name.c_str();
	return 1;
}

int spike2_pinmame_find_switch(const char *name)
{
	const spike2_devices *d = devices();
	const spike2_devices::switch_info *s = d && name ? d->find_switch(name) : nullptr;
	return s ? s->number : -1;
}

unsigned spike2_pinmame_wall_us(void)
{
	return unsigned(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void spike2_pinmame_set_switch(int number, int closed)
{
	spike2_devices *d = devices();
	if (!d) return;
	for (const auto &s : d->switches())
		if (s.number == number && d->switch_closed(s.node, s.position) != (closed != 0)) {
			d->set_switch(s.node, s.position, closed != 0, now_ns());
			if (g_machine->menu) g_machine->last_input_ns = now_ns() | 1;
		}
}

int spike2_pinmame_coil(unsigned index, int *number, const char **name)
{
	const spike2_devices *d = devices();
	if (!d || index >= d->coils().size()) return 0;
	if (number) *number = d->coils()[index].number;
	if (name) *name = d->coils()[index].name.c_str();
	return 1;
}

unsigned spike2_pinmame_coil_level(int number)
{
	const spike2_devices *d = devices();
	if (!d) return 0;
	for (const auto &c : d->coils())
		if (c.number == number) return d->coil_level(c.node, c.position, now_ns());
	return 0;
}

int spike2_pinmame_coil_reflex_armed(int number)
{
	const spike2_devices *d = devices();
	if (!d) return 0;
	for (const auto &c : d->coils())
		if (c.number == number) return d->coil_reflex_armed(c.node, c.position) ? 1 : 0;
	return 0;
}

unsigned spike2_pinmame_led_count(void)
{
	const spike2_devices *d = devices();
	return d ? unsigned(d->leds().size()) : 0;
}

int spike2_pinmame_led(unsigned index, int *number, int *kind, const char **name)
{
	const spike2_devices *d = devices();
	if (!d || index >= d->leds().size()) return 0;
	const auto &led = d->leds()[index];
	if (number) *number = led.number;
	if (kind) *kind = led.kind;
	if (name) *name = led.name.c_str();
	return 1;
}

int spike2_pinmame_led_fitted(unsigned index)
{
	const spike2_devices *d = devices();
	if (!d || index >= d->leds().size()) return 0;
	return d->board_answers(d->leds()[index].node) ? 1 : 0;
}

int spike2_pinmame_led_board(unsigned index)
{
	const spike2_devices *d = devices();
	return d && index < d->leds().size() ? d->leds()[index].node : -1;
}

unsigned spike2_pinmame_led_level(unsigned index)
{
	const spike2_devices *d = devices();
	if (!d || index >= d->leds().size()) return 0;
	return d->led_level(d->leds()[index].node, d->leds()[index].position, now_ns());
}

int spike2_pinmame_motor(unsigned index, int *position, int *moving)
{
	const spike2_devices *d = devices();
	int16_t p = 0;
	bool m = false;
	if (!d || !d->motor_at(index, p, m, now_ns())) return 0;
	if (position) *position = p;
	if (moving) *moving = m;
	return 1;
}

int spike2_pinmame_motor_info(unsigned index, char *text, unsigned size)
{
	const spike2_devices *d = devices();
	const std::string about = d ? d->motor_description(index) : std::string();
	if (about.empty()) return 0;
	if (text && size) std::snprintf(text, size, "%s", about.c_str());
	return 1;
}

// The game's own print of it: "%d%s-%s-%d", the board's address, nothing, the type and the position,
// all three from its device table (spike2_devices' switches, coils and LEDs are that table's)
static int board_address(unsigned node, const char *type, unsigned position, char *text, unsigned size)
{
	if (text && size) std::snprintf(text, size, "%u-%s-%u", node, type, position);
	return 1;
}

int spike2_pinmame_switch_address(unsigned index, char *text, unsigned size)
{
	const spike2_devices *d = devices();
	return d && index < d->switches().size() ? board_address(d->switches()[index].node, "SW", d->switches()[index].position, text, size) : 0;
}

int spike2_pinmame_coil_address(unsigned index, char *text, unsigned size)
{
	const spike2_devices *d = devices();
	return d && index < d->coils().size() ? board_address(d->coils()[index].node, "DR", d->coils()[index].position, text, size) : 0;
}

int spike2_pinmame_led_address(unsigned index, char *text, unsigned size)
{
	const spike2_devices *d = devices();
	return d && index < d->leds().size() ? board_address(d->leds()[index].node, "LP", d->leds()[index].position, text, size) : 0;
}

int spike2_pinmame_coil_motor(unsigned index)
{
	const spike2_devices *d = devices();
	return d && index < d->coils().size() ? d->toy_driven_by(d->coils()[index], true) : -1;
}

int spike2_pinmame_led_motor(unsigned index)
{
	const spike2_devices *d = devices();
	return d && index < d->leds().size() ? d->toy_driven_by(d->leds()[index], false) : -1;
}

int spike2_pinmame_led_drives_motor(unsigned index)
{
	const spike2_devices *d = devices();
	return d && index < d->leds().size() && d->led_drives_motor(d->leds()[index]) ? 1 : 0;
}

void spike2_pinmame_counters(char *dst, unsigned size)
{
	if (!dst || !size) return;
	std::string s;
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS_EX pmc{};
	if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc)))
		s = "process memory " + std::to_string(pmc.PrivateUsage >> 20) + " MB; ";
#endif
	if (g_machine)
		s += "guest threads " + std::to_string(g_machine->os.thread_count()) + " of " + std::to_string(g_machine->os.thread_total()) + "; "
			+ spike2_hle_gst_counters();
	copy_text(s, dst, size);
}

void spike2_pinmame_switch_tally(char *dst, unsigned size)
{
	if (dst && size) copy_text(g_machine ? g_machine->os.devices().switch_tally() : std::string(), dst, size);
}

void spike2_pinmame_memory(unsigned *held_mb, unsigned *from_files_mb)
{
	if (held_mb) *held_mb = g_machine ? unsigned(g_machine->memory.committed_bytes() >> 20) : 0;
	if (from_files_mb) *from_files_mb = g_machine ? unsigned(g_machine->memory.lazy_bytes_read() >> 20) : 0;
}

const unsigned char *spike2_pinmame_lcd_view(unsigned width, unsigned height)
{
	if (!g_machine || !g_machine->lcd_frames || width != g_lcd_width || height != g_lcd_height) return nullptr;
	return g_machine->lcd.data();
}

unsigned spike2_pinmame_lcd(unsigned char *bgra)
{
	if (!g_machine) return 0;
	if (bgra && g_machine->lcd_frames) std::memcpy(bgra, g_machine->lcd.data(), g_machine->lcd.size());
	return g_machine->lcd_frames;
}

unsigned spike2_pinmame_mini_lcd(unsigned char *bgra)
{
	if (!g_machine) return 0;
	if (bgra && g_machine->mini_frames) std::memcpy(bgra, g_machine->mini.data(), g_machine->mini.size());
	return g_machine->mini_frames;
}

const unsigned char *spike2_pinmame_mini_lcd_view(unsigned width, unsigned height)
{
	if (!g_machine || !g_machine->mini_frames || width != g_mini_width || height != g_mini_height) return nullptr;
	return g_machine->mini.data();
}

int spike2_pinmame_tv(unsigned *still, unsigned *level)
{
	const spike2_devices *d = devices();
	uint32_t s = 0;
	uint8_t l = 0;
	if (!d || !d->tv_at(now_ns(), s, l)) return 0;
	if (still) *still = s;
	if (level) *level = l;
	return 1;
}

// Villain Vision's pictures: the stills the board holds are not on the card, so they come from a folder
// beside the set, <number>.ppm each (binary PPM, P6, maxval 255, any size: scaled to the display), read
// ahead on a thread of their own (spike2_tv_stills.h). A still the folder lacks shows black, and the log
// names it once
static std::string g_tv_folder;
static unsigned g_tv_width = 0, g_tv_height = 0;
// not destroyed with the library: its thread ends in spike2_pinmame_stop()
static spike2_tv_stills *g_tv_stills = nullptr;
static std::shared_ptr<const spike2_tv_stills::picture> g_tv_shown; // what the screen shows
static std::set<uint32_t> g_tv_reported;                            // stills the log has named

static void tv_forget(void)
{
	delete g_tv_stills;
	g_tv_stills = nullptr;
	g_tv_shown.reset();
	g_tv_reported.clear();
}

void spike2_pinmame_set_tv(const char *folder, unsigned width, unsigned height)
{
	tv_forget(); // its thread reads what follows
	g_tv_folder = folder ? folder : "";
	g_tv_width = width;
	g_tv_height = height;
}

// on the stills' own thread
static spike2_tv_stills::picture tv_load(uint32_t still)
{
	spike2_tv_stills::picture out;
	const std::string path = g_tv_folder + "/" + std::to_string(still) + ".ppm";
	std::FILE *f = spike2_paths::open(path, "rb");
	if (!f) {
		out.problem = "no picture for still " + std::to_string(still) + " in " + g_tv_folder;
		return out;
	}
	std::vector<uint8_t> file;
	uint8_t buf[65536];
	for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) file.insert(file.end(), buf, buf + n);
	std::fclose(f);
	// the header: P6, width, height, maxval, each after white space and # comments, then one white space
	size_t at = 2;
	unsigned v[3] = {};
	for (int k = 0; k < 3; k++) {
		for (;;) {
			while (at < file.size() && std::isspace(file[at])) at++;
			if (at < file.size() && file[at] == '#') { while (at < file.size() && file[at] != '\n') at++; continue; }
			break;
		}
		while (at < file.size() && std::isdigit(file[at])) v[k] = v[k] * 10 + unsigned(file[at++] - '0');
	}
	at++;
	const unsigned w = v[0], h = v[1];
	if (file.size() < 2 || file[0] != 'P' || file[1] != '6' || !w || !h || v[2] != 255 || file.size() < at + size_t(w) * h * 3) {
		out.problem = path + " is not a binary PPM (P6, maxval 255)";
		return out;
	}
	out.rgb.resize(size_t(g_tv_width) * g_tv_height * 3);
	for (unsigned y = 0; y < g_tv_height; y++)
		for (unsigned x = 0; x < g_tv_width; x++) {
			const uint8_t *p = file.data() + at + (size_t(y * h / g_tv_height) * w + x * w / g_tv_width) * 3;
			std::memcpy(out.rgb.data() + (size_t(y) * g_tv_width + x) * 3, p, 3);
		}
	return out;
}

unsigned spike2_pinmame_tv_picture(unsigned char *bgra)
{
	const spike2_devices *d = devices();
	uint32_t still = 0, last = 0;
	uint8_t level = 0;
	if (!bgra || !g_tv_width || !g_tv_height || !d || !d->tv_at(now_ns(), still, level, &last)) return 0;
	// asked for while the screen is dark too: the game sets the next still before it fades in
	if (!g_tv_stills) g_tv_stills = new spike2_tv_stills(tv_load);
	if (auto now = g_tv_stills->get(still, last)) {
		g_tv_shown = now;
		if (!now->problem.empty() && g_tv_reported.insert(still).second && g_log_sink)
			g_log_sink(("villain vision: " + now->problem).c_str());
	}
	else if (!level) g_tv_shown.reset(); // not the still before it, faded in
	// a still not read yet: the one before it stays for a frame or two
	if (!level || !g_tv_shown || g_tv_shown->rgb.empty()) return 0;
	const uint8_t *src = g_tv_shown->rgb.data();
	for (size_t i = 0, n = size_t(g_tv_width) * g_tv_height; i < n; i++, src += 3, bgra += 4) {
		bgra[0] = uint8_t(src[2] * level / 255);
		bgra[1] = uint8_t(src[1] * level / 255);
		bgra[2] = uint8_t(src[0] * level / 255);
		bgra[3] = 255;
	}
	return 1;
}

unsigned spike2_pinmame_audio_rate(void)
{
	return g_machine ? g_machine->os.hle().audio_rate() : 48000;
}

unsigned spike2_pinmame_audio(short *dst, unsigned frames)
{
	return g_machine && dst ? unsigned(g_machine->os.hle().audio_take(dst, frames)) : 0;
}

} // extern "C"
