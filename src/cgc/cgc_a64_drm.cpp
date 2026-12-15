// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a 64-bit game's display. See cgc_a64_drm.h

#include "cgc_a64_drm.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
constexpr int64_t E_NOENT = 2, E_NOMEM = 12, E_FAULT = 14, E_INVAL = 22, E_NOTTY = 25;
constexpr uint32_t CRTC = 50, ENCODER = 40, CONNECTOR = 33; // object ids
constexpr unsigned OFFSET_SHIFT = 28;                       // MAP_DUMB's offset: the handle up there

void put16(uint8_t *p, uint32_t v) { const uint16_t x = uint16_t(v); std::memcpy(p, &x, 2); }
void put32(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }
uint32_t get32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t get64(const uint8_t *p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
}

void cgc_a64_drm::start(uint32_t width, uint32_t height, uint32_t hz)
{
	const std::lock_guard<std::mutex> lock(m_lock);
	m_width = width;
	m_height = height;
	m_hz = hz;
	m_buffers.clear();
	m_framebuffers.clear();
	m_next_handle = 1;
	m_next_fb = 100;
	m_on_screen = 0;
	m_shown = 0;
	m_copy.clear();
	m_copy_of = buffer();
}

// struct drm_mode_modeinfo, with blanking intervals a panel of the size could have
void cgc_a64_drm::mode(uint8_t out[68]) const
{
	std::memset(out, 0, 68);
	const uint32_t htotal = m_width + 160, vtotal = m_height + 30;
	put32(out + 0, htotal * vtotal / 1000 * m_hz);
	put16(out + 4, m_width); put16(out + 6, m_width + 48); put16(out + 8, m_width + 80); put16(out + 10, htotal);
	put16(out + 14, m_height); put16(out + 16, m_height + 3); put16(out + 18, m_height + 13); put16(out + 20, vtotal);
	put32(out + 24, m_hz);
	put32(out + 32, 0x48); // preferred, from the driver
	std::snprintf(reinterpret_cast<char *>(out + 36), 32, "%ux%u", m_width, m_height);
}

