// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "crypto_internal.h"

typedef uint8_t u8;
typedef uint64_t u64;

int ECCGenerateKeys(LPCWSTR alg_id, LPCWSTR curve_name, DWORD magic_priv,
                    DWORD magic_pub, size_t key_bits, char **pub_pem,
                    char **priv_pem) {
  int use_ed25519 = (alg_id && wcscmp(alg_id, BCRYPT_ECDSA_ALGORITHM) == 0 && curve_name &&
                     wcscmp(curve_name, BCRYPT_ECC_CURVE_25519) == 0);
#ifndef _WIN32
  use_ed25519 = 1;
  (void)magic_priv; (void)magic_pub; (void)key_bits;
#endif
  if (use_ed25519) {
    u8 pk[32];
    u8 sk[64];
    AksCryptoSignKeypair(pk, sk);

    uint8_t zero_y[32] = {0};
    DWORD priv_size = 0;
    BCRYPT_ECCKEY_BLOB *priv_blob =
        AksConstructECCBlob(pk, zero_y, sk, 255, 0x56445345, &priv_size);
    DWORD pub_size = 0;
    BCRYPT_ECCKEY_BLOB *pub_blob =
        AksConstructECCBlob(pk, zero_y, NULL, 255, 0x50445345, &pub_size);

    *priv_pem = DERToPEM((const uint8_t *)priv_blob, priv_size, "PRIVATE KEY");
    *pub_pem = DERToPEM((const uint8_t *)pub_blob, pub_size, "PUBLIC KEY");

    free(priv_blob);
    free(pub_blob);
    return (*priv_pem != NULL) && (*pub_pem != NULL);
  }

#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hKey = NULL;
  NTSTATUS status = BCryptOpenAlgorithmProvider(&hAlg, alg_id, NULL, 0);
  if (status != 0)
    return 0;

  if (curve_name) {
    status =
        BCryptSetProperty(hAlg, BCRYPT_ECC_CURVE_NAME, (PBYTE)curve_name,
                          (ULONG)(wcslen(curve_name) * sizeof(WCHAR) + 2), 0);
    if (status != 0) {
      BCryptCloseAlgorithmProvider(hAlg, 0);
      return 0;
    }
  }

  status = BCryptGenerateKeyPair(hAlg, &hKey, (ULONG)key_bits, 0);
  if (status == 0)
    status = BCryptFinalizeKeyPair(hKey, 0);
  if (status != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  ULONG cbPriv = 0, cbPub = 0;
  BCryptExportKey(hKey, NULL, BCRYPT_PRIVATE_KEY_BLOB, NULL, 0, &cbPriv, 0);
  BCryptExportKey(hKey, NULL, BCRYPT_PUBLIC_KEY_BLOB, NULL, 0, &cbPub, 0);

  uint8_t *priv_der = malloc(cbPriv);
  uint8_t *pub_der = malloc(cbPub);

  status = BCryptExportKey(hKey, NULL, BCRYPT_PRIVATE_KEY_BLOB, priv_der,
                           cbPriv, &cbPriv, 0);
  if (status == 0)
    status = BCryptExportKey(hKey, NULL, BCRYPT_PUBLIC_KEY_BLOB, pub_der, cbPub,
                             &cbPub, 0);

  if (status == 0) {
    *priv_pem = DERToPEM(priv_der, cbPriv, "PRIVATE KEY");
    *pub_pem = DERToPEM(pub_der, cbPub, "PUBLIC KEY");
  }

  free(priv_der);
  free(pub_der);
  BCryptDestroyKey(hKey);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  return 0;
#endif
}

int ECCSignData(LPCWSTR alg_id, LPCWSTR curve_name, const char *priv_pem,
                const uint8_t *hash, size_t hash_len, uint8_t *sig,
                size_t *sig_len) {
  int use_ed25519 = (alg_id && wcscmp(alg_id, BCRYPT_ECDSA_ALGORITHM) == 0 && curve_name &&
                     wcscmp(curve_name, BCRYPT_ECC_CURVE_25519) == 0);
#ifndef _WIN32
  use_ed25519 = 1;
#endif
  if (use_ed25519) {
    DWORD der_len = 0;
    uint8_t *der = PEMToDER(priv_pem, &der_len);
    if (!der || der_len < 104) {
      if (der)
        free(der);
      return 0;
    }

    BCRYPT_ECCKEY_BLOB *ecc = (BCRYPT_ECCKEY_BLOB *)der;
    uint8_t *p = (uint8_t *)(ecc + 1);
    uint8_t *pub_x = p;
    uint8_t *priv_d = p + 64;

    u8 sk[64];
    memcpy(sk, priv_d, 32);     // D (seed)
    memcpy(sk + 32, pub_x, 32); // X (public key)

    u8 *sm = malloc(hash_len + 64);
    u64 smlen = 0;
    AksCryptoSign(sm, &smlen, hash, hash_len, sk);

    memcpy(sig, sm, 64);
    *sig_len = 64;

    free(sm);
    free(der);
    return 1;
  }

#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hKey = NULL;
  if (BCryptOpenAlgorithmProvider(&hAlg, alg_id, NULL, 0) != 0)
    return 0;
  if (curve_name) {
    BCryptSetProperty(hAlg, BCRYPT_ECC_CURVE_NAME, (PBYTE)curve_name,
                      (ULONG)(wcslen(curve_name) * sizeof(WCHAR) + 2), 0);
  }

  DWORD der_len = 0;
  uint8_t *der = PEMToDER(priv_pem, &der_len);
  if (!der) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  NTSTATUS status = BCryptImportKeyPair(hAlg, NULL, BCRYPT_PRIVATE_KEY_BLOB,
                                        &hKey, der, der_len, 0);
  free(der);
  if (status != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  ULONG cbSig = 0;
  status = BCryptSignHash(hKey, NULL, (PUCHAR)hash, (ULONG)hash_len, NULL, 0,
                          &cbSig, 0);
  if (status == 0 && cbSig <= *sig_len) {
    status = BCryptSignHash(hKey, NULL, (PUCHAR)hash, (ULONG)hash_len, sig,
                            (ULONG)*sig_len, &cbSig, 0);
    *sig_len = cbSig;
  }

  BCryptDestroyKey(hKey);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  return 0;
#endif
}

int ECCVerifyData(LPCWSTR alg_id, LPCWSTR curve_name, const char *pub_pem,
                  const uint8_t *hash, size_t hash_len, const uint8_t *sig,
                  size_t sig_len) {
  int use_ed25519 = (alg_id && wcscmp(alg_id, BCRYPT_ECDSA_ALGORITHM) == 0 && curve_name &&
                     wcscmp(curve_name, BCRYPT_ECC_CURVE_25519) == 0);
#ifndef _WIN32
  use_ed25519 = 1;
#endif
  if (use_ed25519) {
    DWORD der_len = 0;
    uint8_t *der = PEMToDER(pub_pem, &der_len);
    if (!der || der_len < 72) {
      if (der)
        free(der);
      return 0;
    }

    BCRYPT_ECCKEY_BLOB *ecc = (BCRYPT_ECCKEY_BLOB *)der;
    uint8_t *pub_x = (uint8_t *)(ecc + 1);

    u8 *sm = malloc(sig_len + hash_len);
    memcpy(sm, sig, sig_len);
    memcpy(sm + sig_len, hash, hash_len);

    u8 *m = malloc(sig_len + hash_len);
    u64 mlen = 0;
    int res = AksCryptoSignOpen(m, &mlen, sm, sig_len + hash_len, pub_x);

    free(sm);
    free(m);
    free(der);
    return (res == 0);
  }

#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hKey = NULL;
  if (BCryptOpenAlgorithmProvider(&hAlg, alg_id, NULL, 0) != 0)
    return 0;
  if (curve_name) {
    BCryptSetProperty(hAlg, BCRYPT_ECC_CURVE_NAME, (PBYTE)curve_name,
                      (ULONG)(wcslen(curve_name) * sizeof(WCHAR) + 2), 0);
  }

  DWORD der_len = 0;
  uint8_t *der = PEMToDER(pub_pem, &der_len);
  if (!der) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  NTSTATUS status = BCryptImportKeyPair(hAlg, NULL, BCRYPT_PUBLIC_KEY_BLOB,
                                        &hKey, der, der_len, 0);
  free(der);
  if (status != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  status = BCryptVerifySignature(hKey, NULL, (PUCHAR)hash, (ULONG)hash_len,
                                 (PUCHAR)sig, (ULONG)sig_len, 0);

  BCryptDestroyKey(hKey);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  return 0;
#endif
}

int Curve25519GenerateHex(LPCWSTR alg_id, char *pub_hex, char *priv_hex) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hKey = NULL;
  NTSTATUS status = BCryptOpenAlgorithmProvider(&hAlg, alg_id, NULL, 0);
  if (status != 0)
    return 0;

  status = BCryptSetProperty(hAlg, BCRYPT_ECC_CURVE_NAME,
                             (PBYTE)BCRYPT_ECC_CURVE_25519,
                             sizeof(BCRYPT_ECC_CURVE_25519), 0);
  if (status == 0)
    status = BCryptGenerateKeyPair(hAlg, &hKey, 255, 0);
  if (status == 0)
    status = BCryptFinalizeKeyPair(hKey, 0);
  if (status != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return 0;
  }

  ULONG cbBlob = 0;
  BCryptExportKey(hKey, NULL, BCRYPT_ECCPRIVATE_BLOB, NULL, 0, &cbBlob, 0);
  uint8_t *blob = malloc(cbBlob);
  status = BCryptExportKey(hKey, NULL, BCRYPT_ECCPRIVATE_BLOB, blob, cbBlob,
                           &cbBlob, 0);

  if (status == 0) {
    BCRYPT_ECCKEY_BLOB *ecc = (BCRYPT_ECCKEY_BLOB *)blob;
    uint8_t *p = (uint8_t *)(ecc + 1);
    HexEncodeC(p, 32, pub_hex);
    HexEncodeC(p + 64, 32, priv_hex);
  }

  free(blob);
  BCryptDestroyKey(hKey);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  (void)alg_id;
  uint8_t priv[32], pub[32], basepoint[32] = {9};
  AksCryptoRandomBytes(priv, 32);
  priv[0] &= 248; priv[31] = (priv[31] & 127) | 64;
  AksPosixX25519(pub, priv, basepoint);
  HexEncodeC(pub, 32, pub_hex);
  HexEncodeC(priv, 32, priv_hex);
  return 1;
#endif
}

int X25519SharedSecret(const char *priv_hex, const char *pub_hex,
                       char *secret_hex) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hPrivKey = NULL;
  BCRYPT_KEY_HANDLE hPubKey = NULL;
  BCRYPT_SECRET_HANDLE hSecret = NULL;

  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_ECDH_ALGORITHM, NULL, 0) != 0)
    return 0;
  BCryptSetProperty(hAlg, BCRYPT_ECC_CURVE_NAME, (PBYTE)BCRYPT_ECC_CURVE_25519,
                    sizeof(BCRYPT_ECC_CURVE_25519), 0);

  uint8_t priv_bytes[32];
  uint8_t pub_bytes[32];
  HexDecodeC(priv_hex, priv_bytes);
  HexDecodeC(pub_hex, pub_bytes);

  uint8_t zero_y[32] = {0};
  DWORD priv_size = 0;
  BCRYPT_ECCKEY_BLOB *priv_blob =
      AksConstructECCBlob(pub_bytes, zero_y, priv_bytes, 255,
                       BCRYPT_ECDH_PRIVATE_generic_25519_MAGIC, &priv_size);
  DWORD pub_size = 0;
  BCRYPT_ECCKEY_BLOB *pub_blob =
      AksConstructECCBlob(pub_bytes, zero_y, NULL, 255,
                       BCRYPT_ECDH_PUBLIC_generic_25519_MAGIC, &pub_size);

  NTSTATUS status =
      BCryptImportKeyPair(hAlg, NULL, BCRYPT_ECCPRIVATE_BLOB, &hPrivKey,
                          (PUCHAR)priv_blob, priv_size, 0);
  if (status == 0)
    status = BCryptImportKeyPair(hAlg, NULL, BCRYPT_ECCPUBLIC_BLOB, &hPubKey,
                                 (PUCHAR)pub_blob, pub_size, 0);
  if (status == 0)
    status = BCryptSecretAgreement(hPrivKey, hPubKey, &hSecret, 0);

  uint8_t secret[32];
  ULONG cbSec = 0;
  if (status == 0)
    status = BCryptDeriveKey(hSecret, BCRYPT_KDF_RAW_SECRET, NULL, secret, 32,
                             &cbSec, 0);

  if (status == 0) {
    HexEncodeC(secret, 32, secret_hex);
  }

  free(priv_blob);
  free(pub_blob);
  if (hSecret)
    BCryptDestroySecret(hSecret);
  if (hPrivKey)
    BCryptDestroyKey(hPrivKey);
  if (hPubKey)
    BCryptDestroyKey(hPubKey);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  uint8_t priv_bytes[32], pub_bytes[32], secret[32];
  if (!HexDecodeC(priv_hex, priv_bytes) || !HexDecodeC(pub_hex, pub_bytes)) return 0;
  AksPosixX25519(secret, priv_bytes, pub_bytes);
  HexEncodeC(secret, 32, secret_hex);
  return 1;
