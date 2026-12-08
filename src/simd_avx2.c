// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* Isolated AVX2/FMA/SSE4.2 translation unit: compiled with target ISA flags on x86/x86-64.
 * Entrypoints here MUST only be invoked when AksCpuHasAvx2() / AksCpuHasSse42() is true. */
#include "simd_dispatch.h"
#include "aks_plat.h"
#include <math.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)

#include <immintrin.h>
#if !defined(_MSC_VER)
#include <nmmintrin.h>
#endif

static inline unsigned long AvxCtz32(uint32_t mask) {
#if defined(_MSC_VER)
    unsigned long idx = 0;
    _BitScanForward(&idx, (unsigned long)mask);
    return idx;
#else
    return (unsigned long)__builtin_ctz(mask);
#endif
}

static inline int64_t AvxPopcnt32(uint32_t mask) {
#if defined(_MSC_VER)
    return (int64_t)__popcnt((unsigned int)mask);
#else
    return (int64_t)__builtin_popcount((unsigned int)mask);
#endif
}

int64_t AksAvx2FindByte(const uint8_t *buf, size_t len, uint8_t target) {
    size_t idx = 0;
    __m256i tvec = _mm256_set1_epi8((char)target);
    for (; idx + 32 <= len; idx += 32) {
        __m256i chunk = _mm256_loadu_si256((const __m256i *)(buf + idx));
        int mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tvec));
        if (mask != 0) return (int64_t)(idx + AvxCtz32((uint32_t)mask));
    }
    for (; idx < len; idx++) {
        if (buf[idx] == target) return (int64_t)idx;
    }
    return -1;
}

int64_t AksAvx2CountByte(const uint8_t *buf, size_t len, uint8_t target) {
    size_t idx = 0;
    int64_t count = 0;
    __m256i tvec = _mm256_set1_epi8((char)target);
    for (; idx + 32 <= len; idx += 32) {
        __m256i chunk = _mm256_loadu_si256((const __m256i *)(buf + idx));
        int mask = _mm256_movemask_epi8(_mm256_cmpeq_epi8(chunk, tvec));
        count += AvxPopcnt32((uint32_t)mask);
    }
    for (; idx < len; idx++) {
        if (buf[idx] == target) count++;
    }
    return count;
}

int64_t AksAvx2FindSubstr(const char *haystack, size_t hlen, const char *needle, size_t nlen) {
    if (hlen < nlen || nlen == 0) return -1;
    size_t limit = hlen - nlen;
    __m256i first_vec = _mm256_set1_epi8(needle[0]);
    size_t i = 0;
    for (; i + 32 <= limit + 1; i += 32) {
        __m256i block = _mm256_loadu_si256((const __m256i *)(haystack + i));
        uint32_t mask = (uint32_t)_mm256_movemask_epi8(_mm256_cmpeq_epi8(block, first_vec));
        while (mask != 0) {
            unsigned long pos = AvxCtz32(mask);
            if (i + pos <= limit && memcmp(haystack + i + pos, needle, nlen) == 0) {
                return (int64_t)(i + pos);
            }
            mask &= mask - 1u;
        }
    }
    for (size_t j = i; j <= limit; j++) {
        if (haystack[j] == needle[0] && memcmp(haystack + j, needle, nlen) == 0) return (int64_t)j;
    }
    return -1;
}

void AksAvx2Vec4dOp(const double a[4], const double b[4], double out[4], int op) {
    __m256d va = _mm256_loadu_pd(a), vb = _mm256_loadu_pd(b), vc;
    if (op == 0) vc = _mm256_add_pd(va, vb);
    else if (op == 1) vc = _mm256_sub_pd(va, vb);
    else if (op == 2) vc = _mm256_mul_pd(va, vb);
    else vc = _mm256_div_pd(va, vb);
    _mm256_storeu_pd(out, vc);
}

void AksAvx2Vec4dSqrt(const double a[4], double out[4]) {
    _mm256_storeu_pd(out, _mm256_sqrt_pd(_mm256_loadu_pd(a)));
}

void AksAvx2Vec16sOp(const int16_t a[16], const int16_t b[16], int16_t out[16], int op) {
    __m256i va = _mm256_loadu_si256((const __m256i *)a);
    __m256i vb = _mm256_loadu_si256((const __m256i *)b);
    __m256i vc = va;
    switch (op) {
    case 0: vc = _mm256_add_epi16(va, vb); break;
    case 1: vc = _mm256_sub_epi16(va, vb); break;
    case 2: vc = _mm256_mullo_epi16(va, vb); break;
    case 3: vc = _mm256_adds_epi16(va, vb); break;
    default: vc = _mm256_subs_epi16(va, vb); break;
    }
    _mm256_storeu_si256((__m256i *)out, vc);
}

