// license:BSD-3-Clause

// VPMU's Pinball Brothers subsystem - the boards, their two links to the game, and the game's process (see
// pb_public.h). The game's process is started by P-ROC's game starter (proc_game.h), whose ELF host path it is: the
// start's words before the program that begin VPMU_ are the host's environment, so the two serial lines go to the
// host as one of them, VPMU_ELF_SERIAL.

#include "pb_public.h"
#include "pb_board.h"
#include "pb_heighway.h"
#include "../proc/proc_game.h"
#include "../proc/proc_link.h"

#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

pb_log_fn g_log = nullptr;
std::unique_ptr<vpmu_pb::board> g_board;         // Pinball Brothers' boards
vpmu_proc::link g_acm, g_usb;              // the commands' line, the switch notifications' line
std::unique_ptr<vpmu_pb::heighway> g_heighway;   // or Heighway Pinball's
vpmu_proc::link g_line[vpmu_pb::k_hw_boards];    // and a line to each
vpmu_pb::io_outputs *g_io = nullptr;             // whichever it is
std::unique_ptr<vpmu_proc::game> g_game;   // when the machine gave a set
std::vector<uint8_t> g_answers, g_notices;
std::vector<vpmu_pb::stepper_mech> g_steppers;
int g_log_coils = 0, g_logged_coils = 0;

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

void copy(const std::string &s, char *buffer, int size)
{
	if (!buffer || size <= 0) return;
	snprintf(buffer, size_t(size), "%s", s.c_str());
}

std::string serial()
{
	if (g_heighway) {
		std::string s;
		for (unsigned i = 0; i < vpmu_pb::k_hw_boards; i++) s += (i ? ";/dev/ttyUSB" : "/dev/ttyUSB") + std::to_string(i) + "=" + g_line[i].address();
		return s;
	}
	return "/dev/ttyACM0=" + g_acm.address() + ";/dev/ttyUSB0=" + g_usb.address();
}

void send_out()
{
	if (g_heighway) {
		static std::vector<uint8_t> said;
		for (unsigned i = 0; i < vpmu_pb::k_hw_boards; i++) {
			said.clear();
			g_heighway->take_notices(i, said);
			if (!said.empty()) g_line[i].send(said);
		}
		return;
	}
	if (!g_answers.empty()) { g_acm.send(g_answers); g_answers.clear(); }
	if (!g_notices.empty()) { g_usb.send(g_notices); g_notices.clear(); }
}

void coil_changed(unsigned coil, bool on, bool from_rule)
{
	if (g_logged_coils >= g_log_coils) return;
	g_logged_coils++;
	logf("coil %u %s%s", coil, on ? "on" : "off", from_rule ? " (the boards, from its switch)" : "");
}

bool open_boards(const pb_start_info *info, std::string &why)
{
	std::vector<vpmu_pb::switch_rule> rules;
	for (const pb_rule *r = info ? info->rules : nullptr; r && r->sw >= 0; r++)
		rules.push_back({ unsigned(r->sw), unsigned(r->coil), r->hold != 0 });
	std::vector<vpmu_pb::stepper_mech> steppers;
	for (const pb_stepper *m = info ? info->steppers : nullptr; m && m->travel > 0; m++)
		steppers.push_back({ unsigned(m->gpio_enable), unsigned(m->gpio_dir), unsigned(m->gpio_step), m->travel, unsigned(m->sw),
			m->in_zone, m->out_zone, m->start });
	g_board.reset(new vpmu_pb::board(rules, steppers));
	g_io = g_board.get();
	if (info && info->firmware) { g_board->firmware_major = uint8_t(info->firmware >> 8); g_board->firmware_minor = uint8_t(info->firmware); }
	g_steppers = steppers;
	g_board->on_coil = coil_changed;
	g_board->on_unknown = [](const uint8_t *f, size_t n) { logf("an opcode the boards do not know: 0x%02x (%zu bytes), acknowledged", f[1], n); };
	g_acm.set_requests([](const uint8_t *in, size_t n, std::vector<uint8_t> &out) { return g_board->answer_requests(in, n, out); });
	if (!g_acm.open(why) || !g_usb.open(why)) return false;
	logf("the boards' two lines listen on 127.0.0.1: commands %s, switch notifications %s",
		g_acm.address().substr(0, g_acm.address().find('#')).c_str(), g_usb.address().substr(0, g_usb.address().find('#')).c_str());
	return true;
}

