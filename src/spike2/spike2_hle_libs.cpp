// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the host's EGL/OpenGL ES, gstreamer/glib and ALSA. See spike2_hle.h
//
// EGL and OpenGL ES go to the host's renderer when there is one (spike2_hle_gl.cpp); without it
// they are a null renderer - every call succeeds and objects get names, so the game sets up its
// display and runs, and nothing is drawn. ALSA takes the game's samples at the pace the card would
// play them.

#include "spike2_hle.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>

namespace {

using call = spike2_hle::call;

constexpr uint32_t EGL_TRUE = 1, EGL_SUCCESS = 0x3000;
constexpr uint64_t FRAME_NS = 1000000000ull / 60; // the LCD's refresh

// Object names GL hands out, one counter for all kinds: names never repeat
uint32_t g_next_name = 1;

// EGL ------------------------------------------------------------------------------------------

struct egl_state
{
	uint64_t next_swap_ns = 0;
	uint64_t swaps = 0;
	std::map<uint32_t, uint32_t> strings; // glGetString name -> guest string
};
egl_state g_egl;

} // anonymous namespace

bool spike2_hle_register_gl(spike2_hle &hle);

void spike2_hle_register_egl(spike2_hle &hle)
{
	if (spike2_hle_register_gl(hle)) return; // the host draws (spike2_hle_gl.cpp)
	g_egl = egl_state();
	g_next_name = 1;
	auto ret_true = [](call &c) { c.ret(EGL_TRUE); };

	// Vivante's framebuffer platform: one display, the LCD
	hle.add_handler("fbGetDisplayByIndex", [](call &c) { c.ret(0x1000); });
	hle.add_handler("fbGetDisplayGeometry", [](call &c) {
		const uint32_t w = c.hle().cfg().display_width, h = c.hle().cfg().display_height;
		if (c.arg(1)) c.mem().write32(c.arg(1), w);
		if (c.arg(2)) c.mem().write32(c.arg(2), h);
		c.ret(0);
	});
	hle.add_handler("fbCreateWindow", [](call &c) { c.ret(0x2000); });

	hle.add_handler("eglGetDisplay", [](call &c) { c.ret(1); });
	hle.add_handler("eglInitialize", [](call &c) {
		if (c.arg(1)) c.mem().write32(c.arg(1), 1);
		if (c.arg(2)) c.mem().write32(c.arg(2), 4);
		c.ret(EGL_TRUE);
	});
	hle.add_handler("eglBindAPI", ret_true);
	hle.add_handler("eglChooseConfig", [](call &c) {
		// (display, attributes, configs, size, count): one config fits everything
		if (c.arg(2) && c.arg(3)) c.mem().write32(c.arg(2), 1);
		if (c.arg(4)) c.mem().write32(c.arg(4), 1);
		c.ret(EGL_TRUE);
	});
	hle.add_handler("eglCreateWindowSurface", [](call &c) { c.ret(0x3001); });
	hle.add_handler("eglCreateContext", [](call &c) { c.ret(0x4001); });
	hle.add_handler("eglMakeCurrent", ret_true);
	hle.add_handler("eglReleaseThread", ret_true);
	hle.add_handler("eglTerminate", ret_true);
	hle.add_handler("eglGetError", [](call &c) { c.ret(EGL_SUCCESS); });
	hle.add_handler("eglGetProcAddress", [](call &c) {
		const std::string name = c.str(0);
		const uint32_t addr = c.hle().address_of(name);
		if (!addr) c.hle().log("hle: eglGetProcAddress(\"" + name + "\") - not provided");
		c.ret(addr);
	});
	// The display shows a frame at each vertical blank: the swap waits for the next one, which is
	// what paces the game's render thread
	hle.add_handler("eglSwapBuffers", [](call &c) {
		const uint64_t now = c.now_ns();
		uint64_t next = g_egl.next_swap_ns;
		if (next <= now) next = (now / FRAME_NS + 1) * FRAME_NS;
		g_egl.next_swap_ns = next + FRAME_NS;
		if (++g_egl.swaps == 1 || g_egl.swaps % 600 == 0)
			c.hle().log("hle: eglSwapBuffers - frame " + std::to_string(g_egl.swaps) + " at " + std::to_string(now / 1000000) + " ms");
		c.ret(EGL_TRUE);
		c.wait_until(next, false);
	});

	// OpenGL ES 2.0, as the board's Vivante driver describes itself
	hle.add_handler("glGetString", [](call &c) {
		const uint32_t name = c.arg(0);
		auto it = g_egl.strings.find(name);
		if (it == g_egl.strings.end()) {
			const char *s = name == 0x1F00 ? "Vivante Corporation"
				: name == 0x1F01 ? "Vivante GC2000"
				: name == 0x1F02 ? "OpenGL ES 2.0"
				: name == 0x8B8C ? "OpenGL ES GLSL ES 1.00"
				: name == 0x1F03 ? "GL_OES_vertex_array_object GL_OES_mapbuffer GL_OES_element_index_uint GL_OES_texture_npot "
				                   "GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_packed_depth_stencil GL_EXT_texture_format_BGRA8888 "
				                   "GL_VIV_direct_texture GL_OES_compressed_ETC1_RGB8_texture"
				: "";
			it = g_egl.strings.emplace(name, c.hle().alloc_string(s)).first;
		}
		c.ret(it->second);
	});
	hle.add_handler("glGetError", [](call &c) { c.ret(0); });
	hle.add_handler("glGetIntegerv", [](call &c) {
		const uint32_t pname = c.arg(0), out = c.arg(1);
		if (!out) return;
		switch (pname) {
		case 0x0D33: c.mem().write32(out, 8192); break;      // GL_MAX_TEXTURE_SIZE
		case 0x8869: c.mem().write32(out, 16); break;        // GL_MAX_VERTEX_ATTRIBS
		case 0x8872: c.mem().write32(out, 16); break;        // GL_MAX_TEXTURE_IMAGE_UNITS
		case 0x8B4D: c.mem().write32(out, 32); break;        // GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS
		case 0x84E8: c.mem().write32(out, 8192); break;      // GL_MAX_RENDERBUFFER_SIZE
		case 0x0BA2: {                                        // GL_VIEWPORT
			const uint32_t v[4] = { 0, 0, c.hle().cfg().display_width, c.hle().cfg().display_height };
			c.mem().write(out, v, 16);
			break;
		}
		default: c.mem().write32(out, 0); break;
		}
	});
	hle.add_handler("glGetBooleanv", [](call &c) { if (c.arg(1)) { const uint8_t f = 0; c.mem().write(c.arg(1), &f, 1); } });
	hle.add_handler("glIsEnabled", [](call &c) { c.ret(0); });
	auto new_name = [](call &c) { c.ret(g_next_name++); };
	auto gen_names = [](call &c) {
		for (uint32_t i = 0; i < c.arg(0); i++) c.mem().write32(c.arg(1) + 4 * i, g_next_name++);
	};
	hle.add_handler("glCreateShader", new_name);
	hle.add_handler("glCreateProgram", new_name);
	for (const char *g : { "glGenBuffers", "glGenTextures", "glGenFramebuffers", "glGenVertexArrays", "glGenRenderbuffers" })
		hle.add_handler(g, gen_names);
	hle.add_handler("glGetShaderiv", [](call &c) {
		const uint32_t pname = c.arg(1), out = c.arg(2);
		if (out) c.mem().write32(out, pname == 0x8B81 ? 1 : 0); // GL_COMPILE_STATUS
	});
	hle.add_handler("glGetProgramiv", [](call &c) {
		const uint32_t pname = c.arg(1), out = c.arg(2);
		if (out) c.mem().write32(out, pname == 0x8B82 || pname == 0x8B83 ? 1 : 0); // GL_LINK_STATUS, GL_VALIDATE_STATUS
	});
	auto empty_log = [](call &c) {
		// (object, size, length*, log)
		if (c.arg(2)) c.mem().write32(c.arg(2), 0);
		if (c.arg(3) && c.arg(1)) { const uint8_t z = 0; c.mem().write(c.arg(3), &z, 1); }
	};
	hle.add_handler("glGetShaderInfoLog", empty_log);
	hle.add_handler("glGetProgramInfoLog", empty_log);
	hle.add_handler("glGetUniformLocation", new_name);
	hle.add_handler("glGetAttribLocation", new_name);
	hle.add_handler("glCheckFramebufferStatus", [](call &c) { c.ret(0x8CD5); }); // GL_FRAMEBUFFER_COMPLETE
	hle.add_handler("glFenceSync", new_name);
	hle.add_handler("glClientWaitSync", [](call &c) { c.ret(0x911A); });          // GL_ALREADY_SIGNALED
	// The Vivante direct-texture extension: the driver hands back the texture's pixel memory
	hle.add_handler("glTexDirectVIV", [](call &c) {
		// (target, width, height, format, void **pixels)
		const uint32_t w = c.arg(1), h = c.arg(2), out = c.arg(4);
		if (out) c.mem().write32(out, c.hle().alloc(w * h * 4 + 4096, 64));
	});
	// Calls that change GL state and return nothing: accepted quietly
	for (const char *g : { "glActiveTexture", "glAttachShader", "glBindAttribLocation", "glBindBuffer", "glBindFramebuffer",
		"glBindTexture", "glBindVertexArray", "glBlendEquation", "glBlendEquationSeparate", "glBlendFunc", "glBlendFuncSeparate",
		"glBufferData", "glBufferSubData", "glClear", "glClearColor", "glCompileShader", "glCompressedTexImage2D",
		"glCompressedTexSubImage2D", "glDeleteBuffers", "glDeleteProgram", "glDeleteShader", "glDeleteSync", "glDeleteTextures",
		"glDeleteVertexArrays", "glDetachShader", "glDisable", "glDisableVertexAttribArray", "glDrawArrays", "glDrawBuffers",
		"glDrawElements", "glDrawRangeElements", "glEnable", "glEnableVertexAttribArray", "glFramebufferTexture2D", "glLineWidth",
		"glLinkProgram", "glReadPixels", "glScissor", "glShaderSource", "glTexImage2D", "glTexParameteri", "glTexSubImage2D",
		"glUniform1f", "glUniform1i", "glUniform2f", "glUniform3f", "glUniform4f", "glUniform4fv", "glUniformMatrix4fv",
		"glUseProgram", "glVertexAttribPointer", "glViewport", "glTexDirectInvalidateVIV" })
		hle.add_handler(g, [](call &) {});
}