int64_t cgc_a64_drm::ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note)
{
	(void)now_ns;
	if (((req >> 8) & 0xff) != 0x64) return -E_NOTTY; // 'd'
	const uint32_t size = (req >> 16) & 0x3fff;
	uint8_t s[128] = {};
	if (size > sizeof(s) || (size && !m_mem.read(arg, s, size))) return -E_FAULT;
	auto done = [&]() { return m_mem.write(arg, s, size) ? int64_t(0) : -E_FAULT; };
	// an object list the caller gives room for: filled when it holds them all
	auto ids = [&](size_t pointer, size_t count, uint32_t id) {
		if (get64(s + pointer) && get32(s + count) >= 1) m_mem.put<uint32_t>(get64(s + pointer), id);
		put32(s + count, 1);
	};
	switch (req & 0xff) {
	case 0x0c: { // GET_CAP { u64 capability, value }: dumb buffers, and nothing more
		const uint64_t v = get64(s) == 1 ? 1 : 0;
		std::memcpy(s + 8, &v, 8);
		return done();
	}
	case 0xa0: // GETRESOURCES: four id lists, their counts, the size limits
		put32(s + 32, 0);
		ids(8, 36, CRTC); ids(16, 40, CONNECTOR); ids(24, 44, ENCODER);
		put32(s + 48, 0); put32(s + 52, 7680); put32(s + 56, 0); put32(s + 60, 7680);
		return done();
	case 0xa1: // GETCRTC { u64 connectors; u32 count, crtc, fb, x, y, gamma, mode_valid; modeinfo }
		if (get32(s + 12) != CRTC) return -E_NOENT;
		put32(s + 16, m_on_screen); put32(s + 20, 0); put32(s + 24, 0); put32(s + 28, 256); put32(s + 32, 1);
		mode(s + 36);
		return done();
	case 0xa2: { // SETCRTC, the same
		if (get32(s + 12) != CRTC) return -E_NOENT;
		const uint32_t fb = get32(s + 16);
		if (fb && !m_framebuffers.count(fb)) return -E_NOENT;
		m_on_screen = fb;
		if (fb) { m_shown++; copy_shown(); }
		return done();
	}
	case 0xa6: // GETENCODER { u32 encoder, type, crtc, possible_crtcs, possible_clones }
		if (get32(s) != ENCODER) return -E_NOENT;
		put32(s + 4, 2); put32(s + 8, CRTC); put32(s + 12, 1); put32(s + 16, 0); // TMDS
		return done();
	case 0xa7: { // GETCONNECTOR { u64 encoders, modes, props, values; u32 modes, props, encoders, encoder, ... }
		if (get32(s + 48) != CONNECTOR) return -E_NOENT;
		if (get64(s + 8) && get32(s + 32) >= 1) { uint8_t m[68]; mode(m); if (!m_mem.write(get64(s + 8), m, sizeof(m))) return -E_FAULT; }
		put32(s + 32, 1);
		put32(s + 36, 0);
		ids(0, 40, ENCODER);
		put32(s + 44, ENCODER);
		put32(s + 52, 11); put32(s + 56, 1); put32(s + 60, 1);    // HDMI-A-1, connected
		put32(s + 64, 480); put32(s + 68, 111); put32(s + 72, 1); // mm; the subpixel order unknown
		return done();
	}
	case 0xae: { // ADDFB { u32 fb, width, height, pitch, bpp, depth, handle }
		const uint32_t handle = get32(s + 24);
		if (!m_buffers.count(handle)) return -E_NOENT;
		const uint32_t fb = m_next_fb++;
		m_framebuffers[fb] = handle;
		put32(s, fb);
		return done();
	}
	case 0xaf: // RMFB
		if (!m_framebuffers.erase(get32(s))) return -E_NOENT;
		if (m_on_screen == get32(s)) m_on_screen = 0;
		return 0;
	case 0xb2: { // CREATE_DUMB { u32 height, width, bpp, flags, handle, pitch; u64 size }
		buffer b;
		b.height = get32(s); b.width = get32(s + 4); b.bpp = get32(s + 8);
		if (!b.width || !b.height || b.width > 7680 || b.height > 7680 || (b.bpp != 16 && b.bpp != 32)) return -E_INVAL;
		b.pitch = (b.width * b.bpp / 8 + 63) & ~63u;
		b.size = (uint64_t(b.pitch) * b.height + cgc_a64_memory::PAGE_SIZE - 1) & ~(cgc_a64_memory::PAGE_SIZE - 1);
		b.addr = m_mem.map(0, b.size, cgc_a64_memory::PROT_READ | cgc_a64_memory::PROT_WRITE);
		if (!b.addr) return -E_NOMEM;
		const uint32_t handle = m_next_handle++;
		m_buffers[handle] = b;
		put32(s + 16, handle); put32(s + 20, b.pitch);
		std::memcpy(s + 24, &b.size, 8);
		note = "display buffer " + std::to_string(handle) + ": " + std::to_string(b.width) + " x " + std::to_string(b.height) + ", " + std::to_string(b.bpp) + " bits";
		return done();
	}
	case 0xb3: { // MAP_DUMB { u32 handle, pad; u64 offset }
		if (!m_buffers.count(get32(s))) return -E_NOENT;
		const uint64_t offset = uint64_t(get32(s)) << OFFSET_SHIFT;
		std::memcpy(s + 8, &offset, 8);
		return done();
	}
	case 0xb4: { // DESTROY_DUMB
		auto it = m_buffers.find(get32(s));
		if (it == m_buffers.end()) return -E_NOENT;
		m_mem.unmap(it->second.addr, it->second.size);
		m_buffers.erase(it);
		return 0;
	}
	default:
		return -E_NOTTY;
	}
}

uint64_t cgc_a64_drm::memory(uint64_t offset, uint64_t len) const
{
	const auto it = m_buffers.find(uint32_t(offset >> OFFSET_SHIFT));
	return it != m_buffers.end() && len <= it->second.size ? it->second.addr : 0;
}

void cgc_a64_drm::copy_shown()
{
	const std::lock_guard<std::mutex> lock(m_lock);
	if (!m_wanted) return;
	const auto fb = m_framebuffers.find(m_on_screen);
	const auto b = fb == m_framebuffers.end() ? m_buffers.end() : m_buffers.find(fb->second);
	if (b == m_buffers.end()) return;
	m_copy_of = b->second;
	m_copy.resize(size_t(b->second.pitch) * b->second.height);
	if (!m_mem.read(b->second.addr, m_copy.data(), m_copy.size())) m_copy.clear();
}

bool cgc_a64_drm::frame(std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h)
{
	const std::lock_guard<std::mutex> lock(m_lock);
	m_wanted = true;
	if (m_copy.empty()) return false;
	w = m_copy_of.width;
	h = m_copy_of.height;
	rgba.resize(size_t(w) * h * 4);
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *src = &m_copy[size_t(y) * m_copy_of.pitch];
		uint8_t *dst = &rgba[size_t(y) * w * 4];
		for (uint32_t x = 0; x < w; x++, dst += 4) {
			if (m_copy_of.bpp == 16) { // RGB565
				uint16_t p;
				std::memcpy(&p, src + 2 * x, 2);
				const unsigned r = p >> 11, g = (p >> 5) & 63, b = p & 31;
				dst[0] = uint8_t(r << 3 | r >> 2); dst[1] = uint8_t(g << 2 | g >> 4); dst[2] = uint8_t(b << 3 | b >> 2);
			} else { dst[0] = src[4 * x + 2]; dst[1] = src[4 * x + 1]; dst[2] = src[4 * x]; }
			dst[3] = 255;
		}
	}
	return true;
}
