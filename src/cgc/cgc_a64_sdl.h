// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - SDL 2's audio side, provided by the host to a 64-bit game
//
// The game uses SDL for sound only: it opens the default device with a callback, which SDL calls on a
// thread of its own for each buffer the device is about to play. Here the thread is the guest's own
// too (the machine's pthread_create makes it, so it has its C library's thread state), its body a
// stand-in function that waits until the next buffer is due in emulated time, calls the game's
// callback and takes what it wrote.

#pragma once

#include "cgc_a64_hle.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class cgc_a64_sdl
{
public:
	// The functions, for cgc_a64_linux's config: the library under `path`; libc where the guest has it.
	// This object outlives the run
	cgc_a64_hle::stand_in library(const std::string &path, const std::string &libc);

	// The sound played since the last call: 16-bit stereo frames, at rate(). From any thread
	size_t take(int16_t *dst, size_t frames);
	uint32_t rate() const { return m_rate; }
	uint64_t buffers() const { return m_buffers; } // callbacks made so far

private:
	static constexpr size_t RING = 48000; // frames kept for a host that is late: the oldest go
	std::string m_libc;
	uint32_t m_rate = 48000, m_channels = 2, m_samples = 1024, m_size = 4096;
	uint64_t m_callback = 0, m_userdata = 0, m_buffer = 0;
	bool m_open = false, m_paused = true, m_filled = false;
	uint64_t m_due_ns = 0, m_buffers = 0;
	std::mutex m_lock;
	std::vector<int16_t> m_ring = std::vector<int16_t>(2 * RING);
	size_t m_head = 0, m_count = 0;

	void open(cgc_a64_hle::call &c);
	void thread(cgc_a64_hle::call &c);
	void collect(cgc_a64_hle::call &c);
};
