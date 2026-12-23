// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a 64-bit game's display: /dev/dri/card*, at the kernel's interface
//
// The game draws with the CPU into "dumb" buffers through the machine's own libdrm, whose requests
// (linux/uapi/drm) arrive here as ioctls: one connected connector with one mode, one encoder, one
// CRTC. SETCRTC is the game's flip: the buffer it names is what the panel shows. (The 32-bit games'
// is in cgc_devices.)

#pragma once

#include "cgc_a64_memory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class cgc_a64_drm
{
public:
	explicit cgc_a64_drm(cgc_a64_memory &mem) : m_mem(mem) {}

	void start(uint32_t width, uint32_t height, uint32_t hz);

	// -errno or the result; -25 (ENOTTY) for a request it does not model
	int64_t ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note);
	// mmap() of the device at the offset MAP_DUMB gave: where the buffer is
	uint64_t memory(uint64_t offset, uint64_t len) const;

	// The picture on the panel, as it was when it went up, as b,g,r,x bytes (little endian 0x00RRGGBB words,
	// the fourth byte unused); false before the first one. From any thread. The shown buffer is copied only
	// while someone asks for pictures
	bool frame(std::vector<uint8_t> &bgra, uint32_t &w, uint32_t &h);
	uint64_t shown() const { return m_shown; }  // pictures shown so far

private:
	struct buffer { uint32_t width = 0, height = 0, bpp = 0, pitch = 0; uint64_t size = 0, addr = 0; };

	cgc_a64_memory &m_mem;
	uint32_t m_width = 0, m_height = 0, m_hz = 60;
	std::map<uint32_t, buffer> m_buffers;         // by handle
	std::map<uint32_t, uint32_t> m_framebuffers;  // framebuffer id -> handle
	uint32_t m_next_handle = 1, m_next_fb = 100, m_on_screen = 0;
	uint64_t m_shown = 0;
	std::mutex m_lock;                            // the picture's copy against a reader on another thread
	bool m_wanted = false;
	buffer m_copy_of;
	std::vector<uint8_t> m_copy;

	void mode(uint8_t out[68]) const;
	void copy_shown();
};