void AksAvx2Vec32u8Op(const uint8_t a[32], const uint8_t b[32], uint8_t out[32], int op) {
    __m256i va = _mm256_loadu_si256((const __m256i *)a);
    __m256i vb = _mm256_loadu_si256((const __m256i *)b);
    __m256i vc = va;
    switch (op) {
    case 0: vc = _mm256_adds_epu8(va, vb); break;
    case 1: vc = _mm256_subs_epu8(va, vb); break;
    case 2: vc = _mm256_avg_epu8(va, vb); break;
    case 3: vc = _mm256_min_epu8(va, vb); break;
    default: vc = _mm256_max_epu8(va, vb); break;
    }
    _mm256_storeu_si256((__m256i *)out, vc);
}

void AksAvx2Vec8iOp(const int32_t a[8], const int32_t b[8], int32_t out[8], int op) {
    __m256i va = _mm256_loadu_si256((const __m256i *)a);
    __m256i vb = _mm256_loadu_si256((const __m256i *)b);
    __m256i vc = va;
    switch (op) {
    case 0: vc = _mm256_add_epi32(va, vb); break;
    case 1: vc = _mm256_sub_epi32(va, vb); break;
    case 2: vc = _mm256_mullo_epi32(va, vb); break;
    case 3: vc = _mm256_and_si256(va, vb); break;
    case 4: vc = _mm256_or_si256(va, vb); break;
    default: vc = _mm256_xor_si256(va, vb); break;
    }
    _mm256_storeu_si256((__m256i *)out, vc);
}

void AksAvx2Vec8fBinary(const float a[8], const float b[8], float out[8], int op) {
    __m256 va = _mm256_loadu_ps(a), vb = _mm256_loadu_ps(b), vr;
    if (op == 0) vr = _mm256_add_ps(va, vb);
    else if (op == 1) vr = _mm256_mul_ps(va, vb);
    else if (op == 2) vr = _mm256_min_ps(va, vb);
    else vr = _mm256_max_ps(va, vb);
    _mm256_storeu_ps(out, vr);
}

void AksAvx2Vec8fUnary(const float a[8], float out[8], int op) {
    __m256 va = _mm256_loadu_ps(a);
    __m256 vr = (op == 0) ? _mm256_sqrt_ps(va) : _mm256_rsqrt_ps(va);
    _mm256_storeu_ps(out, vr);
}

void AksAvx2Vec8fFmadd(const float a[8], const float b[8], const float c[8], float out[8]) {
    __m256 va = _mm256_loadu_ps(a), vb = _mm256_loadu_ps(b), vc = _mm256_loadu_ps(c);
#if defined(_M_X64) || defined(__FMA__)
    __m256 vr = AksCpuHasFma() ? _mm256_fmadd_ps(va, vb, vc) : _mm256_add_ps(_mm256_mul_ps(va, vb), vc);
#else
    __m256 vr = _mm256_add_ps(_mm256_mul_ps(va, vb), vc);
#endif
    _mm256_storeu_ps(out, vr);
}

float AksAvx2Vec8fSum(const float a[8]) {
    __m256 y = _mm256_loadu_ps(a);
    __m128 lo = _mm256_castps256_ps128(y);
    __m128 hi = _mm256_extractf128_ps(y, 1);
    __m128 s = _mm_add_ps(lo, hi);
    s = _mm_hadd_ps(s, s);
    s = _mm_hadd_ps(s, s);
    return _mm_cvtss_f32(s);
}

float AksAvx2Vec8fDot(const float a[8], const float b[8]) {
    __m256 prod = _mm256_mul_ps(_mm256_loadu_ps(a), _mm256_loadu_ps(b));
    __m128 lo = _mm256_castps256_ps128(prod);
    __m128 hi = _mm256_extractf128_ps(prod, 1);
    __m128 s = _mm_add_ps(lo, hi);
    s = _mm_hadd_ps(s, s);
    s = _mm_hadd_ps(s, s);
    return _mm_cvtss_f32(s);
}

void AksAvx2Broadcast8f(float v, float out[8]) {
    _mm256_storeu_ps(out, _mm256_set1_ps(v));
}

