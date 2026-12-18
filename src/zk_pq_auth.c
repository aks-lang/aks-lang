// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "zk_pq_auth.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

static int64_t AuthNowUnixMs(void) {
#ifdef _WIN32
  FILETIME ft;
  ULARGE_INTEGER uli;
  GetSystemTimeAsFileTime(&ft);
  uli.LowPart = ft.dwLowDateTime;
  uli.HighPart = ft.dwHighDateTime;
  const uint64_t epoch_diff = 116444736000000000ULL;
  if (uli.QuadPart <= epoch_diff)
    return 0;
  return (int64_t)((uli.QuadPart - epoch_diff) / 10000ULL);
#else
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

static uint16_t ModAdd12289(uint32_t a, uint32_t b) {
  return (uint16_t)((a + b) % PQ_MOD_Q);
}
static uint16_t ModSub12289(uint32_t a, uint32_t b) {
  return (uint16_t)((a + PQ_MOD_Q - (b % PQ_MOD_Q)) % PQ_MOD_Q);
}

static void PqSampleUniform(PqPoly *p) {
  /* Unbiased rejection sampling: 5 * 12289 = 61445 */
  uint16_t raw[128];
  int idx = 0;
  while (idx < PQ_RING_N) {
    AksCryptoRandomBytes((uint8_t *)raw, sizeof(raw));
    for (int b = 0; b < 128 && idx < PQ_RING_N; b++) {
      if (raw[b] < 61445U) {
        p->coeff[idx++] = (uint16_t)(raw[b] % PQ_MOD_Q);
      }
    }
  }
  AksCryptoSecureZero(raw, sizeof(raw));
}

static void PqSampleNoise(PqPoly *p) {
  uint8_t r[PQ_RING_N];
  AksCryptoRandomBytes(r, sizeof(r));
  for (int i = 0; i < PQ_RING_N; i++) {
    int a = ((r[i] >> 0) & 1) + ((r[i] >> 1) & 1);
    int b = ((r[i] >> 2) & 1) + ((r[i] >> 3) & 1);
    int d = a - b;
    p->coeff[i] = (uint16_t)((d < 0) ? ((int)PQ_MOD_Q + d) : d);
  }
  AksCryptoSecureZero(r, sizeof(r));
}

static void PqPolyAdd(const PqPoly *a, const PqPoly *b, PqPoly *out) {
  for (int i = 0; i < PQ_RING_N; i++)
    out->coeff[i] = ModAdd12289(a->coeff[i], b->coeff[i]);
}

static void PqPolySub(const PqPoly *a, const PqPoly *b, PqPoly *out) {
  for (int i = 0; i < PQ_RING_N; i++)
    out->coeff[i] = ModSub12289(a->coeff[i], b->coeff[i]);
}

static void PqPolyMul(const PqPoly *a, const PqPoly *b, PqPoly *out) {
  /* Constant-time negacyclic polynomial multiplication in Z_q[X]/(X^512 + 1) */
  uint64_t acc[PQ_RING_N];
  uint64_t sub_acc[PQ_RING_N];
  memset(acc, 0, sizeof(acc));
  memset(sub_acc, 0, sizeof(sub_acc));
  for (int i = 0; i < PQ_RING_N; i++) {
    uint64_t ai = (uint64_t)a->coeff[i];
    int k = i;
    for (int j = 0; j < PQ_RING_N; j++) {
      uint64_t prod = ai * (uint64_t)b->coeff[j];
      if (k < PQ_RING_N) {
        acc[k] += prod;
      } else {
        sub_acc[k - PQ_RING_N] += prod;
      }
      k++;
    }
  }
  for (int i = 0; i < PQ_RING_N; i++) {
    uint64_t pos = acc[i] % PQ_MOD_Q;
    uint64_t neg = sub_acc[i] % PQ_MOD_Q;
    out->coeff[i] = (uint16_t)((pos + PQ_MOD_Q - neg) % PQ_MOD_Q);
  }
  AksCryptoSecureZero(acc, sizeof(acc));
  AksCryptoSecureZero(sub_acc, sizeof(sub_acc));
}

static void PqSampleNoiseSeeded(PqPoly *p, const uint8_t seed[32], uint8_t dom) {
  uint8_t blk_in[36], stream[PQ_RING_N];
  memcpy(blk_in, seed, 32);
  blk_in[32] = dom;
  for (uint32_t off = 0; off < PQ_RING_N; off += 64) {
    blk_in[33] = (uint8_t)(off & 0xFF);
    blk_in[34] = (uint8_t)((off >> 8) & 0xFF);
    blk_in[35] = 0;
    Blake2b(blk_in, sizeof(blk_in), stream + off, 64);
  }
  for (int i = 0; i < PQ_RING_N; i++) {
    int a = ((stream[i] >> 0) & 1) + ((stream[i] >> 1) & 1);
    int b = ((stream[i] >> 2) & 1) + ((stream[i] >> 3) & 1);
    int d = a - b;
    p->coeff[i] = (uint16_t)((d < 0) ? ((int)PQ_MOD_Q + d) : d);
  }
  AksCryptoSecureZero(blk_in, sizeof(blk_in));
  AksCryptoSecureZero(stream, sizeof(stream));
}

static void PqEncryptWithMsg(const PqKemPublicKey *pk, const uint8_t m[PQ_RING_N / 8],
                             PqKemCiphertext *ct_out, uint8_t seed_out[32]) {
  uint8_t h_in[PQ_RING_N / 8 + sizeof(PqKemPublicKey)];
  memcpy(h_in, m, PQ_RING_N / 8);
  memcpy(h_in + PQ_RING_N / 8, pk, sizeof(PqKemPublicKey));
  Blake2b(h_in, sizeof(h_in), seed_out, 32);
  PqPoly r, e1, e2, ar, br, enc_m;
  PqSampleNoiseSeeded(&r, seed_out, 0x11);
  PqSampleNoiseSeeded(&e1, seed_out, 0x22);
  PqSampleNoiseSeeded(&e2, seed_out, 0x33);
  PqPolyMul(&pk->a, &r, &ar);
  PqPolyAdd(&ar, &e1, &ct_out->u);
  for (int i = 0; i < PQ_RING_N; i++) {
    uint8_t bit = (uint8_t)((m[i >> 3] >> (i & 7)) & 1u);
    enc_m.coeff[i] = bit ? (uint16_t)(PQ_MOD_Q / 2U) : 0U;
  }
  PqPolyMul(&pk->b, &r, &br);
  PqPolyAdd(&br, &e2, &ct_out->v);
  PqPolyAdd(&ct_out->v, &enc_m, &ct_out->v);
  AksCryptoSecureZero(h_in, sizeof(h_in));
  AksCryptoSecureZero(&r, sizeof(r));
  AksCryptoSecureZero(&e1, sizeof(e1));
  AksCryptoSecureZero(&e2, sizeof(e2));
  AksCryptoSecureZero(&ar, sizeof(ar));
  AksCryptoSecureZero(&br, sizeof(br));
}

static void DeriveKemSharedSecret(const uint8_t msg[32],
                                  const PqKemPublicKey *pk,
                                  const PqKemCiphertext *ct,
                                  uint8_t out[32]) {
  uint8_t cth[32];
  Blake2b(ct, sizeof(*ct), cth, 32);
  uint8_t buf[16 + 32 + 32 + sizeof(PqKemPublicKey)];
  memcpy(buf, "AKS-PQ-RLWE-V2:", 15);
  buf[15] = 0x02;
  memcpy(buf + 16, msg, 32);
  memcpy(buf + 48, cth, 32);
  memcpy(buf + 80, pk, sizeof(PqKemPublicKey));
  Blake2b(buf, sizeof(buf), out, 32);
  AksCryptoSecureZero(cth, sizeof(cth));
  AksCryptoSecureZero(buf, sizeof(buf));
}

void AksPqKemKeygen(PqKemPublicKey *pk_out, PqKemSecretKey *sk_out) {
  if (!pk_out || !sk_out)
    return;
  PqPoly e, as;
  PqSampleUniform(&pk_out->a);
  PqSampleNoise(&sk_out->s);
  PqSampleNoise(&e);
  PqPolyMul(&pk_out->a, &sk_out->s, &as);
  PqPolyAdd(&as, &e, &pk_out->b);
  AksCryptoSecureZero(&e, sizeof(e));
  AksCryptoSecureZero(&as, sizeof(as));
}

void AksPqKemEncaps(const PqKemPublicKey *pk, PqKemCiphertext *ct_out,
                    uint8_t shared_secret_out[32]) {
  if (!pk || !ct_out || !shared_secret_out)
    return;
  uint8_t m[PQ_RING_N / 8], seed32[32];
  AksCryptoRandomBytes(m, sizeof(m));
  PqEncryptWithMsg(pk, m, ct_out, seed32);
  DeriveKemSharedSecret(seed32, pk, ct_out, shared_secret_out);
  AksCryptoSecureZero(seed32, sizeof(seed32));
  AksCryptoSecureZero(m, sizeof(m));
}

void AksPqKemDecaps(const PqKemSecretKey *sk, const PqKemPublicKey *pk,
                    const PqKemCiphertext *ct, uint8_t shared_secret_out[32]) {
  if (!sk || !pk || !ct || !shared_secret_out)
    return;
  PqPoly us, w;
  PqPolyMul(&ct->u, &sk->s, &us);
  PqPolySub(&ct->v, &us, &w);
  uint8_t m[PQ_RING_N / 8];
  memset(m, 0, sizeof(m));
  uint32_t half = PQ_MOD_Q / 2U;
  uint32_t quarter = PQ_MOD_Q / 4U;
  for (int i = 0; i < PQ_RING_N; i++) {
    uint32_t c = w.coeff[i];
    uint32_t dist_half = (c > half) ? (c - half) : (half - c);
    if (dist_half < quarter) {
      m[i >> 3] |= (uint8_t)(1u << (i & 7));
    }
  }
  PqKemCiphertext re_ct;
  uint8_t seed32[32], k_real[32], k_rej[32], sk_digest[32];
  PqEncryptWithMsg(pk, m, &re_ct, seed32);
  int ok = AksCryptoConstTimeMemEq(&re_ct, ct, sizeof(PqKemCiphertext));
  DeriveKemSharedSecret(seed32, pk, ct, k_real);
  Blake2b(&sk->s, sizeof(sk->s), sk_digest, 32);
  DeriveKemSharedSecret(sk_digest, pk, ct, k_rej);
  uint8_t mask = (uint8_t)(0u - (uint8_t)(ok ? 1 : 0));
  for (int k = 0; k < 32; k++) {
    shared_secret_out[k] = (uint8_t)((k_real[k] & mask) | (k_rej[k] & (uint8_t)~mask));
  }
  AksCryptoSecureZero(seed32, sizeof(seed32));
  AksCryptoSecureZero(k_real, sizeof(k_real));
  AksCryptoSecureZero(k_rej, sizeof(k_rej));
  AksCryptoSecureZero(sk_digest, sizeof(sk_digest));
  AksCryptoSecureZero(&re_ct, sizeof(re_ct));
  AksCryptoSecureZero(m, sizeof(m));
  AksCryptoSecureZero(&us, sizeof(us));
  AksCryptoSecureZero(&w, sizeof(w));
}

typedef struct {
  char username[64];
  uint8_t pk_id[32];
  int in_use;
} ZkUserRecord;

typedef struct {
  uint64_t ctx_id;
  AksAuthChallenge chal;
  PqKemSecretKey pq_sk;
  int spent;
  int in_use;
} ZkChallengeCtx;

#define ZK_INIT_USERS 256
#define ZK_MAX_CHALS 256
static ZkUserRecord *g_zk_users = NULL;
static int g_zk_users_cap = 0;
static ZkChallengeCtx g_zk_chals[ZK_MAX_CHALS];
static uint64_t g_zk_next_ctx = 1;

#ifdef _WIN32
static CRITICAL_SECTION g_zk_cs;
static volatile long g_zk_cs_init = 0;
static void ZkLock(void) {
  if (InterlockedCompareExchange(&g_zk_cs_init, 1, 0) == 0) {
    InitializeCriticalSection(&g_zk_cs);
    InterlockedExchange(&g_zk_cs_init, 2);
  }
  while (g_zk_cs_init != 2) {
  }
  EnterCriticalSection(&g_zk_cs);
}
static void ZkUnlock(void) { LeaveCriticalSection(&g_zk_cs); }
#else
static pthread_mutex_t g_zk_mtx = PTHREAD_MUTEX_INITIALIZER;
static void ZkLock(void) { pthread_mutex_lock(&g_zk_mtx); }
static void ZkUnlock(void) { pthread_mutex_unlock(&g_zk_mtx); }
#endif

static void BuildTranscript(const char *username, const char *origin,
                            const uint8_t challenge[32],
                            const PqKemCiphertext *ct,
                            const uint8_t key_confirm[32],
                            uint8_t out_hash[32]) {
  uint8_t ct_hash[32];
  Blake2b(ct, sizeof(*ct), ct_hash, 32);
  uint8_t buf[16 + 64 + 128 + 32 + 32 + 32];
  memset(buf, 0, sizeof(buf));
  memcpy(buf, "AKS-ZKPQ-AUTH1:", 15);
  snprintf((char *)(buf + 16), 64, "%s", username ? username : "");
  snprintf((char *)(buf + 80), 128, "%s", origin ? origin : "");
  memcpy(buf + 208, challenge, 32);
  memcpy(buf + 240, ct_hash, 32);
  memcpy(buf + 272, key_confirm, 32);
  Blake2b(buf, sizeof(buf), out_hash, 32);
}

static void ComputeKeyConfirm(const uint8_t shared_k[32], uint8_t out[32]) {
  uint8_t buf[16 + 32];
  memcpy(buf, "AKS-PQ-CONFIRM:", 15);
  buf[15] = 0x02;
  memcpy(buf + 16, shared_k, 32);
  Blake2b(buf, sizeof(buf), out, 32);
  AksCryptoSecureZero(buf, sizeof(buf));
}

int AksZkPqGenerateIdentity(uint8_t pk_id[32], uint8_t sk_id[64]) {
  if (!pk_id || !sk_id)
    return 0;
  return AksCryptoSignKeypair(pk_id, sk_id) == 0;
}

int AksZkPqRegisterUser(const char *username, const uint8_t pk_id[32]) {
  if (!username || !username[0] || !pk_id)
    return 0;
  ZkLock();
  if (!g_zk_users) {
    g_zk_users = (ZkUserRecord *)calloc(ZK_INIT_USERS, sizeof(ZkUserRecord));
    if (!g_zk_users) {
      ZkUnlock();
      return 0;
    }
    g_zk_users_cap = ZK_INIT_USERS;
  }
  int idx = -1;
  for (int i = 0; i < g_zk_users_cap; i++) {
    if (g_zk_users[i].in_use && strcmp(g_zk_users[i].username, username) == 0) {
      if (memcmp(g_zk_users[i].pk_id, pk_id, 32) != 0) {
        ZkUnlock();
        return 0;
      }
      idx = i;
      break;
    }
    if (!g_zk_users[i].in_use && idx < 0)
      idx = i;
  }
  if (idx < 0) {
    int new_cap = g_zk_users_cap * 2;
    ZkUserRecord *nb = (ZkUserRecord *)realloc(
        g_zk_users, (size_t)new_cap * sizeof(ZkUserRecord));
    if (!nb) {
      ZkUnlock();
      return 0;
    }
    memset(nb + g_zk_users_cap, 0,
           (size_t)(new_cap - g_zk_users_cap) * sizeof(ZkUserRecord));
    idx = g_zk_users_cap;
    g_zk_users = nb;
    g_zk_users_cap = new_cap;
  }
  snprintf(g_zk_users[idx].username, sizeof(g_zk_users[idx].username), "%s",
           username);
  memcpy(g_zk_users[idx].pk_id, pk_id, 32);
  g_zk_users[idx].in_use = 1;
  ZkUnlock();
  return 1;
}

int AksZkPqIssueChallenge(const char *origin, int64_t ttl_ms,
                          AksAuthChallenge *chal_out,
                          uint64_t *server_ctx_id_out) {
  if (!origin || !origin[0] || !chal_out || !server_ctx_id_out)
    return 0;
  AksAuthChallenge ch;
  memset(&ch, 0, sizeof(ch));
  snprintf(ch.origin, sizeof(ch.origin), "%s", origin);
  AksCryptoRandomBytes(ch.challenge, 32);
  ch.expiry_ms = AuthNowUnixMs() + (ttl_ms > 0 ? ttl_ms : 30000);
  PqKemSecretKey pq_sk;
  AksPqKemKeygen(&ch.pq_pk, &pq_sk);

  ZkLock();
  int slot = -1;
  for (int i = 0; i < ZK_MAX_CHALS; i++) {
    if (!g_zk_chals[i].in_use || g_zk_chals[i].spent) {
      slot = i;
      break;
    }
  }
  if (slot < 0)
    slot = (int)(g_zk_next_ctx % ZK_MAX_CHALS);
  uint64_t cid = g_zk_next_ctx++;
  g_zk_chals[slot].ctx_id = cid;
  g_zk_chals[slot].chal = ch;
  g_zk_chals[slot].pq_sk = pq_sk;
  g_zk_chals[slot].spent = 0;
  g_zk_chals[slot].in_use = 1;
  ZkUnlock();

  AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
  *chal_out = ch;
  *server_ctx_id_out = cid;
  return 1;
}

int AksZkPqCreateProof(const char *username, const uint8_t sk_id[64],
                       const AksAuthChallenge *chal, const char *actual_origin,
                       AksAuthProof *proof_out,
                       uint8_t client_session_key_out[32]) {
  if (!username || !sk_id || !chal || !actual_origin || !proof_out ||
      !client_session_key_out)
    return 0;
  memset(proof_out, 0, sizeof(*proof_out));
  snprintf(proof_out->username, sizeof(proof_out->username), "%s", username);
  snprintf(proof_out->origin, sizeof(proof_out->origin), "%s", actual_origin);
  memcpy(proof_out->challenge, chal->challenge, 32);

  AksPqKemEncaps(&chal->pq_pk, &proof_out->pq_ct, client_session_key_out);
  ComputeKeyConfirm(client_session_key_out, proof_out->key_confirm);

  uint8_t thash[32];
  BuildTranscript(proof_out->username, proof_out->origin, proof_out->challenge,
                  &proof_out->pq_ct, proof_out->key_confirm, thash);
  uint8_t sm[32 + 64];
  uint64_t smlen = 0;
  AksCryptoSign(sm, &smlen, thash, 32, sk_id);
  memcpy(proof_out->zk_proof, sm, 64);
  AksCryptoSecureZero(sm, sizeof(sm));
  return 1;
}

int AksZkPqVerifyProof(uint64_t server_ctx_id, const AksAuthProof *proof,
                       AksAuthVerifyReport *report_out) {
  AksAuthVerifyReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!proof || server_ctx_id == 0) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "invalid proof argument");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint8_t pk_id[32];
  int user_found = 0;
  AksAuthChallenge issued_chal;
  PqKemSecretKey pq_sk;
  int ctx_found = 0, already_spent = 0;

  ZkLock();
  for (int i = 0; i < g_zk_users_cap; i++) {
    if (g_zk_users && g_zk_users[i].in_use &&
        strcmp(g_zk_users[i].username, proof->username) == 0) {
      memcpy(pk_id, g_zk_users[i].pk_id, 32);
      user_found = 1;
      break;
    }
  }
  for (int i = 0; i < ZK_MAX_CHALS; i++) {
    if (g_zk_chals[i].in_use && g_zk_chals[i].ctx_id == server_ctx_id) {
      ctx_found = 1;
      already_spent = g_zk_chals[i].spent;
      if (!already_spent) {
        issued_chal = g_zk_chals[i].chal;
        pq_sk = g_zk_chals[i].pq_sk;
        g_zk_chals[i].spent = 1; /* single-use non-replayable */
        AksCryptoSecureZero(&g_zk_chals[i].pq_sk, sizeof(PqKemSecretKey));
      }
      break;
    }
  }
  ZkUnlock();

  if (!ctx_found || already_spent) {
    rep.replay_blocked = already_spent ? 1 : 0;
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             already_spent ? "challenge replay blocked"
                           : "unknown challenge context");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (!user_found) {
    AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "unregistered identity");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (AuthNowUnixMs() > issued_chal.expiry_ms) {
    AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "challenge expired");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (strcmp(issued_chal.origin, proof->origin) != 0 ||
      memcmp(issued_chal.challenge, proof->challenge, 32) != 0) {
    AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "origin or challenge mismatch (anti-phishing rejected)");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  rep.origin_bound = 1;

  uint8_t thash[32];
  BuildTranscript(proof->username, proof->origin, proof->challenge,
                  &proof->pq_ct, proof->key_confirm, thash);
  uint8_t sm[32 + 64], opened[32 + 64];
  uint64_t mlen = 0;
  memcpy(sm, proof->zk_proof, 64);
  memcpy(sm + 64, thash, 32);
  int sig_ok = (AksCryptoSignOpen(opened, &mlen, sm, sizeof(sm), pk_id) == 0 &&
                mlen == 32 && memcmp(opened, thash, 32) == 0);
  if (!sig_ok) {
    AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "zero-knowledge identity signature invalid");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint8_t server_k[32], exp_confirm[32];
  AksPqKemDecaps(&pq_sk, &issued_chal.pq_pk, &proof->pq_ct, server_k);
  AksCryptoSecureZero(&pq_sk, sizeof(pq_sk));
  ComputeKeyConfirm(server_k, exp_confirm);

  uint8_t diff = 0;
  for (int i = 0; i < 32; i++)
    diff |= (uint8_t)(exp_confirm[i] ^ proof->key_confirm[i]);
  if (diff != 0) {
    AksCryptoSecureZero(server_k, sizeof(server_k));
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "post-quantum RLWE key confirmation mismatch");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  static const char hx[] = "0123456789abcdef";
  for (int i = 0; i < 32; i++) {
    rep.session_key_hex[i * 2] = hx[(server_k[i] >> 4) & 0xF];
    rep.session_key_hex[i * 2 + 1] = hx[server_k[i] & 0xF];
  }
  rep.session_key_hex[64] = '\0';
  AksCryptoSecureZero(server_k, sizeof(server_k));
  rep.pq_session_matched = 1;
  rep.authenticated = 1;
  if (report_out)
    *report_out = rep;
  return 1;
}