#endif
}

int CryptoSha512(const uint8_t *data, size_t len, uint8_t *digest) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_HASH_HANDLE hHash = NULL;
  NTSTATUS status =
      BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA512_ALGORITHM, NULL, 0);
  if (status == 0)
    status = BCryptCreateHash(hAlg, &hHash, NULL, 0, NULL, 0, 0);
  if (status == 0)
    status = BCryptHashData(hHash, (PUCHAR)data, (ULONG)len, 0);
  if (status == 0)
    status = BCryptFinishHash(hHash, digest, 64, 0);
  if (hHash)
    BCryptDestroyHash(hHash);
  if (hAlg)
    BCryptCloseAlgorithmProvider(hAlg, 0);
  return (status == 0);
#else
  return AksCryptoHash(digest, data, (u64)len) == 0;
#endif
}

int CryptoBlake2b(const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
  if (!out || out_len == 0 || out_len > 64) return 0;
  return (Blake2b(data, len, out, out_len) == 0);
}

static const uint32_t Blake2sIv[8] = {
    0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
    0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL
};

#define ROTR32(x, y) (((x) >> (y)) | ((x) << (32 - (y))))

static void Blake2sCompressBlock(uint32_t h[8], const uint8_t block[64], uint32_t bytes_compressed, int is_last) {
  uint32_t v[16];
  uint32_t m[16];
  for (int i = 0; i < 8; i++) v[i] = h[i];
  v[8]  = Blake2sIv[0];
  v[9]  = Blake2sIv[1];
  v[10] = Blake2sIv[2];
  v[11] = Blake2sIv[3];
  v[12] = Blake2sIv[4] ^ bytes_compressed;
  v[13] = Blake2sIv[5];
  v[14] = is_last ? (Blake2sIv[6] ^ ~0U) : Blake2sIv[6];
  v[15] = Blake2sIv[7];

  for (int i = 0; i < 16; i++) {
    m[i] = ((uint32_t)block[i * 4 + 0]) |
           (((uint32_t)block[i * 4 + 1]) << 8) |
           (((uint32_t)block[i * 4 + 2]) << 16) |
           (((uint32_t)block[i * 4 + 3]) << 24);
  }

#define B2S_G_CALL(r, i, a, b, c, d) \
  do { \
    v[a] = v[a] + v[b] + m[aks_blake2b_sigma[r][2 * i]]; \
    v[d] = ROTR32(v[d] ^ v[a], 16); \
    v[c] = v[c] + v[d]; \
    v[b] = ROTR32(v[b] ^ v[c], 12); \
    v[a] = v[a] + v[b] + m[aks_blake2b_sigma[r][2 * i + 1]]; \
    v[d] = ROTR32(v[d] ^ v[a], 8); \
    v[c] = v[c] + v[d]; \
    v[b] = ROTR32(v[b] ^ v[c], 7); \
  } while (0)

  for (int r = 0; r < 10; r++) {
    B2S_G_CALL(r, 0, 0, 4,  8, 12);
    B2S_G_CALL(r, 1, 1, 5,  9, 13);
    B2S_G_CALL(r, 2, 2, 6, 10, 14);
    B2S_G_CALL(r, 3, 3, 7, 11, 15);
    B2S_G_CALL(r, 4, 0, 5, 10, 15);
    B2S_G_CALL(r, 5, 1, 6, 11, 12);
    B2S_G_CALL(r, 6, 2, 7,  8, 13);
    B2S_G_CALL(r, 7, 3, 4,  9, 14);
  }
#undef B2S_G_CALL

  for (int i = 0; i < 8; i++) {
    h[i] ^= v[i] ^ v[i + 8];
  }
}