// gstreamer and glib: spike2_hle_gst.cpp

// ALSA ----------------------------------------------------------------------------------------

namespace {
struct pcm_state
{
	uint32_t rate = 48000, channels = 2, format = 2; // SND_PCM_FORMAT_S16_LE
	uint32_t period = 1024, buffer = 4096;          // frames
	uint64_t played_until_ns = 0;                   // when the card has played everything written
	uint64_t frames_written = 0;
	bool center = false;                            // the second card ("sgtl5000center")
	std::deque<int16_t> fifo;                       // what it played, as 16-bit stereo, for the host
	double phase = 0;                               // the center card's frames against the main card's
	bool format_noted = false;
};
std::map<uint32_t, pcm_state> g_pcms;
constexpr size_t FIFO_FRAMES = 2 * 48000;          // what is kept while nobody takes it: 2 s

// The cards' mixer controls as the board's SGTL5000 driver has them. The game sets "PCM" - the
// DAC's volume, 0-192 in half-dB steps, 192 being 0 dB - from its volume setting on both cards
// (ctl "backbox" is card 0, the main codec; "cabinet" card 1, the center one: /etc/asound.conf),
// and "Line Out Mute" on (1) for sound; 0 would silence the card
constexpr uint32_t PCM_MAX = 192, HEADPHONE_MAX = 127;
struct mixer_elem { bool center = false; std::string name; };
struct card_level { double gain = 1.0; bool on = true; };
std::map<uint32_t, bool> g_mixer_center;           // mixer -> attached to the cabinet card
std::map<uint32_t, std::string> g_selem_names;     // simple element id -> name
std::map<uint32_t, mixer_elem> g_elems;            // simple element -> its card and name
card_level g_levels[2];                            // the main card, the center card

// The game's samples as 16-bit stereo: S16_LE as it comes, mono doubled, more channels than two cut
void capture(pcm_state &p, const uint8_t *data, uint32_t frames, call &c)
{
	if (p.format != 2) { // only S16_LE is known here
		if (!p.format_noted) { p.format_noted = true; c.hle().log("hle: snd_pcm sample format " + std::to_string(p.format) + " is not captured"); }
		return;
	}
	const uint32_t ch = std::max<uint32_t>(p.channels, 1);
	for (uint32_t f = 0; f < frames; f++) {
		const uint8_t *s = data + size_t(f) * ch * 2;
		const int16_t l = int16_t(s[0] | (s[1] << 8)), r = ch > 1 ? int16_t(s[2] | (s[3] << 8)) : l;
		p.fifo.push_back(l);
		p.fifo.push_back(r);
	}
	while (p.fifo.size() > 2 * FIFO_FRAMES) { p.fifo.pop_front(); p.fifo.pop_front(); }
}

uint32_t frame_bytes(const pcm_state &p) { return p.channels * (p.format == 2 ? 2 : 4); }
uint64_t frames_ns(const pcm_state &p, uint64_t frames) { return frames * 1000000000ull / std::max<uint32_t>(p.rate, 1); }
} // anonymous namespace

