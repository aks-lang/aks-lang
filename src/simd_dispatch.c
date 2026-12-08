// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "simd_dispatch.h"
#include "aks_plat.h"
#include <math.h>
#include <string.h>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
#include <cpuid.h>
#endif

static volatile int g_cpu_caps_inited = 0;
static int g_cpu_has_avx2 = 0;
static int g_cpu_has_fma = 0;
static int g_cpu_has_sse42 = 0;
static int g_cpu_has_bmi2 = 0;
static volatile int g_force_scalar_simd = 0;

static void DetectCpuFeaturesOnce(void) {
    if (g_cpu_caps_inited) return;
    int sse42 = 0, avx2 = 0, fma = 0, bmi2 = 0;
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int info[4] = {0};
    __cpuid(info, 0);
    int max_leaf = info[0];
    int avx_xcr0_ok = 0;
    if (max_leaf >= 1) {
        int l1[4] = {0};
        __cpuid(l1, 1);
        sse42 = (l1[2] & (1 << 20)) != 0;
        int osxsave = (l1[2] & (1 << 27)) != 0;
        int avx = (l1[2] & (1 << 28)) != 0;
        int fma_bit = (l1[2] & (1 << 12)) != 0;
        if (osxsave && avx) {
            unsigned long long xcr0 = _xgetbv(0);
            if ((xcr0 & 0x6ULL) == 0x6ULL) {
                fma = fma_bit;
                avx_xcr0_ok = 1;
            }
        }
    }
    if (max_leaf >= 7) {
        int l7[4] = {0};
        __cpuidex(l7, 7, 0);
        bmi2 = (l7[1] & (1 << 8)) != 0;
        if (avx_xcr0_ok) avx2 = (l7[1] & (1 << 5)) != 0;
    }
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    unsigned int max_leaf = __get_cpuid_max(0, NULL);
    int avx_xcr0_ok = 0;
    if (max_leaf >= 1 && __get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
        sse42 = (ecx & (1u << 20)) != 0;
        int osxsave = (ecx & (1u << 27)) != 0;
        int avx = (ecx & (1u << 28)) != 0;
        int fma_bit = (ecx & (1u << 12)) != 0;
        if (osxsave && avx) {
            unsigned int x_lo = 0, x_hi = 0;
            __asm__ __volatile__("xgetbv" : "=a"(x_lo), "=d"(x_hi) : "c"(0));
            (void)x_hi;
            if ((x_lo & 0x6u) == 0x6u) {
                fma = fma_bit;
                avx_xcr0_ok = 1;
            }
        }
    }
    if (max_leaf >= 7 && __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx)) {
        bmi2 = (ebx & (1u << 8)) != 0;
        if (avx_xcr0_ok) avx2 = (ebx & (1u << 5)) != 0;
    }
#endif
    g_cpu_has_sse42 = sse42;
    g_cpu_has_fma = fma;
    g_cpu_has_avx2 = avx2;
    g_cpu_has_bmi2 = bmi2;
    g_cpu_caps_inited = 1;
}

int AksCpuHasAvx2(void) {
    DetectCpuFeaturesOnce();
    if (g_force_scalar_simd) return 0;
    return g_cpu_has_avx2;
}

int AksCpuHasFma(void) {
    DetectCpuFeaturesOnce();
    if (g_force_scalar_simd) return 0;
    return g_cpu_has_fma;
}

int AksCpuHasSse42(void) {
    DetectCpuFeaturesOnce();
    if (g_force_scalar_simd) return 0;
    return g_cpu_has_sse42;
}

int AksCpuHasBmi2(void) {
    DetectCpuFeaturesOnce();
    if (g_force_scalar_simd) return 0;
    return g_cpu_has_bmi2;
}

void AksSimdSetForceScalar(int enable) {
    g_force_scalar_simd = enable ? 1 : 0;
}

int AksSimdGetForceScalar(void) {
    return g_force_scalar_simd;
}

int64_t AksSimdFindByte(const uint8_t *buf, size_t len, uint8_t target) {
    if (!buf || len == 0) return -1;
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && len >= 32) return AksAvx2FindByte(buf, len, target);
#endif
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == target) return (int64_t)i;
    }
    return -1;
}

int64_t AksSimdCountByte(const uint8_t *buf, size_t len, uint8_t target) {
    if (!buf || len == 0) return 0;
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && len >= 32) return AksAvx2CountByte(buf, len, target);
#endif
    int64_t c = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == target) c++;
    }
    return c;
}