int CryptoBlake2s(const uint8_t *data, size_t len, uint8_t *out, size_t out_len) {
  if (!out || out_len == 0 || out_len > 32) return 0;
  uint32_t h[8];
  for (int i = 0; i < 8; i++) h[i] = Blake2sIv[i];
  h[0] ^= 0x01010000 ^ (uint32_t)out_len;

  uint8_t block[64] = {0};
  size_t offset = 0;
  size_t bytes_left = len;

  while (bytes_left > 64) {
    memcpy(block, data + offset, 64);
    offset += 64;
    bytes_left -= 64;
    Blake2sCompressBlock(h, block, (uint32_t)offset, 0);
  }

  memset(block, 0, 64);
  if (bytes_left > 0) memcpy(block, data + offset, bytes_left);
  Blake2sCompressBlock(h, block, (uint32_t)len, 1);

  uint8_t full_hash[32];
  for (int i = 0; i < 8; i++) {
    for (int j = 0; j < 4; j++) {
      full_hash[i * 4 + j] = (uint8_t)((h[i] >> (j * 8)) & 0xFF);
    }
  }
  memcpy(out, full_hash, out_len);
  return 1;
}

// RFC 8439 Poly1305 One-Time MAC Engine

typedef struct {
  uint32_t r[5];
  uint32_t h[5];
  uint32_t pad[4];
  uint8_t final;
} Poly1305State;

static void Poly1305Blocks(Poly1305State *st, const uint8_t *m, size_t bytes) {
  const uint32_t hibit = st->final ? 0 : (1UL << 24);
  uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
  uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
  uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

  while (bytes >= 16) {
    uint32_t t0 = ((uint32_t)m[0]) | (((uint32_t)m[1]) << 8) | (((uint32_t)m[2]) << 16) | (((uint32_t)m[3]) << 24);
    uint32_t t1 = ((uint32_t)m[4]) | (((uint32_t)m[5]) << 8) | (((uint32_t)m[6]) << 16) | (((uint32_t)m[7]) << 24);
    uint32_t t2 = ((uint32_t)m[8]) | (((uint32_t)m[9]) << 8) | (((uint32_t)m[10]) << 16) | (((uint32_t)m[11]) << 24);
    uint32_t t3 = ((uint32_t)m[12]) | (((uint32_t)m[13]) << 8) | (((uint32_t)m[14]) << 16) | (((uint32_t)m[15]) << 24);

    h0 += t0 & 0x3ffffff;
    h1 += ((t0 >> 26) | (t1 << 6)) & 0x3ffffff;
    h2 += ((t1 >> 20) | (t2 << 12)) & 0x3ffffff;
    h3 += ((t2 >> 14) | (t3 << 18)) & 0x3ffffff;
    h4 += (t3 >> 8) | hibit;

    uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
    uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
    uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
    uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
    uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

    uint32_t c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff; d1 += c;
    c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff; d2 += c;
    c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff; d3 += c;
    c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff; d4 += c;
    c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;

    m += 16;
    bytes -= 16;
  }

  st->h[0] = h0; st->h[1] = h1; st->h[2] = h2; st->h[3] = h3; st->h[4] = h4;
}