void AksAvx2CvtI32ToF32_8(const int32_t a[8], float out[8]) {
    __m256i cvi = _mm256_loadu_si256((const __m256i *)a);
    _mm256_storeu_ps(out, _mm256_cvtepi32_ps(cvi));
}

void AksAvx2Vec4qOp(const int64_t a[4], const int64_t b[4], int64_t out[4], int op) {
    __m256i va = _mm256_loadu_si256((const __m256i *)a);
    __m256i vb = _mm256_loadu_si256((const __m256i *)b);
    __m256i vr;
    if (op == 0) vr = _mm256_add_epi64(va, vb);
    else if (op == 1) vr = _mm256_sub_epi64(va, vb);
    else if (op == 2) vr = _mm256_and_si256(va, vb);
    else if (op == 3) vr = _mm256_or_si256(va, vb);
    else vr = _mm256_xor_si256(va, vb);
    _mm256_storeu_si256((__m256i *)out, vr);
}

void AksAvx2BulkF64Op(const double *a, const double *b, double *out, int n, int op) {
    int i = 0;
    int avxlimit = (n / 4) * 4;
    for (; i < avxlimit; i += 4) {
        __m256d va = _mm256_loadu_pd(&a[i]);
        __m256d vb = _mm256_loadu_pd(&b[i]);
        __m256d vc;
        if (op == 1) vc = _mm256_mul_pd(va, vb);
        else if (op == 2) vc = _mm256_sub_pd(va, vb);
        else if (op == 3) vc = _mm256_div_pd(va, vb);
        else vc = _mm256_add_pd(va, vb);
        _mm256_storeu_pd(&out[i], vc);
    }
    for (; i < n; i++) {
        if (op == 1) out[i] = a[i] * b[i];
        else if (op == 2) out[i] = a[i] - b[i];
        else if (op == 3) out[i] = (b[i] == 0.0) ? 0.0 : (a[i] / b[i]);
        else out[i] = a[i] + b[i];
    }
}

