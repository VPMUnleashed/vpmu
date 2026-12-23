// license:BSD-3-Clause

// AES-256 (FIPS-197), for a game's software that its maker encrypts with a key the user has: the user types it into
// the builder, which uses it for that build only and keeps it nowhere. Decryption (CBC), and the cipher itself for
// CFB, whose decryption runs it forwards (OpenPGP's). Written from the standard; portable, no platform library
#pragma once

#include <cstddef>
#include <cstdint>

namespace rombuild
{

class Aes256Decrypt
{
public:
   explicit Aes256Decrypt(const uint8_t key[32]);
   ~Aes256Decrypt();
   Aes256Decrypt(const Aes256Decrypt&) = delete;
   Aes256Decrypt& operator=(const Aes256Decrypt&) = delete;

   void decrypt_block(const uint8_t in[16], uint8_t out[16]) const;
   // CBC: n bytes (a multiple of 16) of ciphertext; `before` is the 16 bytes before in[0] (the IV for the first
   // block). in and out may be the same
   void cbc_decrypt(const uint8_t before[16], const uint8_t* in, uint8_t* out, size_t n) const;

private:
   uint32_t m_rk[60];   // the equivalent inverse cipher's round keys
};

class Aes256Encrypt
{
public:
   explicit Aes256Encrypt(const uint8_t key[32]);
   ~Aes256Encrypt();
   Aes256Encrypt(const Aes256Encrypt&) = delete;
   Aes256Encrypt& operator=(const Aes256Encrypt&) = delete;

   void encrypt_block(const uint8_t in[16], uint8_t out[16]) const;

private:
   uint32_t m_rk[60];   // the cipher's round keys
};

} // namespace rombuild
