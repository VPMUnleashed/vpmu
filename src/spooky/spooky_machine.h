// license:BSD-3-Clause
#pragma once

// A Spooky Pinball machine: the game program in a process of its own (vpmu_unity) and the Warden board it
// talks to (spooky_warden). poll() moves the bytes between them; call it about every millisecond.

#include "spooky_warden.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

class spooky_machine
{
public:
	struct setup
	{
		std::filesystem::path player;   // vpmu_unity.exe
		std::filesystem::path uptest;   // the game: UnityPlayer.dll, main_Data
		std::filesystem::path assets;   // its media
		std::filesystem::path game;     // its settings, audits, scores and logs: written to
		int width = 1280, height = 720;
	};

	explicit spooky_machine(std::function<void (const std::string &)> log);
	~spooky_machine();

	bool start(const setup &s, std::string &error);
	void stop();
	void poll(uint64_t now);               // milliseconds
	bool running(std::string &reason) const;
	bool connected() const;                // the game has opened its board
	spooky_warden &board() { return m_board; }

	// The newest picture, BGRA, rows top down; returns how many there have been (0: none yet). It is only
	// copied when there is one newer than `have`
	uint32_t picture(uint32_t have, std::vector<uint8_t> &pixels, int &width, int &height) const;

	// The sound since the last call, 16-bit stereo at 48 kHz: up to `frames` of them
	static constexpr int AUDIO_HZ = 48000;
	unsigned sound(int16_t *to, unsigned frames);

private:
	struct process;
	std::unique_ptr<process> m_process;
	std::function<void (const std::string &)> m_log;
	spooky_warden m_board;
	uint32_t m_heard = 0;
};
