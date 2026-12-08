// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CRYPTO_INTERNAL_H
#define CRYPTO_INTERNAL_H

#include "aks_plat.h"
#ifdef _WIN32
#include <bcrypt.h>
#include <wincrypt.h>
#else
typedef struct {
  uint32_t dwMagic;
  uint32_t cbKey;
} BCRYPT_ECCKEY_BLOB;
#endif

#include "value.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BCRYPT_CHACHA20_POLY1305_ALGORITHM
#define BCRYPT_CHACHA20_POLY1305_ALGORITHM L"CHACHA20_POLY1305"
#endif

#ifndef BCRYPT_SHA3_256_ALGORITHM
#define BCRYPT_SHA3_256_ALGORITHM L"SHA3-256"
#endif

#ifndef BCRYPT_SHA3_512_ALGORITHM
#define BCRYPT_SHA3_512_ALGORITHM L"SHA3-512"
#endif

#ifndef BCRYPT_ECC_CURVE_25519
#define BCRYPT_ECC_CURVE_25519 L"curve25519"
#endif

#ifndef BCRYPT_ECDH_PRIVATE_generic_25519_MAGIC
#define BCRYPT_ECDH_PRIVATE_generic_25519_MAGIC 0x564b4345
#endif

#ifndef BCRYPT_ECDH_PUBLIC_generic_25519_MAGIC
#define BCRYPT_ECDH_PUBLIC_generic_25519_MAGIC 0x504b4345
#endif

#define ROTR64(x, y) (((x) >> (y)) | ((x) << (64 - (y))))
#define ROL64(x, y) (((x) << (y)) | ((x) >> (64 - (y))))

static inline void AksCryptoSecureZero(void *p, size_t n) {
#if defined(_WIN32)
  SecureZeroMemory(p, n);
#elif defined(__STDC_LIB_EXT1__)
  memset_s(p, n, 0, n);
#else
  volatile uint8_t *vp = (volatile uint8_t *)p;
  while (n--) *vp++ = 0;
#endif
}

extern const uint8_t aks_blake2b_sigma[12][16];

void HexEncodeC(const uint8_t *in, size_t in_len, char *out);
int HexDecodeC(const char *in, uint8_t *out);
uint8_t *PEMToDER(const char *pem, DWORD *out_len);
char *DERToPEM(const uint8_t *der, DWORD der_len, const char *header);
int Blake2b(const void *in, size_t inlen, void *out, size_t outlen);

BCRYPT_ECCKEY_BLOB *AksConstructECCBlob(const uint8_t *pub_x,
                                        const uint8_t *pub_y,
                                        const uint8_t *priv,
                                        size_t key_bits, DWORD magic,
                                        DWORD *out_size);
void AksCryptoRandomBytes(uint8_t *x, uint64_t len);
int AksCryptoHash(uint8_t *out, const uint8_t *m, uint64_t n);
int AksCryptoSignKeypair(uint8_t *pk, uint8_t *sk);
int AksCryptoSign(uint8_t *sm, uint64_t *smlen, const uint8_t *m, uint64_t n,
                  const uint8_t *sk);
int AksCryptoSignOpen(uint8_t *m, uint64_t *mlen, const uint8_t *sm, uint64_t n,
                      const uint8_t *pk);

static inline int AksCryptoConstTimeMemEq(const void *pa, const void *pb, size_t len) {
    const volatile uint8_t *a = (const volatile uint8_t *)pa;
    const volatile uint8_t *b = (const volatile uint8_t *)pb;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

void AksPoly1305Mac(const uint8_t key32[32], const uint8_t *msg,
                    size_t msg_len, uint8_t tag_out[16]);
void AksX25519(uint8_t *q, const uint8_t *n, const uint8_t *p);

#ifndef _WIN32
void AksPosixHmacSha256(const uint8_t *key, size_t keylen, const uint8_t *data,
                        size_t datalen, uint8_t out[32]);
int AksPosixPbkdf2Sha256(const uint8_t *pwd, size_t pwd_len,
                         const uint8_t *salt, size_t salt_len, uint32_t iters,
                         uint8_t *dk, size_t dk_len);
void AksPosixAesEncryptBlock(const uint8_t *key, size_t key_len,
                             const uint8_t in[16], uint8_t out[16]);
void AksPosixAesDecryptBlock(const uint8_t *key, size_t key_len,
                             const uint8_t in[16], uint8_t out[16]);
#define AksPosixX25519 AksX25519
#endif

#endif