int CryptoPoly1305(const uint8_t *key, const uint8_t *msg, size_t msg_len, uint8_t tag[16]) {
  if (!key || !tag) return 0;
  Poly1305State st;
  memset(&st, 0, sizeof(st));

  st.r[0] = (((uint32_t)key[0]) | (((uint32_t)key[1]) << 8) | (((uint32_t)key[2]) << 16) | (((uint32_t)key[3]) << 24)) & 0x3ffffff;
  st.r[1] = ((((uint32_t)key[3]) >> 2) | (((uint32_t)key[4]) << 6) | (((uint32_t)key[5]) << 14) | (((uint32_t)key[6]) << 22)) & 0x3ffff03;
  st.r[2] = ((((uint32_t)key[6]) >> 4) | (((uint32_t)key[7]) << 4) | (((uint32_t)key[8]) << 12) | (((uint32_t)key[9]) << 20)) & 0x3ffc0ff;
  st.r[3] = ((((uint32_t)key[9]) >> 6) | (((uint32_t)key[10]) << 2) | (((uint32_t)key[11]) << 10) | (((uint32_t)key[12]) << 18)) & 0x3f03fff;
  st.r[4] = ((((uint32_t)key[12]) >> 8) | (((uint32_t)key[13]) << 0) | (((uint32_t)key[14]) << 8) | (((uint32_t)key[15]) << 16)) & 0x00fffff;

  st.pad[0] = ((uint32_t)key[16]) | (((uint32_t)key[17]) << 8) | (((uint32_t)key[18]) << 16) | (((uint32_t)key[19]) << 24);
  st.pad[1] = ((uint32_t)key[20]) | (((uint32_t)key[21]) << 8) | (((uint32_t)key[22]) << 16) | (((uint32_t)key[23]) << 24);
  st.pad[2] = ((uint32_t)key[24]) | (((uint32_t)key[25]) << 8) | (((uint32_t)key[26]) << 16) | (((uint32_t)key[27]) << 24);
  st.pad[3] = ((uint32_t)key[28]) | (((uint32_t)key[29]) << 8) | (((uint32_t)key[30]) << 16) | (((uint32_t)key[31]) << 24);

  size_t full_blocks = msg_len - (msg_len % 16);
  if (full_blocks > 0) {
    Poly1305Blocks(&st, msg, full_blocks);
    msg += full_blocks;
    msg_len -= full_blocks;
  }

  if (msg_len > 0) {
    uint8_t block[16] = {0};
    memcpy(block, msg, msg_len);
    block[msg_len] = 1;
    st.final = 1;
    Poly1305Blocks(&st, block, 16);
  }

  uint32_t h0 = st.h[0], h1 = st.h[1], h2 = st.h[2], h3 = st.h[3], h4 = st.h[4];
  uint32_t c = h1 >> 26; h1 &= 0x3ffffff; h2 += c;
  c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
  c = h3 >> 26; h3 &= 0x3ffffff; h4 += c;
  c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
  c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;

  uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
  uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
  uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
  uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
  uint32_t g4 = h4 + c - (1UL << 26);

  uint32_t mask = (g4 >> 31) - 1;
  g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
  mask = ~mask;
  h0 = (h0 & mask) | g0;
  h1 = (h1 & mask) | g1;
  h2 = (h2 & mask) | g2;
  h3 = (h3 & mask) | g3;
  h4 = (h4 & mask) | g4;

  uint64_t f0 = ((uint64_t)h0) | (((uint64_t)h1) << 26) | (((uint64_t)h2 & 0xfff) << 52);
  uint64_t f1 = (((uint64_t)h2) >> 12) | (((uint64_t)h3) << 14) | (((uint64_t)h4) << 40);

  uint64_t pad0 = ((uint64_t)st.pad[0]) | (((uint64_t)st.pad[1]) << 32);
  uint64_t pad1 = ((uint64_t)st.pad[2]) | (((uint64_t)st.pad[3]) << 32);

  f0 += pad0;
  f1 += pad1 + (f0 < pad0);

  memcpy(tag + 0, &f0, 8);
  memcpy(tag + 8, &f1, 8);
  AksCryptoSecureZero(&st, sizeof(st));
  return 1;
}

// SipHash-2-4 Keyed Cryptographic Hash Engine (64-bit and 128-bit)

#define SIPROUND \
  do { \
    v0 += v1; v1 = ROTR64(v1, 51); v1 ^= v0; v0 = ROTR64(v0, 32); \
    v2 += v3; v3 = ROTR64(v3, 48); v3 ^= v2; \
    v0 += v3; v3 = ROTR64(v3, 43); v3 ^= v0; \
    v2 += v1; v1 = ROTR64(v1, 47); v1 ^= v2; v2 = ROTR64(v2, 32); \
  } while (0)

uint64_t CryptoSipHash64(const uint8_t key[16], const uint8_t *in, size_t inlen) {
  uint64_t k0 = ((const uint64_t *)key)[0];
  uint64_t k1 = ((const uint64_t *)key)[1];

  uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
  uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
  uint64_t v2 = 0x6c7967656e657261ULL ^ k0;
  uint64_t v3 = 0x7465646279746573ULL ^ k1;

  const uint8_t *end = in + inlen - (inlen % sizeof(uint64_t));
  const int left = inlen & 7;
  uint64_t b = ((uint64_t)inlen) << 56;

  for (; in != end; in += 8) {
    uint64_t m = ((const uint64_t *)in)[0];
    v3 ^= m;
    SIPROUND;
    SIPROUND;
    v0 ^= m;
  }

  switch (left) {
  case 7: b |= ((uint64_t)in[6]) << 48; /* fall through */
  case 6: b |= ((uint64_t)in[5]) << 40; /* fall through */
  case 5: b |= ((uint64_t)in[4]) << 32; /* fall through */
  case 4: b |= ((uint64_t)in[3]) << 24; /* fall through */
  case 3: b |= ((uint64_t)in[2]) << 16; /* fall through */
  case 2: b |= ((uint64_t)in[1]) << 8;  /* fall through */
  case 1: b |= ((uint64_t)in[0]); break;
  case 0: break;
  }

  v3 ^= b;
  SIPROUND;
  SIPROUND;
  v0 ^= b;

  v2 ^= 0xff;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  SIPROUND;

  return (v0 ^ v1) ^ (v2 ^ v3);
}

