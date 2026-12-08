// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "fhe_compute.h"
#include "crypto_internal.h"
#include <string.h>

typedef struct {
    uint64_t lo;
    uint64_t hi;
} U128;

typedef struct {
    int neg;
    U128 mag;
} I128;

static U128 U128FromU64(uint64_t v) {
    U128 r = { v, 0 };
    return r;
}

static U128 U128Add(U128 a, U128 b) {
    U128 r;
    r.lo = a.lo + b.lo;
    r.hi = a.hi + b.hi + (r.lo < a.lo ? 1ULL : 0ULL);
    return r;
}

static U128 U128Sub(U128 a, U128 b) {
    U128 r;
    r.lo = a.lo - b.lo;
    r.hi = a.hi - b.hi - (a.lo < b.lo ? 1ULL : 0ULL);
    return r;
}

static int U128Cmp(U128 a, U128 b) {
    if (a.hi != b.hi) return a.hi > b.hi ? 1 : -1;
    if (a.lo != b.lo) return a.lo > b.lo ? 1 : -1;
    return 0;
}

static U128 U128Mul64(uint64_t a, uint64_t b) {
    uint64_t a0 = a & 0xFFFFFFFFULL, a1 = a >> 32;
    uint64_t b0 = b & 0xFFFFFFFFULL, b1 = b >> 32;
    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;

    uint64_t mid = (p00 >> 32) + (p01 & 0xFFFFFFFFULL) + (p10 & 0xFFFFFFFFULL);
    U128 r;
    r.lo = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    r.hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    return r;
}

static void U128DivMod64(U128 num, uint64_t den, U128 *quot_out, uint64_t *rem_out) {
    U128 q = {0, 0};
    uint64_t r = 0;
    for (int bit = 127; bit >= 0; bit--) {
        uint64_t b = (bit >= 64) ? ((num.hi >> (bit - 64)) & 1ULL) : ((num.lo >> bit) & 1ULL);
        uint64_t overflow = (r >> 63);
        r = (r << 1) | b;
        if (overflow || r >= den) {
            r -= den;
            if (bit >= 64) q.hi |= (1ULL << (bit - 64));
            else q.lo |= (1ULL << bit);
        }
    }
    if (quot_out) *quot_out = q;
    if (rem_out) *rem_out = r;
}

static I128 I128FromI64(int64_t v) {
    I128 r;
    if (v < 0) {
        r.neg = 1;
        r.mag = U128FromU64((uint64_t)(-(v + 1)) + 1ULL);
    } else {
        r.neg = 0;
        r.mag = U128FromU64((uint64_t)v);
    }
    return r;
}

static I128 I128Add(I128 a, I128 b) {
    if (a.neg == b.neg) {
        I128 r = { a.neg, U128Add(a.mag, b.mag) };
        if (r.mag.hi == 0 && r.mag.lo == 0) r.neg = 0;
        return r;
    }
    int c = U128Cmp(a.mag, b.mag);
    if (c == 0) return I128FromI64(0);
    if (c > 0) {
        I128 r = { a.neg, U128Sub(a.mag, b.mag) };
        return r;
    } else {
        I128 r = { b.neg, U128Sub(b.mag, a.mag) };
        return r;
    }
}

static uint64_t ModMulCrandall(uint64_t a, uint64_t b, uint64_t mod, int bits, uint64_t k_c);

static uint64_t ModReduceQ128(U128 p) {
    /* Exact 53-bit Crandall reduction for FHE_MOD_Q = 2^53 - 126975ULL */
    const uint64_t mask = (1ULL << 53) - 1ULL;
    for (int step = 0; step < 3 && (p.hi != 0 || p.lo >= FHE_MOD_Q); step++) {
        uint64_t lo = p.lo & mask;
        uint64_t hi = (p.lo >> 53) | (p.hi << 11);
        p = U128Add(U128FromU64(lo), U128Mul64(hi, 126975ULL));
    }
    uint64_t r = p.lo;
    while (r >= FHE_MOD_Q) r -= FHE_MOD_Q;
    return r;
}

static uint64_t ModMulQ(uint64_t a, uint64_t b) {
    if (a >= FHE_MOD_Q) a %= FHE_MOD_Q;
    if (b >= FHE_MOD_Q) b %= FHE_MOD_Q;
    return ModReduceQ128(U128Mul64(a, b));
}