double AksAvx2SumF64Values(const AKSValue *items, int count) {
    double accum = 0.0;
    int i = 0;
    if (count >= 8 && ValIsFloat(items[0])) {
        const double *p = (const double *)items;
        __m256d acc0 = _mm256_setzero_pd(), acc1 = _mm256_setzero_pd();
        for (; i + 7 < count; i += 8) {
            acc0 = _mm256_add_pd(acc0, _mm256_loadu_pd(&p[i]));
            acc1 = _mm256_add_pd(acc1, _mm256_loadu_pd(&p[i + 4]));
        }
        acc0 = _mm256_add_pd(acc0, acc1);
        double lanes[4];
        _mm256_storeu_pd(lanes, acc0);
        accum += lanes[0] + lanes[1] + lanes[2] + lanes[3];
        for (; i < count; i++) accum += p[i];
        return accum;
    }
    __m256d acc0 = _mm256_setzero_pd(), acc1 = _mm256_setzero_pd();
    for (; i + 7 < count; i += 8) {
        double d0[4], d1[4];
        for (int k = 0; k < 4; k++) {
            AKSValue v = items[i + k];
            d0[k] = (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
            v = items[i + 4 + k];
            d1[k] = (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
        }
        acc0 = _mm256_add_pd(acc0, _mm256_loadu_pd(d0));
        acc1 = _mm256_add_pd(acc1, _mm256_loadu_pd(d1));
    }
    acc0 = _mm256_add_pd(acc0, acc1);
    double lanes[4];
    _mm256_storeu_pd(lanes, acc0);
    accum += lanes[0] + lanes[1] + lanes[2] + lanes[3];
    for (; i < count; i++) {
        AKSValue v = items[i];
        accum += (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
    }
    return accum;
}

double AksAvx2DotF64Values(const AKSValue *a_items, const AKSValue *b_items, int n) {
    double total = 0.0;
    int i = 0;
    int use_fma = AksCpuHasFma();
    if (n >= 8 && ValIsFloat(a_items[0]) && ValIsFloat(b_items[0])) {
        const double *pA = (const double *)a_items;
        const double *pB = (const double *)b_items;
        __m256d acc0 = _mm256_setzero_pd(), acc1 = _mm256_setzero_pd();
        for (; i + 7 < n; i += 8) {
            __m256d va0 = _mm256_loadu_pd(&pA[i]), vb0 = _mm256_loadu_pd(&pB[i]);
            __m256d va1 = _mm256_loadu_pd(&pA[i + 4]), vb1 = _mm256_loadu_pd(&pB[i + 4]);
            if (use_fma) {
                acc0 = _mm256_fmadd_pd(va0, vb0, acc0);
                acc1 = _mm256_fmadd_pd(va1, vb1, acc1);
            } else {
                acc0 = _mm256_add_pd(_mm256_mul_pd(va0, vb0), acc0);
                acc1 = _mm256_add_pd(_mm256_mul_pd(va1, vb1), acc1);
            }
        }
        acc0 = _mm256_add_pd(acc0, acc1);
        double lanes[4];
        _mm256_storeu_pd(lanes, acc0);
        total = lanes[0] + lanes[1] + lanes[2] + lanes[3];
        for (; i < n; i++) total += pA[i] * pB[i];
        return total;
    }
    __m256d acc0 = _mm256_setzero_pd(), acc1 = _mm256_setzero_pd();
    for (; i + 7 < n; i += 8) {
        double d0[4], d1[4], e0[4], e1[4];
        for (int k = 0; k < 4; k++) {
            AKSValue vA = a_items[i + k], vB = b_items[i + k];
            d0[k] = (ValKind(vA) == VALFLOAT) ? ValToFloat(vA) : (double)ValToInt(vA);
            e0[k] = (ValKind(vB) == VALFLOAT) ? ValToFloat(vB) : (double)ValToInt(vB);
            vA = a_items[i + 4 + k]; vB = b_items[i + 4 + k];
            d1[k] = (ValKind(vA) == VALFLOAT) ? ValToFloat(vA) : (double)ValToInt(vA);
            e1[k] = (ValKind(vB) == VALFLOAT) ? ValToFloat(vB) : (double)ValToInt(vB);
        }
        acc0 = _mm256_add_pd(_mm256_mul_pd(_mm256_loadu_pd(d0), _mm256_loadu_pd(e0)), acc0);
        acc1 = _mm256_add_pd(_mm256_mul_pd(_mm256_loadu_pd(d1), _mm256_loadu_pd(e1)), acc1);
    }
    acc0 = _mm256_add_pd(acc0, acc1);
    double lanes[4];
    _mm256_storeu_pd(lanes, acc0);
    total += lanes[0] + lanes[1] + lanes[2] + lanes[3];
    for (; i < n; i++) {
        AKSValue va = a_items[i], vb = b_items[i];
        double a = (ValKind(va) == VALFLOAT) ? ValToFloat(va) : (double)ValToInt(va);
        double b = (ValKind(vb) == VALFLOAT) ? ValToFloat(vb) : (double)ValToInt(vb);
        total += a * b;
    }
    return total;
}

void AksAvx2OpArraysValues(const AKSValue *a1, const AKSValue *a2, AKSValue *res, int count, int op) {
    int i = 0;
    for (; i <= count - 4; i += 4) {
        double t1[4], t2[4], tr[4];
        for (int j = 0; j < 4; j++) {
            t1[j] = ValToFloat(a1[i + j]);
            t2[j] = ValToFloat(a2[i + j]);
        }
        __m256d v1 = _mm256_loadu_pd(t1), v2 = _mm256_loadu_pd(t2), vr;
        if (op == 0) vr = _mm256_add_pd(v1, v2);
        else if (op == 1) vr = _mm256_sub_pd(v1, v2);
        else if (op == 2) vr = _mm256_mul_pd(v1, v2);
        else vr = _mm256_div_pd(v1, v2);
        _mm256_storeu_pd(tr, vr);
        for (int j = 0; j < 4; j++) res[i + j] = ValFloat(tr[j]);
    }
    for (; i < count; i++) {
        double d1 = ValToFloat(a1[i]), d2 = ValToFloat(a2[i]);
        double r = (op == 0) ? (d1 + d2) : (op == 1) ? (d1 - d2) : (op == 2) ? (d1 * d2) : ((d2 == 0.0) ? 0.0 : d1 / d2);
        res[i] = ValFloat(r);
    }
}

void AksAvx2FmaArraysValues(const AKSValue *a1, const AKSValue *a2, const AKSValue *a3, AKSValue *res, int count) {
    int i = 0;
    int use_fma = AksCpuHasFma();
    for (; i <= count - 4; i += 4) {
        double t1[4], t2[4], t3[4], tr[4];
        for (int j = 0; j < 4; j++) {
            t1[j] = ValToFloat(a1[i + j]);
            t2[j] = ValToFloat(a2[i + j]);
            t3[j] = ValToFloat(a3[i + j]);
        }
        __m256d v1 = _mm256_loadu_pd(t1), v2 = _mm256_loadu_pd(t2), v3 = _mm256_loadu_pd(t3);
        __m256d vr = use_fma ? _mm256_fmadd_pd(v1, v2, v3) : _mm256_add_pd(_mm256_mul_pd(v1, v2), v3);
        _mm256_storeu_pd(tr, vr);
        for (int j = 0; j < 4; j++) res[i + j] = ValFloat(tr[j]);
    }
    for (; i < count; i++) {
        res[i] = ValFloat(ValToFloat(a1[i]) * ValToFloat(a2[i]) + ValToFloat(a3[i]));
    }
}

void AksAvx2MatMulDense(int r1, int c1, const double *d1, int c2, const double *d2, double *res) {
    int use_fma = AksCpuHasFma();
    for (int i = 0; i < r1; i++) {
        for (int k = 0; k < c1; k++) {
            double val1 = d1[i * c1 + k];
            int j = 0;
            __m256d v_val1 = _mm256_set1_pd(val1);
            for (; j <= c2 - 4; j += 4) {
                __m256d v_d2 = _mm256_loadu_pd(&d2[k * c2 + j]);
                __m256d v_res = _mm256_loadu_pd(&res[i * c2 + j]);
                v_res = use_fma ? _mm256_fmadd_pd(v_val1, v_d2, v_res)
                                : _mm256_add_pd(_mm256_mul_pd(v_val1, v_d2), v_res);
                _mm256_storeu_pd(&res[i * c2 + j], v_res);
            }
            for (; j < c2; j++) res[i * c2 + j] += val1 * d2[k * c2 + j];
        }
    }
}

void AksAvx2MatMulBTDense(int rowsA, int colsA, int rowsB, int colsB,
                          const double *denseA, const double *denseBT, AKSArray **c_rows) {
    int i = 0;
    int use_fma = AksCpuHasFma();
    for (; i + 1 < rowsA; i += 2) {
        AKSArray *row0 = c_rows[i];
        AKSArray *row1 = c_rows[i + 1];
        const double *a_row0 = &denseA[i * colsA];
        const double *a_row1 = &denseA[(i + 1) * colsA];
        int j = 0;
        for (; j + 3 < colsB; j += 4) {
            const double *b_col0 = &denseBT[j * rowsB];
            const double *b_col1 = &denseBT[(j + 1) * rowsB];
            const double *b_col2 = &denseBT[(j + 2) * rowsB];
            const double *b_col3 = &denseBT[(j + 3) * rowsB];
            __m256d acc00 = _mm256_setzero_pd(), acc01 = _mm256_setzero_pd();
            __m256d acc02 = _mm256_setzero_pd(), acc03 = _mm256_setzero_pd();
            __m256d acc10 = _mm256_setzero_pd(), acc11 = _mm256_setzero_pd();
            __m256d acc12 = _mm256_setzero_pd(), acc13 = _mm256_setzero_pd();
            int k = 0;
            for (; k + 3 < colsA; k += 4) {
                __m256d va0 = _mm256_loadu_pd(&a_row0[k]), va1 = _mm256_loadu_pd(&a_row1[k]);
                __m256d vb0 = _mm256_loadu_pd(&b_col0[k]), vb1 = _mm256_loadu_pd(&b_col1[k]);
                __m256d vb2 = _mm256_loadu_pd(&b_col2[k]), vb3 = _mm256_loadu_pd(&b_col3[k]);
                if (use_fma) {
                    acc00 = _mm256_fmadd_pd(va0, vb0, acc00); acc10 = _mm256_fmadd_pd(va1, vb0, acc10);
                    acc01 = _mm256_fmadd_pd(va0, vb1, acc01); acc11 = _mm256_fmadd_pd(va1, vb1, acc11);
                    acc02 = _mm256_fmadd_pd(va0, vb2, acc02); acc12 = _mm256_fmadd_pd(va1, vb2, acc12);
                    acc03 = _mm256_fmadd_pd(va0, vb3, acc03); acc13 = _mm256_fmadd_pd(va1, vb3, acc13);
                } else {
                    acc00 = _mm256_add_pd(_mm256_mul_pd(va0, vb0), acc00); acc10 = _mm256_add_pd(_mm256_mul_pd(va1, vb0), acc10);
                    acc01 = _mm256_add_pd(_mm256_mul_pd(va0, vb1), acc01); acc11 = _mm256_add_pd(_mm256_mul_pd(va1, vb1), acc11);
                    acc02 = _mm256_add_pd(_mm256_mul_pd(va0, vb2), acc02); acc12 = _mm256_add_pd(_mm256_mul_pd(va1, vb2), acc12);
                    acc03 = _mm256_add_pd(_mm256_mul_pd(va0, vb3), acc03); acc13 = _mm256_add_pd(_mm256_mul_pd(va1, vb3), acc13);
                }
            }
            __m256d r00_01 = _mm256_hadd_pd(acc00, acc01), r02_03 = _mm256_hadd_pd(acc02, acc03);
            __m128d s00_01 = _mm_add_pd(_mm256_castpd256_pd128(r00_01), _mm256_extractf128_pd(r00_01, 1));
            __m128d s02_03 = _mm_add_pd(_mm256_castpd256_pd128(r02_03), _mm256_extractf128_pd(r02_03, 1));
            __m256d all4_row0 = _mm256_set_m128d(s02_03, s00_01);

            __m256d r10_11 = _mm256_hadd_pd(acc10, acc11), r12_13 = _mm256_hadd_pd(acc12, acc13);
            __m128d s10_11 = _mm_add_pd(_mm256_castpd256_pd128(r10_11), _mm256_extractf128_pd(r10_11, 1));
            __m128d s12_13 = _mm_add_pd(_mm256_castpd256_pd128(r12_13), _mm256_extractf128_pd(r12_13, 1));
            __m256d all4_row1 = _mm256_set_m128d(s12_13, s10_11);

            if (k < colsA) {
                double lanes0[4], lanes1[4];
                _mm256_storeu_pd(lanes0, all4_row0);
                _mm256_storeu_pd(lanes1, all4_row1);
                for (; k < colsA; k++) {
                    double a0 = a_row0[k], a1 = a_row1[k];
                    double b0 = b_col0[k], b1 = b_col1[k], b2 = b_col2[k], b3 = b_col3[k];
                    lanes0[0] += a0 * b0; lanes0[1] += a0 * b1; lanes0[2] += a0 * b2; lanes0[3] += a0 * b3;
                    lanes1[0] += a1 * b0; lanes1[1] += a1 * b1; lanes1[2] += a1 * b2; lanes1[3] += a1 * b3;
                }
                all4_row0 = _mm256_loadu_pd(lanes0);
                all4_row1 = _mm256_loadu_pd(lanes1);
            }
            _mm256_storeu_pd((double *)&row0->items[j], all4_row0);
            _mm256_storeu_pd((double *)&row1->items[j], all4_row1);
        }
        for (; j < colsB; j++) {
            const double *b_col = &denseBT[j * rowsB];
            double s0 = 0.0, s1 = 0.0;
            for (int k = 0; k < colsA; k++) { s0 += a_row0[k] * b_col[k]; s1 += a_row1[k] * b_col[k]; }
            row0->items[j] = ValFloat(s0);
            row1->items[j] = ValFloat(s1);
        }
    }
    for (; i < rowsA; i++) {
        AKSArray *row = c_rows[i];
        const double *a_row = &denseA[i * colsA];
        for (int j = 0; j < colsB; j++) {
            const double *b_col = &denseBT[j * rowsB];
            double s = 0.0;
            for (int k = 0; k < colsA; k++) s += a_row[k] * b_col[k];
            row->items[j] = ValFloat(s);
        }
    }
}

static inline double AvxA_elem(int i, int j) {
    return 1.0 / (double)((i + j) * (i + j + 1) / 2 + i + 1);
}

void AksAvx2SpectralRowSlice(int n, int start, int end, const double *v, double *out, int transposed) {
    int use_fma = AksCpuHasFma();
    for (int i = start; i < end; i++) {
        __m256d sum0 = _mm256_setzero_pd();
        int j = 0;
        for (; j + 3 < n; j += 4) {
            __m256d a = transposed
                            ? _mm256_set_pd(AvxA_elem(j + 3, i), AvxA_elem(j + 2, i), AvxA_elem(j + 1, i), AvxA_elem(j, i))
                            : _mm256_set_pd(AvxA_elem(i, j + 3), AvxA_elem(i, j + 2), AvxA_elem(i, j + 1), AvxA_elem(i, j));
            __m256d u = _mm256_loadu_pd(&v[j]);
            sum0 = use_fma ? _mm256_fmadd_pd(a, u, sum0) : _mm256_add_pd(_mm256_mul_pd(a, u), sum0);
        }
        double lanes[4];
        _mm256_storeu_pd(lanes, sum0);
        double s = lanes[0] + lanes[1] + lanes[2] + lanes[3];
        for (; j < n; j++) s += (transposed ? AvxA_elem(j, i) : AvxA_elem(i, j)) * v[j];
        out[i] = s;
    }
}

double AksAvx2PiMidpointSlice(int64_t start, int64_t end, double step) {
    __m256d vfour = _mm256_set1_pd(4.0), vone = _mm256_set1_pd(1.0);
    __m256d vacc0 = _mm256_setzero_pd(), vacc1 = _mm256_setzero_pd();
    __m256d veight_step = _mm256_set1_pd(8.0 * step);
    double base = (double)start;
    __m256d vx0 = _mm256_set_pd((base + 3.5) * step, (base + 2.5) * step, (base + 1.5) * step, (base + 0.5) * step);
    __m256d vx1 = _mm256_set_pd((base + 7.5) * step, (base + 6.5) * step, (base + 5.5) * step, (base + 4.5) * step);
    int use_fma = AksCpuHasFma();
    int64_t i = start;
    for (; i + 7 < end; i += 8) {
        __m256d d0 = use_fma ? _mm256_fmadd_pd(vx0, vx0, vone) : _mm256_add_pd(_mm256_mul_pd(vx0, vx0), vone);
        __m256d d1 = use_fma ? _mm256_fmadd_pd(vx1, vx1, vone) : _mm256_add_pd(_mm256_mul_pd(vx1, vx1), vone);
        vacc0 = _mm256_add_pd(vacc0, _mm256_div_pd(vfour, d0));
        vacc1 = _mm256_add_pd(vacc1, _mm256_div_pd(vfour, d1));
        vx0 = _mm256_add_pd(vx0, veight_step);
        vx1 = _mm256_add_pd(vx1, veight_step);
    }
    vacc0 = _mm256_add_pd(vacc0, vacc1);
    double lanes[4];
    _mm256_storeu_pd(lanes, vacc0);
    double s = lanes[0] + lanes[1] + lanes[2] + lanes[3];
    for (; i < end; i++) {
        double x = ((double)i + 0.5) * step;
        s += 4.0 / (1.0 + x * x);
    }
    return s;
}

double AksAvx2PiLeibnizSlice(int64_t start, int64_t end) {
    __m256d vone = _mm256_set1_pd(1.0);
    __m256d vpos_acc = _mm256_setzero_pd(), vneg_acc = _mm256_setzero_pd();
    double b = (double)start;
    __m256d vpos_den = _mm256_set_pd(2.0 * (b + 6.0) + 1.0, 2.0 * (b + 4.0) + 1.0, 2.0 * (b + 2.0) + 1.0, 2.0 * (b + 0.0) + 1.0);
    __m256d vneg_den = _mm256_set_pd(2.0 * (b + 7.0) + 1.0, 2.0 * (b + 5.0) + 1.0, 2.0 * (b + 3.0) + 1.0, 2.0 * (b + 1.0) + 1.0);
    __m256d vstep_den = _mm256_set1_pd(16.0);
    int64_t i = start;
    for (; i + 7 < end; i += 8) {
        vpos_acc = _mm256_add_pd(vpos_acc, _mm256_div_pd(vone, vpos_den));
        vneg_acc = _mm256_add_pd(vneg_acc, _mm256_div_pd(vone, vneg_den));
        vpos_den = _mm256_add_pd(vpos_den, vstep_den);
        vneg_den = _mm256_add_pd(vneg_den, vstep_den);
    }
    vpos_acc = _mm256_sub_pd(vpos_acc, vneg_acc);
    double lanes[4];
    _mm256_storeu_pd(lanes, vpos_acc);
    double s = lanes[0] + lanes[1] + lanes[2] + lanes[3];
    for (; i < end; i++) {
        double term = 1.0 / (2.0 * (double)i + 1.0);
        if (i & 1) s -= term;
        else s += term;
    }
    return s;
}

int64_t AksAvx2MandelbrotRowSlice(int width, int height, int y_start, int y_end, int max_iters) {
    double dx = 2.5 / (double)width;
    double dy = 2.5 / (double)height;
    int64_t total = 0;
    int use_fma = AksCpuHasFma();
    for (int y = y_start; y < y_end; y++) {
        double ci = -1.25 + (double)y * dy;
        int x = 0;
        for (; x + 3 < width; x += 4) {
            __m256d cr = _mm256_set_pd(-2.0 + (double)(x + 3) * dx, -2.0 + (double)(x + 2) * dx,
                                       -2.0 + (double)(x + 1) * dx, -2.0 + (double)x * dx);
            __m256d vci = _mm256_set1_pd(ci);
            __m256d zr = _mm256_setzero_pd(), zi = _mm256_setzero_pd();
            __m256d vfour = _mm256_set1_pd(4.0), vtwo = _mm256_set1_pd(2.0);
            int iters[4] = {0, 0, 0, 0};
            int active = 0xF;
            for (int it = 0; it < max_iters && active; it++) {
                __m256d zr2 = _mm256_mul_pd(zr, zr), zi2 = _mm256_mul_pd(zi, zi);
                __m256d mask = _mm256_cmp_pd(_mm256_add_pd(zr2, zi2), vfour, _CMP_LE_OQ);
                int m = _mm256_movemask_pd(mask);
                for (int k = 0; k < 4; k++) if ((m >> k) & 1) iters[k]++;
                active = m;
                if (!active) break;
                __m256d mul2 = _mm256_mul_pd(_mm256_mul_pd(vtwo, zr), zi);
                __m256d new_zi = use_fma ? _mm256_fmadd_pd(_mm256_mul_pd(vtwo, zr), zi, vci) : _mm256_add_pd(mul2, vci);
                __m256d new_zr = _mm256_add_pd(_mm256_sub_pd(zr2, zi2), cr);
                zr = new_zr; zi = new_zi;
            }
            total += (int64_t)(iters[0] + iters[1] + iters[2] + iters[3]);
        }
        for (; x < width; x++) {
            double cr = -2.0 + (double)x * dx, zr = 0.0, zi = 0.0;
            int it = 0;
            for (; it < max_iters; it++) {
                double zr2 = zr * zr, zi2 = zi * zi;
                if (zr2 + zi2 > 4.0) break;
                zi = 2.0 * zr * zi + ci;
                zr = zr2 - zi2 + cr;
            }
            total += it;
        }
    }
    return total;
}

uint32_t AksSse42Crc32cUpdate(uint32_t crc, const uint8_t *data, size_t len) {
    size_t i = 0;
    while (i + 8 <= len) {
        uint64_t v = 0;
        memcpy(&v, data + i, 8);
        crc = (uint32_t)_mm_crc32_u64(crc, v);
        i += 8;
    }
    while (i + 4 <= len) {
        uint32_t v = 0;
        memcpy(&v, data + i, 4);
        crc = _mm_crc32_u32(crc, v);
        i += 4;
    }
    while (i < len) {
        crc = _mm_crc32_u8(crc, data[i++]);
    }
    return crc;
}

uint64_t AksBmi2PextU64(uint64_t src, uint64_t mask) {
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) || \
    (defined(__BMI2__) && (defined(__x86_64__) || defined(__amd64__)))
    return (uint64_t)_pext_u64(src, mask);
#else
    uint64_t res = 0, bit = 1;
    for (int i = 0; i < 64; i++) {
        if (mask & (1ULL << i)) {
            if (src & (1ULL << i)) res |= bit;
            bit <<= 1;
        }
    }
    return res;
#endif
}

uint64_t AksBmi2PdepU64(uint64_t src, uint64_t mask) {
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) || \
    (defined(__BMI2__) && (defined(__x86_64__) || defined(__amd64__)))
    return (uint64_t)_pdep_u64(src, mask);
#else
    uint64_t res = 0, bit = 1;
    for (int i = 0; i < 64; i++) {
        if (mask & (1ULL << i)) {
            if (src & bit) res |= (1ULL << i);
            bit <<= 1;
        }
    }
    return res;
#endif
}

uint64_t AksBmi2BzhiU64(uint64_t src, int64_t index) {
    if (index <= 0) return 0;
    if (index >= 64) return src;
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) || \
    (defined(__BMI2__) && (defined(__x86_64__) || defined(__amd64__)))
    return (uint64_t)_bzhi_u64(src, (unsigned int)index);
#else
    return src & ((1ULL << index) - 1ULL);
#endif
}

#endif
