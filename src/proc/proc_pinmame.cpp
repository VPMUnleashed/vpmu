// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the board, its link to the game, and the game's processes (see proc_public.h)

#include "proc_public.h"
#include "proc_board.h"
#include "proc_game.h"
#include "proc_link.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

proc_log_fn g_log = nullptr;
std::unique_ptr<vpmu_proc::board> g_board;
vpmu_proc::link g_link;
std::unique_ptr<vpmu_proc::game> g_game;   // when the machine gave a set
std::vector<uint8_t> g_out;
std::string g_set;                         // its folder

// what goes in the log: the first driver changes (as many as the start asked), and the first few rule changes,
// watchdog turns and I2C writes
int g_log_drivers = 0, g_logged_drivers = 0, g_logged_rules = 0, g_logged_watchdog = 0, g_logged_i2c = 0;
FILE *g_i2c_trace = nullptr;
std::chrono::steady_clock::time_point g_i2c_t0;
constexpr int k_log_rules = 24, k_log_watchdog = 10, k_log_i2c = 16;

void logf(const char *fmt, ...)
{
	if (!g_log) return;
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	g_log(line);
}

void send_out()
{
	if (g_out.empty()) return;
	g_link.send(g_out);
	g_out.clear();
}

// A game on a WPC machine's board runs the maker's PinMAME from its menu (Bride of Pinbot 2.0's 1991 game), which
// brings its window to the front: while such a game runs, no other program takes the front from the table (VPX's
// process, the front one, locks it; the system lets it go again at the player's Alt or click)
bool g_front_locked = false;

void lock_front(bool lock)
{
#ifdef _WIN32
	if (lock == g_front_locked) return;
	if (LockSetForegroundWindow(lock ? LSFW_LOCK : LSFW_UNLOCK)) {
		g_front_locked = lock;
		logf(lock ? "the front window is locked: no program the game runs takes it" : "the front window is free again");
	} else if (lock)
		logf("the front window could not be locked (VPX is not the front program): the maker's PinMAME may take it");
#else
	(void)lock;
#endif
}

// Alice Cooper's topper (proc_public.h)
constexpr int k_topper_parts = 4, k_topper_logged = 60;
struct topper_state {
	bool there = false;
	std::string in;                           // a command not whole yet
	int part[k_topper_parts] = { -1, -1, -1, 0 };
} g_topper;

void topper_command(const std::string &c)
{
	static const struct { const char *name; int part, value; } commands[] = {
		{ "MAD", 0, 1 }, { "ARC", 0, 20 }, { "ADD", 0, 21 }, { "BLD", 0, 22 }, { "C1W", 0, 23 }, { "FAR", 0, 24 }, { "CIS", 0, 25 },
		{ "C0S", 0, 26 }, { "CSS", 0, 27 }, { "SWT", 0, 28 }, { "TAR", 0, 29 }, { "RON", 0, 30 }, { "ROF", 0, 31 }, { "MON", 0, 32 },
		{ "BRL", 1, 1 }, { "BRC", 1, 2 }, { "BRR", 1, 3 }, { "SBL", 1, 4 }, { "SBC", 1, 5 }, { "SBR", 1, 6 }, { "SHK", 2, 10 } };
	int part = -1, value = 0;
	for (const auto &x : commands) if (c == x.name) { part = x.part; value = x.value; }
	const bool digit = c[1] >= '0' && c[1] <= '9';
	if (part < 0 && digit && c[0] == 'M' && c[2] == 'D') { part = 0; value = 10 + c[1] - '0'; }
	if (part < 0 && digit && c[0] == 'W' && c[2] == 'W') { part = 2; value = c[1] - '0'; }
	if (part >= 0) g_topper.part[part] = value;
	if (++g_topper.part[3] <= k_topper_logged)
		logf("the topper: %s%s%s", c.c_str(), part < 0 ? ", a command VPMU does not know" : "", g_topper.part[3] == k_topper_logged ? "; no more of its commands logged this run" : "");
}

void topper_pump()
{
	std::string bytes;
	g_topper.there = g_link.topper_take(bytes);
	for (const char ch : bytes) {
		if (ch < '!' || ch > '~') continue;
		g_topper.in += ch;
		if (g_topper.in.size() < 3) continue;
		topper_command(g_topper.in);
		g_topper.in.clear();
	}
}

void copy(const std::string &s, char *buffer, int size)
{
	if (!buffer || size <= 0) return;
	snprintf(buffer, size_t(size), "%s", s.c_str());
}

} // namespace