static uint64_t ModAddQ(uint64_t a, uint64_t b) {
    uint64_t s = a + b;
    return (s >= FHE_MOD_Q) ? (s - FHE_MOD_Q) : s;
}

static uint64_t ModSubQ(uint64_t a, uint64_t b) {
    return (a >= b) ? (a - b) : (FHE_MOD_Q - (b - a));
}

static int64_t CenterLiftQ(uint64_t x) {
    x %= FHE_MOD_Q;
    if (x > FHE_MOD_Q / 2) return -(int64_t)(FHE_MOD_Q - x);
    return (int64_t)x;
}

static uint64_t SignedToModQ(int64_t v) {
    int64_t m = v % (int64_t)FHE_MOD_Q;
    if (m < 0) m += (int64_t)FHE_MOD_Q;
    return (uint64_t)m;
}

static void PolyRandomUniformQ(FhePoly *p) {
    /* Unbiased rejection sampling over [0, FHE_MOD_Q) */
    uint64_t batch[64];
    int idx = 0;
    while (idx < FHE_RING_N) {
        AksCryptoRandomBytes((uint8_t *)batch, sizeof(batch));
        for (int b = 0; b < 64 && idx < FHE_RING_N; b++) {
            uint64_t cand = batch[b] & 0x001FFFFFFFFFFFFFULL;
            if (cand < FHE_MOD_Q) {
                p->coeff[idx++] = cand;
            }
        }
    }
    AksCryptoSecureZero(batch, sizeof(batch));
}

static void PolyRandomTernary(FhePoly *p) {
    /* Unbiased ternary sampling over {-1, 0, 1} by rejecting byte == 255 */
    uint8_t batch[256];
    int idx = 0;
    while (idx < FHE_RING_N) {
        AksCryptoRandomBytes(batch, sizeof(batch));
        for (int b = 0; b < 256 && idx < FHE_RING_N; b++) {
            if (batch[b] < 255) {
                int8_t tr = (int8_t)((batch[b] % 3) - 1);
                p->coeff[idx++] = SignedToModQ((int64_t)tr);
            }
        }
    }
    AksCryptoSecureZero(batch, sizeof(batch));
}

static void PolyRandomError(FhePoly *p) {
    /* Centered binomial B_2 in [-2, 2] */
    uint8_t r[FHE_RING_N];
    AksCryptoRandomBytes(r, sizeof(r));
    for (int i = 0; i < FHE_RING_N; i++) {
        int a = ((r[i] >> 0) & 1) + ((r[i] >> 1) & 1);
        int b = ((r[i] >> 2) & 1) + ((r[i] >> 3) & 1);
        p->coeff[i] = SignedToModQ((int64_t)(a - b));
    }
    AksCryptoSecureZero(r, sizeof(r));
}

static void PolyAddQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    for (int i = 0; i < FHE_RING_N; i++) out->coeff[i] = ModAddQ(a->coeff[i], b->coeff[i]);
}

static void PolySubQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    for (int i = 0; i < FHE_RING_N; i++) out->coeff[i] = ModSubQ(a->coeff[i], b->coeff[i]);
}

static void PolyNegQ(const FhePoly *a, FhePoly *out) {
    for (int i = 0; i < FHE_RING_N; i++) out->coeff[i] = a->coeff[i] == 0 ? 0 : (FHE_MOD_Q - a->coeff[i]);
}

/* General O(N log N) negacyclic NTT for modulus mod = 2^bits - k_crandall */
static uint64_t ModMulCrandall(uint64_t a, uint64_t b, uint64_t mod, int bits, uint64_t k_c) {
    U128 p = U128Mul64(a, b);
    uint64_t mask = (1ULL << bits) - 1ULL;
    for (int step = 0; step < 3 && (p.hi != 0 || p.lo >= mod); step++) {
        uint64_t lo = p.lo & mask;
        uint64_t hi = (p.lo >> bits) | (p.hi << (64 - bits));
        p = U128Add(U128FromU64(lo), U128Mul64(hi, k_c));
    }
    uint64_t r = p.lo;
    while (r >= mod) r -= mod;
    return r;
}