bool open_heighway(std::string &why)
{
	g_steppers = vpmu_pb::heighway_alien_steppers();
	g_heighway.reset(new vpmu_pb::heighway(vpmu_pb::heighway_alien_banks, g_steppers));
	g_io = g_heighway.get();
	g_heighway->on_coil = coil_changed;
	g_heighway->on_unknown = [](unsigned b, const std::string &line) { logf("a command the boards do not know, to board %u: \"%s\", acknowledged", b, line.c_str()); };
	std::string all;
	for (unsigned i = 0; i < vpmu_pb::k_hw_boards; i++) {
		g_line[i].set_requests([i](const uint8_t *in, size_t n, std::vector<uint8_t> &out) { g_heighway->receive(i, in, n, out); return n; });
		g_line[i].set_answer_delay(1000);   // a full-speed USB serial port's frame
		if (!g_line[i].open(why)) return false;
		all += (i ? ", " : "") + g_line[i].address().substr(0, g_line[i].address().find('#'));
	}
	logf("Heighway Pinball's four boards listen on 127.0.0.1: %s", all.c_str());
	return true;
}

// The first start of a version that updates another: what the older one's game had written (its files/ folder: scores,
// settings, the country) is copied, its logs not. The older version keeps its own
void carry_over(const std::string &state, const std::string &older)
{
	namespace fs = std::filesystem;
	std::error_code ec;
	const fs::path to = fs::path(state) / "files", from = fs::path(older) / "files";
	if (fs::exists(to, ec) || !fs::is_directory(from / "game", ec)) return;
	size_t copied = 0;
	bool whole = true;
	for (fs::recursive_directory_iterator it(from / "game", ec), end; !ec && it != end; it.increment(ec)) {
		if (!it->is_regular_file(ec) || it->path().extension() == ".log") continue;
		const fs::path at = to / it->path().lexically_relative(from);
		std::error_code made;
		fs::create_directories(at.parent_path(), made);
		if (fs::copy_file(it->path(), at, made)) copied++;
		else whole = false;
	}
	if (copied || !whole) logf("the first start of this version: %zu files of scores and settings from %s%s", copied, older.c_str(), whole ? "" : " (not all could be copied)");
}

} // namespace

