// license:BSD-3-Clause
#pragma once

// The shared memory through which vpmu_unity (spooky_player.cpp) hands the game's pictures to VPMU
// (spooky_machine_win.cpp): the newest of three buffers, rows top down, BGRA. And its sound: 16-bit stereo at
// 48 kHz in a ring, `audio` counting the frames written.

#include <atomic>
#include <cstdint>

struct spooky_video
{
	static constexpr uint32_t MAGIC = 0x564b5053, MAX_W = 1920, MAX_H = 1080;
	uint32_t magic;
	uint32_t width, height;
	std::atomic<uint32_t> frames;  // pictures finished; the newest is in pixels[(frames - 1) % 3]
	std::atomic<uint32_t> audio;
	uint32_t reserved[11];
	static constexpr uint32_t AUDIO_HZ = 48000, AUDIO_FRAMES = 1u << 16;
	int16_t sound[AUDIO_FRAMES][2];
	uint8_t pixels[3][MAX_W * MAX_H * 4];
};