void spike2_hle_register_alsa(spike2_hle &hle)
{
	g_pcms.clear();
	g_mixer_center.clear();
	g_selem_names.clear();
	g_elems.clear();
	g_levels[0] = g_levels[1] = card_level();
	auto ok = [](call &c) { c.ret(0); };

	hle.add_handler("snd_pcm_open", [](call &c) {
		// (snd_pcm_t **pcm, name, stream, mode)
		const uint32_t handle = c.hle().alloc(64, 8);
		const std::string name = c.str(1);
		g_pcms[handle] = pcm_state();
		g_pcms[handle].center = name.find("center") != std::string::npos;
		if (c.arg(0)) c.mem().write32(c.arg(0), handle);
		c.hle().log("hle: snd_pcm_open(\"" + name + "\")");
		c.ret(0);
	});
	hle.add_handler("snd_pcm_hw_params_sizeof", [](call &c) { c.ret(512); });
	for (const char *f : { "snd_pcm_hw_params_any", "snd_pcm_hw_params_set_access", "snd_pcm_hw_params", "snd_pcm_prepare",
		"snd_pcm_drain", "snd_pcm_close", "snd_pcm_nonblock", "snd_pcm_hw_params_current" })
		hle.add_handler(f, ok);
	hle.add_handler("snd_pcm_hw_params_set_format", [](call &c) { g_pcms[c.arg(0)].format = c.arg(2); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_set_channels", [](call &c) { g_pcms[c.arg(0)].channels = c.arg(2); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_set_rate", [](call &c) { g_pcms[c.arg(0)].rate = c.arg(2); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_set_rate_near", [](call &c) {
		uint32_t v = 48000;
		if (c.arg(2)) c.mem().read32(c.arg(2), v);
		g_pcms[c.arg(0)].rate = v;
		c.ret(0);
	});
	hle.add_handler("snd_pcm_hw_params_set_period_size", [](call &c) { g_pcms[c.arg(0)].period = c.arg(2); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_set_buffer_size", [](call &c) { g_pcms[c.arg(0)].buffer = c.arg(2); c.ret(0); });
	// getters take (params, value*, [dir*]); the one PCM's settings answer them
	auto first_pcm = []() -> pcm_state & { if (g_pcms.empty()) g_pcms[0] = pcm_state(); return g_pcms.begin()->second; };
	hle.add_handler("snd_pcm_hw_params_get_rate", [first_pcm](call &c) { c.mem().write32(c.arg(1), first_pcm().rate); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_get_channels", [first_pcm](call &c) { c.mem().write32(c.arg(1), first_pcm().channels); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_get_format", [first_pcm](call &c) { c.mem().write32(c.arg(1), first_pcm().format); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_get_period_size", [first_pcm](call &c) { c.mem().write32(c.arg(1), first_pcm().period); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_get_buffer_size", [first_pcm](call &c) { c.mem().write32(c.arg(1), first_pcm().buffer); c.ret(0); });
	hle.add_handler("snd_pcm_hw_params_get_period_time", [first_pcm](call &c) {
		const pcm_state &p = first_pcm();
		c.mem().write32(c.arg(1), uint32_t(uint64_t(p.period) * 1000000 / std::max<uint32_t>(p.rate, 1)));
		c.ret(0);
	});
	// The card plays at its rate: a write waits while more than its buffer is still to play
	hle.add_handler("snd_pcm_writei", [](call &c) {
		pcm_state &p = g_pcms[c.arg(0)];
		const uint32_t frames = c.arg(2);
		const uint64_t now = c.now_ns(), buffer_ns = frames_ns(p, p.buffer);
		if (p.played_until_ns > now + buffer_ns) {
			c.wait_until(p.played_until_ns - buffer_ns, true);
			return;
		}
		p.played_until_ns = std::max(p.played_until_ns, now) + frames_ns(p, frames);
		p.frames_written += frames;
		if (const uint8_t *data = c.mem().host(c.arg(1), frames * frame_bytes(p), false)) capture(p, data, frames, c);
		c.ret(frames);
	});
	auto avail = [](call &c) {
		pcm_state &p = g_pcms[c.arg(0)];
		const uint64_t now = c.now_ns();
		const uint64_t queued = p.played_until_ns > now ? (p.played_until_ns - now) * p.rate / 1000000000ull : 0;
		c.ret(uint32_t(p.buffer > queued ? p.buffer - queued : 0));
	};
	hle.add_handler("snd_pcm_avail", avail);
	hle.add_handler("snd_pcm_avail_update", avail);
	// The simple setup a program other than the game uses (one that chooses the code): (pcm, format, access,
	// channels, rate, soft_resample, latency in us); the buffer holds the latency
	hle.add_handler("snd_pcm_set_params", [](call &c) {
		pcm_state &p = g_pcms[c.arg(0)];
		p.format = c.arg(1);
		p.channels = c.arg(3);
		p.rate = c.stack32(0) ? c.stack32(0) : 48000;
		const uint64_t frames = uint64_t(c.stack32(8)) * p.rate / 1000000;
		p.buffer = uint32_t(std::clamp<uint64_t>(frames, 256, 4 * 48000));
		p.period = std::max<uint32_t>(p.buffer / 4, 64);
		c.ret(0);
	});
	// (pcm, buffer_size *, period_size *)
	hle.add_handler("snd_pcm_get_params", [](call &c) {
		const pcm_state &p = g_pcms[c.arg(0)];
		if (c.arg(1)) c.mem().write32(c.arg(1), p.buffer);
		if (c.arg(2)) c.mem().write32(c.arg(2), p.period);
		c.ret(0);
	});
	// RUNNING while some of what was written is still to play, else PREPARED: the device never runs dry
	// into an XRUN here, a write just starts it again
	hle.add_handler("snd_pcm_state", [](call &c) { const pcm_state &p = g_pcms[c.arg(0)]; c.ret(p.played_until_ns > c.now_ns() ? 3 : 2); });
	hle.add_handler("snd_pcm_recover", ok);
	hle.add_handler("snd_lib_error_set_handler", ok);

	hle.add_handler("snd_mixer_open", [](call &c) { if (c.arg(0)) c.mem().write32(c.arg(0), c.hle().alloc(64, 8)); c.ret(0); });
	hle.add_handler("snd_mixer_attach", [](call &c) {
		// (mixer, ctl name): "backbox" (card 0) or "cabinet" (card 1)
		const std::string name = c.str(1);
		g_mixer_center[c.arg(0)] = name.find("cabinet") != std::string::npos || name == "hw:1";
		c.ret(0);
	});
	hle.add_handler("snd_mixer_selem_id_sizeof", [](call &c) { c.ret(64); });
	hle.add_handler("snd_mixer_selem_id_set_name", [](call &c) { g_selem_names[c.arg(0)] = c.str(1); c.ret(0); });
	hle.add_handler("snd_mixer_find_selem", [](call &c) {
		// (mixer, id): an element of the mixer's card, by the id's name
		const uint32_t elem = c.hle().alloc(64, 8);
		g_elems[elem] = { g_mixer_center[c.arg(0)], g_selem_names[c.arg(1)] };
		c.ret(elem);
	});
	hle.add_handler("snd_mixer_selem_get_playback_volume_range", [](call &c) {
		// (elem, long *min, long *max)
		const std::string &name = g_elems[c.arg(0)].name;
		if (c.arg(1)) c.mem().write32(c.arg(1), 0);
		if (c.arg(2)) c.mem().write32(c.arg(2), name == "PCM" ? PCM_MAX : name == "Headphone" ? HEADPHONE_MAX : 255);
		c.ret(0);
	});
	hle.add_handler("snd_mixer_selem_set_playback_volume_all", [](call &c) {
		// (elem, value): the DAC's volume sets the card's level; the headphone output is not heard here
		const mixer_elem &e = g_elems[c.arg(0)];
		if (e.name == "PCM") {
			const uint32_t v = std::min(c.arg(1), PCM_MAX);
			g_levels[e.center].gain = v ? std::pow(10.0, (double(v) - PCM_MAX) * 0.5 / 20.0) : 0.0;
		}
		c.ret(0);
	});
	hle.add_handler("snd_mixer_selem_set_playback_switch_all", [](call &c) {
		// (elem, value)
		const mixer_elem &e = g_elems[c.arg(0)];
		if (e.name.find("Line Out") != std::string::npos) g_levels[e.center].on = c.arg(1) != 0;
		c.ret(0);
	});
	for (const char *f : { "snd_mixer_close", "snd_mixer_load", "snd_mixer_selem_id_set_index", "snd_mixer_selem_register" })
		hle.add_handler(f, ok);
}

// The two cards mixed for the host: the main card's frames, with the center card's added to both
// sides (taken at its own rate against the main card's). The center card drives the cabinet
// speaker as a differential pair - its right channel is its left inverted (the spike2docs notes,
// measured on Godzilla; King Kong here: L/R correlation -1.000, |L+R| 0) - so it is (L - R) / 2,
// the same on both sides: added as L and R it was out of phase between them, and gone in mono.
// The two are mixed at half level each: the cards carry the same music at the same level
// (Deadpool at the owner's volume: each peaks at 16000-20000, the sum at up to 41000), which on
// the machine two amplifiers play through their own speakers; summed at full level it clipped,
// heard as static that grew as the game got louder (2026-10-13)
size_t spike2_hle::audio_take(int16_t *dst, size_t frames)
{
	pcm_state *main = nullptr, *center = nullptr;
	for (auto &p : g_pcms) (p.second.center ? center : main) = &p.second;
	if (!main) return 0;
	const size_t n = std::min(frames, main->fifo.size() / 2);
	const double step = center && main->rate ? double(center->rate) / main->rate : 1.0;
	// each card at the level the game set on its mixer, at half with two cards
	const double share = center ? 0.5 : 1.0;
	const double gm = (g_levels[0].on ? g_levels[0].gain : 0.0) * share, gc = (g_levels[1].on ? g_levels[1].gain : 0.0) * share;
	for (size_t i = 0; i < n; i++) {
		double l = main->fifo.front() * gm; main->fifo.pop_front();
		double r = main->fifo.front() * gm; main->fifo.pop_front();
		if (center && center->fifo.size() >= 2) {
			const double cabinet = (double(center->fifo[0]) - center->fifo[1]) * 0.5 * gc;
			l += cabinet;
			r += cabinet;
			for (center->phase += step; center->phase >= 1.0 && center->fifo.size() >= 2; center->phase -= 1.0) {
				center->fifo.pop_front();
				center->fifo.pop_front();
			}
		}
		dst[2 * i] = int16_t(std::clamp(l, -32768.0, 32767.0));
		dst[2 * i + 1] = int16_t(std::clamp(r, -32768.0, 32767.0));
	}
	return n;
}

uint32_t spike2_hle::audio_rate() const
{
	for (const auto &p : g_pcms) if (!p.second.center) return p.second.rate;
	return 48000;
}