extern "C" {

void pb_pinmame_set_log(pb_log_fn log) { g_log = log; }

static void stop_game(void);
static int start_game(const pb_start_info *info, char *error, int error_size)
{
	g_log_coils = info ? info->log_coils : 0;
	g_logged_coils = 0;
	std::string why;
	if (!(info && info->boards == PB_BOARDS_HEIGHWAY ? open_heighway(why) : open_boards(info, why))) {
		copy("the boards' links do not open: " + why, error, error_size);
		stop_game();
		return 0;
	}
	if (info && info->set && *info->set) {
		if (info->state && info->older) carry_over(info->state, info->older);
		if (info->state && info->older2) carry_over(info->state, info->older2);   // nothing, once it has files
		vpmu_proc::game_setup s;
		s.set = info->set;
		s.zip = info->zip ? info->zip : "";
		s.state = info->state ? info->state : "";
		s.start = "VPMU_ELF_SERIAL=" + serial() + " " + (info->start ? info->start : "");
		s.code = "root";
		s.screens = info->screens ? info->screens : "";
		s.sound = true;   // pinprog's /dev/dsp into PinMAME's sound (pb.c's pb_sndInt)
		s.respawn = true; // its init's loops: leaving the service menu ends pinprog (and it vidprog), to start again
		g_game.reset(new vpmu_proc::game([](const std::string &line) { logf("%s", line.c_str()); }));
		if (!g_game->start(s, why)) {
			copy(why, error, error_size);
			stop_game();
			return 0;
		}
	}
	return 1;
}

int pb_pinmame_start(const pb_start_info *info, char *error, int error_size)
{
	pb_pinmame_stop();
	if (info && info->set && *info->set) {
		// apart from this computer; when that cannot be, or the game does not start so, as it did before
		vpmu_proc::game_setup s;
		s.set = info->set;
		s.zip = info->zip ? info->zip : "";
		s.state = info->state ? info->state : "";
		s.start = info->start ? info->start : "";
		const std::string how = vpmu_proc::enter_container(s);
		if (!how.empty()) logf("%s", how.c_str());
		if (start_game(info, error, error_size)) return 1;
		stop_game();
		if (!vpmu_proc::leave_container()) return 0;
		logf("the game does not start apart from this computer (%s): once more, as it did before", error);
	}
	return start_game(info, error, error_size);
}

void pb_pinmame_stop(void)
{
	stop_game();
	vpmu_proc::leave_container();
}

static void stop_game(void)
{
	g_game.reset();   // the game first: its lines then close on boards that are still there
	g_acm.close();
	g_usb.close();
	for (vpmu_proc::link &l : g_line) l.close();
	g_io = nullptr;
	g_board.reset();
	g_heighway.reset();
	g_answers.clear();
	g_notices.clear();
}

int pb_pinmame_running(char *reason, int reason_size)
{
	std::string why = "no game";
	if (g_game && g_game->running(why)) return 1;
	copy(why, reason, reason_size);
	return 0;
}

int pb_pinmame_preparing(char *what, int what_size)
{
	const int percent = g_game ? g_game->preparing() : -1;
	if (percent >= 0) copy("unpacking the set (its zip's first run): " + std::to_string(percent) + "%", what, what_size);
	return percent;
}

int pb_pinmame_frame(int screen, unsigned int *dst, int dst_pitch, int width, int height)
{
	return g_game && screen >= 0 ? g_game->frame(reinterpret_cast<uint32_t *>(dst), dst_pitch, width, height, screen) : -1;
}

int pb_pinmame_sound(short *left, short *right, int frames)
{
	return g_game && g_game->sound(left, right, frames) ? 1 : 0;
}

int pb_pinmame_serial(char *buffer, int size)
{
	if (g_heighway ? !g_line[0].is_open() : !g_board || !g_acm.is_open() || !g_usb.is_open()) return 0;
	copy(serial(), buffer, size);
	return 1;
}

void pb_pinmame_pump(double now_ms)
{
	if (!g_io) return;
	if (g_game) g_game->pump();
	// kept from call to call (1000 a second): take() swaps, so the links' readers get these back with their capacity
	static std::vector<uint8_t> in, usb_in;
	static std::vector<std::string> notes, usb_notes;
	if (g_heighway) {
		// the lines' own threads take what comes and answer it (open_heighway); what waits here came with a
		// connection's first bytes, before the machine had heard of the connection
		static std::vector<uint8_t> out;
		for (unsigned i = 0; i < vpmu_pb::k_hw_boards; i++) {
			bool fresh = false;
			in.clear(); notes.clear(); out.clear();
			g_line[i].take(in, fresh, notes);
			for (const std::string &n : notes) logf("board line %u: %s", i, n.c_str());
			if (fresh) g_heighway->restart_link(i);
			if (!in.empty()) g_heighway->receive(i, in.data(), in.size(), out);
			if (!out.empty()) g_line[i].send(out);
			if (!in.empty() || fresh) g_line[i].answered(true);
		}
		g_heighway->tick(now_ms);
		send_out();
		return;
	}
	in.clear(); usb_in.clear(); notes.clear(); usb_notes.clear();
	bool fresh = false, usb_fresh = false;
	g_acm.take(in, fresh, notes);
	g_usb.take(usb_in, usb_fresh, usb_notes);   // the game never writes to this line
	for (const std::string &n : notes) logf("%s", n.c_str());
	for (const std::string &n : usb_notes) logf("%s", n.c_str());
	if (fresh) g_board->restart_link();
	if (!in.empty()) g_board->receive(in.data(), in.size(), now_ms, g_answers);
	g_board->tick(now_ms);
	g_board->take_notices(g_notices);
	send_out();
	if (!in.empty() || fresh) g_acm.answered(!g_board->mid_frame());
}

void pb_pinmame_set_switch(int number, int closed, double now_ms)
{
	if (!g_io || number < 0) return;
	if (g_heighway) g_heighway->set_switch(unsigned(number), closed != 0);
	else g_board->set_switch(unsigned(number), closed != 0, now_ms, g_notices);
	send_out();
}

int pb_pinmame_switch(int number) { return g_io && number >= 0 && g_io->switch_closed(unsigned(number)) ? 1 : 0; }

unsigned pb_pinmame_coil(int number, double now_ms) { return g_io && number >= 0 ? g_io->coil_percent(unsigned(number), now_ms) : 0; }
int pb_pinmame_coil_used(int number) { return g_io && number >= 0 && g_io->coil_used(unsigned(number)) ? 1 : 0; }
int pb_pinmame_play(void) { return g_io && g_io->play_enabled() ? 1 : 0; }

int pb_pinmame_led(int number, unsigned char rgb[3])
{
	rgb[0] = rgb[1] = rgb[2] = 0;
	if (!g_io || number < 0 || number >= int(vpmu_pb::k_leds)) return 0;
	const vpmu_pb::rgb_led l = g_io->led(unsigned(number));
	if (!l.used) return 0;
	rgb[0] = l.r; rgb[1] = l.g; rgb[2] = l.b;
	return 1;
}

int pb_pinmame_gpio(int number, double now_ms) { return g_io && number >= 0 && g_io->gpio_on(unsigned(number), now_ms) ? 1 : 0; }
int pb_pinmame_servo(int number) { return g_io && number >= 0 ? g_io->servo_position(unsigned(number)) : -1; }
int pb_pinmame_stepper(int number) { return g_io && number >= 0 ? g_io->stepper_position(unsigned(number)) : -1; }
int pb_pinmame_stepper_switch(int number) { return g_io && number >= 0 && size_t(number) < g_steppers.size() ? int(g_steppers[size_t(number)].sw) : -1; }

void pb_pinmame_counters(char *buffer, int size)
{
	if (!g_io) { copy("stopped", buffer, size); return; }
	if (g_heighway) {
		const vpmu_pb::heighway_counts c = g_heighway->counts();
		uint64_t in = 0, out = 0;
		unsigned up = 0;
		for (vpmu_proc::link &l : g_line) { const auto a = l.get_stats(); in += a.bytes_in; out += a.bytes_out; up += a.up; }
		char text[500];
		snprintf(text, sizeof text, "%u of 4 lines up (%llu bytes in, %llu out), %u boards set up; %llu commands: %llu coils fired, %llu stopped, "
			"%llu LEDs, %llu outputs, %llu restarts, %llu unknown; %llu switch notifications; the tongue at %d (%llu steps, %llu lost at its stops)",
			up, (unsigned long long)in, (unsigned long long)out, g_heighway->boards_up(), (unsigned long long)c.lines, (unsigned long long)c.fires,
			(unsigned long long)c.stops, (unsigned long long)c.leds, (unsigned long long)c.outputs, (unsigned long long)c.resets,
			(unsigned long long)c.unknown, (unsigned long long)c.notices, g_heighway->stepper_position(0), (unsigned long long)c.steps,
			(unsigned long long)g_heighway->stepper_lost(0));
		copy(text, buffer, size);
		return;
	}
	const vpmu_pb::board_counts &c = g_board->counts();
	const auto a = g_acm.get_stats(), u = g_usb.get_stats();
	char line[700];
	int at = snprintf(line, sizeof line,
		"commands' line %s (%llu in, %llu out, %llu connects), notifications' line %s (%llu out); frames %llu: %llu acknowledged, "
		"%llu answered with data (%llu of them as they came), %llu notifications; coils fired %llu by the game, %llu by the boards; %llu bytes dropped, %llu unknown",
		a.up ? "up" : "down", (unsigned long long)a.bytes_in, (unsigned long long)a.bytes_out, (unsigned long long)a.connects,
		u.up ? "up" : "down", (unsigned long long)u.bytes_out, (unsigned long long)c.frames, (unsigned long long)c.acks,
		(unsigned long long)(c.data_answers + g_board->requests_answered()), (unsigned long long)g_board->requests_answered(), (unsigned long long)c.notices, (unsigned long long)c.host_fires,
		(unsigned long long)c.rule_fires, (unsigned long long)c.bytes_dropped, (unsigned long long)c.unknown);
	// the commands the boards acknowledge but do not act on, as the game sent them
	static const uint8_t kept[] = { 0x13, 0x16, 0x37, 0x45, 0x47, 0x58 };
	bool first = true;
	for (uint8_t op : kept)
		if (c.by_opcode[op] && at > 0 && at < int(sizeof line)) {
			at += snprintf(line + at, sizeof line - size_t(at), "%s0x%02x x%llu", first ? "; not acted on: " : ", ", op, (unsigned long long)c.by_opcode[op]);
			first = false;
		}
	if (c.programs && at > 0 && at < int(sizeof line))
		at += snprintf(line + at, sizeof line - size_t(at), "; %llu pulse trains (%llu ended by their switch)",
			(unsigned long long)c.programs, (unsigned long long)c.programs_stopped);
	// the GPIOs the game has turned on (PinMAME shows 0-27, as solenoids 51-78), and its writes past the model's
	if (c.gpio_seen && at > 0 && at < int(sizeof line))
		at += snprintf(line + at, sizeof line - size_t(at), "; GPIOs turned on: 0x%08x, %llu writes past 31",
			unsigned(c.gpio_seen), (unsigned long long)c.gpio_dropped);
	for (size_t i = 0; i < g_board->steppers() && at > 0 && at < int(sizeof line); i++)
		at += snprintf(line + at, sizeof line - size_t(at), "; stepper %zu at %d (%llu steps lost at its stops)", i, g_board->stepper_position(unsigned(i)),
			(unsigned long long)g_board->stepper_lost(unsigned(i)));
	copy(line, buffer, size);
}

} // extern "C"
