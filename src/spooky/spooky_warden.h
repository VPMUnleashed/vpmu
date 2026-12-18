// license:BSD-3-Clause
#pragma once

// The Warden board of Spooky Pinball's machines (Evil Dead and others) as the game program sees it on its
// serial line. The protocol and the board's behaviour are ported from Pinball Asset Decryptor's
// tools/spooky_emu/spkwarden.py, Copyright (c) 2026 David Vanderburgh, MIT License (THIRD_PARTY_NOTICES.md).
//
//   host -> board   0x3E <opcode> <arguments>   a fixed count per opcode (argument_count)
//   board -> host   0x3C 1|0 <switch>           a switch went active / inactive
//                   0x3C <opcode> <reply>       switch state, coil configuration, board name, stepper
//
// The board reports logical switch states: 1 is what the game calls active, optos included.
// Nothing here has a thread or a clock of its own: the caller passes the time in milliseconds and calls tick().

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

class spooky_warden
{
public:
	static constexpr int SWITCHES = 256, COILS = 256, LEDS = 256, SERVOS = 256;

	using log_func = std::function<void (const std::string &)>;
	explicit spooky_warden(log_func log = nullptr) : m_log(std::move(log)) {}

	// ---- the game's side of the line
	void host_bytes(const uint8_t *data, size_t size, uint64_t now);
	std::vector<uint8_t> take_output() { std::vector<uint8_t> out; out.swap(m_out); return out; }
	void tick(uint64_t now);               // what was due by now: releases, timed holds, the stepper

	// ---- the table's side
	void set_switch(int n, bool on, uint64_t now);
	bool switch_state(int n) const { return valid(n) && m_switch[size_t(n)]; }
	bool coil_on(int n, uint64_t now) const; // held, pulsed within PULSE_MS, or a flipper's while its button is closed
	uint32_t coil_pulses(int n) const { return valid(n) ? m_pulses[size_t(n)] : 0; }
	uint32_t led(int n, uint64_t now) const; // 0xRRGGBB as it shows now: the overlay over the base, blinking
	int servo(int n) const { return valid(n) ? m_servo[size_t(n)] : -1; } // degrees; -1: never set
	bool start_lamp() const { return m_startLamp; }
	bool launch_lamp() const { return m_launchLamp; }
	bool power_48v() const { return m_48v; }
	uint32_t stepper_position() const { return m_stepMm; }

	// ---- telemetry
	uint64_t messages() const { return m_messages; }
	int coils_configured() const { return int(m_coilConfig.size()); }
	const std::map<int, uint32_t> &unknown() const { return m_unknown; }

	static int argument_count(int opcode); // -1: not an opcode of the board

	static constexpr uint64_t PULSE_MS = 80;      // how long a pulse reads on: a table looks once a frame
	static constexpr uint64_t MIN_PRESS_MS = 120; // the cabinet's buttons: the game asks again before it believes one
	static constexpr uint64_t EOS_MS = 15;        // a flipper's end of stroke after its button
	static constexpr int FIRST_CABINET = 81;      // switches from here on are the cabinet's

private:
	enum class mode : uint8_t { SOLID, BLINK, BREATHE, CHIRP, RAINBOW, CROSSFADE };
	struct light { uint32_t rgb = 0; mode how = mode::SOLID; uint8_t speed = 0; };
	struct flipper { uint8_t high, low, eos; };
	struct action { uint8_t coil, delay; };
	struct due { uint64_t at; int kind, n; uint32_t gen; };
	enum { DUE_RELEASE, DUE_FIRE, DUE_HOLD_END, DUE_STEPPER, DUE_EOS_ON, DUE_EOS_OFF };
	enum { STEPPER_MOVING = 2, STEPPER_IDLE = 3, STEPPER_DISABLED = 4, STEPPER_HOMING = 5 };

	static bool valid(int n) { return n >= 0 && n < 256; }
	void message(int op, const uint8_t *a, uint64_t now);
	void led_message(int op, const uint8_t *a);
	void stepper_message(int op, const uint8_t *a, uint64_t now);
	void fire(int coil, uint64_t now);
	void hold(int coil, bool on);
	void put_switch(int n, bool on, uint64_t now);
	void send(std::initializer_list<uint8_t> bytes) { m_out.insert(m_out.end(), bytes); }
	void later(uint64_t at, int kind, int n, uint32_t gen) { m_due.push_back({ at, kind, n, gen }); }
	void log(const std::string &text) const { if (m_log) m_log(text); }
	static uint32_t shown(const light &l, uint64_t now);

	log_func m_log;
	std::vector<uint8_t> m_in, m_out;
	std::vector<due> m_due;
	std::array<uint8_t, 256> m_switch{}, m_wanted{}, m_held{}, m_inverted{};
	std::array<uint64_t, 256> m_madeAt{}, m_pulsedAt{};
	std::array<uint32_t, 256> m_pulses{}, m_holdGen{}, m_pressGen{};
	std::array<light, 256> m_led{}, m_overlay{};
	std::array<int, 256> m_servo = [] { std::array<int, 256> a{}; a.fill(-1); return a; }();
	std::map<int, std::array<uint8_t, 4>> m_coilConfig;
	std::map<int, flipper> m_flippers;
	std::map<int, action> m_actions;
	std::map<int, uint32_t> m_unknown;
	bool m_startLamp = false, m_launchLamp = false, m_48v = false;
	int m_stepState = STEPPER_IDLE;
	uint32_t m_stepMm = 0, m_stepTarget = 0, m_stepSpeed = 0; // millimetres, and a second
	uint64_t m_messages = 0;
};
