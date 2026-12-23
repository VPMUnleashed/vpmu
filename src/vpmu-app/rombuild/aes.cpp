// license:BSD-3-Clause

#include "aes.h"

#include <cstring>

namespace rombuild
{

namespace
{

// The tables, made once from the field GF(2^8) mod x^8 + x^4 + x^3 + x + 1: the S-box and its inverse, and the
// round's and the inverse round's four tables each (MixColumns over SubBytes, InvMixColumns over InvSubBytes, one per
// byte place)
struct Tables
{
   uint8_t s[256], si[256];
   uint32_t te[4][256], td[4][256];

   static uint8_t mul(uint8_t a, uint8_t b)
   {
      uint8_t p = 0;
      while (b)
      {
         if (b & 1)
            p ^= a;
         a = static_cast<uint8_t>((a << 1) ^ ((a & 0x80) ? 0x1b : 0));
         b >>= 1;
      }
      return p;
   }

   Tables()
   {
      for (int x = 0; x < 256; x++)
      {
         // the multiplicative inverse (0 for 0), then the affine map
         uint8_t inv = 0;
         if (x)
            for (int y = 1; y < 256; y++)
               if (mul(static_cast<uint8_t>(x), static_cast<uint8_t>(y)) == 1)
               {
                  inv = static_cast<uint8_t>(y);
                  break;
               }
         uint8_t b = inv;
         for (int k = 1; k <= 4; k++)
            b ^= static_cast<uint8_t>((inv << k) | (inv >> (8 - k)));
         b ^= 0x63;
         s[x] = b;
         si[b] = static_cast<uint8_t>(x);
      }
      for (int x = 0; x < 256; x++)
      {
         const uint8_t v = si[x];
         const uint32_t w = static_cast<uint32_t>(mul(v, 0x0e)) << 24 | static_cast<uint32_t>(mul(v, 0x09)) << 16
            | static_cast<uint32_t>(mul(v, 0x0d)) << 8 | mul(v, 0x0b);
         td[0][x] = w;
         td[1][x] = w >> 8 | w << 24;
         td[2][x] = w >> 16 | w << 16;
         td[3][x] = w >> 24 | w << 8;
         const uint8_t f = s[x];
         const uint32_t e = static_cast<uint32_t>(mul(f, 2)) << 24 | static_cast<uint32_t>(f) << 16 | static_cast<uint32_t>(f) << 8 | mul(f, 3);
         te[0][x] = e;
         te[1][x] = e >> 8 | e << 24;
         te[2][x] = e >> 16 | e << 16;
         te[3][x] = e >> 24 | e << 8;
      }
   }
};

const Tables& tables()
{
   static const Tables t;
   return t;
}

uint32_t load_be(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3]; }
void store_be(uint8_t* p, uint32_t v)
{
   p[0] = static_cast<uint8_t>(v >> 24);
   p[1] = static_cast<uint8_t>(v >> 16);
   p[2] = static_cast<uint8_t>(v >> 8);
   p[3] = static_cast<uint8_t>(v);
}

// the cipher's key expansion (Nk 8, 15 round keys)
void expand_key(const uint8_t key[32], uint32_t w[60])
{
   const Tables& t = tables();
   for (int i = 0; i < 8; i++)
      w[i] = load_be(key + 4 * i);
   uint8_t rcon = 1;
   for (int i = 8; i < 60; i++)
   {
      uint32_t temp = w[i - 1];
      if (i % 8 == 0)
      {
         temp = temp << 8 | temp >> 24;
         temp = static_cast<uint32_t>(t.s[temp >> 24]) << 24 | static_cast<uint32_t>(t.s[(temp >> 16) & 0xff]) << 16
            | static_cast<uint32_t>(t.s[(temp >> 8) & 0xff]) << 8 | t.s[temp & 0xff];
         temp ^= static_cast<uint32_t>(rcon) << 24;
         rcon = Tables::mul(rcon, 2);
      }
      else if (i % 8 == 4)
         temp = static_cast<uint32_t>(t.s[temp >> 24]) << 24 | static_cast<uint32_t>(t.s[(temp >> 16) & 0xff]) << 16
            | static_cast<uint32_t>(t.s[(temp >> 8) & 0xff]) << 8 | t.s[temp & 0xff];
      w[i] = w[i - 8] ^ temp;
   }
}

} // namespace

Aes256Decrypt::Aes256Decrypt(const uint8_t key[32])
{
   const Tables& t = tables();
   uint32_t w[60];
   expand_key(key, w);
   // the equivalent inverse cipher's: the round keys last first, InvMixColumns on all but the first and last
   for (int r = 0; r <= 14; r++)
      for (int c = 0; c < 4; c++)
      {
         uint32_t k = w[4 * (14 - r) + c];
         if (r > 0 && r < 14)
            k = t.td[0][t.s[k >> 24]] ^ t.td[1][t.s[(k >> 16) & 0xff]] ^ t.td[2][t.s[(k >> 8) & 0xff]] ^ t.td[3][t.s[k & 0xff]];
         m_rk[4 * r + c] = k;
      }
   std::memset(w, 0, sizeof(w));
}

Aes256Decrypt::~Aes256Decrypt()
{
   volatile uint32_t* p = m_rk;
   for (size_t i = 0; i < sizeof(m_rk) / sizeof(m_rk[0]); i++)
      p[i] = 0;
}