int64_t AksSimdFindSubstr(const char *haystack, size_t hlen, const char *needle, size_t nlen) {
    if (!haystack || !needle || nlen == 0 || hlen < nlen) return -1;
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && hlen >= 32) return AksAvx2FindSubstr(haystack, hlen, needle, nlen);
#endif
    size_t limit = hlen - nlen;
    for (size_t i = 0; i <= limit; i++) {
        if (haystack[i] == needle[0] && memcmp(haystack + i, needle, nlen) == 0) return (int64_t)i;
    }
    return -1;
}

void AksSimdVec4dOp(const double a[4], const double b[4], double out[4], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec4dOp(a, b, out, op); return; }
#endif
    for (int i = 0; i < 4; i++) {
        if (op == 0) out[i] = a[i] + b[i];
        else if (op == 1) out[i] = a[i] - b[i];
        else if (op == 2) out[i] = a[i] * b[i];
        else out[i] = (b[i] == 0.0) ? 0.0 : (a[i] / b[i]);
    }
}

void AksSimdVec4dSqrt(const double a[4], double out[4]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec4dSqrt(a, out); return; }
#endif
    for (int i = 0; i < 4; i++) out[i] = (a[i] >= 0.0) ? sqrt(a[i]) : 0.0;
}

void AksSimdVec16sOp(const int16_t a[16], const int16_t b[16], int16_t out[16], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec16sOp(a, b, out, op); return; }
#endif
    for (int i = 0; i < 16; i++) {
        int32_t s = 0;
        switch (op) {
        case 0: out[i] = (int16_t)(a[i] + b[i]); break;
        case 1: out[i] = (int16_t)(a[i] - b[i]); break;
        case 2: out[i] = (int16_t)(a[i] * b[i]); break;
        case 3:
            s = (int32_t)a[i] + (int32_t)b[i];
            out[i] = (int16_t)(s > 32767 ? 32767 : (s < -32768 ? -32768 : s));
            break;
        default:
            s = (int32_t)a[i] - (int32_t)b[i];
            out[i] = (int16_t)(s > 32767 ? 32767 : (s < -32768 ? -32768 : s));
            break;
        }
    }
}

void AksSimdVec32u8Op(const uint8_t a[32], const uint8_t b[32], uint8_t out[32], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec32u8Op(a, b, out, op); return; }
#endif
    for (int i = 0; i < 32; i++) {
        int s = 0;
        switch (op) {
        case 0: s = (int)a[i] + (int)b[i]; out[i] = (uint8_t)(s > 255 ? 255 : s); break;
        case 1: s = (int)a[i] - (int)b[i]; out[i] = (uint8_t)(s < 0 ? 0 : s); break;
        case 2: out[i] = (uint8_t)(((uint32_t)a[i] + (uint32_t)b[i] + 1u) >> 1); break;
        case 3: out[i] = (a[i] < b[i]) ? a[i] : b[i]; break;
        default: out[i] = (a[i] > b[i]) ? a[i] : b[i]; break;
        }
    }
}

void AksSimdVec8iOp(const int32_t a[8], const int32_t b[8], int32_t out[8], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec8iOp(a, b, out, op); return; }
#endif
    for (int i = 0; i < 8; i++) {
        switch (op) {
        case 0: out[i] = (int32_t)((uint32_t)a[i] + (uint32_t)b[i]); break;
        case 1: out[i] = (int32_t)((uint32_t)a[i] - (uint32_t)b[i]); break;
        case 2: out[i] = (int32_t)((uint32_t)a[i] * (uint32_t)b[i]); break;
        case 3: out[i] = a[i] & b[i]; break;
        case 4: out[i] = a[i] | b[i]; break;
        default: out[i] = a[i] ^ b[i]; break;
        }
    }
}

void AksSimdVec8fBinary(const float a[8], const float b[8], float out[8], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec8fBinary(a, b, out, op); return; }
#endif
    for (int i = 0; i < 8; i++) {
        if (op == 0) out[i] = a[i] + b[i];
        else if (op == 1) out[i] = a[i] * b[i];
        else if (op == 2) out[i] = (a[i] < b[i]) ? a[i] : b[i];
        else out[i] = (a[i] > b[i]) ? a[i] : b[i];
    }
}

void AksSimdVec8fUnary(const float a[8], float out[8], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec8fUnary(a, out, op); return; }
#endif
    for (int i = 0; i < 8; i++) {
        if (op == 0) out[i] = (a[i] >= 0.0f) ? sqrtf(a[i]) : 0.0f;
        else out[i] = (a[i] > 0.0f) ? (1.0f / sqrtf(a[i])) : 0.0f;
    }
}