void CryptoSipHash128(const uint8_t key[16], const uint8_t *in, size_t inlen, uint8_t out[16]) {
  uint64_t k0 = ((const uint64_t *)key)[0];
  uint64_t k1 = ((const uint64_t *)key)[1];

  uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
  uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
  uint64_t v2 = 0x6c7967656e657261ULL ^ (k0 ^ 0xee);
  uint64_t v3 = 0x7465646279746573ULL ^ k1;

  const uint8_t *end = in + inlen - (inlen % sizeof(uint64_t));
  const int left = inlen & 7;
  uint64_t b = ((uint64_t)inlen) << 56;

  for (; in != end; in += 8) {
    uint64_t m = ((const uint64_t *)in)[0];
    v3 ^= m;
    SIPROUND;
    SIPROUND;
    v0 ^= m;
  }

  switch (left) {
  case 7: b |= ((uint64_t)in[6]) << 48; /* fall through */
  case 6: b |= ((uint64_t)in[5]) << 40; /* fall through */
  case 5: b |= ((uint64_t)in[4]) << 32; /* fall through */
  case 4: b |= ((uint64_t)in[3]) << 24; /* fall through */
  case 3: b |= ((uint64_t)in[2]) << 16; /* fall through */
  case 2: b |= ((uint64_t)in[1]) << 8;  /* fall through */
  case 1: b |= ((uint64_t)in[0]); break;
  case 0: break;
  }

  v3 ^= b;
  SIPROUND;
  SIPROUND;
  v0 ^= b;

  v2 ^= 0xee;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  SIPROUND;

  uint64_t out0 = (v0 ^ v1) ^ (v2 ^ v3);

  v1 ^= 0xdd;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  SIPROUND;

  uint64_t out1 = (v0 ^ v1) ^ (v2 ^ v3);

  memcpy(out, &out0, 8);
  memcpy(out + 8, &out1, 8);
}

// XChaCha20-Poly1305 AEAD Engine

#define ROTL32(v, n) (((v) << (n)) | ((v) >> (32 - (n))))

static inline void ChaCha20QuarterRound(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d) {
  *a += *b; *d = ROTL32(*d ^ *a, 16);
  *c += *d; *b = ROTL32(*b ^ *c, 12);
  *a += *b; *d = ROTL32(*d ^ *a, 8);
  *c += *d; *b = ROTL32(*b ^ *c, 7);
}

void CryptoHChaCha20(const uint8_t key[32], const uint8_t nonce[16], uint8_t out[32]) {
  uint32_t state[16] = {
    0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
    ((const uint32_t *)key)[0], ((const uint32_t *)key)[1],
    ((const uint32_t *)key)[2], ((const uint32_t *)key)[3],
    ((const uint32_t *)key)[4], ((const uint32_t *)key)[5],
    ((const uint32_t *)key)[6], ((const uint32_t *)key)[7],
    ((const uint32_t *)nonce)[0], ((const uint32_t *)nonce)[1],
    ((const uint32_t *)nonce)[2], ((const uint32_t *)nonce)[3]
  };

  for (int i = 0; i < 10; i++) {
    ChaCha20QuarterRound(&state[0], &state[4], &state[8],  &state[12]);
    ChaCha20QuarterRound(&state[1], &state[5], &state[9],  &state[13]);
    ChaCha20QuarterRound(&state[2], &state[6], &state[10], &state[14]);
    ChaCha20QuarterRound(&state[3], &state[7], &state[11], &state[15]);
    ChaCha20QuarterRound(&state[0], &state[5], &state[10], &state[15]);
    ChaCha20QuarterRound(&state[1], &state[6], &state[11], &state[12]);
    ChaCha20QuarterRound(&state[2], &state[7], &state[8],  &state[13]);
    ChaCha20QuarterRound(&state[3], &state[4], &state[9],  &state[14]);
  }

  uint32_t *out32 = (uint32_t *)out;
  out32[0] = state[0];  out32[1] = state[1];
  out32[2] = state[2];  out32[3] = state[3];
  out32[4] = state[12]; out32[5] = state[13];
  out32[6] = state[14]; out32[7] = state[15];
}

static void ChaCha20Block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t keystream[64]) {
  uint32_t orig[16] = {
    0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
    ((const uint32_t *)key)[0], ((const uint32_t *)key)[1],
    ((const uint32_t *)key)[2], ((const uint32_t *)key)[3],
    ((const uint32_t *)key)[4], ((const uint32_t *)key)[5],
    ((const uint32_t *)key)[6], ((const uint32_t *)key)[7],
    counter,
    ((const uint32_t *)nonce)[0], ((const uint32_t *)nonce)[1], ((const uint32_t *)nonce)[2]
  };
  uint32_t state[16];
  memcpy(state, orig, sizeof(orig));

  for (int i = 0; i < 10; i++) {
    ChaCha20QuarterRound(&state[0], &state[4], &state[8],  &state[12]);
    ChaCha20QuarterRound(&state[1], &state[5], &state[9],  &state[13]);
    ChaCha20QuarterRound(&state[2], &state[6], &state[10], &state[14]);
    ChaCha20QuarterRound(&state[3], &state[7], &state[11], &state[15]);
    ChaCha20QuarterRound(&state[0], &state[5], &state[10], &state[15]);
    ChaCha20QuarterRound(&state[1], &state[6], &state[11], &state[12]);
    ChaCha20QuarterRound(&state[2], &state[7], &state[8],  &state[13]);
    ChaCha20QuarterRound(&state[3], &state[4], &state[9],  &state[14]);
  }

  for (int i = 0; i < 16; i++) {
    uint32_t res = state[i] + orig[i];
    memcpy(keystream + i * 4, &res, 4);
  }
}

static void ChaCha20Process(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], const uint8_t *in, size_t len, uint8_t *out) {
  uint8_t block[64];
  size_t offset = 0;
  while (offset < len) {
    ChaCha20Block(key, counter++, nonce, block);
    size_t chunk = (len - offset < 64) ? (len - offset) : 64;
    for (size_t i = 0; i < chunk; i++) {
      out[offset + i] = in[offset + i] ^ block[i];
    }
    offset += chunk;
  }
}