static void NttNegacyclicGeneric(uint64_t *a, uint64_t mod, int bits, uint64_t k_c,
                                 uint64_t psi, uint64_t inv_psi, uint64_t inv_n, int inverse) {
    if (!inverse) {
        uint64_t w = 1;
        for (int i = 0; i < FHE_RING_N; i++) {
            a[i] = ModMulCrandall(a[i], w, mod, bits, k_c);
            w = ModMulCrandall(w, psi, mod, bits, k_c);
        }
    }
    for (int i = 1, j = 0; i < FHE_RING_N; i++) {
        int bit = FHE_RING_N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { uint64_t t = a[i]; a[i] = a[j]; a[j] = t; }
    }
    uint64_t base_root = inverse
        ? ModMulCrandall(inv_psi, inv_psi, mod, bits, k_c)
        : ModMulCrandall(psi, psi, mod, bits, k_c);
    for (int len = 2; len <= FHE_RING_N; len <<= 1) {
        uint64_t wlen = base_root;
        for (int step = FHE_RING_N; step > len; step >>= 1) {
            wlen = ModMulCrandall(wlen, wlen, mod, bits, k_c);
        }
        for (int i = 0; i < FHE_RING_N; i += len) {
            uint64_t w = 1;
            int half = len >> 1;
            for (int j = 0; j < half; j++) {
                uint64_t u = a[i + j];
                uint64_t v = ModMulCrandall(a[i + j + half], w, mod, bits, k_c);
                uint64_t s = u + v;
                if (s >= mod) s -= mod;
                uint64_t d = (u >= v) ? (u - v) : (mod - (v - u));
                a[i + j] = s;
                a[i + j + half] = d;
                w = ModMulCrandall(w, wlen, mod, bits, k_c);
            }
        }
    }
    if (inverse) {
        uint64_t w = inv_n;
        for (int i = 0; i < FHE_RING_N; i++) {
            a[i] = ModMulCrandall(a[i], w, mod, bits, k_c);
            w = ModMulCrandall(w, inv_psi, mod, bits, k_c);
        }
    }
}

/* Negacyclic convolution in Z_q[X]/(X^N + 1) via O(N log N) NTT */
static void PolyMulNegacyclicQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    static const uint64_t Q_PSI = 4156503839710694ULL;
    static const uint64_t Q_IPSI = 5951614007848886ULL;
    static const uint64_t Q_INVN = 8998403161591933ULL;
    uint64_t *ta = (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N);
    uint64_t *tb = (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N);
    if (!ta || !tb) { free(ta); free(tb); memset(out, 0, sizeof(*out)); return; }
    for (int i = 0; i < FHE_RING_N; i++) {
        ta[i] = a->coeff[i] % FHE_MOD_Q;
        tb[i] = b->coeff[i] % FHE_MOD_Q;
    }
    NttNegacyclicGeneric(ta, FHE_MOD_Q, 53, 126975ULL, Q_PSI, Q_IPSI, Q_INVN, 0);
    NttNegacyclicGeneric(tb, FHE_MOD_Q, 53, 126975ULL, Q_PSI, Q_IPSI, Q_INVN, 0);
    for (int i = 0; i < FHE_RING_N; i++) {
        ta[i] = ModMulQ(ta[i], tb[i]);
    }
    NttNegacyclicGeneric(ta, FHE_MOD_Q, 53, 126975ULL, Q_PSI, Q_IPSI, Q_INVN, 1);
    memcpy(out->coeff, ta, sizeof(uint64_t) * FHE_RING_N);
    free(ta);
    free(tb);
}