void AksSimdVec8fFmadd(const float a[8], const float b[8], const float c[8], float out[8]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec8fFmadd(a, b, c, out); return; }
#endif
    for (int i = 0; i < 8; i++) out[i] = a[i] * b[i] + c[i];
}

float AksSimdVec8fSum(const float a[8]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) return AksAvx2Vec8fSum(a);
#endif
    float s = 0.0f;
    for (int i = 0; i < 8; i++) s += a[i];
    return s;
}

float AksSimdVec8fDot(const float a[8], const float b[8]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) return AksAvx2Vec8fDot(a, b);
#endif
    float d = 0.0f;
    for (int i = 0; i < 8; i++) d += a[i] * b[i];
    return d;
}

void AksSimdBroadcast8f(float v, float out[8]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Broadcast8f(v, out); return; }
#endif
    for (int i = 0; i < 8; i++) out[i] = v;
}

void AksSimdCvtI32ToF32_8(const int32_t a[8], float out[8]) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2CvtI32ToF32_8(a, out); return; }
#endif
    for (int i = 0; i < 8; i++) out[i] = (float)a[i];
}

void AksSimdVec4qOp(const int64_t a[4], const int64_t b[4], int64_t out[4], int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2()) { AksAvx2Vec4qOp(a, b, out, op); return; }
#endif
    for (int i = 0; i < 4; i++) {
        if (op == 0) out[i] = a[i] + b[i];
        else if (op == 1) out[i] = a[i] - b[i];
        else if (op == 2) out[i] = a[i] & b[i];
        else if (op == 3) out[i] = a[i] | b[i];
        else out[i] = a[i] ^ b[i];
    }
}

void AksSimdBulkF64Op(const double *a, const double *b, double *out, int n, int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && n >= 4) { AksAvx2BulkF64Op(a, b, out, n, op); return; }
#endif
    for (int i = 0; i < n; i++) {
        if (op == 1) out[i] = a[i] * b[i];
        else if (op == 2) out[i] = a[i] - b[i];
        else if (op == 3) out[i] = (b[i] == 0.0) ? 0.0 : (a[i] / b[i]);
        else out[i] = a[i] + b[i];
    }
}

double AksSimdSumF64Values(const AKSValue *items, int count) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && count >= 4) return AksAvx2SumF64Values(items, count);
#endif
    double accum = 0.0;
    for (int i = 0; i < count; i++) {
        AKSValue v = items[i];
        accum += (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
    }
    return accum;
}

double AksSimdDotF64Values(const AKSValue *a_items, const AKSValue *b_items, int n) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && n >= 8) return AksAvx2DotF64Values(a_items, b_items, n);
#endif
    double total = 0.0;
    for (int i = 0; i < n; i++) {
        AKSValue va = a_items[i], vb = b_items[i];
        double a = (ValKind(va) == VALFLOAT) ? ValToFloat(va) : (double)ValToInt(va);
        double b = (ValKind(vb) == VALFLOAT) ? ValToFloat(vb) : (double)ValToInt(vb);
        total += a * b;
    }
    return total;
}

void AksSimdOpArraysValues(const AKSValue *a1, const AKSValue *a2, AKSValue *res, int count, int op) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && count >= 4) { AksAvx2OpArraysValues(a1, a2, res, count, op); return; }
#endif
    for (int i = 0; i < count; i++) {
        double d1 = ValToFloat(a1[i]);
        double d2 = ValToFloat(a2[i]);
        double r = (op == 0) ? (d1 + d2) : (op == 1) ? (d1 - d2) : (op == 2) ? (d1 * d2) : ((d2 == 0.0) ? 0.0 : d1 / d2);
        res[i] = ValFloat(r);
    }
}

void AksSimdFmaArraysValues(const AKSValue *a1, const AKSValue *a2, const AKSValue *a3, AKSValue *res, int count) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && count >= 4) { AksAvx2FmaArraysValues(a1, a2, a3, res, count); return; }
#endif
    for (int i = 0; i < count; i++) {
        res[i] = ValFloat(ValToFloat(a1[i]) * ValToFloat(a2[i]) + ValToFloat(a3[i]));
    }
}

