// license:BSD-3-Clause

// VPMU's Pinball Brothers subsystem - the boards, their two links to the game, and the game's process (see
// pb_public.h). The game's process is started by P-ROC's game starter (proc_game.h), whose ELF host path it is: the
// start's words before the program that begin VPMU_ are the host's environment, so the two serial lines go to the
// host as one of them, VPMU_ELF_SERIAL.

#include "pb_public.h"
#include "pb_board.h"
#include "../proc/proc_game.h"
#include "../proc/proc_link.h"

#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {

pb_log_fn g_log = nullptr;
std::unique_ptr<vpmu_pb::board> g_board;
vpmu_proc::link g_acm, g_usb;              // the commands' line, the switch notifications' line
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

std::string serial() { return "/dev/ttyACM0=" + g_acm.address() + ";/dev/ttyUSB0=" + g_usb.address(); }

void send_out()
{
	if (!g_answers.empty()) { g_acm.send(g_answers); g_answers.clear(); }
	if (!g_notices.empty()) { g_usb.send(g_notices); g_notices.clear(); }
}

} // namespace

extern "C" {

void pb_pinmame_set_log(pb_log_fn log) { g_log = log; }

int pb_pinmame_start(const pb_start_info *info, char *error, int error_size)
{
	pb_pinmame_stop();
	std::vector<vpmu_pb::switch_rule> rules;
	for (const pb_rule *r = info ? info->rules : nullptr; r && r->sw >= 0; r++)
		rules.push_back({ unsigned(r->sw), unsigned(r->coil), r->hold != 0 });
	std::vector<vpmu_pb::stepper_mech> steppers;
	for (const pb_stepper *m = info ? info->steppers : nullptr; m && m->travel > 0; m++)
		steppers.push_back({ unsigned(m->gpio_enable), unsigned(m->gpio_dir), unsigned(m->gpio_step), m->travel, unsigned(m->sw),
			m->in_zone, m->out_zone, m->start });
	g_board.reset(new vpmu_pb::board(rules, steppers));
	g_steppers = steppers;
	g_log_coils = info ? info->log_coils : 0;
	g_logged_coils = 0;
	g_board->on_coil = [](unsigned coil, bool on, bool from_rule) {
		if (g_logged_coils >= g_log_coils) return;
		g_logged_coils++;
		logf("coil %u %s%s", coil, on ? "on" : "off", from_rule ? " (the boards, from its switch)" : "");
	};
	g_board->on_unknown = [](const uint8_t *f, size_t n) { logf("an opcode the boards do not know: 0x%02x (%zu bytes), acknowledged", f[1], n); };
	g_acm.set_requests([](const uint8_t *in, size_t n, std::vector<uint8_t> &out) { return g_board->answer_requests(in, n, out); });
	std::string why;
	if (!g_acm.open(why) || !g_usb.open(why)) {
		copy("the boards' links do not open: " + why, error, error_size);
		pb_pinmame_stop();
		return 0;
	}
	logf("the boards' two lines listen on 127.0.0.1: commands %s, switch notifications %s",
		g_acm.address().substr(0, g_acm.address().find('#')).c_str(), g_usb.address().substr(0, g_usb.address().find('#')).c_str());
	if (info && info->set && *info->set) {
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
			pb_pinmame_stop();
			return 0;
		}
	}
	return 1;
}

void pb_pinmame_stop(void)
{
	g_game.reset();   // the game first: its lines then close on boards that are still there
	g_acm.close();
	g_usb.close();
	g_board.reset();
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
	if (!g_board || !g_acm.is_open() || !g_usb.is_open()) return 0;
	copy(serial(), buffer, size);
	return 1;
}

void pb_pinmame_pump(double now_ms)
{
	if (!g_board) return;
	if (g_game) g_game->pump();
	// kept from call to call (1000 a second): take() swaps, so the links' readers get these back with their capacity
	static std::vector<uint8_t> in, usb_in;
	static std::vector<std::string> notes, usb_notes;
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
	if (!g_board || number < 0) return;
	g_board->set_switch(unsigned(number), closed != 0, now_ms, g_notices);
	send_out();
}

int pb_pinmame_switch(int number) { return g_board && number >= 0 && g_board->switch_closed(unsigned(number)) ? 1 : 0; }

unsigned pb_pinmame_coil(int number, double now_ms) { return g_board && number >= 0 ? g_board->coil_percent(unsigned(number), now_ms) : 0; }
int pb_pinmame_coil_used(int number) { return g_board && number >= 0 && g_board->coil_used(unsigned(number)) ? 1 : 0; }
int pb_pinmame_play(void) { return g_board && g_board->play_enabled() ? 1 : 0; }

int pb_pinmame_led(int number, unsigned char rgb[3])
{
	rgb[0] = rgb[1] = rgb[2] = 0;
	if (!g_board || number < 0 || number >= int(vpmu_pb::k_leds)) return 0;
	const vpmu_pb::rgb_led &l = g_board->led(unsigned(number));
	if (!l.used) return 0;
	rgb[0] = l.r; rgb[1] = l.g; rgb[2] = l.b;
	return 1;
}

int pb_pinmame_gpio(int number, double now_ms) { return g_board && number >= 0 && g_board->gpio_on(unsigned(number), now_ms) ? 1 : 0; }
int pb_pinmame_servo(int number) { return g_board && number >= 0 ? g_board->servo_position(unsigned(number)) : -1; }
int pb_pinmame_stepper(int number) { return g_board && number >= 0 ? g_board->stepper_position(unsigned(number)) : -1; }
int pb_pinmame_stepper_switch(int number) { return g_board && number >= 0 && size_t(number) < g_steppers.size() ? int(g_steppers[size_t(number)].sw) : -1; }

void pb_pinmame_counters(char *buffer, int size)
{
	if (!g_board) { copy("stopped", buffer, size); return; }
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
	static const uint8_t kept[] = { 0x13, 0x16, 0x36, 0x37, 0x38, 0x45, 0x46, 0x47, 0x57, 0x58 };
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