/* Exact centered integer negacyclic poly convolution via 3-prime 39-bit CRT NTT */
static void PolyMulCenteredScaleTQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    static const uint64_t primes[3] = { 549755809793ULL, 549755779073ULL, 549755754497ULL };
    static const uint64_t kc[3]     = { 4095ULL, 34815ULL, 59391ULL };
    static const uint64_t psis[3]   = { 101013714802ULL, 64221569879ULL, 67453096040ULL };
    static const uint64_t ipsis[3]  = { 468150752229ULL, 26444953535ULL, 196670830736ULL };
    static const uint64_t invns[3]  = { 549218938885ULL, 549218908195ULL, 549218883643ULL };
    static const uint64_t INV_P0_P1 = 476437112834ULL;
    static const uint64_t INV_P01_P2 = 493738085803ULL;
    static const U128 P01_CONST = { 0xffb40100087f6801ULL, 0x0000000000003fffULL };
    static const U128 HALF_P_CONST = { 0x8f3ffce6491f4000ULL, 0x000fffffd0006024ULL };
    static const U128 FULL_P_CONST = { 0x1e7ff9cc923e8001ULL, 0x001fffffa000c049ULL };

    uint64_t *res_crt[3] = {
        (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N),
        (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N),
        (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N)
    };
    uint64_t *tb = (uint64_t *)malloc(sizeof(uint64_t) * FHE_RING_N);
    if (!res_crt[0] || !res_crt[1] || !res_crt[2] || !tb) {
        free(res_crt[0]); free(res_crt[1]); free(res_crt[2]); free(tb);
        memset(out, 0, sizeof(*out));
        return;
    }

    for (int m = 0; m < 3; m++) {
        uint64_t p = primes[m];
        for (int i = 0; i < FHE_RING_N; i++) {
            int64_t ai = CenterLiftQ(a->coeff[i]);
            int64_t bi = CenterLiftQ(b->coeff[i]);
            int64_t am = ai % (int64_t)p; if (am < 0) am += (int64_t)p;
            int64_t bm = bi % (int64_t)p; if (bm < 0) bm += (int64_t)p;
            res_crt[m][i] = (uint64_t)am;
            tb[i] = (uint64_t)bm;
        }
        NttNegacyclicGeneric(res_crt[m], p, 39, kc[m], psis[m], ipsis[m], invns[m], 0);
        NttNegacyclicGeneric(tb, p, 39, kc[m], psis[m], ipsis[m], invns[m], 0);
        for (int i = 0; i < FHE_RING_N; i++) {
            res_crt[m][i] = ModMulCrandall(res_crt[m][i], tb[i], p, 39, kc[m]);
        }
        NttNegacyclicGeneric(res_crt[m], p, 39, kc[m], psis[m], ipsis[m], invns[m], 1);
    }
    free(tb);

    uint64_t half_q = FHE_MOD_Q / 2ULL;
    for (int i = 0; i < FHE_RING_N; i++) {
        uint64_t r0 = res_crt[0][i];
        uint64_t r1 = res_crt[1][i];
        uint64_t r2 = res_crt[2][i];

        /* Garner CRT reconstruction into [0, FULL_P) */
        uint64_t x0 = r0;
        uint64_t d1 = (r1 >= (x0 % primes[1])) ? (r1 - (x0 % primes[1])) : (primes[1] - ((x0 % primes[1]) - r1));
        uint64_t x1 = ModMulCrandall(d1, INV_P0_P1, primes[1], 39, kc[1]);
        uint64_t v01_p2 = (x0 + (x1 % primes[2]) * (primes[0] % primes[2])) % primes[2];
        uint64_t d2 = (r2 >= v01_p2) ? (r2 - v01_p2) : (primes[2] - (v01_p2 - r2));
        uint64_t x2 = ModMulCrandall(d2, INV_P01_P2, primes[2], 39, kc[2]);

        U128 x1p0 = U128Mul64(x1, primes[0]);
        U128 v01 = U128Add(U128FromU64(x0), x1p0);
        U128 x2p01 = U128Mul64(P01_CONST.lo, x2);
        x2p01.hi += P01_CONST.hi * x2;
        U128 full_v = U128Add(v01, x2p01);

        I128 v;
        if (U128Cmp(full_v, HALF_P_CONST) > 0) {
            v.neg = 1;
            v.mag = U128Sub(FULL_P_CONST, full_v);
        } else {
            v.neg = 0;
            v.mag = full_v;
        }
        if (v.mag.hi == 0 && v.mag.lo == 0) v.neg = 0;

        U128 mul_lo = U128Mul64(v.mag.lo, FHE_PLAIN_T);
        U128 mul_hi = U128Mul64(v.mag.hi, FHE_PLAIN_T);
        uint64_t w0 = mul_lo.lo + half_q;
        uint64_t c0 = (w0 < mul_lo.lo) ? 1ULL : 0ULL;
        uint64_t mid1 = mul_lo.hi + mul_hi.lo;
        uint64_t c1a = (mid1 < mul_lo.hi) ? 1ULL : 0ULL;
        uint64_t w1 = mid1 + c0;
        uint64_t c1b = (w1 < mid1) ? 1ULL : 0ULL;
        uint64_t w2 = mul_hi.hi + c1a + c1b;
        uint64_t w_words[3] = { w0, w1, w2 };
        uint64_t r = 0, qmod = 0;
        for (int bit = 191; bit >= 0; bit--) {
            uint64_t bw = (w_words[bit >> 6] >> (bit & 63)) & 1ULL;
            uint64_t ov = r >> 63;
            r = (r << 1) | bw;
            qmod = ModAddQ(qmod, qmod);
            if (ov || r >= FHE_MOD_Q) {
                r -= FHE_MOD_Q;
                qmod = ModAddQ(qmod, 1ULL);
            }
        }
        out->coeff[i] = v.neg ? (qmod == 0 ? 0 : FHE_MOD_Q - qmod) : qmod;
    }

    free(res_crt[0]);
    free(res_crt[1]);
    free(res_crt[2]);
}