void AksSimdMatMulDense(int r1, int c1, const double *d1, int c2, const double *d2, double *res) {
    memset(res, 0, (size_t)r1 * (size_t)c2 * sizeof(double));
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && c2 >= 4) { AksAvx2MatMulDense(r1, c1, d1, c2, d2, res); return; }
#endif
    for (int i = 0; i < r1; i++) {
        for (int k = 0; k < c1; k++) {
            double v1 = d1[i * c1 + k];
            for (int j = 0; j < c2; j++) {
                res[i * c2 + j] += v1 * d2[k * c2 + j];
            }
        }
    }
}

void AksSimdMatMulBTDense(int rowsA, int colsA, int rowsB, int colsB,
                          const double *denseA, const double *denseBT, AKSArray **c_rows) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && rowsA >= 2 && colsB >= 4) {
        AksAvx2MatMulBTDense(rowsA, colsA, rowsB, colsB, denseA, denseBT, c_rows);
        return;
    }
#endif
    for (int i = 0; i < rowsA; i++) {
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

static inline double AksA_elem_scalar(int i, int j) {
    return 1.0 / (double)((i + j) * (i + j + 1) / 2 + i + 1);
}

void AksSimdSpectralRowSlice(int n, int start, int end, const double *v, double *out, int transposed) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && n >= 4) { AksAvx2SpectralRowSlice(n, start, end, v, out, transposed); return; }
#endif
    for (int i = start; i < end; i++) {
        double s = 0.0;
        for (int j = 0; j < n; j++) {
            s += (transposed ? AksA_elem_scalar(j, i) : AksA_elem_scalar(i, j)) * v[j];
        }
        out[i] = s;
    }
}

double AksSimdPiMidpointSlice(int64_t start, int64_t end, double step) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && (end - start) >= 8) return AksAvx2PiMidpointSlice(start, end, step);
#endif
    double s = 0.0;
    for (int64_t i = start; i < end; i++) {
        double x = ((double)i + 0.5) * step;
        s += 4.0 / (1.0 + x * x);
    }
    return s;
}

double AksSimdPiLeibnizSlice(int64_t start, int64_t end) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && (end - start) >= 8) return AksAvx2PiLeibnizSlice(start, end);
#endif
    double s = 0.0;
    for (int64_t i = start; i < end; i++) {
        double term = 1.0 / (2.0 * (double)i + 1.0);
        if (i & 1) s -= term;
        else s += term;
    }
    return s;
}

int64_t AksSimdMandelbrotRowSlice(int width, int height, int y_start, int y_end, int max_iters) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasAvx2() && width >= 4) return AksAvx2MandelbrotRowSlice(width, height, y_start, y_end, max_iters);
#endif
    double dx = 2.5 / (double)width;
    double dy = 2.5 / (double)height;
    int64_t total = 0;
    for (int y = y_start; y < y_end; y++) {
        double ci = -1.25 + (double)y * dy;
        for (int x = 0; x < width; x++) {
            double cr = -2.0 + (double)x * dx;
            double zr = 0.0, zi = 0.0;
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

static uint32_t Crc32cSoftware(uint32_t crc, const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
        }
    }
    return crc;
}

uint32_t AksSimdCrc32cUpdate(uint32_t crc, const uint8_t *data, size_t len) {
    if (!data || len == 0) return crc;
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasSse42()) return AksSse42Crc32cUpdate(crc, data, len);
#endif
    return Crc32cSoftware(crc, data, len);
}

uint64_t AksSimdBmi2Pext(uint64_t src, uint64_t mask) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasBmi2()) return AksBmi2PextU64(src, mask);
#endif
    uint64_t res = 0, bit = 1;
    for (int i = 0; i < 64; i++) {
        if (mask & (1ULL << i)) {
            if (src & (1ULL << i)) res |= bit;
            bit <<= 1;
        }
    }
    return res;
}

uint64_t AksSimdBmi2Pdep(uint64_t src, uint64_t mask) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasBmi2()) return AksBmi2PdepU64(src, mask);
#endif
    uint64_t res = 0, bit = 1;
    for (int i = 0; i < 64; i++) {
        if (mask & (1ULL << i)) {
            if (src & bit) res |= (1ULL << i);
            bit <<= 1;
        }
    }
    return res;
}

uint64_t AksSimdBmi2Bzhi(uint64_t src, int64_t index) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) || defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
    if (AksCpuHasBmi2()) return AksBmi2BzhiU64(src, index);
#endif
    if (index <= 0) return 0;
    if (index >= 64) return src;
    return src & ((1ULL << index) - 1ULL);
}
