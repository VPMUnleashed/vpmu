// license:BSD-3-Clause
// Generated blocks only. The text fixture stores the 56 texture shapes.
#include "spike2_s3tc.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <random>
using GLenum = unsigned;
#include "reference_dxt.h"
using clock1 = std::chrono::steady_clock;
int main() {
  std::mt19937 rng(909);
  std::vector<uint8_t> src(1360 * 768 * 2), a, b;
  for (auto &x : src)
    x = rng();
  int n = 0;
  for (unsigned f = 0x83f0; f <= 0x83f3; f++)
    for (int k = 0; k < 5000; k++) {
      unsigned w = rng() % 72, h = rng() % 65,
               len = ((w + 3) / 4) * ((h + 3) / 4) * (f <= 0x83f1 ? 8 : 16);
      const uint8_t *p = k % 17 ? src.data() + rng() % 1000000 : nullptr;
      if (k % 5 == 0 && len)
        len = rng() % len;
      s3tc_decode(f, p, len, w, h, a);
      spike2_s3tc::decode(f, p, len, w, h, b);
      if (a != b) {
        printf("FAIL %x %u %u %u\n", f, w, h, len);
        return 1;
      }
      n++;
    }
  printf("%d identical\n", n);
  std::vector<std::array<unsigned, 4>> batch;
  unsigned f, w, h, l, size;
  while (scanf("%x %u %u %u %u", &f, &w, &h, &l, &size) == 5)
    batch.push_back({f, w, h, size});
  if (batch.empty())
    return 2;
  for (auto [format, width, height, bytes] : batch) {
    if (bytes > src.size() || width > 4096 || height > 4096 ||
        format < 0x83f0 || format > 0x83f3)
      return 3;
    s3tc_decode(format, src.data(), bytes, width, height, a);
    spike2_s3tc::decode(format, src.data(), bytes, width, height, b);
    if (a != b)
      return 4;
  }
  std::vector<double> times[2];
  for (int r = 0; r < 14; r++) {
    for (int v = 0; v < 2; v++) {
      int i = (v + r) % 2;
      auto s = clock1::now();
      for (auto [f, w, h, size] : batch) {
        if (size > src.size())
          return 3;
        if (i)
          spike2_s3tc::decode(f, src.data(), size, w, h, b);
        else
          s3tc_decode(f, src.data(), size, w, h, a);
      }
      if (r >= 2)
        times[i].push_back(
            std::chrono::duration<double, std::milli>(clock1::now() - s)
                .count());
    }
    if (a != b)
      return 4;
  }
  for (int i = 0; i < 2; i++) {
    auto &v = times[i];
    std::sort(v.begin(), v.end());
    printf("%zu textures %s median %.3f ms\n", batch.size(), i ? "candidate" : "reference",
           (v[5] + v[6]) / 2);
  }
}