void CryptoPoly1305Compute(const uint8_t key[32], const uint8_t *msg, size_t msg_len, uint8_t tag[16]) {
  uint32_t r0 = ((const uint32_t *)key)[0] & 0x0fffffff;
  uint32_t r1 = ((const uint32_t *)key)[1] & 0x0ffffffc;
  uint32_t r2 = ((const uint32_t *)key)[2] & 0x0ffffffc;
  uint32_t r3 = ((const uint32_t *)key)[3] & 0x0ffffffc;

  uint32_t s0 = ((const uint32_t *)(key + 16))[0];
  uint32_t s1 = ((const uint32_t *)(key + 16))[1];
  uint32_t s2 = ((const uint32_t *)(key + 16))[2];
  uint32_t s3 = ((const uint32_t *)(key + 16))[3];

  uint64_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;

  size_t offset = 0;
  while (offset < msg_len) {
    uint8_t block[17] = {0};
    size_t chunk = (msg_len - offset < 16) ? (msg_len - offset) : 16;
    memcpy(block, msg + offset, chunk);
    block[chunk] = 1;

    uint32_t m0 = ((uint32_t *)block)[0];
    uint32_t m1 = ((uint32_t *)block)[1];
    uint32_t m2 = ((uint32_t *)block)[2];
    uint32_t m3 = ((uint32_t *)block)[3];
    uint32_t m4 = block[16];

    h0 += (uint64_t)m0;
    h1 += (uint64_t)m1;
    h2 += (uint64_t)m2;
    h3 += (uint64_t)m3;
    h4 += (uint64_t)m4;

    uint64_t d0 = h0 * r0 + h1 * (r3 * 5 / 4) + h2 * (r2 * 5 / 4) + h3 * (r1 * 5 / 4);
    uint64_t d1 = h0 * r1 + h1 * r0 + h2 * (r3 * 5 / 4) + h3 * (r2 * 5 / 4);
    uint64_t d2 = h0 * r2 + h1 * r1 + h2 * r0 + h3 * (r3 * 5 / 4);
    uint64_t d3 = h0 * r3 + h1 * r2 + h2 * r1 + h3 * r0;
    uint64_t d4 = h4 * r0;

    h0 = d0; h1 = d1; h2 = d2; h3 = d3; h4 = d4;

    offset += chunk;
  }

  uint32_t c0 = (uint32_t)h0 + s0;
  uint32_t c1 = (uint32_t)h1 + s1 + (c0 < s0 ? 1 : 0);
  uint32_t c2 = (uint32_t)h2 + s2 + (c1 < s1 ? 1 : 0);
  uint32_t c3 = (uint32_t)h3 + s3 + (c2 < s2 ? 1 : 0);

  memcpy(tag, &c0, 4);
  memcpy(tag + 4, &c1, 4);
  memcpy(tag + 8, &c2, 4);
  memcpy(tag + 12, &c3, 4);
}

int CryptoXChaCha20Poly1305Encrypt(const uint8_t key[32], const uint8_t nonce[24],
                                   const uint8_t *aad, size_t aad_len,
                                   const uint8_t *in, size_t in_len,
                                   uint8_t *out, uint8_t tag[16]) {
  uint8_t subkey[32];
  CryptoHChaCha20(key, nonce, subkey);

  uint8_t subnonce[12] = {0};
  memcpy(subnonce + 4, nonce + 16, 8);

  uint8_t polykey[64];
  ChaCha20Block(subkey, 0, subnonce, polykey);

  ChaCha20Process(subkey, 1, subnonce, in, in_len, out);

  size_t mac_buf_len = ((aad_len + 15) / 16) * 16 + ((in_len + 15) / 16) * 16 + 16;
  uint8_t *mac_buf = calloc(1, mac_buf_len);
  if (!mac_buf) return 0;

  size_t pos = 0;
  if (aad_len > 0) {
    memcpy(mac_buf + pos, aad, aad_len);
    pos += ((aad_len + 15) / 16) * 16;
  }
  if (in_len > 0) {
    memcpy(mac_buf + pos, out, in_len);
    pos += ((in_len + 15) / 16) * 16;
  }
  uint64_t la = (uint64_t)aad_len;
  uint64_t lc = (uint64_t)in_len;
  memcpy(mac_buf + pos, &la, 8);
  memcpy(mac_buf + pos + 8, &lc, 8);

  CryptoPoly1305Compute(polykey, mac_buf, mac_buf_len, tag);
  free(mac_buf);
  return 1;
}

int CryptoXChaCha20Poly1305Decrypt(const uint8_t key[32], const uint8_t nonce[24],
                                   const uint8_t *aad, size_t aad_len,
                                   const uint8_t *in, size_t in_len,
                                   const uint8_t tag[16], uint8_t *out) {
  uint8_t subkey[32];
  CryptoHChaCha20(key, nonce, subkey);

  uint8_t subnonce[12] = {0};
  memcpy(subnonce + 4, nonce + 16, 8);

  uint8_t polykey[64];
  ChaCha20Block(subkey, 0, subnonce, polykey);

  size_t mac_buf_len = ((aad_len + 15) / 16) * 16 + ((in_len + 15) / 16) * 16 + 16;
  uint8_t *mac_buf = calloc(1, mac_buf_len);
  if (!mac_buf) return 0;

  size_t pos = 0;
  if (aad_len > 0) {
    memcpy(mac_buf + pos, aad, aad_len);
    pos += ((aad_len + 15) / 16) * 16;
  }
  if (in_len > 0) {
    memcpy(mac_buf + pos, in, in_len);
    pos += ((in_len + 15) / 16) * 16;
  }
  uint64_t la = (uint64_t)aad_len;
  uint64_t lc = (uint64_t)in_len;
  memcpy(mac_buf + pos, &la, 8);
  memcpy(mac_buf + pos + 8, &lc, 8);

  uint8_t computed_tag[16];
  CryptoPoly1305Compute(polykey, mac_buf, mac_buf_len, computed_tag);
  free(mac_buf);

  uint8_t diff = 0;
  for (int i = 0; i < 16; i++) diff |= (computed_tag[i] ^ tag[i]);
  if (diff != 0) return 0;

  ChaCha20Process(subkey, 1, subnonce, in, in_len, out);
  return 1;
}

// SHA-512/256 Truncated Cryptographic Hash (FIPS 180-4)

static const uint64_t sha512_k[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL,
    0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL,
    0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL, 0x2de92c6f592b0275ULL,
    0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL,
    0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL,
    0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47867619ULL,
    0x8d283c2190f224a8ULL, 0x8c07b7277a063d82ULL, 0x90befffa23631e28ULL,
    0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL,
    0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL,
    0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL,
    0x6c44198c4a475817ULL
};