extern "C" {

void proc_pinmame_set_log(proc_log_fn log) { g_log = log; }

static void stop_game(void);
static int start_game(const proc_start_info *info, char *error, int error_size)
{
	const bool p_roc = info && info->p_roc;
	const int fpga = info && info->fpga ? info->fpga : 0x20006;
	g_board.reset(new vpmu_proc::board(p_roc ? vpmu_proc::k_p_roc_chip_id : vpmu_proc::k_p3_roc_chip_id, uint16_t(fpga >> 16),
		uint16_t(fpga & 0xffff)));
	g_board->set_wpc(info && info->wpc);
	g_board->set_wpc_helmet(info && info->wpc && info->helmet);
	g_log_drivers = info ? info->log_drivers : 0;
	g_logged_drivers = g_logged_rules = g_logged_watchdog = g_logged_i2c = 0;
	g_board->on_driver = [](unsigned d, const vpmu_proc::driver_config &c, bool from_rule) {
		if (from_rule ? g_logged_rules++ < k_log_rules : g_logged_drivers++ < g_log_drivers)
			logf("driver %u: %s%s", d, c.describe().c_str(), from_rule ? " (a switch rule)" : "");
	};
	g_board->on_watchdog = [](bool expired) {
		if (g_logged_watchdog++ < k_log_watchdog) {
			if (expired) logf("the watchdog ran out (not tickled for %u ms): every driver is off", g_board->watchdog_ms());
			else logf("the watchdog is tickled again");
		}
	};
	// VPMU_PROC_I2C_TRACE=<file>: every write to the I2C bus (seconds from the start, device, register, byte)
	if (g_i2c_trace) fclose(g_i2c_trace);
	g_i2c_trace = getenv("VPMU_PROC_I2C_TRACE") && *getenv("VPMU_PROC_I2C_TRACE") ? fopen(getenv("VPMU_PROC_I2C_TRACE"), "w") : nullptr;
	g_i2c_t0 = std::chrono::steady_clock::now();
	g_board->on_i2c = [](unsigned dev, unsigned reg, uint8_t value) {
		if (g_logged_i2c++ < k_log_i2c) logf("I2C 0x%02x register 0x%02x = 0x%02x", dev, reg, value);
		if (g_i2c_trace)
			fprintf(g_i2c_trace, "%.4f %02x %03x %02x\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - g_i2c_t0).count(), dev, reg, value);
	};
	std::string why;
	if (!g_link.open(why)) {
		copy(why, error, error_size);
		g_board.reset();
		return 0;
	}
	logf("the %s's link listens on 127.0.0.1 (%s)%s", p_roc ? "P-ROC" : "P3-ROC", g_link.address().substr(0, g_link.address().find('#')).c_str(),
		g_board->wpc() ? "; the board is set for a WPC machine" : "");
	g_set = info && info->set ? info->set : "";
	if (info && info->set && *info->set) {
		vpmu_proc::game_setup s;
		s.set = info->set;
		s.zip = info->zip ? info->zip : "";
		s.state = info->state ? info->state : "";
		s.start = info->start ? info->start : "";
		s.display = info->display ? info->display : "";
		s.display_port = info->display_port;
		s.width = info->width;
		s.height = info->height;
		s.folders = info->folders ? info->folders : "";
		s.code = info->code && *info->code ? info->code : "code";
		s.screens = info->screens ? info->screens : "";
		s.config = info->config ? info->config : "";
		s.unity = info->unity ? info->unity : "";
		s.python = info->python ? info->python : "";
		s.display_version = info->display_version ? info->display_version : "";
		s.display_program = info->display_program ? info->display_program : "";
		s.link = g_link.address();
		g_game.reset(new vpmu_proc::game([](const std::string &line) { logf("%s", line.c_str()); }));
		if (!g_game->start(s, why)) {
			copy(why, error, error_size);
			stop_game();
			return 0;
		}
	}
	if (info && info->wpc) lock_front(true);
	return 1;
}

int proc_pinmame_start(const proc_start_info *info, char *error, int error_size)
{
	proc_pinmame_stop();
	if (info && info->set && *info->set) {
		// apart from this computer; when that cannot be, or the game does not start so, as it did before
		vpmu_proc::game_setup s;
		s.set = info->set;
		s.zip = info->zip ? info->zip : "";
		s.state = info->state ? info->state : "";
		s.start = info->start ? info->start : "";
		s.display = info->display ? info->display : "";
		s.python = info->python ? info->python : "";
		const std::string how = vpmu_proc::enter_container(s);
		if (!how.empty()) logf("%s", how.c_str());
		if (start_game(info, error, error_size)) return 1;
		stop_game();
		if (!vpmu_proc::leave_container()) return 0;
		logf("the game does not start apart from this computer (%s): once more, as it did before", error);
	}
	return start_game(info, error, error_size);
}

void proc_pinmame_stop(void)
{
	stop_game();
	vpmu_proc::leave_container();
}

static void stop_game(void)
{
	g_game.reset();   // the game first: its link then closes on a board that is still there
	g_link.close();
	g_board.reset();
	g_out.clear();
	g_topper = topper_state();
	if (g_i2c_trace) fclose(g_i2c_trace);
	g_i2c_trace = nullptr;
	lock_front(false);
}

int proc_pinmame_running(char *reason, int reason_size)
{
	std::string why = "no game";
	if (g_game && g_game->running(why)) return 1;
	copy(why, reason, reason_size);
	return 0;
}

int proc_pinmame_preparing(char *what, int what_size)
{
	const int percent = g_game ? g_game->preparing() : -1;
	if (percent >= 0) copy("unpacking the set (its zip's first run): " + std::to_string(percent) + "%", what, what_size);
	return percent;
}

int proc_pinmame_frame(unsigned int *dst, int dst_pitch, int width, int height)
{
	return g_game ? g_game->frame(reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height) : -1;
}

int proc_pinmame_screen(int screen, unsigned int *dst, int dst_pitch, int width, int height)
{
	return g_game && screen >= 0 ? g_game->frame(reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height, screen) : -1;
}

int proc_pinmame_sound(short *left, short *right, int frames)
{
	return g_game && g_game->sound(reinterpret_cast<int16_t *>(left), reinterpret_cast<int16_t *>(right), frames) ? 1 : 0;
}

int proc_pinmame_topper(int part) { return g_topper.there && part >= 0 && part < k_topper_parts ? g_topper.part[part] : 0; }

int proc_pinmame_original_take(char *what, int what_size)
{
	std::string ask;
	if (!g_link.is_open() || !g_link.original_take(ask)) return 0;
	copy(ask, what, what_size);
	return 1;
}

int proc_pinmame_original_waiting(void) { return g_link.is_open() && g_link.original_waiting() ? 1 : 0; }

void proc_pinmame_original_end(int code) { g_link.original_end(code); }

void proc_pinmame_original_send(const char *line) { if (line && g_link.is_open()) g_link.original_send(line); }

int proc_pinmame_set_folder(char *set, int set_size)
{
	if (g_set.empty()) return 0;
	copy(g_set, set, set_size);
	return 1;
}

int proc_pinmame_link(char *buffer, int size)
{
	if (!g_board || !g_link.is_open()) return 0;
	copy(g_link.address(), buffer, size);
	return 1;
}

void proc_pinmame_pump(double now_ms)
{
	topper_pump();
	if (!g_board) return;
	if (g_game) g_game->pump();
	std::vector<uint8_t> in;
	std::vector<std::string> notes;
	bool fresh = false;
	g_link.take(in, fresh, notes);
	for (const std::string &n : notes) logf("%s", n.c_str());
	if (fresh) g_board->restart_link();
	if (!in.empty()) g_board->receive(in.data(), in.size(), now_ms, g_out);
	else g_board->tick(now_ms);
	send_out();
}

void proc_pinmame_set_switch(int number, int closed, double now_ms)
{
	if (!g_board || number < 0) return;
	g_board->set_switch(unsigned(number), closed != 0, now_ms, g_out);
	send_out();
}

int proc_pinmame_switch(int number) { return g_board && number >= 0 && g_board->switch_closed(unsigned(number)) ? 1 : 0; }

int proc_pinmame_rule_drives(int number, int closed, int driver)
{
	return g_board && number >= 0 && driver >= 0 && g_board->rule_drives(unsigned(number), closed != 0, unsigned(driver)) ? 1 : 0;
}

int proc_pinmame_driver(int number, double now_ms)
{
	return g_board && number >= 0 && number < int(vpmu_proc::k_drivers) && g_board->driver_on(unsigned(number), now_ms) ? 1 : 0;
}

unsigned proc_pinmame_driver_level(int number, double now_ms)
{
	if (!g_board || number < 0 || number >= int(vpmu_proc::k_drivers)) return 0;
	return unsigned(g_board->driver_duty(unsigned(number), now_ms) * 255.0 + 0.5);
}

int proc_pinmame_pulse_ended(int number, double since_ms, double now_ms)
{
	return g_board && number >= 0 && number < int(vpmu_proc::k_drivers) && g_board->pulse_ended(unsigned(number), since_ms, now_ms) ? 1 : 0;
}

int proc_pinmame_driver_used(int number)
{
	return g_board && number >= 0 && number < int(vpmu_proc::k_drivers) && g_board->driver_used(unsigned(number)) ? 1 : 0;
}

double proc_pinmame_driver_rises(int number, double now_ms)
{
	return g_board && number >= 0 && number < int(vpmu_proc::k_drivers) ? g_board->driver_rises(unsigned(number), now_ms) : 0;
}

double proc_pinmame_aux_rises(int line, double now_ms)
{
	return g_board && line >= 0 ? g_board->aux_rises(unsigned(line), now_ms) : 0;
}

int proc_pinmame_wpc_helmet(unsigned long long *bits)
{
	uint64_t b = 0;
	const bool any = g_board && g_board->wpc_helmet(b);
	if (bits) *bits = (unsigned long long)b;
	return any ? 1 : 0;
}

int proc_pinmame_pdled(int board, int output, double now_ms)
{
	if (!g_board || board < 0 || output < 0 || !g_board->pdled_used(unsigned(board))) return -1;
	return g_board->pdled(unsigned(board), unsigned(output), now_ms);
}

int proc_pinmame_servo_us(int device, int channel, int *powered)
{
	if (powered) *powered = 0;
	if (!g_board || device < 0 || channel < 0) return -1;
	if (powered) *powered = g_board->pca9685_pulse_us(unsigned(device), unsigned(channel)) >= 0 ? 1 : 0;
	return g_board->pca9685_position_us(unsigned(device), unsigned(channel));
}

int proc_pinmame_led(int device, int channel)
{
	if (!g_board || device < 0 || channel < 0) return -1;
	return g_board->pca9685_on_counts(unsigned(device), unsigned(channel));
}

int proc_pinmame_watchdog_expired(void) { return g_board && g_board->watchdog_expired() ? 1 : 0; }

void proc_pinmame_counters(char *buffer, int size)
{
	if (!g_board) { copy("stopped", buffer, size); return; }
	const vpmu_proc::link::stats l = g_link.get_stats();
	const vpmu_proc::board_counts &c = g_board->counts();
	// the PD-LED boards the game has written to, by their addresses
	std::string boards;
	for (unsigned a = 0; a + 1 < vpmu_proc::k_pdb_boards; a++)
		if (g_board->pdled_used(a)) boards += (boards.empty() ? " at " : " ") + std::to_string(a);
	char s[1200];
	snprintf(s, sizeof s,
		"%s; link %s (%llu connects, %llu refused), %llu bytes in, %llu out; %llu words, %llu requests, %llu events; "
		"drivers %llu writes, %llu ended; rules %llu writes, %llu fired, %llu held; PDB %llu words (%llu PD-LED%s, %llu unknown); "
		"I2C %llu writes, %llu reads; aux %llu; watchdog %llu tickles, %llu run out%s; %llu unknown words; host events %s",
		g_game ? g_game->describe().c_str() : "no game", l.up ? "up" : "down", (unsigned long long)l.connects, (unsigned long long)l.refused,
		(unsigned long long)l.bytes_in, (unsigned long long)l.bytes_out,
		(unsigned long long)c.words, (unsigned long long)c.requests, (unsigned long long)c.events,
		(unsigned long long)c.driver_writes, (unsigned long long)c.drivers_ended,
		(unsigned long long)c.rule_writes, (unsigned long long)c.rules_fired, (unsigned long long)c.reload_held,
		(unsigned long long)c.pdb_words, (unsigned long long)c.pdled_writes, boards.c_str(), (unsigned long long)c.pdb_unknown,
		(unsigned long long)c.i2c_writes, (unsigned long long)c.i2c_reads, (unsigned long long)c.aux_words,
		(unsigned long long)c.watchdog, (unsigned long long)c.watchdog_expired, g_board->watchdog_expired() ? " (now)" : "",
		(unsigned long long)c.unknown_words, g_board->host_events() ? "on" : "off");
	copy(s, buffer, size);
}

} // extern "C"
