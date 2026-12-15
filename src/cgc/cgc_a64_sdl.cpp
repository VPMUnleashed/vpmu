// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - SDL 2's audio side for a 64-bit game. See cgc_a64_sdl.h

#include "cgc_a64_sdl.h"

#include <algorithm>
#include <cstring>

namespace {
const char *const THREAD = "cgc_sdl_audio_thread"; // the stand-in's own export: the audio thread's body
constexpr uint32_t DEVICE = 2;                     // SDL_OpenAudioDevice's first id; 1 is SDL_OpenAudio's
constexpr uint16_t S16LSB = 0x8010;
}

cgc_a64_hle::stand_in cgc_a64_sdl::library(const std::string &path, const std::string &libc)
{
	using call = cgc_a64_hle::call;
	m_libc = libc;
	m_open = m_filled = false;
	m_paused = true;
	m_buffer = 0;
	m_head = m_count = 0;
	auto zero = [](call &c) { c.ret(0); };
	auto text = [](const char *s) { return [s](call &c) { c.ret(c.hle().alloc_string(s)); }; };
	cgc_a64_hle::stand_in lib;
	lib.soname = "libSDL2-2.0.so.0";
	lib.path = path;
	lib.functions = {
		{ "SDL_Init", zero }, { "SDL_Quit", zero },
		{ "SDL_GetError", text("") },
		{ "SDL_GetTicks", [](call &c) { c.ret(uint32_t(c.now_ns() / 1000000)); } },
		{ "SDL_GetNumAudioDrivers", [](call &c) { c.ret(1); } },
		{ "SDL_GetAudioDriver", text("alsa") }, { "SDL_GetCurrentAudioDriver", text("alsa") },
		{ "SDL_GetAudioDeviceName", text("PinMAME") },
		{ "SDL_OpenAudioDevice", [this](call &c) { open(c); } },
		{ "SDL_CloseAudioDevice", [this](call &c) { m_open = false; c.ret(0); } },
		{ "SDL_PauseAudioDevice", [this](call &c) { m_paused = c.x(1) != 0; if (!m_paused) m_due_ns = std::max(m_due_ns, c.now_ns()); c.ret(0); } },
		// SDL_OpenAudio's device, which the game does not open
		{ "SDL_PauseAudio", zero }, { "SDL_LockAudio", zero }, { "SDL_UnlockAudio", zero },
		{ THREAD, [this](call &c) { thread(c); } },
	};
	return lib;
}

// SDL_OpenAudioDevice(name, iscapture, const SDL_AudioSpec *desired, SDL_AudioSpec *obtained, allowed):
// the spec is { int freq; u16 format; u8 channels, silence; u16 samples, pad; u32 size; callback; userdata }
void cgc_a64_sdl::open(cgc_a64_hle::call &c)
{
	uint8_t spec[32];
	const uint64_t obtained = c.x(3);
	uint16_t format = 0, samples = 0;
	if (m_open || c.x(1) || !c.mem().read(c.x(2), spec, sizeof(spec))) { c.ret(0); return; }
	std::memcpy(&m_rate, spec, 4);
	std::memcpy(&format, spec + 4, 2);
	m_channels = spec[6];
	std::memcpy(&samples, spec + 8, 2);
	std::memcpy(&m_callback, spec + 16, 8);
	std::memcpy(&m_userdata, spec + 24, 8);
	const uint64_t create = c.hle().guest_function(m_libc, "pthread_create"), body = c.hle().address_of(THREAD);
	if (format != S16LSB || !m_channels || m_channels > 2 || !samples || m_rate < 8000 || !m_callback || !create || !body) {
		c.hle().log("sdl: the audio device was not opened (format " + std::to_string(format) + ", " + std::to_string(m_channels) + " channels)");
		c.ret(0);
		return;
	}
	m_samples = samples;
	m_size = m_samples * m_channels * 2;
	std::memcpy(spec + 12, &m_size, 4);
	if (obtained) c.mem().write(obtained, spec, sizeof(spec));
	m_buffer = c.hle().alloc(m_size);
	const uint64_t id = c.hle().alloc(8);
	m_open = true;
	m_paused = true;
	m_filled = false;
	m_due_ns = c.now_ns();
	c.hle().log("sdl: audio at " + std::to_string(m_rate) + " Hz, " + std::to_string(m_channels) + " channels, " + std::to_string(m_samples) + " samples a buffer");
	c.call_guest(create, { id, 0, body, 0 }, [this](cgc_a64_hle::call &r) {
		if (r.result()) { m_open = false; r.hle().log("sdl: no audio thread"); }
		r.ret(m_open ? DEVICE : 0);
	});
}

// The audio thread: once a buffer's time is up, the next one is filled. It runs again (as itself, then
// as its continuation) each time a wait is over
void cgc_a64_sdl::thread(cgc_a64_hle::call &c)
{
	if (m_filled) collect(c);
	if (!m_open) { c.ret(0); return; } // the thread ends
	if (m_paused) { c.wait_until(c.now_ns() + 5000000, true); return; }
	if (c.now_ns() < m_due_ns) { c.wait_until(m_due_ns, true); return; }
	std::memset(c.mem().host(m_buffer, m_size), 0, m_size);
	m_filled = true;
	c.call_guest(m_callback, { m_userdata, m_buffer, m_size }, [this](cgc_a64_hle::call &r) { thread(r); });
}

void cgc_a64_sdl::collect(cgc_a64_hle::call &c)
{
	m_filled = false;
	m_buffers++;
	m_due_ns += uint64_t(m_samples) * 1000000000ull / m_rate;
	if (m_due_ns + 100000000 < c.now_ns()) m_due_ns = c.now_ns(); // far behind (a long stall): from now on again
	const int16_t *src = reinterpret_cast<const int16_t *>(c.mem().host(m_buffer, m_size, false));
	if (!src) return;
	const std::lock_guard<std::mutex> lock(m_lock);
	for (uint32_t i = 0; i < m_samples; i++) {
		const size_t at = (m_head + m_count) % RING;
		m_ring[2 * at] = src[i * m_channels];
		m_ring[2 * at + 1] = src[i * m_channels + m_channels - 1];
		if (m_count < RING) m_count++; else m_head = (m_head + 1) % RING;
	}
}

size_t cgc_a64_sdl::take(int16_t *dst, size_t frames)
{
	const std::lock_guard<std::mutex> lock(m_lock);
	const size_t n = std::min(frames, m_count);
	for (size_t i = 0; i < n; i++) {
		dst[2 * i] = m_ring[2 * m_head];
		dst[2 * i + 1] = m_ring[2 * m_head + 1];
		m_head = (m_head + 1) % RING;
	}
	m_count -= n;
	return n;
}
