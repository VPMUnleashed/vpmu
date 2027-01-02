// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - FunHouse 2.0's two LCD panels, drawn on the host
//
// `pinterface` draws with SDL2's 2D renderer, on an OpenGL ES window on each panel: the backbox's
// 1280x390 and the mini playfield's 480x800, 25 frames a second each. Emulating the Pi's GPU (or
// running Mesa on the emulated CPU) is out of the question, so the renderer calls the program makes
// are the host's (cgc_hle): the textures live here, and each SDL_RenderPresent composites one
// window's frame in software, as SDL would: nearest-neighbour scaling, SDL's blend modes and alpha
// mod, RenderCopyEx's rotation and flips, YUV clips converted as SDL's automatic mode does (BT.601
// up to 576 lines, BT.709 above). Text arrives as SDL_ttf's surfaces from guest memory; IMG_LoadTexture
// decodes the picture on the host (src/vpmu_common/vpmu_image.h). Blending, turning and YUV are VPMU's
// shared helpers' (src/vpmu_common/vpmu_pixels.h). The rest of SDL (its init with the dummy video driver,
// the frame pacing, surfaces) stays the program's own.

#pragma once

#include "cgc_hle.h"
#include "cgc_memory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

class cgc_fh2_video
{
public:
	using reader = std::function<bool (const std::string &path, std::vector<uint8_t> &bytes)>;
	cgc_fh2_video(cgc_memory &mem, reader read) : m_mem(mem), m_read(std::move(read)) {}

	// The renderer's functions, into the library the host provides
	void add_functions(cgc_hle &hle);

	// Display d - its windows in the order the program makes them: 0 the backbox's, 1 the mini
	// playfield's - as last presented, 0xAARRGGBB a pixel (alpha 255), top row first; nullptr before
	// its first frame. frames counts the presents
	const uint32_t *shown(int d, uint32_t &width, uint32_t &height, uint64_t &frames) const;
	std::string summary() const;
	std::function<void (const std::string &)> log;
	// called as a frame is presented, in the program's thread: where a panel's vertical blank is
	// waited for (the classic game's display loop has no other pace than the panel's)
	std::function<void ()> presented;

private:
	struct rect { int x = 0, y = 0, w = 0, h = 0; };
	struct texture
	{
		int w = 0, h = 0, access = 0;
		uint32_t format = 0;
		std::vector<uint32_t> px; // 0xAARRGGBB, straight alpha
		uint8_t alpha = 255;
		int blend = 0;            // SDL_BlendMode
	};
	struct target
	{
		int window = 0, w = 0, h = 0;
		std::vector<uint32_t> fb, shown;
		uint8_t r = 0, g = 0, b = 0, a = 255;
		uint64_t frames = 0, copies = 0;
	};

	cgc_memory &m_mem;
	reader m_read;
	std::vector<rect> m_windows;              // by handle index: their sizes
	std::map<uint32_t, target> m_targets;     // by handle
	std::map<uint32_t, texture> m_textures;   // by handle
	uint32_t m_next_texture = 0, m_next_target = 0;
	uint64_t m_images = 0, m_image_failures = 0, m_surfaces = 0, m_yuv = 0, m_yuv_refused = 0;

	texture *tex(uint32_t handle);
	target *tgt(uint32_t handle);
	bool read_rect(uint32_t addr, rect &r);
	uint32_t new_texture(texture t);
	void copy(target &t, const texture &s, const rect *src, const rect *dst, double angle, bool has_center, double cx, double cy, int flip);
	void fill(target &t, const rect *r, bool blend);
	bool load_image(const std::vector<uint8_t> &file, texture &t, std::string &why);
	bool from_surface(uint32_t surface, texture &t);
	void yuv_to_argb(texture &t, const rect &r, const uint8_t *y, int yp, const uint8_t *u, int up, const uint8_t *v, int vp);
	void note(const std::string &s) const { if (log) log("fh2 video: " + s); }
};