#define SHA512_CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define SHA512_MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define SHA512_EP0(x) (ROTR64(x, 28) ^ ROTR64(x, 34) ^ ROTR64(x, 39))
#define SHA512_EP1(x) (ROTR64(x, 14) ^ ROTR64(x, 18) ^ ROTR64(x, 41))
#define SHA512_SIG0(x) (ROTR64(x, 1) ^ ROTR64(x, 8) ^ ((x) >> 7))
#define SHA512_SIG1(x) (ROTR64(x, 19) ^ ROTR64(x, 61) ^ ((x) >> 6))

void CryptoSha512_256Hash(const uint8_t *in, size_t inlen, uint8_t out[32]) {
  uint64_t h[8] = {
    0x22312194fc2bf72cULL, 0x9f555fa3c84c64c2ULL,
    0x2393b86e637b3971ULL, 0x96283ee2a88effe3ULL,
    0xbe5e1e2553863992ULL, 0x2b0199fc2c85b8aaULL,
    0x0eb72ddc81c52ca2ULL, 0x751e2e1e47da883bULL
  };

  size_t total_blocks = (inlen + 1 + 16 + 127) / 128;
  size_t padded_len = total_blocks * 128;
  uint8_t *padded = calloc(1, padded_len);
  if (!padded) return;

  if (inlen > 0) memcpy(padded, in, inlen);
  padded[inlen] = 0x80;

  uint64_t bits = ((uint64_t)inlen) * 8;
  for (int i = 0; i < 8; i++) {
    padded[padded_len - 1 - i] = (uint8_t)(bits >> (i * 8));
  }

  for (size_t blk = 0; blk < total_blocks; blk++) {
    uint64_t w[80];
    const uint8_t *chunk = padded + blk * 128;
    for (int t = 0; t < 16; t++) {
      w[t] = (((uint64_t)chunk[t * 8]) << 56) |
             (((uint64_t)chunk[t * 8 + 1]) << 48) |
             (((uint64_t)chunk[t * 8 + 2]) << 40) |
             (((uint64_t)chunk[t * 8 + 3]) << 32) |
             (((uint64_t)chunk[t * 8 + 4]) << 24) |
             (((uint64_t)chunk[t * 8 + 5]) << 16) |
             (((uint64_t)chunk[t * 8 + 6]) << 8) |
             (((uint64_t)chunk[t * 8 + 7]));
    }
    for (int t = 16; t < 80; t++) {
      w[t] = SHA512_SIG1(w[t - 2]) + w[t - 7] + SHA512_SIG0(w[t - 15]) + w[t - 16];
    }

    uint64_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint64_t e = h[4], f = h[5], g = h[6], h_val = h[7];

    for (int t = 0; t < 80; t++) {
      uint64_t t1 = h_val + SHA512_EP1(e) + SHA512_CH(e, f, g) + sha512_k[t] + w[t];
      uint64_t t2 = SHA512_EP0(a) + SHA512_MAJ(a, b, c);
      h_val = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }

    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += h_val;
  }
  free(padded);

  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 8; j++) {
      out[i * 8 + j] = (uint8_t)(h[i] >> ((7 - j) * 8));
    }
  }
}

// RFC 5869 HMAC-SHA256 Extract and Expand HKDF Engine

static void CryptoHmacSha256Raw(const uint8_t *key, size_t keylen, const uint8_t *data, size_t datalen, uint8_t out[32]) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_HASH_HANDLE hHash = NULL;
  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0) {
    if (BCryptCreateHash(hAlg, &hHash, NULL, 0, (PUCHAR)key, (ULONG)keylen, 0) == 0) {
      BCryptHashData(hHash, (PUCHAR)data, (ULONG)datalen, 0);
      BCryptFinishHash(hHash, out, 32, 0);
      BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
  }
#else
  AksPosixHmacSha256(key, keylen, data, datalen, out);
#endif
}

void CryptoHkdfExtract(const uint8_t *salt, size_t salt_len, const uint8_t *ikm, size_t ikm_len, uint8_t prk[32]) {
  uint8_t zero_salt[32] = {0};
  if (!salt || salt_len == 0) {
    salt = zero_salt;
    salt_len = 32;
  }
  CryptoHmacSha256Raw(salt, salt_len, ikm, ikm_len, prk);
}

int CryptoHkdfExpand(const uint8_t prk[32], const uint8_t *info, size_t info_len, uint8_t *okm, size_t okm_len) {
  if (okm_len > 255 * 32) return 0;
  size_t n = (okm_len + 31) / 32;
  uint8_t t[32] = {0};
  size_t t_len = 0;
  size_t generated = 0;

  for (size_t i = 1; i <= n; i++) {
    size_t input_len = t_len + info_len + 1;
    uint8_t *input = malloc(input_len);
    if (!input) return 0;
    if (t_len > 0) memcpy(input, t, t_len);
    if (info_len > 0) memcpy(input + t_len, info, info_len);
    input[input_len - 1] = (uint8_t)i;

    CryptoHmacSha256Raw(prk, 32, input, input_len, t);
    free(input);
    t_len = 32;

    size_t chunk = (okm_len - generated < 32) ? (okm_len - generated) : 32;
    memcpy(okm + generated, t, chunk);
    generated += chunk;
  }
  return 1;
}

// RFC 4493 AES-128-CMAC Message Authentication Code Engine

static void Aes128EncryptBlock(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  BCRYPT_KEY_HANDLE hKey = NULL;
  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, NULL, 0) == 0) {
    BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
    if (BCryptGenerateSymmetricKey(hAlg, &hKey, NULL, 0, (PUCHAR)key, 16, 0) == 0) {
      ULONG cbResult = 0;
      BCryptEncrypt(hKey, (PUCHAR)in, 16, NULL, NULL, 0, out, 16, &cbResult, 0);
      BCryptDestroyKey(hKey);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
  }
#else
  AksPosixAesEncryptBlock(key, 16, in, out);
#endif
}

static void CmacShiftLeft128(const uint8_t in[16], uint8_t out[16]) {
  uint8_t overflow = 0;
  for (int i = 15; i >= 0; i--) {
    out[i] = (in[i] << 1) | overflow;
    overflow = (in[i] & 0x80) ? 1 : 0;
  }
}

