// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SIMD_DISPATCH_H
#define SIMD_DISPATCH_H

#include "value.h"
#include <stddef.h>
#include <stdint.h>

/* Runtime CPU feature detection (cached via CPUID + OSXSAVE XGETBV) */
int AksCpuHasAvx2(void);
int AksCpuHasFma(void);
int AksCpuHasSse42(void);
int AksCpuHasBmi2(void);

/* Optional runtime dispatch override (0 = auto CPUID, 1 = force baseline scalar
 * path) */
void AksSimdSetForceScalar(int enable);
int AksSimdGetForceScalar(void);

/* Dispatch entrypoints called by baseline runtime modules (dispatch to AVX2 TU
 * only if CPU supports AVX2) */
int64_t AksSimdFindByte(const uint8_t *buf, size_t len, uint8_t target);
int64_t AksSimdCountByte(const uint8_t *buf, size_t len, uint8_t target);
int64_t AksSimdFindSubstr(const char *haystack, size_t hlen, const char *needle,
                          size_t nlen);

void AksSimdVec4dOp(const double a[4], const double b[4], double out[4],
                    int op);
void AksSimdVec4dSqrt(const double a[4], double out[4]);
void AksSimdVec16sOp(const int16_t a[16], const int16_t b[16], int16_t out[16],
                     int op);
void AksSimdVec32u8Op(const uint8_t a[32], const uint8_t b[32], uint8_t out[32],
                      int op);
void AksSimdVec8iOp(const int32_t a[8], const int32_t b[8], int32_t out[8],
                    int op);
void AksSimdVec8fBinary(const float a[8], const float b[8], float out[8],
                        int op);
void AksSimdVec8fUnary(const float a[8], float out[8], int op);
void AksSimdVec8fFmadd(const float a[8], const float b[8], const float c[8],
                       float out[8]);
float AksSimdVec8fSum(const float a[8]);
float AksSimdVec8fDot(const float a[8], const float b[8]);
void AksSimdBroadcast8f(float v, float out[8]);
void AksSimdCvtI32ToF32_8(const int32_t a[8], float out[8]);
void AksSimdVec4qOp(const int64_t a[4], const int64_t b[4], int64_t out[4],
                    int op);

void AksSimdBulkF64Op(const double *a, const double *b, double *out, int n,
                      int op);
double AksSimdSumF64Values(const AKSValue *items, int count);
double AksSimdDotF64Values(const AKSValue *a_items, const AKSValue *b_items,
                           int n);
void AksSimdOpArraysValues(const AKSValue *a1, const AKSValue *a2,
                           AKSValue *res, int count, int op);
void AksSimdFmaArraysValues(const AKSValue *a1, const AKSValue *a2,
                            const AKSValue *a3, AKSValue *res, int count);

void AksSimdMatMulDense(int r1, int c1, const double *d1, int c2,
                        const double *d2, double *res);
void AksSimdMatMulBTDense(int rowsA, int colsA, int rowsB, int colsB,
                          const double *denseA, const double *denseBT,
                          AKSArray **c_rows);
void AksSimdSpectralRowSlice(int n, int start, int end, const double *v,
                             double *out, int transposed);
double AksSimdPiMidpointSlice(int64_t start, int64_t end, double step);
double AksSimdPiLeibnizSlice(int64_t start, int64_t end);
int64_t AksSimdMandelbrotRowSlice(int width, int height, int y_start, int y_end,
                                  int max_iters);

uint32_t AksSimdCrc32cUpdate(uint32_t crc, const uint8_t *data, size_t len);
uint64_t AksSimdBmi2Pext(uint64_t src, uint64_t mask);
uint64_t AksSimdBmi2Pdep(uint64_t src, uint64_t mask);
uint64_t AksSimdBmi2Bzhi(uint64_t src, int64_t index);

/* Isolated AVX2/SSE4.2/BMI2 translation unit targets (defined in src/simd_avx2.c) */
#if defined(__x86_64__) || defined(_M_X64) || defined(__amd64__) ||            \
    defined(_M_AMD64) || defined(__i386__) || defined(_M_IX86)
int64_t AksAvx2FindByte(const uint8_t *buf, size_t len, uint8_t target);
int64_t AksAvx2CountByte(const uint8_t *buf, size_t len, uint8_t target);
int64_t AksAvx2FindSubstr(const char *haystack, size_t hlen, const char *needle,
                          size_t nlen);
void AksAvx2Vec4dOp(const double a[4], const double b[4], double out[4],
                    int op);
void AksAvx2Vec4dSqrt(const double a[4], double out[4]);
void AksAvx2Vec16sOp(const int16_t a[16], const int16_t b[16], int16_t out[16],
                     int op);
void AksAvx2Vec32u8Op(const uint8_t a[32], const uint8_t b[32], uint8_t out[32],
                      int op);
void AksAvx2Vec8iOp(const int32_t a[8], const int32_t b[8], int32_t out[8],
                    int op);
void AksAvx2Vec8fBinary(const float a[8], const float b[8], float out[8],
                        int op);
void AksAvx2Vec8fUnary(const float a[8], float out[8], int op);
void AksAvx2Vec8fFmadd(const float a[8], const float b[8], const float c[8],
                       float out[8]);
float AksAvx2Vec8fSum(const float a[8]);
float AksAvx2Vec8fDot(const float a[8], const float b[8]);
void AksAvx2Broadcast8f(float v, float out[8]);
void AksAvx2CvtI32ToF32_8(const int32_t a[8], float out[8]);
void AksAvx2Vec4qOp(const int64_t a[4], const int64_t b[4], int64_t out[4],
                    int op);
void AksAvx2BulkF64Op(const double *a, const double *b, double *out, int n,
                      int op);
double AksAvx2SumF64Values(const AKSValue *items, int count);
double AksAvx2DotF64Values(const AKSValue *a_items, const AKSValue *b_items,
                           int n);
void AksAvx2OpArraysValues(const AKSValue *a1, const AKSValue *a2,
                           AKSValue *res, int count, int op);
void AksAvx2FmaArraysValues(const AKSValue *a1, const AKSValue *a2,
                            const AKSValue *a3, AKSValue *res, int count);
void AksAvx2MatMulDense(int r1, int c1, const double *d1, int c2,
                        const double *d2, double *res);
void AksAvx2MatMulBTDense(int rowsA, int colsA, int rowsB, int colsB,
                          const double *denseA, const double *denseBT,
                          AKSArray **c_rows);
void AksAvx2SpectralRowSlice(int n, int start, int end, const double *v,
                             double *out, int transposed);
double AksAvx2PiMidpointSlice(int64_t start, int64_t end, double step);
double AksAvx2PiLeibnizSlice(int64_t start, int64_t end);
int64_t AksAvx2MandelbrotRowSlice(int width, int height, int y_start, int y_end,
                                  int max_iters);
uint32_t AksSse42Crc32cUpdate(uint32_t crc, const uint8_t *data, size_t len);
uint64_t AksBmi2PextU64(uint64_t src, uint64_t mask);
uint64_t AksBmi2PdepU64(uint64_t src, uint64_t mask);
uint64_t AksBmi2BzhiU64(uint64_t src, int64_t index);
#endif

#endif