void AksFheKeygen(FheSecretKey *sk_out, FheEvalKey *ek_out) {
    if (!sk_out || !ek_out) return;
    memset(sk_out, 0, sizeof(*sk_out));
    memset(ek_out, 0, sizeof(*ek_out));

    /* Sample ternary secret s in {-1, 0, 1} without modulo bias */
    PolyRandomTernary(&sk_out->s);

    /* pk = (-(a*s) + e, a) */
    FhePoly a, e, as, neg_as;
    PolyRandomUniformQ(&a);
    PolyRandomError(&e);
    PolyMulNegacyclicQ(&a, &sk_out->s, &as);
    PolyNegQ(&as, &neg_as);
    PolyAddQ(&neg_as, &e, &ek_out->pk0);
    ek_out->pk1 = a;

    /* Relinearization keys for s^2 under base B = 2^18 (3 limbs: 1, 2^18, 2^36) */
    FhePoly s2;
    PolyMulNegacyclicQ(&sk_out->s, &sk_out->s, &s2);
    const uint64_t B_scales[3] = { 1ULL, (1ULL << 18), (1ULL << 36) };
    for (int l = 0; l < 3; l++) {
        FhePoly ra, re, ras, neg_ras, scaled_s2;
        PolyRandomUniformQ(&ra);
        PolyRandomError(&re);
        PolyMulNegacyclicQ(&ra, &sk_out->s, &ras);
        PolyNegQ(&ras, &neg_ras);
        uint64_t scale = B_scales[l];
        for (int i = 0; i < FHE_RING_N; i++) scaled_s2.coeff[i] = ModMulQ(s2.coeff[i], scale);
        PolyAddQ(&neg_ras, &re, &ek_out->rlk0[l]);
        PolyAddQ(&ek_out->rlk0[l], &scaled_s2, &ek_out->rlk0[l]);
        ek_out->rlk1[l] = ra;
    }

    AksCryptoSecureZero(&e, sizeof(e));
    AksCryptoSecureZero(&s2, sizeof(s2));
}

void AksFheEncrypt(const FheEvalKey *ek, int64_t msg, FheCiphertext *ct_out) {
    if (!ek || !ct_out) return;
    int64_t mm = msg % (int64_t)FHE_PLAIN_T;
    if (mm < 0) mm += (int64_t)FHE_PLAIN_T;
    uint64_t delta = FHE_MOD_Q / FHE_PLAIN_T;

    FhePoly u, e1, e2, upk0, upk1;
    PolyRandomTernary(&u);
    PolyRandomError(&e1);
    PolyRandomError(&e2);

    PolyMulNegacyclicQ(&ek->pk0, &u, &upk0);
    PolyMulNegacyclicQ(&ek->pk1, &u, &upk1);
    PolyAddQ(&upk0, &e1, &ct_out->c0);
    ct_out->c0.coeff[0] = ModAddQ(ct_out->c0.coeff[0], ModMulQ((uint64_t)mm, delta));
    PolyAddQ(&upk1, &e2, &ct_out->c1);

    AksCryptoSecureZero(&u, sizeof(u));
    AksCryptoSecureZero(&e1, sizeof(e1));
    AksCryptoSecureZero(&e2, sizeof(e2));
}

