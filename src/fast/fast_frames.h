// license:BSD-3-Clause

// PinMAME FAST subsystem - a screen of the game's, cut out of its picture.
//
// A FAST game on Godot draws all its screens in one window (Labyrinth: 1280x1110, its 1280x720 score screen above
// its 1280x390 playfield screen). Its GDExtension (gd/fast_serial_gd.cpp) puts the window's picture after each frame
// in the library's frame block, laid out as Spooky's (spooky_frames.h: two slots, sequence numbers, B G R x pixels).
// A screen is a rectangle of that picture; read_rect cuts it out of the newest one.
//
// Header-only, for the library and the bench alike.

#ifndef INC_FAST_FRAMES
#define INC_FAST_FRAMES

#include "../spooky/spooky_frames.h"

namespace fast_frames {

struct rect { int x, y, width, height; bool mirrored = false; };   // top left 0,0; mirrored: read from its right edge to its left

// The newest picture's rect, scaled (nearest pixel) to width x height, top row first, as 32-bit pixels (0x00RRGGBB,
// PinMAME's 32-bit colour), rows dst_pitch pixels apart. The rect is in the pixels of a base_width x base_height
// picture (the game's window as the game asks for it), scaled to the picture's own size should the engine draw it
// bigger (the system's display scale); base_width 0: the picture's own pixels. Each screen keeps its own `seen`.
// 1: a new picture is in dst; 0: none new since seen (dst untouched); -1: none yet, the rect is not inside the
// picture, or the picture was written over while read (dropped; dst may hold part of it)
inline int read_rect(spooky_frames::Header *h, uint32_t &seen, rect r, int base_width, int base_height, uint32_t *dst, int dst_pitch,
	int width, int height)
{
	if (!h || width <= 0 || height <= 0 || r.width <= 0 || r.height <= 0 || r.x < 0 || r.y < 0) return -1;
	const uint32_t frames = h->frames.load(std::memory_order_acquire);
	if (frames == 0) return -1;
	if (frames == seen) return 0;
	const int i = int(h->newest.load(std::memory_order_acquire) & 1);
	spooky_frames::Slot &s = h->slot[i];
	const uint32_t seq = s.seq.load(std::memory_order_acquire);
	if (seq & 1) return 0;   // the writer is on it: next time
	std::atomic_thread_fence(std::memory_order_acquire);
	const uint32_t sw = s.width, sh = s.height, stride = s.stride, flags = s.flags;
	if (!sw || !sh || uint64_t(stride) * sh > h->slot_bytes) return -1;
	if (base_width > 0 && base_height > 0 && (sw != uint32_t(base_width) || sh != uint32_t(base_height))) {
		const auto scale = [](int v, uint32_t to, int from) { return int(uint64_t(v) * to / uint32_t(from)); };
		const int x1 = scale(r.x + r.width, sw, base_width), y1 = scale(r.y + r.height, sh, base_height);
		r.x = scale(r.x, sw, base_width);
		r.y = scale(r.y, sh, base_height);
		r.width = x1 - r.x;
		r.height = y1 - r.y;
		if (r.width <= 0 || r.height <= 0) return -1;
	}
	if (uint32_t(r.x + r.width) > sw || uint32_t(r.y + r.height) > sh) return -1;
	const uint8_t *src = spooky_frames::slot_data(h, i);
	for (int y = 0; y < height; y++) {
		uint32_t sy = uint32_t(r.y) + uint32_t(uint64_t(y) * uint32_t(r.height) / uint32_t(height));
		if (flags & spooky_frames::kBottomUp) sy = sh - 1 - sy;
		const uint32_t *row = reinterpret_cast<const uint32_t *>(src + size_t(sy) * stride) + r.x;
		uint32_t *out = dst + size_t(y) * size_t(dst_pitch);
		if (r.mirrored) for (int x = 0; x < width; x++) out[x] = row[uint32_t(r.width) - 1 - uint32_t(uint64_t(x) * uint32_t(r.width) / uint32_t(width))];
		else if (r.width == width) memcpy(out, row, size_t(width) * 4);
		else for (int x = 0; x < width; x++) out[x] = row[uint64_t(x) * uint32_t(r.width) / uint32_t(width)];
	}
	std::atomic_thread_fence(std::memory_order_acquire);
	if (s.seq.load(std::memory_order_acquire) != seq) return -1;   // written over while read: dropped
	seen = frames;
	return 1;
}

} // namespace fast_frames

#endif