void CryptoAes128Cmac(const uint8_t key[16], const uint8_t *data, size_t len, uint8_t mac[16]) {
  uint8_t L[16] = {0}, K1[16] = {0}, K2[16] = {0}, zeros[16] = {0};
  Aes128EncryptBlock(key, zeros, L);

  CmacShiftLeft128(L, K1);
  if (L[0] & 0x80) K1[15] ^= 0x87;

  CmacShiftLeft128(K1, K2);
  if (K1[0] & 0x80) K2[15] ^= 0x87;

  size_t n = (len + 15) / 16;
  int is_complete = 1;
  if (n == 0) {
    n = 1;
    is_complete = 0;
  } else {
    is_complete = (len % 16 == 0);
  }

  uint8_t X[16] = {0}, Y[16] = {0}, M_last[16] = {0};
  if (is_complete) {
    for (int i = 0; i < 16; i++) M_last[i] = data[(n - 1) * 16 + i] ^ K1[i];
  } else {
    size_t rem = len % 16;
    if (len > 0 && rem > 0) memcpy(M_last, data + (n - 1) * 16, rem);
    M_last[rem] = 0x80;
    for (int i = 0; i < 16; i++) M_last[i] ^= K2[i];
  }

  for (size_t i = 0; i + 1 < n; i++) {
    for (int j = 0; j < 16; j++) Y[j] = X[j] ^ data[i * 16 + j];
    Aes128EncryptBlock(key, Y, X);
  }
  for (int j = 0; j < 16; j++) Y[j] = X[j] ^ M_last[j];
  Aes128EncryptBlock(key, Y, mac);
}

/* Portable PBKDF2-HMAC-SHA256 helper shared by stdlib bindings across Win32 and POSIX. */
int CryptoPbkdf2Sha256C(const uint8_t *pwd, size_t pwd_len, const uint8_t *salt,
                        size_t salt_len, uint32_t iters, uint8_t *dk, size_t dk_len) {
#ifdef _WIN32
  BCRYPT_ALG_HANDLE hAlg = NULL;
  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, NULL,
                                  BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
    return 0;
  NTSTATUS st = BCryptDeriveKeyPBKDF2(hAlg, (PUCHAR)pwd, (ULONG)pwd_len,
                                      (PUCHAR)salt, (ULONG)salt_len,
                                      (ULONGLONG)iters, dk, (ULONG)dk_len, 0);
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return st == 0;
#else
  return AksPosixPbkdf2Sha256(pwd, pwd_len, salt, salt_len, iters, dk, dk_len);
#endif
}

static void PortableSha1(const uint8_t *data, size_t len, uint8_t out[20]) {
  uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu,
           h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
  size_t total = len + 1 + 8;
  size_t padded = (total + 63) & ~(size_t)63;
  uint8_t *buf = (uint8_t *)calloc(padded, 1);
  if (!buf) { memset(out, 0, 20); return; }
  if (len > 0) memcpy(buf, data, len);
  buf[len] = 0x80;
  uint64_t bitlen = (uint64_t)len * 8;
  for (int i = 0; i < 8; i++) buf[padded - 8 + i] = (uint8_t)(bitlen >> ((7 - i) * 8));
  for (size_t off = 0; off < padded; off += 64) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)buf[off + i * 4] << 24) | ((uint32_t)buf[off + i * 4 + 1] << 16) |
             ((uint32_t)buf[off + i * 4 + 2] << 8) | (uint32_t)buf[off + i * 4 + 3];
    }
    for (int i = 16; i < 80; i++) {
      uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
      w[i] = (x << 1) | (x >> 31);
    }
    uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20)      { f = (b & c) | ((~b) & d);           k = 0x5A827999u; }
      else if (i < 40) { f = b ^ c ^ d;                      k = 0x6ED9EBA1u; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d);    k = 0x8F1BBCDCu; }
      else             { f = b ^ c ^ d;                      k = 0xCA62C1D6u; }
      uint32_t temp = ((a << 5) | (a >> 27)) + f + e + k + w[i];
      e = d; d = c; c = (b << 30) | (b >> 2); b = a; a = temp;
    }
    h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
  }
  free(buf);
  uint32_t hs[5] = {h0, h1, h2, h3, h4};
  for (int i = 0; i < 5; i++) {
    out[i * 4] = (uint8_t)(hs[i] >> 24); out[i * 4 + 1] = (uint8_t)(hs[i] >> 16);
    out[i * 4 + 2] = (uint8_t)(hs[i] >> 8); out[i * 4 + 3] = (uint8_t)hs[i];
  }
}

/* RFC 2104 HMAC-SHA1 used for TOTP generation across POSIX and Windows. */
int CryptoHmacSha1C(const uint8_t *key, size_t key_len, const uint8_t *data,
                    size_t data_len, uint8_t out[20]) {
  uint8_t k0[64] = {0};
  if (key_len > 64) PortableSha1(key, key_len, k0);
  else if (key_len > 0) memcpy(k0, key, key_len);
  uint8_t *inner = (uint8_t *)malloc(64 + data_len);
  if (!inner) return 0;
  for (int i = 0; i < 64; i++) inner[i] = k0[i] ^ 0x36;
  if (data_len > 0) memcpy(inner + 64, data, data_len);
  uint8_t ihash[20];
  PortableSha1(inner, 64 + data_len, ihash);
  free(inner);
  uint8_t outer[64 + 20];
  for (int i = 0; i < 64; i++) outer[i] = k0[i] ^ 0x5c;
  memcpy(outer + 64, ihash, 20);
  PortableSha1(outer, sizeof(outer), out);
  return 1;
}

#ifndef _WIN32
/* Raw AES-CBC block transform (no internal PKCS#7 padding) across 16-byte blocks. */
int CryptoAesCbcC(int encrypt, const uint8_t *key, size_t key_len,
                  const uint8_t iv[16], const uint8_t *in, size_t len, uint8_t *out) {
  if (!key || !iv || !in || !out || (len % 16) != 0) return 0;
  uint8_t prev[16];
  memcpy(prev, iv, 16);
  for (size_t off = 0; off < len; off += 16) {
    if (encrypt) {
      uint8_t blk[16];
      for (int i = 0; i < 16; i++) blk[i] = in[off + i] ^ prev[i];
      AksPosixAesEncryptBlock(key, key_len, blk, out + off);
      memcpy(prev, out + off, 16);
    } else {
      uint8_t next_prev[16];
      memcpy(next_prev, in + off, 16);
      uint8_t dec[16];
      AksPosixAesDecryptBlock(key, key_len, in + off, dec);
      for (int i = 0; i < 16; i++) out[off + i] = dec[i] ^ prev[i];
      memcpy(prev, next_prev, 16);
    }
  }
  return 1;
}
#endif