int64_t AksFheDecrypt(const FheSecretKey *sk, const FheCiphertext *ct) {
    if (!sk || !ct) return 0;
    FhePoly c1s, dec;
    PolyMulNegacyclicQ(&ct->c1, &sk->s, &c1s);
    PolyAddQ(&ct->c0, &c1s, &dec);

    /* Compute round(t * (dec[0] mod q) / q) mod t */
    uint64_t v = dec.coeff[0] % FHE_MOD_Q;
    U128 prod = U128Add(U128Mul64(v, FHE_PLAIN_T), U128FromU64(FHE_MOD_Q / 2ULL));
    U128 quot = {0, 0};
    U128DivMod64(prod, FHE_MOD_Q, &quot, NULL);
    uint64_t res = quot.lo % FHE_PLAIN_T;
    if (res > FHE_PLAIN_T / 2ULL) return (int64_t)res - (int64_t)FHE_PLAIN_T;
    return (int64_t)res;
}

void AksFheAdd(const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out) {
    if (!a || !b || !out) return;
    PolyAddQ(&a->c0, &b->c0, &out->c0);
    PolyAddQ(&a->c1, &b->c1, &out->c1);
}

void AksFheSub(const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out) {
    if (!a || !b || !out) return;
    PolySubQ(&a->c0, &b->c0, &out->c0);
    PolySubQ(&a->c1, &b->c1, &out->c1);
}

void AksFheMulPlain(const FheCiphertext *a, int64_t scalar, FheCiphertext *out) {
    if (!a || !out) return;
    uint64_t sm = SignedToModQ(scalar);
    for (int i = 0; i < FHE_RING_N; i++) {
        out->c0.coeff[i] = ModMulQ(a->c0.coeff[i], sm);
        out->c1.coeff[i] = ModMulQ(a->c1.coeff[i], sm);
    }
}

void AksFheMul(const FheEvalKey *ek, const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out) {
    if (!ek || !a || !b || !out) return;
    FhePoly d0, d1, d2, a0b1, a1b0;
    PolyMulCenteredScaleTQ(&a->c0, &b->c0, &d0);
    PolyMulCenteredScaleTQ(&a->c0, &b->c1, &a0b1);
    PolyMulCenteredScaleTQ(&a->c1, &b->c0, &a1b0);
    PolyAddQ(&a0b1, &a1b0, &d1);
    PolyMulCenteredScaleTQ(&a->c1, &b->c1, &d2);

    /* Base-2^18 balanced gadget decomposition of d2 across 3 limbs */
    FhePoly d2_limb[3];
    const int64_t B = (1LL << 18);
    for (int i = 0; i < FHE_RING_N; i++) {
        int64_t v = CenterLiftQ(d2.coeff[i]);
        int64_t l0 = v % B;
        if (l0 > B / 2) l0 -= B;
        else if (l0 < -B / 2) l0 += B;
        int64_t v1 = (v - l0) / B;
        int64_t l1 = v1 % B;
        if (l1 > B / 2) l1 -= B;
        else if (l1 < -B / 2) l1 += B;
        int64_t l2 = (v1 - l1) / B;
        d2_limb[0].coeff[i] = SignedToModQ(l0);
        d2_limb[1].coeff[i] = SignedToModQ(l1);
        d2_limb[2].coeff[i] = SignedToModQ(l2);
    }

    FhePoly out0 = d0, out1 = d1;
    for (int l = 0; l < 3; l++) {
        FhePoly t0, t1;
        PolyMulNegacyclicQ(&d2_limb[l], &ek->rlk0[l], &t0);
        PolyMulNegacyclicQ(&d2_limb[l], &ek->rlk1[l], &t1);
        PolyAddQ(&out0, &t0, &out0);
        PolyAddQ(&out1, &t1, &out1);
    }
    out->c0 = out0;
    out->c1 = out1;
}

void AksFheDotProduct(const FheEvalKey *ek, const FheCiphertext *a, const FheCiphertext *b,
                      int count, FheCiphertext *out) {
    if (!ek || !a || !b || !out || count <= 0) return;
    FheCiphertext acc;
    AksFheMul(ek, &a[0], &b[0], &acc);
    for (int i = 1; i < count; i++) {
        FheCiphertext prod;
        AksFheMul(ek, &a[i], &b[i], &prod);
        AksFheAdd(&acc, &prod, &acc);
    }
    *out = acc;
}
