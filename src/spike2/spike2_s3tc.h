// license:BSD-3-Clause
// DXT blocks for Spike 2's GL bridge. The output is tightly packed RGBA8.
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace spike2_s3tc {

inline uint32_t rgb565(unsigned c)
{
	return ((c >> 11) * 255 / 31) | ((((c >> 5) & 63) * 255 / 63) << 8) | (((c & 31) * 255 / 31) << 16);
}

template<unsigned Format>
void blocks(const uint8_t *src, size_t size, uint32_t w, uint32_t h, std::vector<uint8_t> &out)
{
	constexpr bool dxt1 = Format <= 0x83f1;
	constexpr unsigned bytes = dxt1 ? 8 : 16;
	const size_t bw = (size_t(w) + 3) / 4, bh = (size_t(h) + 3) / 4;
	const size_t length = size_t(w) * h * 4;
	if (!src || size / bytes < bw * bh) out.assign(length, 0);
	else out.resize(length); // valid input overwrites every output byte
	if (!src || !w || !h) return;
	for (size_t y = 0; y < h; y += 4) {
		for (size_t x = 0; x < w; x += 4) {
			if (size < bytes) return;
			const uint8_t *col = src + (bytes - 8);
			const unsigned c0 = col[0] | col[1] << 8, c1 = col[2] | col[3] << 8;
			uint32_t p[4] = { rgb565(c0), rgb565(c1) };
			// Keep the old decoder's floor rounding on each channel.
			if (!dxt1 || c0 > c1) {
				for (unsigned k = 0; k < 24; k += 8) {
					const unsigned a = (p[0] >> k) & 255, b = (p[1] >> k) & 255;
					p[2] |= ((2 * a + b) / 3) << k;
					p[3] |= ((a + 2 * b) / 3) << k;
				}
			} else {
				p[2] = (p[0] & p[1]) + (((p[0] ^ p[1]) & 0xfefefe) >> 1);
			}
			uint32_t alpha[8];
			uint64_t bits = 0;
			if constexpr (dxt1) {
				p[0] |= 0xff000000;
				p[1] |= 0xff000000;
				p[2] |= 0xff000000;
				if (Format == 0x83f0 || c0 > c1) p[3] |= 0xff000000;
			} else {
				std::memcpy(&bits, src, 8);
				if constexpr (std::endian::native == std::endian::big) {
					bits = 0;
					for (int i = 7; i >= 0; --i) bits = (bits << 8) | src[i];
				}
				if constexpr (Format == 0x83f3) {
					const unsigned a = src[0], b = src[1];
					alpha[0] = a << 24;
					alpha[1] = b << 24;
					if (a > b) {
						for (int i = 1; i < 7; ++i) alpha[i+1] = (((7-i)*a + i*b) / 7) << 24;
					} else {
						for (int i = 1; i < 5; ++i) alpha[i+1] = (((5-i)*a + i*b) / 5) << 24;
						alpha[6] = 0;
						alpha[7] = 0xff000000;
					}
					bits >>= 16;
				}
			}
			const size_t rowBytes = std::min<size_t>(4, w-x) * 4;
			for (size_t r = 0; r < 4 && y+r < h; ++r) {
				unsigned indices = col[4+r];
				uint32_t row[4];
				for (unsigned j = 0; j < 4; ++j) {
					uint32_t pixel = p[indices & 3];
					indices >>= 2;
					if constexpr (Format == 0x83f3) {
						pixel |= alpha[bits & 7];
						bits >>= 3;
					} else if constexpr (Format == 0x83f2) {
						pixel |= uint32_t(bits & 15) * 0x11000000u;
						bits >>= 4;
					}
					if constexpr (std::endian::native == std::endian::big)
						pixel = (pixel >> 24) | ((pixel >> 8) & 0xff00) | ((pixel << 8) & 0xff0000) | (pixel << 24);
					row[j] = pixel;
				}
				uint8_t *dst = out.data() + ((y+r)*w + x)*4;
				if (rowBytes == 16) std::memcpy(dst, row, 16);
				else std::memcpy(dst, row, rowBytes);
			}
			src += bytes;
			size -= bytes;
		}
	}
}

inline void decode(unsigned format, const uint8_t *src, size_t size, uint32_t w, uint32_t h, std::vector<uint8_t> &out)
{
	switch (format) {
	case 0x83f0: return blocks<0x83f0>(src, size, w, h, out);
	case 0x83f1: return blocks<0x83f1>(src, size, w, h, out);
	case 0x83f2: return blocks<0x83f2>(src, size, w, h, out);
	case 0x83f3: return blocks<0x83f3>(src, size, w, h, out);
	}
}
} // namespace spike2_s3tc
