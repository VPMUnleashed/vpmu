// license:BSD-3-Clause

#include "vpmu_image.h"

#include <cstring>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#if defined(__aarch64__) || defined(_M_ARM64)
#define STBI_NEON   // its JPEG's NEON loops, built only when asked (every ARM64 CPU has NEON); x64's SSE2 by itself
#endif
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4701 4702 4100 4505 4127 4996)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wconversion-null"   // its PNG header read passes NULL for two int arguments
#endif
#endif
#include "../../ext/stb/stb_image.h"   // stb_image 2.30, public domain (or MIT): Sean Barrett's
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace vpmu_image {

bool decode(const void *data, size_t size, picture &out, std::string &why)
{
	if (!data || size == 0 || size > 0x7fffffff) {
		why = "no data";
		return false;
	}
	int w = 0, h = 0, n = 0;
	unsigned char *p = stbi_load_from_memory(static_cast<const unsigned char *>(data), int(size), &w, &h, &n, 4);
	if (!p) {
		const char *r = stbi_failure_reason();
		why = r ? r : "not a picture";
		return false;
	}
	out.w = w;
	out.h = h;
	out.px.resize(size_t(w) * size_t(h));
	bool opaque = true;
	for (size_t i = 0; i < out.px.size(); i++) {   // R, G, B, A bytes to 0xAARRGGBB
		uint32_t c;
		memcpy(&c, p + i * 4, 4);
		out.px[i] = (c & 0xFF00FF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16);
		opaque = opaque && (c >> 24) == 255;
	}
	stbi_image_free(p);
	out.opaque = opaque;
	out.alpha = n == 2 || n == 4 || !opaque;   // a transparent colour (tRNS) becomes transparent pixels
	return true;
}

bool size(const void *data, size_t size, int &w, int &h, bool &alpha)
{
	int n = 0;
	if (!data || size == 0 || size > 0x7fffffff || !stbi_info_from_memory(static_cast<const unsigned char *>(data), int(size), &w, &h, &n)) return false;
	alpha = n == 2 || n == 4;
	return true;
}

bool size(const void *data, size_t size, int &w, int &h)
{
	bool alpha = false;
	return vpmu_image::size(data, size, w, h, alpha);
}

} // namespace vpmu_image