void Aes256Decrypt::decrypt_block(const uint8_t in[16], uint8_t out[16]) const
{
   const Tables& t = tables();
   const uint32_t* rk = m_rk;
   uint32_t s0 = load_be(in) ^ rk[0], s1 = load_be(in + 4) ^ rk[1], s2 = load_be(in + 8) ^ rk[2], s3 = load_be(in + 12) ^ rk[3];
   for (int r = 1; r < 14; r++)
   {
      rk += 4;
      const uint32_t t0 = t.td[0][s0 >> 24] ^ t.td[1][(s3 >> 16) & 0xff] ^ t.td[2][(s2 >> 8) & 0xff] ^ t.td[3][s1 & 0xff] ^ rk[0];
      const uint32_t t1 = t.td[0][s1 >> 24] ^ t.td[1][(s0 >> 16) & 0xff] ^ t.td[2][(s3 >> 8) & 0xff] ^ t.td[3][s2 & 0xff] ^ rk[1];
      const uint32_t t2 = t.td[0][s2 >> 24] ^ t.td[1][(s1 >> 16) & 0xff] ^ t.td[2][(s0 >> 8) & 0xff] ^ t.td[3][s3 & 0xff] ^ rk[2];
      const uint32_t t3 = t.td[0][s3 >> 24] ^ t.td[1][(s2 >> 16) & 0xff] ^ t.td[2][(s1 >> 8) & 0xff] ^ t.td[3][s0 & 0xff] ^ rk[3];
      s0 = t0;
      s1 = t1;
      s2 = t2;
      s3 = t3;
   }
   rk += 4;
   const uint8_t* si = t.si;
   const auto last = [si](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
      return static_cast<uint32_t>(si[a >> 24]) << 24 | static_cast<uint32_t>(si[(b >> 16) & 0xff]) << 16
         | static_cast<uint32_t>(si[(c >> 8) & 0xff]) << 8 | si[d & 0xff];
   };
   store_be(out, last(s0, s3, s2, s1) ^ rk[0]);
   store_be(out + 4, last(s1, s0, s3, s2) ^ rk[1]);
   store_be(out + 8, last(s2, s1, s0, s3) ^ rk[2]);
   store_be(out + 12, last(s3, s2, s1, s0) ^ rk[3]);
}

void Aes256Decrypt::cbc_decrypt(const uint8_t before[16], const uint8_t* in, uint8_t* out, size_t n) const
{
   uint8_t prev[16], cur[16], plain[16];
   std::memcpy(prev, before, 16);
   for (size_t at = 0; at + 16 <= n; at += 16)
   {
      std::memcpy(cur, in + at, 16);
      decrypt_block(cur, plain);
      for (int i = 0; i < 16; i++)
         out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(plain[i] ^ prev[i]);
      std::memcpy(prev, cur, 16);
   }
}

Aes256Encrypt::Aes256Encrypt(const uint8_t key[32])
{
   expand_key(key, m_rk);
}

Aes256Encrypt::~Aes256Encrypt()
{
   volatile uint32_t* p = m_rk;
   for (size_t i = 0; i < sizeof(m_rk) / sizeof(m_rk[0]); i++)
      p[i] = 0;
}

void Aes256Encrypt::encrypt_block(const uint8_t in[16], uint8_t out[16]) const
{
   const Tables& t = tables();
   const uint32_t* rk = m_rk;
   uint32_t s0 = load_be(in) ^ rk[0], s1 = load_be(in + 4) ^ rk[1], s2 = load_be(in + 8) ^ rk[2], s3 = load_be(in + 12) ^ rk[3];
   for (int r = 1; r < 14; r++)
   {
      rk += 4;
      const uint32_t t0 = t.te[0][s0 >> 24] ^ t.te[1][(s1 >> 16) & 0xff] ^ t.te[2][(s2 >> 8) & 0xff] ^ t.te[3][s3 & 0xff] ^ rk[0];
      const uint32_t t1 = t.te[0][s1 >> 24] ^ t.te[1][(s2 >> 16) & 0xff] ^ t.te[2][(s3 >> 8) & 0xff] ^ t.te[3][s0 & 0xff] ^ rk[1];
      const uint32_t t2 = t.te[0][s2 >> 24] ^ t.te[1][(s3 >> 16) & 0xff] ^ t.te[2][(s0 >> 8) & 0xff] ^ t.te[3][s1 & 0xff] ^ rk[2];
      const uint32_t t3 = t.te[0][s3 >> 24] ^ t.te[1][(s0 >> 16) & 0xff] ^ t.te[2][(s1 >> 8) & 0xff] ^ t.te[3][s2 & 0xff] ^ rk[3];
      s0 = t0;
      s1 = t1;
      s2 = t2;
      s3 = t3;
   }
   rk += 4;
   const uint8_t* s = t.s;
   const auto last = [s](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
      return static_cast<uint32_t>(s[a >> 24]) << 24 | static_cast<uint32_t>(s[(b >> 16) & 0xff]) << 16
         | static_cast<uint32_t>(s[(c >> 8) & 0xff]) << 8 | s[d & 0xff];
   };
   store_be(out, last(s0, s1, s2, s3) ^ rk[0]);
   store_be(out + 4, last(s1, s2, s3, s0) ^ rk[1]);
   store_be(out + 8, last(s2, s3, s0, s1) ^ rk[2]);
   store_be(out + 12, last(s3, s0, s1, s2) ^ rk[3]);
}

} // namespace rombuild
