// license:BSD-3-Clause
#pragma once
#include <stdint.h>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
/* Little-endian b,g,r,x bytes (0x..RRGGBB words), four independent 0RRRRRGGGGGBBBBB results.
   Only 15 bits are populated, so signed saturating pack is exact. */
static inline __m128i spike2_pack4_555(__m128i v)
{
  const __m128i r = _mm_and_si128(_mm_srli_epi32(v, 9), _mm_set1_epi32(0x7c00));
  const __m128i g = _mm_and_si128(_mm_srli_epi32(v, 6), _mm_set1_epi32(0x3e0));
  const __m128i b = _mm_and_si128(_mm_srli_epi32(v, 3), _mm_set1_epi32(0x1f));
  return _mm_or_si128(_mm_or_si128(r, g), b);
}
#endif

static inline void spike2_bgra_to_555(uint16_t *line, const uint8_t *src, int width)
{
  int x = 0;
#if defined(_M_X64) || defined(__SSE2__)
  for (; x + 8 <= width; x += 8, src += 32) {
    const __m128i a = _mm_loadu_si128((const __m128i *)src);
    const __m128i b = _mm_loadu_si128((const __m128i *)(src + 16));
    _mm_storeu_si128((__m128i *)(line + x), _mm_packs_epi32(spike2_pack4_555(a), spike2_pack4_555(b)));
  }
#endif
  for (; x < width; x++, src += 4)
    line[x] = (uint16_t)(((src[2] >> 3) << 10) | ((src[1] >> 3) << 5) | (src[0] >> 3));
}
