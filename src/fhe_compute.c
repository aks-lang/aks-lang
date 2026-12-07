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

static uint64_t ModMulQ(uint64_t a, uint64_t b) {
    uint64_t rem = 0;
    U128DivMod64(U128Mul64(a % FHE_MOD_Q, b % FHE_MOD_Q), FHE_MOD_Q, NULL, &rem);
    return rem;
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
    uint64_t raw[FHE_RING_N];
    AksCryptoRandomBytes((uint8_t *)raw, sizeof(raw));
    for (int i = 0; i < FHE_RING_N; i++) {
        p->coeff[i] = raw[i] % FHE_MOD_Q;
    }
    AksCryptoSecureZero(raw, sizeof(raw));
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

/* Negacyclic convolution in Z_q[X]/(X^N + 1) */
static void PolyMulNegacyclicQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    FhePoly res;
    memset(&res, 0, sizeof(res));
    for (int i = 0; i < FHE_RING_N; i++) {
        if (a->coeff[i] == 0) continue;
        for (int j = 0; j < FHE_RING_N; j++) {
            if (b->coeff[j] == 0) continue;
            uint64_t prod = ModMulQ(a->coeff[i], b->coeff[j]);
            int idx = i + j;
            if (idx < FHE_RING_N) {
                res.coeff[idx] = ModAddQ(res.coeff[idx], prod);
            } else {
                res.coeff[idx - FHE_RING_N] = ModSubQ(res.coeff[idx - FHE_RING_N], prod);
            }
        }
    }
    *out = res;
}

/* Exact centered integer negacyclic poly convolution scaled by round(t * coeff / q) mod q */
static void PolyMulCenteredScaleTQ(const FhePoly *a, const FhePoly *b, FhePoly *out) {
    I128 acc[FHE_RING_N];
    for (int i = 0; i < FHE_RING_N; i++) acc[i] = I128FromI64(0);

    for (int i = 0; i < FHE_RING_N; i++) {
        int64_t ai = CenterLiftQ(a->coeff[i]);
        if (ai == 0) continue;
        int an = ai < 0;
        uint64_t am = (uint64_t)(an ? -ai : ai);
        for (int j = 0; j < FHE_RING_N; j++) {
            int64_t bj = CenterLiftQ(b->coeff[j]);
            if (bj == 0) continue;
            int bn = bj < 0;
            uint64_t bm = (uint64_t)(bn ? -bj : bj);
            U128 pm = U128Mul64(am, bm);
            int pneg = an ^ bn;
            int idx = i + j;
            if (idx >= FHE_RING_N) {
                idx -= FHE_RING_N;
                pneg ^= 1;
            }
            I128 term = { (pm.hi == 0 && pm.lo == 0) ? 0 : pneg, pm };
            acc[idx] = I128Add(acc[idx], term);
        }
    }

    uint64_t half_q = FHE_MOD_Q / 2ULL;
    for (int i = 0; i < FHE_RING_N; i++) {
        /* Compute round(t * acc[i] / q) where acc[i] is bounded by 64 * 2^94 < 2^100 */
        I128 v = acc[i];
        /* Multiply mag (<= 2^100) by t (17-bit) -> fits cleanly inside U128 (<= 2^117) */
        U128 mul_lo = U128Mul64(v.mag.lo, FHE_PLAIN_T);
        U128 mul_hi = U128Mul64(v.mag.hi, FHE_PLAIN_T);
        U128 prod = mul_lo;
        prod.hi += mul_hi.lo; /* mul_hi.hi is 0 since v.mag.hi < 2^36 and t < 2^17 */
        prod = U128Add(prod, U128FromU64(half_q));
        U128 quot = {0, 0};
        U128DivMod64(prod, FHE_MOD_Q, &quot, NULL);
        uint64_t qmod = 0;
        U128DivMod64(quot, FHE_MOD_Q, NULL, &qmod);
        out->coeff[i] = v.neg ? (qmod == 0 ? 0 : FHE_MOD_Q - qmod) : qmod;
    }
}

void AksFheKeygen(FheSecretKey *sk_out, FheEvalKey *ek_out) {
    if (!sk_out || !ek_out) return;
    memset(sk_out, 0, sizeof(*sk_out));
    memset(ek_out, 0, sizeof(*ek_out));

    /* Sample ternary secret s in {-1, 0, 1} */
    uint8_t sb[FHE_RING_N];
    AksCryptoRandomBytes(sb, sizeof(sb));
    for (int i = 0; i < FHE_RING_N; i++) {
        int8_t tr = (int8_t)((sb[i] % 3) - 1);
        sk_out->s.coeff[i] = SignedToModQ((int64_t)tr);
    }
    AksCryptoSecureZero(sb, sizeof(sb));

    /* pk = (-(a*s) + e, a) */
    FhePoly a, e, as, neg_as;
    PolyRandomUniformQ(&a);
    PolyRandomError(&e);
    PolyMulNegacyclicQ(&a, &sk_out->s, &as);
    PolyNegQ(&as, &neg_as);
    PolyAddQ(&neg_as, &e, &ek_out->pk0);
    ek_out->pk1 = a;

    /* Relinearization keys for s^2 under base B = 2^24 (2 limbs: B^0=1, B^1=2^24) */
    FhePoly s2;
    PolyMulNegacyclicQ(&sk_out->s, &sk_out->s, &s2);
    const uint64_t B1 = (1ULL << 24);
    for (int l = 0; l < 2; l++) {
        FhePoly ra, re, ras, neg_ras, scaled_s2;
        PolyRandomUniformQ(&ra);
        PolyRandomError(&re);
        PolyMulNegacyclicQ(&ra, &sk_out->s, &ras);
        PolyNegQ(&ras, &neg_ras);
        uint64_t scale = (l == 0) ? 1ULL : B1;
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
    uint8_t ub[FHE_RING_N];
    AksCryptoRandomBytes(ub, sizeof(ub));
    for (int i = 0; i < FHE_RING_N; i++) u.coeff[i] = SignedToModQ((int64_t)((ub[i] % 3) - 1));
    AksCryptoSecureZero(ub, sizeof(ub));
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

    /* Base-2^24 balanced gadget decomposition of d2 */
    FhePoly d2_limb[2];
    const int64_t B = (1LL << 24);
    for (int i = 0; i < FHE_RING_N; i++) {
        int64_t v = CenterLiftQ(d2.coeff[i]);
        int64_t l0 = v % B;
        if (l0 > B / 2) l0 -= B;
        else if (l0 < -B / 2) l0 += B;
        int64_t l1 = (v - l0) / B;
        d2_limb[0].coeff[i] = SignedToModQ(l0);
        d2_limb[1].coeff[i] = SignedToModQ(l1);
    }

    FhePoly out0 = d0, out1 = d1;
    for (int l = 0; l < 2; l++) {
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
