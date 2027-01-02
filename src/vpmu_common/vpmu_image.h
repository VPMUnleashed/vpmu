// license:BSD-3-Clause
//
// VPMU's picture files, for the subsystems that draw a game's screen themselves (P-ROC's American Pinball display,
// Chicago Gaming's FunHouse 2.0 panels): a PNG, JPEG, BMP or TGA in memory to 0xAARRGGBB pixels, straight alpha,
// top row first, by stb_image (vpmu_image.cpp, the one copy of it these subsystems share).
// A full-screen PNG takes 5-19 ms: see the TODO on decoding picture sequences ahead in src/proc/av/av_draw.cpp.

#ifndef VPMU_COMMON_IMAGE_H
#define VPMU_COMMON_IMAGE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vpmu_image {

struct picture {
	int w = 0, h = 0;
	std::vector<uint32_t> px;   // 0xAARRGGBB, straight alpha
	bool alpha = false;         // the file has transparency: an alpha channel, or a transparent colour
	bool opaque = true;         // every pixel's alpha is 255
};

// false: not a picture this reads (why says what is wrong)
bool decode(const void *data, size_t size, picture &out, std::string &why);

// its width and height from the file's first bytes, without decoding it; false: not a picture this reads
bool size(const void *data, size_t size, int &w, int &h);
// the same, and whether it has transparency (picture::alpha)
bool size(const void *data, size_t size, int &w, int &h, bool &alpha);

} // namespace vpmu_image

#endif
