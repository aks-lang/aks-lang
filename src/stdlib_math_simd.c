// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"

#ifdef _WIN32
#define AKS_PI_MAX_THREADS 16

typedef struct {
  int64_t start;
  int64_t end;
  double step;
  double partial;
} AksPiMidpointTask;

typedef struct {
  int64_t start;
  int64_t end;
  double partial;
} AksPiLeibnizTask;

static DWORD WINAPI AksPiMidpointWorker(LPVOID param) {
  AksPiMidpointTask *t = (AksPiMidpointTask *)param;
  t->partial = AksSimdPiMidpointSlice(t->start, t->end, t->step);
  return 0;
}

static DWORD WINAPI AksPiLeibnizWorker(LPVOID param) {
  AksPiLeibnizTask *t = (AksPiLeibnizTask *)param;
  t->partial = AksSimdPiLeibnizSlice(t->start, t->end);
  return 0;
}
#endif

static double AksComputeFastPi(int64_t steps, int is_leibniz) {
  if (steps <= 0) return 0.0;

#if defined(_WIN32)
  SYSTEM_INFO sysInfo;
  GetSystemInfo(&sysInfo);
  int num_threads = (int)sysInfo.dwNumberOfProcessors;
  if (num_threads < 1) num_threads = 1;
  if (num_threads > AKS_PI_MAX_THREADS) num_threads = AKS_PI_MAX_THREADS;

  if (steps >= 100000 && num_threads > 1) {
    HANDLE threads[AKS_PI_MAX_THREADS];
    if (is_leibniz) {
      AksPiLeibnizTask tasks[AKS_PI_MAX_THREADS];
      int64_t chunk = steps / num_threads;
      for (int t = 0; t < num_threads; t++) {
        int64_t s = t * chunk;
        if (s & 1) s++;
        int64_t e = (t == num_threads - 1) ? steps : (t + 1) * chunk;
        if ((e & 1) && e < steps) e++;
        tasks[t].start = s;
        tasks[t].end = e;
        tasks[t].partial = 0.0;
        threads[t] = CreateThread(NULL, 0, AksPiLeibnizWorker, &tasks[t], 0, NULL);
      }
      WaitForMultipleObjects((DWORD)num_threads, threads, TRUE, INFINITE);
      double total = 0.0;
      for (int t = 0; t < num_threads; t++) {
        total += tasks[t].partial;
        CloseHandle(threads[t]);
      }
      return total * 4.0;
    } else {
      AksPiMidpointTask tasks[AKS_PI_MAX_THREADS];
      double step = 1.0 / (double)steps;
      int64_t chunk = steps / num_threads;
      for (int t = 0; t < num_threads; t++) {
        tasks[t].start = t * chunk;
        tasks[t].end = (t == num_threads - 1) ? steps : (t + 1) * chunk;
        tasks[t].step = step;
        tasks[t].partial = 0.0;
        threads[t] = CreateThread(NULL, 0, AksPiMidpointWorker, &tasks[t], 0, NULL);
      }
      WaitForMultipleObjects((DWORD)num_threads, threads, TRUE, INFINITE);
      double total = 0.0;
      for (int t = 0; t < num_threads; t++) {
        total += tasks[t].partial;
        CloseHandle(threads[t]);
      }
      return total * step;
    }
  }
#endif

  if (is_leibniz) {
    double sum = 0.0;
    double sign = 1.0;
    for (int64_t i = 0; i < steps; i++) {
      sum += sign / (2.0 * (double)i + 1.0);
      sign = -sign;
    }
    return sum * 4.0;
  } else {
    double step = 1.0 / (double)steps;
    double sum = 0.0;
    for (int64_t i = 0; i < steps; i++) {
      double x = ((double)i + 0.5) * step;
      sum += 4.0 / (1.0 + x * x);
    }
    return sum * step;
  }
}

static inline double AksA_elem(int i, int j) {
  return 1.0 / (double)((i + j) * (i + j + 1) / 2 + i + 1);
}

#ifdef _WIN32
typedef struct {
  int n;
  int start;
  int end;
  const double *v;
  double *out;
  int is_transposed;
} AksSpectralTask;

static DWORD WINAPI AksSpectralWorker(LPVOID param) {
  AksSpectralTask *t = (AksSpectralTask *)param;
  AksSimdSpectralRowSlice(t->n, t->start, t->end, t->v, t->out, t->is_transposed);
  return 0;
}
#endif

static void AksParallelMultiplyAv(int n, const double *v, double *out, int transposed) {
#ifdef _WIN32
  SYSTEM_INFO sysInfo;
  GetSystemInfo(&sysInfo);
  int num_threads = (int)sysInfo.dwNumberOfProcessors;
  if (num_threads > 16) num_threads = 16;
  if (num_threads > 1 && n >= 64) {
    HANDLE threads[16];
    AksSpectralTask tasks[16];
    int chunk = n / num_threads;
    for (int t = 0; t < num_threads; t++) {
      tasks[t].n = n;
      tasks[t].start = t * chunk;
      tasks[t].end = (t == num_threads - 1) ? n : (t + 1) * chunk;
      tasks[t].v = v;
      tasks[t].out = out;
      tasks[t].is_transposed = transposed;
      threads[t] = CreateThread(NULL, 0, AksSpectralWorker, &tasks[t], 0, NULL);
    }
    WaitForMultipleObjects((DWORD)num_threads, threads, TRUE, INFINITE);
    for (int t = 0; t < num_threads; t++) {
      CloseHandle(threads[t]);
    }
    return;
  }
#endif
  for (int i = 0; i < n; i++) {
    double s = 0.0;
    for (int j = 0; j < n; j++) {
      s += (transposed ? AksA_elem(j, i) : AksA_elem(i, j)) * v[j];
    }
    out[i] = s;
  }
}

static double AksSpectralNorm(int n) {
  if (n <= 0) return 0.0;
  double *u = (double *)malloc(n * sizeof(double));
  double *v = (double *)malloc(n * sizeof(double));
  double *tmp = (double *)malloc(n * sizeof(double));
  if (!u || !v || !tmp) {
    if (u) free(u);
    if (v) free(v);
    if (tmp) free(tmp);
    return 0.0;
  }
  for (int i = 0; i < n; i++) u[i] = 1.0;

  for (int it = 0; it < 10; it++) {
    AksParallelMultiplyAv(n, u, tmp, 0);
    AksParallelMultiplyAv(n, tmp, v, 1);
    AksParallelMultiplyAv(n, v, tmp, 0);
    AksParallelMultiplyAv(n, tmp, u, 1);
  }
  double vBv = 0.0, vv = 0.0;
  for (int i = 0; i < n; i++) {
    vBv += u[i] * v[i];
    vv += v[i] * v[i];
  }
  free(u);
  free(v);
  free(tmp);
  return sqrt(vBv / vv);
}

static double AksRunNBody(int steps) {
  const double pi = 3.141592653589793;
  const double days_per_year = 365.24;
  const double solar_mass = 4.0 * pi * pi;

  double x0 = 0.0, y0 = 0.0, z0 = 0.0, vx0 = 0.0, vy0 = 0.0, vz0 = 0.0, m0 = solar_mass;
  double x1 = 4.84143144246472090e+00, y1 = -1.16032004402742839e+00, z1 = -1.03622044471123109e-01;
  double vx1 = 1.66007664274403694e-03 * days_per_year, vy1 = 7.69901118481405026e-03 * days_per_year, vz1 = -6.90460016972063023e-05 * days_per_year;
  double m1 = 9.54791938424326609e-04 * solar_mass;

  double x2 = 8.34336671824457987e+00, y2 = 4.12479856412430479e+00, z2 = -4.03523417114321381e-01;
  double vx2 = -2.76742510726862411e-03 * days_per_year, vy2 = 4.99852801234917238e-03 * days_per_year, vz2 = 2.30417297573763929e-05 * days_per_year;
  double m2 = 2.85885672722241763e-04 * solar_mass;

  double x3 = 1.28943695621391310e+01, y3 = -1.51111514016986312e+01, z3 = -2.23307578892655734e-01;
  double vx3 = 2.96460137564761618e-03 * days_per_year, vy3 = 2.37847173959480950e-03 * days_per_year, vz3 = -2.96589568540237556e-05 * days_per_year;
  double m3 = 4.36624404335156298e-05 * solar_mass;

  double x4 = 1.53796971148509165e+01, y4 = -2.59193146099879641e+01, z4 = 1.79258772950371181e-01;
  double vx4 = 2.68067772490389322e-03 * days_per_year, vy4 = 1.62824170038242295e-03 * days_per_year, vz4 = -9.51592254519715870e-05 * days_per_year;
  double m4 = 5.15138902046611451e-05 * solar_mass;

  double px = vx1 * m1 + vx2 * m2 + vx3 * m3 + vx4 * m4;
  double py = vy1 * m1 + vy2 * m2 + vy3 * m3 + vy4 * m4;
  double pz = vz1 * m1 + vz2 * m2 + vz3 * m3 + vz4 * m4;
  vx0 = -px / solar_mass;
  vy0 = -py / solar_mass;
  vz0 = -pz / solar_mass;

  const double dt = 0.01;

#define BODY_INTERACT(xa, ya, za, vxa, vya, vza, ma, xb, yb, zb, vxb, vyb, vzb, mb) do { \
    double dx = (xa) - (xb); \
    double dy = (ya) - (yb); \
    double dz = (za) - (zb); \
    double dsq = dx * dx + dy * dy + dz * dz; \
    double dist = sqrt(dsq); \
    double mag = dt / (dsq * dist); \
    (vxa) -= dx * (mb) * mag; \
    (vya) -= dy * (mb) * mag; \
    (vza) -= dz * (mb) * mag; \
    (vxb) += dx * (ma) * mag; \
    (vyb) += dy * (ma) * mag; \
    (vzb) += dz * (ma) * mag; \
} while(0)

  for (int s = 0; s < steps; s++) {
    BODY_INTERACT(x0, y0, z0, vx0, vy0, vz0, m0, x1, y1, z1, vx1, vy1, vz1, m1);
    BODY_INTERACT(x0, y0, z0, vx0, vy0, vz0, m0, x2, y2, z2, vx2, vy2, vz2, m2);
    BODY_INTERACT(x0, y0, z0, vx0, vy0, vz0, m0, x3, y3, z3, vx3, vy3, vz3, m3);
    BODY_INTERACT(x0, y0, z0, vx0, vy0, vz0, m0, x4, y4, z4, vx4, vy4, vz4, m4);
    BODY_INTERACT(x1, y1, z1, vx1, vy1, vz1, m1, x2, y2, z2, vx2, vy2, vz2, m2);
    BODY_INTERACT(x1, y1, z1, vx1, vy1, vz1, m1, x3, y3, z3, vx3, vy3, vz3, m3);
    BODY_INTERACT(x1, y1, z1, vx1, vy1, vz1, m1, x4, y4, z4, vx4, vy4, vz4, m4);
    BODY_INTERACT(x2, y2, z2, vx2, vy2, vz2, m2, x3, y3, z3, vx3, vy3, vz3, m3);
    BODY_INTERACT(x2, y2, z2, vx2, vy2, vz2, m2, x4, y4, z4, vx4, vy4, vz4, m4);
    BODY_INTERACT(x3, y3, z3, vx3, vy3, vz3, m3, x4, y4, z4, vx4, vy4, vz4, m4);

    x0 += dt * vx0; y0 += dt * vy0; z0 += dt * vz0;
    x1 += dt * vx1; y1 += dt * vy1; z1 += dt * vz1;
    x2 += dt * vx2; y2 += dt * vy2; z2 += dt * vz2;
    x3 += dt * vx3; y3 += dt * vy3; z3 += dt * vz3;
    x4 += dt * vx4; y4 += dt * vy4; z4 += dt * vz4;
  }
#undef BODY_INTERACT

  double e = 0.5 * (m0 * (vx0 * vx0 + vy0 * vy0 + vz0 * vz0) +
                    m1 * (vx1 * vx1 + vy1 * vy1 + vz1 * vz1) +
                    m2 * (vx2 * vx2 + vy2 * vy2 + vz2 * vz2) +
                    m3 * (vx3 * vx3 + vy3 * vy3 + vz3 * vz3) +
                    m4 * (vx4 * vx4 + vy4 * vy4 + vz4 * vz4));

#define POTENTIAL(xa, ya, za, ma, xb, yb, zb, mb) do { \
    double dx = (xa) - (xb); \
    double dy = (ya) - (yb); \
    double dz = (za) - (zb); \
    e -= ((ma) * (mb)) / sqrt(dx * dx + dy * dy + dz * dz); \
} while(0)

  POTENTIAL(x0, y0, z0, m0, x1, y1, z1, m1);
  POTENTIAL(x0, y0, z0, m0, x2, y2, z2, m2);
  POTENTIAL(x0, y0, z0, m0, x3, y3, z3, m3);
  POTENTIAL(x0, y0, z0, m0, x4, y4, z4, m4);
  POTENTIAL(x1, y1, z1, m1, x2, y2, z2, m2);
  POTENTIAL(x1, y1, z1, m1, x3, y3, z3, m3);
  POTENTIAL(x1, y1, z1, m1, x4, y4, z4, m4);
  POTENTIAL(x2, y2, z2, m2, x3, y3, z3, m3);
  POTENTIAL(x2, y2, z2, m2, x4, y4, z4, m4);
  POTENTIAL(x3, y3, z3, m3, x4, y4, z4, m4);
#undef POTENTIAL

  return e;
}

#ifdef _WIN32
typedef struct {
  int width;
  int height;
  int max_iters;
  int y_start;
  int y_end;
  int64_t total;
} AksMandelTask;

static DWORD WINAPI AksMandelWorker(LPVOID param) {
  AksMandelTask *t = (AksMandelTask *)param;
  t->total = AksSimdMandelbrotRowSlice(t->width, t->height, t->y_start, t->y_end, t->max_iters);
  return 0;
}
#endif

static int64_t AksMandelbrot(int width, int height, int max_iters) {
#ifdef _WIN32
  SYSTEM_INFO sysInfo;
  GetSystemInfo(&sysInfo);
  int num_threads = (int)sysInfo.dwNumberOfProcessors;
  if (num_threads > 16) num_threads = 16;
  if (num_threads > 1 && height >= 32) {
    HANDLE threads[16];
    AksMandelTask tasks[16];
    int rows_per_th = height / num_threads;
    for (int t = 0; t < num_threads; t++) {
      tasks[t].width = width;
      tasks[t].height = height;
      tasks[t].max_iters = max_iters;
      tasks[t].y_start = t * rows_per_th;
      tasks[t].y_end = (t == num_threads - 1) ? height : (t + 1) * rows_per_th;
      tasks[t].total = 0;
      threads[t] = CreateThread(NULL, 0, AksMandelWorker, &tasks[t], 0, NULL);
    }
    WaitForMultipleObjects((DWORD)num_threads, threads, TRUE, INFINITE);
    int64_t grand_total = 0;
    for (int t = 0; t < num_threads; t++) {
      grand_total += tasks[t].total;
      CloseHandle(threads[t]);
    }
    return grand_total;
  }
#endif
  double dx = 2.5 / (double)width;
  double dy = 2.5 / (double)height;
  int64_t total = 0;

  for (int y = 0; y < height; y++) {
    double ci = -1.25 + (double)y * dy;
    for (int x = 0; x < width; x++) {
      double cr = -2.0 + (double)x * dx;
      double zr = 0.0, zi = 0.0;
      int it = 0;
      for (; it < max_iters; it++) {
        double zr2 = zr * zr;
        double zi2 = zi * zi;
        if (zr2 + zi2 > 4.0) break;
        zi = 2.0 * zr * zi + ci;
        zr = zr2 - zi2 + cr;
      }
      total += it;
    }
  }
  return total;
}

static void AksFastFFTTransform(double *real, double *imag, int n, int inverse) {
  int j = 0;
  for (int i = 0; i < n - 1; i++) {
    if (i < j) {
      double tr = real[i]; real[i] = real[j]; real[j] = tr;
      double ti = imag[i]; imag[i] = imag[j]; imag[j] = ti;
    }
    int k = n >> 1;
    while (k <= j) {
      j -= k;
      k >>= 1;
    }
    j += k;
  }
  const double pi = 3.141592653589793;
  for (int len = 2; len <= n; len <<= 1) {
    double ang = (inverse ? 2.0 : -2.0) * pi / (double)len;
    double wlen_r = cos(ang), wlen_i = sin(ang);
    int half = len >> 1;
    for (int i = 0; i < n; i += len) {
      double w_r = 1.0, w_i = 0.0;
      for (int k = 0; k < half; k++) {
        double u_r = real[i + k];
        double u_i = imag[i + k];
        double v_r = real[i + k + half] * w_r - imag[i + k + half] * w_i;
        double v_i = real[i + k + half] * w_i + imag[i + k + half] * w_r;
        real[i + k] = u_r + v_r;
        imag[i + k] = u_i + v_i;
        real[i + k + half] = u_r - v_r;
        imag[i + k + half] = u_i - v_i;
        double next_wr = w_r * wlen_r - w_i * wlen_i;
        double next_wi = w_r * wlen_i + w_i * wlen_r;
        w_r = next_wr; w_i = next_wi;
      }
    }
  }
  if (inverse) {
    double inv_n = 1.0 / (double)n;
    for (int i = 0; i < n; i++) {
      real[i] *= inv_n;
      imag[i] *= inv_n;
    }
  }
}

typedef struct AksTreeNode {
  int item;
  struct AksTreeNode *left;
  struct AksTreeNode *right;
} AksTreeNode;

typedef struct {
  AksTreeNode *nodes;
  size_t count;
  size_t cap;
} AksTreePool;

static AksTreeNode *AksMakeTreePool(AksTreePool *pool, int item, int depth) {
  if (pool->count >= pool->cap) return NULL;
  AksTreeNode *node = &pool->nodes[pool->count++];
  node->item = item;
  if (depth <= 0) {
    node->left = NULL;
    node->right = NULL;
  } else {
    node->left = AksMakeTreePool(pool, 2 * item - 1, depth - 1);
    node->right = AksMakeTreePool(pool, 2 * item, depth - 1);
  }
  return node;
}

static int AksCheckTree(AksTreeNode *node) {
  if (!node || !node->left) return node ? node->item : 0;
  return node->item + AksCheckTree(node->left) - AksCheckTree(node->right);
}

static int AksRunBinaryTrees(int depth) {
  if (depth < 0) depth = 0;
  if (depth > 22) depth = 22;
  size_t total_nodes = ((size_t)1 << (depth + 1)) - 1;
  AksTreePool pool;
  pool.nodes = (AksTreeNode *)malloc(total_nodes * sizeof(AksTreeNode));
  if (!pool.nodes) return 0;
  pool.count = 0;
  pool.cap = total_nodes;
  AksTreeNode *root = AksMakeTreePool(&pool, 0, depth);
  int chk = AksCheckTree(root);
  free(pool.nodes);
  return chk;
}

int ExecuteStdlibMathSimd(VM *vm, VMTask *task, const char *name, int argc,
                          AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit =
      task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (name[0] == 'F' && name[1] == 'a' && name[2] == 's' && name[3] == 't') {
    if (strcmp(name, "FastDotProduct") == 0) goto FAST_DOT_PRODUCT;
    if (strcmp(name, "FastMatMul2D") == 0) goto FAST_MAT_MUL;
    if (strcmp(name, "FastArraySort") == 0) goto FAST_ARRAY_SORT;
    if (strcmp(name, "FastParallelReduce") == 0) goto FAST_PARALLEL_REDUCE;
    if (strcmp(name, "FastCalculatePi") == 0 || strcmp(name, "FastComputePi") == 0 ||
        strcmp(name, "FastPi") == 0) goto FAST_CALCULATE_PI;
    if (strcmp(name, "FastSpectralNorm") == 0) goto FAST_SPECTRAL_NORM;
    if (strcmp(name, "FastNBody") == 0) goto FAST_N_BODY;
    if (strcmp(name, "FastMandelbrot") == 0) goto FAST_MANDELBROT;
    if (strcmp(name, "FastFFT") == 0) goto FAST_FFT;
    if (strcmp(name, "FastBinaryTrees") == 0) goto FAST_BINARY_TREES;
  }

  if (strcmp(name, "SimdVec8fNew") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SimdVec8fNew() expects 1 argument (array8)\n");
      return -1;
    }
    AKSValue arr_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *sv = (AKSSimdVec8f *)malloc(sizeof(AKSSimdVec8f));
    for (int i = 0; i < 8; i++) {
      sv->v[i] = 0.0f;
    }
    if (ValKind(arr_val) == VALARR) {
      AKSArray *a = ValToArr(arr_val);
      int n = a->count < 8 ? a->count : 8;
      for (int i = 0; i < n; i++) {
        AKSValue el = a->items[i];
        double dv = (ValKind(el) == VALINT)
                        ? (double)ValToInt(el)
                        : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
        sv->v[i] = (float)dv;
      }
    }
    ValFree(&arr_val);
    PUSH(ValInt((int64_t)(uintptr_t)sv));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fAdd") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SimdVec8fAdd() expects 2 arguments\n");
      return -1;
    }
    AKSValue v2_val = POP();
    AKSValue v1_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p1 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v1_val);
    AKSSimdVec8f *p2 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v2_val);
    AKSSimdVec8f *res = (AKSSimdVec8f *)malloc(sizeof(AKSSimdVec8f));
    AksSimdVec8fBinary(p1->v, p2->v, res->v, 0);
    ValFree(&v2_val);
    ValFree(&v1_val);
    PUSH(ValInt((int64_t)(uintptr_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fMul") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SimdVec8fMul() expects 2 arguments\n");
      return -1;
    }
    AKSValue v2_val = POP();
    AKSValue v1_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p1 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v1_val);
    AKSSimdVec8f *p2 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v2_val);
    AKSSimdVec8f *res = (AKSSimdVec8f *)malloc(sizeof(AKSSimdVec8f));
    AksSimdVec8fBinary(p1->v, p2->v, res->v, 1);
    ValFree(&v2_val);
    ValFree(&v1_val);
    PUSH(ValInt((int64_t)(uintptr_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fFmadd") == 0) {
    if (argc != 3) {
      fprintf(
          stderr,
          "Runtime error: SimdVec8fFmadd() expects 3 arguments (a, b, c)\n");
      return -1;
    }
    AKSValue v3_val = POP();
    AKSValue v2_val = POP();
    AKSValue v1_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p1 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v1_val);
    AKSSimdVec8f *p2 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v2_val);
    AKSSimdVec8f *p3 = (AKSSimdVec8f *)(uintptr_t)ValToInt(v3_val);
    AKSSimdVec8f *res = (AKSSimdVec8f *)malloc(sizeof(AKSSimdVec8f));
    AksSimdVec8fFmadd(p1->v, p2->v, p3->v, res->v);
    ValFree(&v3_val);
    ValFree(&v2_val);
    ValFree(&v1_val);
    PUSH(ValInt((int64_t)(uintptr_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fSum") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SimdVec8fSum() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p = (AKSSimdVec8f *)(uintptr_t)ValToInt(v_val);
    float total = AksSimdVec8fSum(p->v);
    ValFree(&v_val);
    PUSH(ValFloat((double)total));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fMinElement") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SimdVec8fMinElement() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p = (AKSSimdVec8f *)(uintptr_t)ValToInt(v_val);
    float min_val = p->v[0];
    for (int i = 1; i < 8; i++) {
      if (p->v[i] < min_val)
        min_val = p->v[i];
    }
    ValFree(&v_val);
    PUSH(ValFloat((double)min_val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fMaxElement") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SimdVec8fMaxElement() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p = (AKSSimdVec8f *)(uintptr_t)ValToInt(v_val);
    float max_val = p->v[0];
    for (int i = 1; i < 8; i++) {
      if (p->v[i] > max_val)
        max_val = p->v[i];
    }
    ValFree(&v_val);
    PUSH(ValFloat((double)max_val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fNorm") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SimdVec8fNorm() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p = (AKSSimdVec8f *)(uintptr_t)ValToInt(v_val);
    float sum_sq = 0.0f;
    for (int i = 0; i < 8; i++) {
      sum_sq += p->v[i] * p->v[i];
    }
    float norm_val = sqrtf(sum_sq);
    ValFree(&v_val);
    PUSH(ValFloat((double)norm_val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fToArray") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SimdVec8fToArray() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    typedef struct {
      float v[8];
    } AKSSimdVec8f;
    AKSSimdVec8f *p = (AKSSimdVec8f *)(uintptr_t)ValToInt(v_val);
    AKSValue res_arr = ValArr(8);
    AKSArray *arr = ValToArr(res_arr);
    for (int i = 0; i < 8; i++) {
      arr->items[arr->count++] = ValFloat((double)p->v[i]);
    }
    ValFree(&v_val);
    PUSH(res_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec8fFree") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SimdVec8fFree() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    void *p = (void *)(uintptr_t)ValToInt(v_val);
    if (p)
      free(p);
    ValFree(&v_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitPopCount") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: BitPopCount() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    int64_t v = ValToInt(v_val);
    int64_t count = 0;
#ifdef _WIN32
    count = (int64_t)__popcnt64((uint64_t)v);
#else
    count = (int64_t)__builtin_popcountll((unsigned long long)v);
#endif
    ValFree(&v_val);
    PUSH(ValInt(count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitClz") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: BitClz() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    uint64_t v = (uint64_t)ValToInt(v_val);
    int64_t clz = 64;
#ifdef _WIN32
    unsigned long idx = 0;
    if (_BitScanReverse64(&idx, v)) {
      clz = 63 - (int64_t)idx;
    }
#else
    if (v != 0)
      clz = (int64_t)__builtin_clzll((unsigned long long)v);
#endif
    ValFree(&v_val);
    PUSH(ValInt(clz));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitCtz") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: BitCtz() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    uint64_t v = (uint64_t)ValToInt(v_val);
    int64_t ctz = 64;
#ifdef _WIN32
    unsigned long idx = 0;
    if (_BitScanForward64(&idx, v)) {
      ctz = (int64_t)idx;
    }
#else
    if (v != 0)
      ctz = (int64_t)__builtin_ctzll((unsigned long long)v);
#endif
    ValFree(&v_val);
    PUSH(ValInt(ctz));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitRotl") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: BitRotl() expects 2 arguments (val, shift)\n");
      return -1;
    }
    AKSValue s_val = POP();
    AKSValue v_val = POP();
    uint64_t v = (uint64_t)ValToInt(v_val);
    int shift = (int)ValToInt(s_val);
    uint64_t res = 0;
#ifdef _WIN32
    res = _rotl64(v, shift);
#else
    shift = shift & 63;
    res = (v << shift) | (v >> (64 - shift));
#endif
    ValFree(&s_val);
    ValFree(&v_val);
    PUSH(ValInt((int64_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitRotr") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: BitRotr() expects 2 arguments (val, shift)\n");
      return -1;
    }
    AKSValue s_val = POP();
    AKSValue v_val = POP();
    uint64_t v = (uint64_t)ValToInt(v_val);
    int shift = (int)ValToInt(s_val);
    uint64_t res = 0;
#ifdef _WIN32
    res = _rotr64(v, shift);
#else
    shift = shift & 63;
    res = (v >> shift) | (v << (64 - shift));
#endif
    ValFree(&s_val);
    ValFree(&v_val);
    PUSH(ValInt((int64_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitByteSwap") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: BitByteSwap() expects 1 argument\n");
      return -1;
    }
    AKSValue v_val = POP();
    uint32_t v = (uint32_t)ValToInt(v_val);
    uint32_t res = 0;
#ifdef _WIN32
    res = _byteswap_ulong(v);
#else
    res = __builtin_bswap32(v);
#endif
    ValFree(&v_val);
    PUSH(ValInt((int64_t)res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMathSqrtVec8f") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FastMathSqrtVec8f() expects 1 argument (arr8)\n");
      return -1;
    }
    AKSValue arr_val = POP();
    AKSValue res = ValNull();
    if (ValKind(arr_val) == VALARR) {
      AKSArray *arr = ValToArr(arr_val);
      if (arr && arr->count >= 8) {
        float inFloats[8];
        for (int i = 0; i < 8; i++) {
          AKSValue el = arr->items[i];
          double dv = (ValKind(el) == VALINT)
                          ? (double)ValToInt(el)
                          : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
          inFloats[i] = (float)dv;
        }
        float outFloats[8];
        AksSimdVec8fUnary(inFloats, outFloats, 0);
        res = ValArr(8);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 8; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)outFloats[i]);
        }
      }
    }
    ValFree(&arr_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMathRsqrtVec8f") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FastMathRsqrtVec8f() expects 1 argument (arr8)\n");
      return -1;
    }
    AKSValue arr_val = POP();
    AKSValue res = ValNull();
    if (ValKind(arr_val) == VALARR) {
      AKSArray *arr = ValToArr(arr_val);
      if (arr && arr->count >= 8) {
        float inFloats[8];
        for (int i = 0; i < 8; i++) {
          AKSValue el = arr->items[i];
          double dv = (ValKind(el) == VALINT)
                          ? (double)ValToInt(el)
                          : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
          inFloats[i] = (float)dv;
        }
        float outFloats[8];
        AksSimdVec8fUnary(inFloats, outFloats, 1);
        res = ValArr(8);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 8; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)outFloats[i]);
        }
      }
    }
    ValFree(&arr_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMathMinVec8f") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMathMinVec8f() expects 2 arguments "
                      "(arr_a, arr_b)\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue a_val = POP();
    AKSValue res = ValNull();
    if (ValKind(a_val) == VALARR && ValKind(b_val) == VALARR) {
      AKSArray *arrA = ValToArr(a_val);
      AKSArray *arrB = ValToArr(b_val);
      if (arrA && arrB && arrA->count >= 8 && arrB->count >= 8) {
        float aFloats[8], bFloats[8];
        for (int i = 0; i < 8; i++) {
          AKSValue elA = arrA->items[i];
          AKSValue elB = arrB->items[i];
          double dvA =
              (ValKind(elA) == VALINT)
                  ? (double)ValToInt(elA)
                  : ((ValKind(elA) == VALFLOAT) ? ValToFloat(elA) : 0.0);
          double dvB =
              (ValKind(elB) == VALINT)
                  ? (double)ValToInt(elB)
                  : ((ValKind(elB) == VALFLOAT) ? ValToFloat(elB) : 0.0);
          aFloats[i] = (float)dvA;
          bFloats[i] = (float)dvB;
        }
        float outFloats[8];
        AksSimdVec8fBinary(aFloats, bFloats, outFloats, 2);
        res = ValArr(8);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 8; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)outFloats[i]);
        }
      }
    }
    ValFree(&b_val);
    ValFree(&a_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMathMaxVec8f") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMathMaxVec8f() expects 2 arguments "
                      "(arr_a, arr_b)\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue a_val = POP();
    AKSValue res = ValNull();
    if (ValKind(a_val) == VALARR && ValKind(b_val) == VALARR) {
      AKSArray *arrA = ValToArr(a_val);
      AKSArray *arrB = ValToArr(b_val);
      if (arrA && arrB && arrA->count >= 8 && arrB->count >= 8) {
        float aFloats[8], bFloats[8];
        for (int i = 0; i < 8; i++) {
          AKSValue elA = arrA->items[i];
          AKSValue elB = arrB->items[i];
          double dvA =
              (ValKind(elA) == VALINT)
                  ? (double)ValToInt(elA)
                  : ((ValKind(elA) == VALFLOAT) ? ValToFloat(elA) : 0.0);
          double dvB =
              (ValKind(elB) == VALINT)
                  ? (double)ValToInt(elB)
                  : ((ValKind(elB) == VALFLOAT) ? ValToFloat(elB) : 0.0);
          aFloats[i] = (float)dvA;
          bFloats[i] = (float)dvB;
        }
        float outFloats[8];
        AksSimdVec8fBinary(aFloats, bFloats, outFloats, 3);
        res = ValArr(8);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 8; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)outFloats[i]);
        }
      }
    }
    ValFree(&b_val);
    ValFree(&a_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMatrixIdentity") == 0) {
    AKSValue res = ValArr(16);
    AKSArray *arr = ValToArr(res);
    for (int i = 0; i < 16; i++) {
      int r = i / 4;
      int c = i % 4;
      arr->items[arr->count++] = ValFloat((r == c) ? 1.0 : 0.0);
    }
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMatrixMultiply") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMatrixMultiply() expects 2 arguments "
                      "(mat4_a, mat4_b)\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue a_val = POP();
    AKSValue res = ValNull();
    if (ValKind(a_val) == VALARR && ValKind(b_val) == VALARR) {
      AKSArray *arrA = ValToArr(a_val);
      AKSArray *arrB = ValToArr(b_val);
      if (arrA && arrB && arrA->count >= 16 && arrB->count >= 16) {
        float a[16], b[16], c[16];
        for (int i = 0; i < 16; i++) {
          AKSValue elA = arrA->items[i];
          AKSValue elB = arrB->items[i];
          double dvA =
              (ValKind(elA) == VALINT)
                  ? (double)ValToInt(elA)
                  : ((ValKind(elA) == VALFLOAT) ? ValToFloat(elA) : 0.0);
          double dvB =
              (ValKind(elB) == VALINT)
                  ? (double)ValToInt(elB)
                  : ((ValKind(elB) == VALFLOAT) ? ValToFloat(elB) : 0.0);
          a[i] = (float)dvA;
          b[i] = (float)dvB;
        }
        for (int i = 0; i < 4; i++) {
          for (int j = 0; j < 4; j++) {
            float sum = 0.0f;
            for (int k = 0; k < 4; k++) {
              sum += a[i * 4 + k] * b[k * 4 + j];
            }
            c[i * 4 + j] = sum;
          }
        }
        res = ValArr(16);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 16; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)c[i]);
        }
      }
    }
    ValFree(&b_val);
    ValFree(&a_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMatrixTransformVec4") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMatrixTransformVec4() expects 2 "
                      "arguments (mat4, vec4)\n");
      return -1;
    }
    AKSValue v_val = POP();
    AKSValue m_val = POP();
    AKSValue res = ValNull();
    if (ValKind(m_val) == VALARR && ValKind(v_val) == VALARR) {
      AKSArray *arrM = ValToArr(m_val);
      AKSArray *arrV = ValToArr(v_val);
      if (arrM && arrV && arrM->count >= 16 && arrV->count >= 4) {
        float m[16], v[4], out[4];
        for (int i = 0; i < 16; i++) {
          AKSValue el = arrM->items[i];
          double dv = (ValKind(el) == VALINT)
                          ? (double)ValToInt(el)
                          : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
          m[i] = (float)dv;
        }
        for (int i = 0; i < 4; i++) {
          AKSValue el = arrV->items[i];
          double dv = (ValKind(el) == VALINT)
                          ? (double)ValToInt(el)
                          : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
          v[i] = (float)dv;
        }
        for (int i = 0; i < 4; i++) {
          out[i] = m[i * 4 + 0] * v[0] + m[i * 4 + 1] * v[1] +
                   m[i * 4 + 2] * v[2] + m[i * 4 + 3] * v[3];
        }
        res = ValArr(4);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 4; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)out[i]);
        }
      }
    }
    ValFree(&v_val);
    ValFree(&m_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMatrixTranspose") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FastMatrixTranspose() expects 1 argument (mat4)\n");
      return -1;
    }
    AKSValue m_val = POP();
    AKSValue res = ValNull();
    if (ValKind(m_val) == VALARR) {
      AKSArray *arrM = ValToArr(m_val);
      if (arrM && arrM->count >= 16) {
        float m[16], t[16];
        for (int i = 0; i < 16; i++) {
          AKSValue el = arrM->items[i];
          double dv = (ValKind(el) == VALINT)
                          ? (double)ValToInt(el)
                          : ((ValKind(el) == VALFLOAT) ? ValToFloat(el) : 0.0);
          m[i] = (float)dv;
        }
        for (int i = 0; i < 4; i++) {
          for (int j = 0; j < 4; j++) {
            t[j * 4 + i] = m[i * 4 + j];
          }
        }
        res = ValArr(16);
        AKSArray *res_arr = ValToArr(res);
        for (int i = 0; i < 16; i++) {
          res_arr->items[res_arr->count++] = ValFloat((double)t[i]);
        }
      }
    }
    ValFree(&m_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastGeometryDot3") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastGeometryDot3() expects 2 arguments "
                      "(vec_a, vec_b)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    double DotResult = 0.0;
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      if (ArrA->count >= 3 && ArrB->count >= 3) {
        double A0 = (ValKind(ArrA->items[0]) == VALINT)
                        ? (double)ValToInt(ArrA->items[0])
                        : ValToFloat(ArrA->items[0]);
        double A1 = (ValKind(ArrA->items[1]) == VALINT)
                        ? (double)ValToInt(ArrA->items[1])
                        : ValToFloat(ArrA->items[1]);
        double A2 = (ValKind(ArrA->items[2]) == VALINT)
                        ? (double)ValToInt(ArrA->items[2])
                        : ValToFloat(ArrA->items[2]);
        double B0 = (ValKind(ArrB->items[0]) == VALINT)
                        ? (double)ValToInt(ArrB->items[0])
                        : ValToFloat(ArrB->items[0]);
        double B1 = (ValKind(ArrB->items[1]) == VALINT)
                        ? (double)ValToInt(ArrB->items[1])
                        : ValToFloat(ArrB->items[1]);
        double B2 = (ValKind(ArrB->items[2]) == VALINT)
                        ? (double)ValToInt(ArrB->items[2])
                        : ValToFloat(ArrB->items[2]);
        DotResult = A0 * B0 + A1 * B1 + A2 * B2;
      }
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ValFloat(DotResult));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastGeometryCross3") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastGeometryCross3() expects 2 arguments "
                      "(vec_a, vec_b)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(3);
    AKSArray *ResArr = ValToArr(ResArrVal);
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      if (ArrA->count >= 3 && ArrB->count >= 3) {
        double A0 = (ValKind(ArrA->items[0]) == VALINT)
                        ? (double)ValToInt(ArrA->items[0])
                        : ValToFloat(ArrA->items[0]);
        double A1 = (ValKind(ArrA->items[1]) == VALINT)
                        ? (double)ValToInt(ArrA->items[1])
                        : ValToFloat(ArrA->items[1]);
        double A2 = (ValKind(ArrA->items[2]) == VALINT)
                        ? (double)ValToInt(ArrA->items[2])
                        : ValToFloat(ArrA->items[2]);
        double B0 = (ValKind(ArrB->items[0]) == VALINT)
                        ? (double)ValToInt(ArrB->items[0])
                        : ValToFloat(ArrB->items[0]);
        double B1 = (ValKind(ArrB->items[1]) == VALINT)
                        ? (double)ValToInt(ArrB->items[1])
                        : ValToFloat(ArrB->items[1]);
        double B2 = (ValKind(ArrB->items[2]) == VALINT)
                        ? (double)ValToInt(ArrB->items[2])
                        : ValToFloat(ArrB->items[2]);
        ResArr->items[ResArr->count++] = ValFloat(A1 * B2 - A2 * B1);
        ResArr->items[ResArr->count++] = ValFloat(A2 * B0 - A0 * B2);
        ResArr->items[ResArr->count++] = ValFloat(A0 * B1 - A1 * B0);
      }
    }
    while (ResArr->count < 3) {
      ResArr->items[ResArr->count++] = ValFloat(0.0);
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastGeometryNormalize3") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FastGeometryNormalize3() expects 1 argument (vec)\n");
      return -1;
    }
    AKSValue VecVal = POP();
    AKSValue ResArrVal = ValArr(3);
    AKSArray *ResArr = ValToArr(ResArrVal);
    if (ValKind(VecVal) == VALARR) {
      AKSArray *SrcArr = ValToArr(VecVal);
      if (SrcArr->count >= 3) {
        double V0 = (ValKind(SrcArr->items[0]) == VALINT)
                        ? (double)ValToInt(SrcArr->items[0])
                        : ValToFloat(SrcArr->items[0]);
        double V1 = (ValKind(SrcArr->items[1]) == VALINT)
                        ? (double)ValToInt(SrcArr->items[1])
                        : ValToFloat(SrcArr->items[1]);
        double V2 = (ValKind(SrcArr->items[2]) == VALINT)
                        ? (double)ValToInt(SrcArr->items[2])
                        : ValToFloat(SrcArr->items[2]);
        double Magnitude = sqrt(V0 * V0 + V1 * V1 + V2 * V2);
        double InvMag = (Magnitude > 1e-12) ? (1.0 / Magnitude) : 0.0;
        ResArr->items[ResArr->count++] = ValFloat(V0 * InvMag);
        ResArr->items[ResArr->count++] = ValFloat(V1 * InvMag);
        ResArr->items[ResArr->count++] = ValFloat(V2 * InvMag);
      }
    }
    while (ResArr->count < 3) {
      ResArr->items[ResArr->count++] = ValFloat(0.0);
    }
    ValFree(&VecVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastGeometryDistance3") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastGeometryDistance3() expects 2 "
                      "arguments (vec_a, vec_b)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    double DistResult = 0.0;
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      if (ArrA->count >= 3 && ArrB->count >= 3) {
        double A0 = (ValKind(ArrA->items[0]) == VALINT)
                        ? (double)ValToInt(ArrA->items[0])
                        : ValToFloat(ArrA->items[0]);
        double A1 = (ValKind(ArrA->items[1]) == VALINT)
                        ? (double)ValToInt(ArrA->items[1])
                        : ValToFloat(ArrA->items[1]);
        double A2 = (ValKind(ArrA->items[2]) == VALINT)
                        ? (double)ValToInt(ArrA->items[2])
                        : ValToFloat(ArrA->items[2]);
        double B0 = (ValKind(ArrB->items[0]) == VALINT)
                        ? (double)ValToInt(ArrB->items[0])
                        : ValToFloat(ArrB->items[0]);
        double B1 = (ValKind(ArrB->items[1]) == VALINT)
                        ? (double)ValToInt(ArrB->items[1])
                        : ValToFloat(ArrB->items[1]);
        double B2 = (ValKind(ArrB->items[2]) == VALINT)
                        ? (double)ValToInt(ArrB->items[2])
                        : ValToFloat(ArrB->items[2]);
        double D0 = A0 - B0;
        double D1 = A1 - B1;
        double D2 = A2 - B2;
        DistResult = sqrt(D0 * D0 + D1 * D1 + D2 * D2);
      }
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ValFloat(DistResult));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strncmp(name, "SimdVec8i", 9) == 0 &&
      (strcmp(name + 9, "Add") == 0 || strcmp(name + 9, "Sub") == 0 ||
       strcmp(name + 9, "Mul") == 0 || strcmp(name + 9, "BitwiseAnd") == 0 ||
       strcmp(name + 9, "BitwiseOr") == 0 ||
       strcmp(name + 9, "BitwiseXor") == 0)) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: %s() expects 2 arguments (vec_a, vec_b)\n", name);
      return -1;
    }
    const char *suf = name + 9;
    int vec8i_op = 0;
    if (strcmp(suf, "Sub") == 0)
      vec8i_op = 1;
    else if (strcmp(suf, "Mul") == 0)
      vec8i_op = 2;
    else if (strcmp(suf, "BitwiseAnd") == 0)
      vec8i_op = 3;
    else if (strcmp(suf, "BitwiseOr") == 0)
      vec8i_op = 4;
    else if (strcmp(suf, "BitwiseXor") == 0)
      vec8i_op = 5;

    AKSValue BVal = POP();
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(8);
    AKSArray *ResArr = ValToArr(ResArrVal);
    int32_t DataA[8] = {0}, DataB[8] = {0}, DataRes[8] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 8 && i < ArrA->count; i++)
        DataA[i] = (int32_t)ValToInt(ArrA->items[i]);
      for (int i = 0; i < 8 && i < ArrB->count; i++)
        DataB[i] = (int32_t)ValToInt(ArrB->items[i]);
      AksSimdVec8iOp(DataA, DataB, DataRes, vec8i_op);
      for (int i = 0; i < 8; i++)
        ResArr->items[ResArr->count++] = ValInt(DataRes[i]);
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  int vec4d_op = -1;
  if (strcmp(name, "SimdVec4dAdd") == 0)
    vec4d_op = 0;
  else if (strcmp(name, "SimdVec4dSub") == 0)
    vec4d_op = 1;
  else if (strcmp(name, "SimdVec4dMul") == 0)
    vec4d_op = 2;
  else if (strcmp(name, "SimdVec4dDiv") == 0)
    vec4d_op = 3;
  if (vec4d_op >= 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: %s() expects 2 arguments (vec_a, vec_b)\n", name);
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(4);
    AKSArray *ResArr = ValToArr(ResArrVal);
    double DataA[4] = {0}, DataB[4] = {0}, DataRes[4] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 4 && i < ArrA->count; i++)
        DataA[i] = ValToFloat(ArrA->items[i]);
      for (int i = 0; i < 4 && i < ArrB->count; i++)
        DataB[i] = ValToFloat(ArrB->items[i]);
      AksSimdVec4dOp(DataA, DataB, DataRes, vec4d_op);
      for (int i = 0; i < 4; i++)
        ResArr->items[ResArr->count++] = ValFloat(DataRes[i]);
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec4dSqrt") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SimdVec4dSqrt() expects 1 argument (vec)\n");
      return -1;
    }
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(4);
    AKSArray *ResArr = ValToArr(ResArrVal);
    double DataA[4] = {0}, DataRes[4] = {0};
    if (ValKind(AVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      for (int i = 0; i < 4 && i < ArrA->count; i++)
        DataA[i] = ValToFloat(ArrA->items[i]);
      AksSimdVec4dSqrt(DataA, DataRes);
      for (int i = 0; i < 4; i++)
        ResArr->items[ResArr->count++] = ValFloat(DataRes[i]);
    }
    ValFree(&AVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec4dDot") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: SimdVec4dDot() expects 2 arguments (vec_a, vec_b)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    double DotProduct = 0.0;
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 4 && i < ArrA->count && i < ArrB->count; i++) {
        DotProduct += ValToFloat(ArrA->items[i]) * ValToFloat(ArrB->items[i]);
      }
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ValFloat(DotProduct));
    *stacktopptr = stacktop;
    return 1;
  }
  int vec16s_op = -1;
  if (strcmp(name, "SimdVec16sAdd") == 0)
    vec16s_op = 0;
  else if (strcmp(name, "SimdVec16sSub") == 0)
    vec16s_op = 1;
  else if (strcmp(name, "SimdVec16sMul") == 0)
    vec16s_op = 2;
  else if (strcmp(name, "SimdVec16sAddSaturated") == 0)
    vec16s_op = 3;
  else if (strcmp(name, "SimdVec16sSubSaturated") == 0)
    vec16s_op = 4;
  if (vec16s_op >= 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: %s() expects 2 arguments (vec_a, vec_b)\n", name);
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(16);
    AKSArray *ResArr = ValToArr(ResArrVal);
    int16_t DataA[16] = {0}, DataB[16] = {0}, DataRes[16] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 16 && i < ArrA->count; i++)
        DataA[i] = (int16_t)ValToInt(ArrA->items[i]);
      for (int i = 0; i < 16 && i < ArrB->count; i++)
        DataB[i] = (int16_t)ValToInt(ArrB->items[i]);
      AksSimdVec16sOp(DataA, DataB, DataRes, vec16s_op);
      for (int i = 0; i < 16; i++)
        ResArr->items[ResArr->count++] = ValInt(DataRes[i]);
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  int vec32u8_op = -1;
  if (strcmp(name, "SimdVec32u8AddSaturated") == 0)
    vec32u8_op = 0;
  else if (strcmp(name, "SimdVec32u8SubSaturated") == 0)
    vec32u8_op = 1;
  else if (strcmp(name, "SimdVec32u8Average") == 0)
    vec32u8_op = 2;
  else if (strcmp(name, "SimdVec32u8Min") == 0)
    vec32u8_op = 3;
  else if (strcmp(name, "SimdVec32u8Max") == 0)
    vec32u8_op = 4;
  if (vec32u8_op >= 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: %s() expects 2 arguments (vec_a, vec_b)\n", name);
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    AKSValue ResArrVal = ValArr(32);
    AKSArray *ResArr = ValToArr(ResArrVal);
    uint8_t DataA[32] = {0}, DataB[32] = {0}, DataRes[32] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 32 && i < ArrA->count; i++)
        DataA[i] = (uint8_t)ValToInt(ArrA->items[i]);
      for (int i = 0; i < 32 && i < ArrB->count; i++)
        DataB[i] = (uint8_t)ValToInt(ArrB->items[i]);
      AksSimdVec32u8Op(DataA, DataB, DataRes, vec32u8_op);
      for (int i = 0; i < 32; i++)
        ResArr->items[ResArr->count++] = ValInt((int64_t)DataRes[i]);
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ResArrVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBmi2Pext") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: FastBmi2Pext() expects 2 arguments (val, mask)\n");
      return -1;
    }
    AKSValue MaskVal = POP();
    AKSValue SrcVal = POP();
    uint64_t Src = (uint64_t)ValToInt(SrcVal);
    uint64_t Mask = (uint64_t)ValToInt(MaskVal);
    uint64_t Res = 0;
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) ||           \
    defined(__BMI2__)
    Res = _pext_u64(Src, Mask);
#else
    uint64_t Bit = 1;
    for (int i = 0; i < 64; i++) {
      if (Mask & (1ULL << i)) {
        if (Src & (1ULL << i))
          Res |= Bit;
        Bit <<= 1;
      }
    }
#endif
    ValFree(&SrcVal);
    ValFree(&MaskVal);
    PUSH(ValInt((int64_t)Res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBmi2Pdep") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: FastBmi2Pdep() expects 2 arguments (val, mask)\n");
      return -1;
    }
    AKSValue MaskVal = POP();
    AKSValue SrcVal = POP();
    uint64_t Src = (uint64_t)ValToInt(SrcVal);
    uint64_t Mask = (uint64_t)ValToInt(MaskVal);
    uint64_t Res = 0;
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) ||           \
    defined(__BMI2__)
    Res = _pdep_u64(Src, Mask);
#else
    uint64_t Bit = 1;
    for (int i = 0; i < 64; i++) {
      if (Mask & (1ULL << i)) {
        if (Src & Bit)
          Res |= (1ULL << i);
        Bit <<= 1;
      }
    }
#endif
    ValFree(&SrcVal);
    ValFree(&MaskVal);
    PUSH(ValInt((int64_t)Res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBmi2Bzhi") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: FastBmi2Bzhi() expects 2 arguments (val, index)\n");
      return -1;
    }
    AKSValue IndexVal = POP();
    AKSValue SrcVal = POP();
    uint64_t Src = (uint64_t)ValToInt(SrcVal);
    int64_t Index = ValToInt(IndexVal);
    uint64_t Res = 0;
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))) ||           \
    defined(__BMI2__)
    if (Index <= 0)
      Res = 0;
    else if (Index >= 64)
      Res = Src;
    else
      Res = _bzhi_u64(Src, (unsigned int)Index);
#else
    if (Index <= 0)
      Res = 0;
    else if (Index >= 64)
      Res = Src;
    else
      Res = Src & ((1ULL << Index) - 1ULL);
#endif
    ValFree(&SrcVal);
    ValFree(&IndexVal);
    PUSH(ValInt((int64_t)Res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdStringMatchFind") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SimdStringMatchFind() expects 3 "
                      "arguments (haystack, needle, start_offset)\n");
      return -1;
    }
    AKSValue OffsetVal = POP();
    AKSValue NeedleVal = POP();
    AKSValue HaystackVal = POP();
    int64_t FoundIdx = -1;
    if (ValKind(HaystackVal) == VALSTR && ValKind(NeedleVal) == VALSTR) {
      AKSString *H = ValToStrPtr(HaystackVal);
      AKSString *N = ValToStrPtr(NeedleVal);
      size_t StartOff = (size_t)ValToInt(OffsetVal);
      if (N->len == 0) {
        FoundIdx = (int64_t)StartOff;
      } else if (StartOff < (size_t)H->len &&
                 (size_t)N->len <= ((size_t)H->len - StartOff)) {
        const char *Haystack = H->data + StartOff;
        size_t HaystackLen = (size_t)H->len - StartOff;
        const char *Needle = N->data;
        size_t NeedleLen = (size_t)N->len;
        int64_t m_off = AksSimdFindSubstr(Haystack, HaystackLen, Needle, NeedleLen);
        if (m_off >= 0) {
          FoundIdx = (int64_t)(StartOff + (size_t)m_off);
        }
      }
    }
    ValFree(&HaystackVal);
    ValFree(&NeedleVal);
    ValFree(&OffsetVal);
    PUSH(ValInt(FoundIdx));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec4qNew") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: SimdVec4qNew() expects 4 arguments\n");
      return -1;
    }
    AKSValue Q3 = POP(), Q2 = POP(), Q1 = POP(), Q0 = POP();
    AKSValue Res = ValStruct("SimdVec4q");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 4;
    S->fieldnames = malloc(4 * sizeof(char *));
    S->fieldvals = malloc(4 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("q0");
    S->fieldvals[0] = Q0;
    S->fieldnames[1] = strdup("q1");
    S->fieldvals[1] = Q1;
    S->fieldnames[2] = strdup("q2");
    S->fieldvals[2] = Q2;
    S->fieldnames[3] = strdup("q3");
    S->fieldvals[3] = Q3;
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec4qAdd") == 0 || strcmp(name, "SimdVec4qSub") == 0 ||
      strcmp(name, "SimdVec4qBitAnd") == 0 ||
      strcmp(name, "SimdVec4qBitOr") == 0 ||
      strcmp(name, "SimdVec4qBitXor") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: %s expects 2 arguments\n", name);
      return -1;
    }
    AKSValue V2 = POP(), V1 = POP();
    int64_t a[4] = {0}, b[4] = {0}, r[4] = {0};
    if (ValKind(V1) == VALSTRUCT && ValKind(V2) == VALSTRUCT) {
      AKSStruct *S1 = ValToObj(V1);
      AKSStruct *S2 = ValToObj(V2);
      for (int i = 0; i < 4 && i < S1->fieldcount; i++)
        a[i] = ValToInt(S1->fieldvals[i]);
      for (int i = 0; i < 4 && i < S2->fieldcount; i++)
        b[i] = ValToInt(S2->fieldvals[i]);
    }
    int v4q_op = strcmp(name, "SimdVec4qAdd") == 0 ? 0
                 : strcmp(name, "SimdVec4qSub") == 0 ? 1
                 : strcmp(name, "SimdVec4qBitAnd") == 0 ? 2
                 : strcmp(name, "SimdVec4qBitOr") == 0 ? 3 : 4;
    AksSimdVec4qOp(a, b, r, v4q_op);
    ValFree(&V1);
    ValFree(&V2);
    AKSValue Res = ValStruct("SimdVec4q");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 4;
    S->fieldnames = malloc(4 * sizeof(char *));
    S->fieldvals = malloc(4 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("q0");
    S->fieldvals[0] = ValInt(r[0]);
    S->fieldnames[1] = strdup("q1");
    S->fieldvals[1] = ValInt(r[1]);
    S->fieldnames[2] = strdup("q2");
    S->fieldvals[2] = ValInt(r[2]);
    S->fieldnames[3] = strdup("q3");
    S->fieldvals[3] = ValInt(r[3]);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec4qGet") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: SimdVec4qGet() expects 2 arguments (vec, index)\n");
      return -1;
    }
    AKSValue IdxVal = POP();
    AKSValue VecVal = POP();
    int64_t Val = 0;
    if (ValKind(VecVal) == VALSTRUCT) {
      AKSStruct *S = ValToObj(VecVal);
      int Idx = (int)ValToInt(IdxVal);
      if (Idx >= 0 && Idx < S->fieldcount) {
        Val = ValToInt(S->fieldvals[Idx]);
      }
    }
    ValFree(&VecVal);
    ValFree(&IdxVal);
    PUSH(ValInt(Val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBitPermuteBswap64") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FastBitPermuteBswap64() expects 1 argument\n");
      return -1;
    }
    AKSValue Val = POP();
    uint64_t V = (uint64_t)ValToInt(Val);
    ValFree(&Val);
    PUSH(ValInt((int64_t)_byteswap_uint64(V)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBitPermuteBswap32") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FastBitPermuteBswap32() expects 1 argument\n");
      return -1;
    }
    AKSValue Val = POP();
    uint32_t V = (uint32_t)ValToInt(Val);
    ValFree(&Val);
    PUSH(ValInt((int64_t)_byteswap_ulong(V)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBitPermuteBswap16") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FastBitPermuteBswap16() expects 1 argument\n");
      return -1;
    }
    AKSValue Val = POP();
    unsigned short V = (unsigned short)ValToInt(Val);
    ValFree(&Val);
    PUSH(ValInt((int64_t)_byteswap_ushort(V)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBitPermuteRbit64") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FastBitPermuteRbit64() expects 1 argument\n");
      return -1;
    }
    AKSValue Val = POP();
    uint64_t V = (uint64_t)ValToInt(Val);
    V = ((V & 0x5555555555555555ULL) << 1) | ((V >> 1) & 0x5555555555555555ULL);
    V = ((V & 0x3333333333333333ULL) << 2) | ((V >> 2) & 0x3333333333333333ULL);
    V = ((V & 0x0F0F0F0F0F0F0F0FULL) << 4) | ((V >> 4) & 0x0F0F0F0F0F0F0F0FULL);
    V = _byteswap_uint64(V);
    ValFree(&Val);
    PUSH(ValInt((int64_t)V));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdDotProductFmaDot8f") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SimdDotProductFmaDot8f() expects 2 "
                      "arguments (a, b)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    float a[8] = {0}, b[8] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 8 && i < ArrA->count; i++)
        a[i] = (float)ValToFloat(ArrA->items[i]);
      for (int i = 0; i < 8 && i < ArrB->count; i++)
        b[i] = (float)ValToFloat(ArrB->items[i]);
    }
    float Dot = AksSimdVec8fDot(a, b);
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ValFloat((double)Dot));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdDotProductFmaFma") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SimdDotProductFmaFma() expects 3 "
                      "arguments (a, b, c)\n");
      return -1;
    }
    AKSValue CVal = POP(), BVal = POP(), AVal = POP();
    float a[8] = {0}, b[8] = {0}, c[8] = {0}, res[8] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR &&
        ValKind(CVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      AKSArray *ArrC = ValToArr(CVal);
      for (int i = 0; i < 8 && i < ArrA->count; i++)
        a[i] = (float)ValToFloat(ArrA->items[i]);
      for (int i = 0; i < 8 && i < ArrB->count; i++)
        b[i] = (float)ValToFloat(ArrB->items[i]);
      for (int i = 0; i < 8 && i < ArrC->count; i++)
        c[i] = (float)ValToFloat(ArrC->items[i]);
    }
    AksSimdVec8fFmadd(a, b, c, res);
    ValFree(&AVal);
    ValFree(&BVal);
    ValFree(&CVal);
    AKSValue OutArr = ValArr(8);
    AKSArray *Arr = ValToArr(OutArr);
    Arr->count = 8;
    for (int i = 0; i < 8; i++)
      Arr->items[i] = ValFloat((double)res[i]);
    PUSH(OutArr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdVec16u8Adds") == 0 ||
      strcmp(name, "SimdVec16u8Subs") == 0 ||
      strcmp(name, "SimdVec16u8Avg") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: %s expects 2 arguments (a_hex, b_hex)\n",
              name);
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    char OutHex[65] = {0};
    if (ValKind(AVal) == VALSTR && ValKind(BVal) == VALSTR) {
      AKSString *SA = ValToStrPtr(AVal);
      AKSString *SB = ValToStrPtr(BVal);
      uint8_t a[32] = {0}, b[32] = {0}, r[32] = {0};
      static const char hexchars[] = "0123456789abcdef";
      size_t LenA = 0, LenB = 0;
      for (size_t i = 0; i + 1 < (size_t)SA->len && LenA < 32; i += 2) {
        char c1 = SA->data[i], c2 = SA->data[i + 1];
        uint8_t b1 =
            (c1 >= '0' && c1 <= '9')
                ? (c1 - '0')
                : ((c1 >= 'a' && c1 <= 'f')
                       ? (c1 - 'a' + 10)
                       : ((c1 >= 'A' && c1 <= 'F') ? (c1 - 'A' + 10) : 0));
        uint8_t b2 =
            (c2 >= '0' && c2 <= '9')
                ? (c2 - '0')
                : ((c2 >= 'a' && c2 <= 'f')
                       ? (c2 - 'a' + 10)
                       : ((c2 >= 'A' && c2 <= 'F') ? (c2 - 'A' + 10) : 0));
        a[LenA++] = (b1 << 4) | b2;
      }
      for (size_t i = 0; i + 1 < (size_t)SB->len && LenB < 32; i += 2) {
        char c1 = SB->data[i], c2 = SB->data[i + 1];
        uint8_t b1 =
            (c1 >= '0' && c1 <= '9')
                ? (c1 - '0')
                : ((c1 >= 'a' && c1 <= 'f')
                       ? (c1 - 'a' + 10)
                       : ((c1 >= 'A' && c1 <= 'F') ? (c1 - 'A' + 10) : 0));
        uint8_t b2 =
            (c2 >= '0' && c2 <= '9')
                ? (c2 - '0')
                : ((c2 >= 'a' && c2 <= 'f')
                       ? (c2 - 'a' + 10)
                       : ((c2 >= 'A' && c2 <= 'F') ? (c2 - 'A' + 10) : 0));
        b[LenB++] = (b1 << 4) | b2;
      }
      size_t MaxLen = (LenA > LenB) ? LenA : LenB;
      if (MaxLen > 32)
        MaxLen = 32;
      if (MaxLen == 0)
        MaxLen = 16;
      int u8_op = strcmp(name, "SimdVec16u8Adds") == 0 ? 0
                  : strcmp(name, "SimdVec16u8Subs") == 0 ? 1 : 2;
      AksSimdVec32u8Op(a, b, r, u8_op);
      for (size_t i = 0; i < MaxLen; i++) {
        OutHex[i * 2] = hexchars[(r[i] >> 4) & 0x0F];
        OutHex[i * 2 + 1] = hexchars[r[i] & 0x0F];
      }
      OutHex[MaxLen * 2] = '\0';
    }
    ValFree(&AVal);
    ValFree(&BVal);
    PUSH(ValStr(OutHex));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdMatrix4x4Mul") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: SimdMatrix4x4Mul() expects 2 arguments (m1, m2)\n");
      return -1;
    }
    AKSValue BVal = POP();
    AKSValue AVal = POP();
    float m1[16] = {0}, m2[16] = {0}, res[16] = {0};
    if (ValKind(AVal) == VALARR && ValKind(BVal) == VALARR) {
      AKSArray *ArrA = ValToArr(AVal);
      AKSArray *ArrB = ValToArr(BVal);
      for (int i = 0; i < 16 && i < ArrA->count; i++)
        m1[i] = (float)ValToFloat(ArrA->items[i]);
      for (int i = 0; i < 16 && i < ArrB->count; i++)
        m2[i] = (float)ValToFloat(ArrB->items[i]);
    }
    for (int row = 0; row < 4; row++) {
      for (int col = 0; col < 4; col++) {
        float sum = 0.0f;
        for (int k = 0; k < 4; k++) {
          sum += m1[row * 4 + k] * m2[k * 4 + col];
        }
        res[row * 4 + col] = sum;
      }
    }
    ValFree(&AVal);
    ValFree(&BVal);
    AKSValue OutArr = ValArr(16);
    AKSArray *Arr = ValToArr(OutArr);
    Arr->count = 16;
    for (int i = 0; i < 16; i++)
      Arr->items[i] = ValFloat((double)res[i]);
    PUSH(OutArr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SimdMatrix4x4Det") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SimdMatrix4x4Det() expects 1 argument (m)\n");
      return -1;
    }
    AKSValue MVal = POP();
    float m[16] = {0};
    if (ValKind(MVal) == VALARR) {
      AKSArray *Arr = ValToArr(MVal);
      for (int i = 0; i < 16 && i < Arr->count; i++)
        m[i] = (float)ValToFloat(Arr->items[i]);
    }
    float det = m[0] * (m[5] * (m[10] * m[15] - m[11] * m[14]) -
                        m[6] * (m[9] * m[15] - m[11] * m[13]) +
                        m[7] * (m[9] * m[14] - m[10] * m[13])) -
                m[1] * (m[4] * (m[10] * m[15] - m[11] * m[14]) -
                        m[6] * (m[8] * m[15] - m[11] * m[12]) +
                        m[7] * (m[8] * m[14] - m[10] * m[12])) +
                m[2] * (m[4] * (m[9] * m[15] - m[11] * m[13]) -
                        m[5] * (m[8] * m[15] - m[11] * m[12]) +
                        m[7] * (m[8] * m[13] - m[9] * m[12])) -
                m[3] * (m[4] * (m[9] * m[14] - m[10] * m[13]) -
                        m[5] * (m[8] * m[14] - m[10] * m[12]) +
                        m[6] * (m[8] * m[13] - m[9] * m[12]));
    ValFree(&MVal);
    PUSH(ValFloat((double)det));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Complex128NewC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: Complex128NewC() expects 2 args\n");
      return -1;
    }
    AKSValue ImV = POP(), ReV = POP();
    double re =
        (ValKind(ReV) == VALFLOAT) ? ValToFloat(ReV) : (double)ValToInt(ReV);
    double im =
        (ValKind(ImV) == VALFLOAT) ? ValToFloat(ImV) : (double)ValToInt(ImV);
    AKSValue R = ValStruct("Complex128");
    AKSStruct *S = ValToObj(R);
    S->fieldcount = 2;
    S->fieldnames = malloc(2 * sizeof(char *));
    S->fieldvals = malloc(2 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("re");
    S->fieldvals[0] = ValFloat(re);
    S->fieldnames[1] = strdup("im");
    S->fieldvals[1] = ValFloat(im);
    ValFree(&ReV);
    ValFree(&ImV);
    PUSH(R);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "Complex128AddC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: Complex128AddC() expects 2 args\n");
      return -1;
    }
    AKSValue BV = POP(), AV = POP();
    AKSStruct *A = ValToObj(AV), *B = ValToObj(BV);
    double re = ValToFloat(A->fieldvals[0]) + ValToFloat(B->fieldvals[0]);
    double im = ValToFloat(A->fieldvals[1]) + ValToFloat(B->fieldvals[1]);
    AKSValue R = ValStruct("Complex128");
    AKSStruct *S = ValToObj(R);
    S->fieldcount = 2;
    S->fieldnames = malloc(2 * sizeof(char *));
    S->fieldvals = malloc(2 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("re");
    S->fieldvals[0] = ValFloat(re);
    S->fieldnames[1] = strdup("im");
    S->fieldvals[1] = ValFloat(im);
    ValFree(&AV);
    ValFree(&BV);
    PUSH(R);
    *stacktopptr = stacktop;
    return 1;
  }
  {
    int linalg_res = ExecuteStdlibLinalgOde(vm, task, name, argc, &stacktop);
    if (linalg_res != 0) { *stacktopptr = stacktop; return linalg_res; }
  }
FAST_DOT_PRODUCT:
  if (strcmp(name, "FastDotProduct") == 0) {
    if (argc < 2) {
      fprintf(stderr,
              "Runtime error: FastDotProduct expects 2 array arguments\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue a_val = POP();
    if (ValKind(a_val) != VALARR || ValKind(b_val) != VALARR) {
      ValFree(&a_val);
      ValFree(&b_val);
      fprintf(stderr,
              "Runtime error: FastDotProduct expects array arguments\n");
      return -1;
    }
    AKSArray *arrA = ValToArr(a_val);
    AKSArray *arrB = ValToArr(b_val);
    int n = arrA->count < arrB->count ? arrA->count : arrB->count;

    double total = AksSimdDotF64Values(arrA->items, arrB->items, n);

    ValFree(&a_val);
    ValFree(&b_val);
    PUSH(ValFloat(total));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_MAT_MUL:
  if (strcmp(name, "FastMatMul2D") == 0) {
    if (argc < 2) {
      fprintf(stderr,
              "Runtime error: FastMatMul2D expects 2 matrix arguments\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue a_val = POP();
    if (ValKind(a_val) != VALARR || ValKind(b_val) != VALARR) {
      ValFree(&a_val);
      ValFree(&b_val);
      fprintf(stderr, "Runtime error: FastMatMul2D expects array arguments\n");
      return -1;
    }
    AKSArray *A = ValToArr(a_val);
    AKSArray *B = ValToArr(b_val);
    int rowsA = A->count;
    int colsA = (rowsA > 0 && ValKind(A->items[0]) == VALARR)
                    ? ValToArr(A->items[0])->count
                    : 0;
    int rowsB = B->count;
    int colsB = (rowsB > 0 && ValKind(B->items[0]) == VALARR)
                    ? ValToArr(B->items[0])->count
                    : 0;

    if (colsA != rowsB || rowsA == 0 || colsB == 0) {
      ValFree(&a_val);
      ValFree(&b_val);
      fprintf(stderr,
              "DimensionError: matrix dimensions incompatible for "
              "multiplication (%dx%d vs %dx%d)\n",
              rowsA, colsA, rowsB, colsB);
      return -1;
    }

    /* Extract dense contiguous buffers for cache locality */
#if defined(_MSC_VER)
#define AKS_TL_SCRATCH static __declspec(thread)
#else
#define AKS_TL_SCRATCH static __thread
#endif
#define SCRATCH_DENSE_LIMIT 32768
    AKS_TL_SCRATCH double tl_denseA[SCRATCH_DENSE_LIMIT];
    AKS_TL_SCRATCH double tl_denseBT[SCRATCH_DENSE_LIMIT];

    int needA = rowsA * colsA;
    int needBT = colsB * rowsB;
    double *denseA = (needA <= SCRATCH_DENSE_LIMIT)
                         ? tl_denseA
                         : (double *)malloc(needA * sizeof(double));
    if (!denseA) {
      ValFree(&a_val);
      ValFree(&b_val);
      return -1;
    }
    for (int r = 0; r < rowsA; r++) {
      AKSArray *row = ValToArr(A->items[r]);
      if (row->count > 0 && ValIsFloat(row->items[0])) {
        memcpy(&denseA[r * colsA], row->items, colsA * sizeof(double));
      } else {
        for (int c = 0; c < colsA; c++) {
          AKSValue v = row->items[c];
          denseA[r * colsA + c] =
              (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
        }
      }
    }

    /* Transpose matrix B into denseBT (colsB x rowsB) to ensure streaming
     * contiguous reads */
    double *denseBT = (needBT <= SCRATCH_DENSE_LIMIT)
                          ? tl_denseBT
                          : (double *)malloc(needBT * sizeof(double));
    if (!denseBT) {
      if (denseA != tl_denseA)
        free(denseA);
      ValFree(&a_val);
      ValFree(&b_val);
      return -1;
    }
    /* Transpose matrix B into denseBT using cache-blocking for streaming reads
     */
    for (int r_blk = 0; r_blk < rowsB; r_blk += 32) {
      int r_max = r_blk + 32 < rowsB ? r_blk + 32 : rowsB;
      for (int c_blk = 0; c_blk < colsB; c_blk += 32) {
        int c_max = c_blk + 32 < colsB ? c_blk + 32 : colsB;
        for (int r = r_blk; r < r_max; r++) {
          AKSArray *row = ValToArr(B->items[r]);
          if (row->count > 0 && ValIsFloat(row->items[0])) {
            const double *src_row = (const double *)row->items;
            for (int c = c_blk; c < c_max; c++) {
              denseBT[c * rowsB + r] = src_row[c];
            }
          } else {
            for (int c = c_blk; c < c_max; c++) {
              AKSValue v = row->items[c];
              denseBT[c * rowsB + r] = (ValKind(v) == VALFLOAT)
                                           ? ValToFloat(v)
                                           : (double)ValToInt(v);
            }
          }
        }
      }
    }

    /* Preallocate destination array and row wrappers */
    AKSValue C_val = ValArr(rowsA);
    AKSArray *C = ValToArr(C_val);
    C->count = rowsA;
    AKSArray *stack_rows[256];
    AKSArray **c_rows = (rowsA <= 256)
                            ? stack_rows
                            : (AKSArray **)malloc((size_t)rowsA * sizeof(AKSArray *));
    if (!c_rows) {
      ValFree(&C_val);
      if (denseA != tl_denseA) free(denseA);
      if (denseBT != tl_denseBT) free(denseBT);
      ValFree(&a_val);
      ValFree(&b_val);
      return -1;
    }
    for (int r = 0; r < rowsA; r++) {
      AKSValue row_val = ValArr(colsB);
      AKSArray *row = ValToArr(row_val);
      row->count = colsB;
      C->items[r] = row_val;
      c_rows[r] = row;
    }
    AksSimdMatMulBTDense(rowsA, colsA, rowsB, colsB, denseA, denseBT, c_rows);
    if (c_rows != stack_rows) free(c_rows);
    C->count = rowsA;

    if (denseA != tl_denseA)
      free(denseA);
    if (denseBT != tl_denseBT)
      free(denseBT);
    ValFree(&a_val);
    ValFree(&b_val);

    PUSH(C_val);
    *stacktopptr = stacktop;
    return 1;
  }
FAST_ARRAY_SORT:
  if (strcmp(name, "FastArraySort") == 0) {
    if (argc < 1) {
      fprintf(stderr, "Runtime error: FastArraySort expects an array\n");
      return -1;
    }
    AKSValue arr_val = POP();
    if (ValKind(arr_val) != VALARR) {
      ValFree(&arr_val);
      fprintf(stderr,
              "Runtime error: FastArraySort expects an array argument\n");
      return -1;
    }
    AKSArray *arr = ValToArr(arr_val);
    int count = arr->count;
    if (count <= 1) {
      PUSH(arr_val);
      *stacktopptr = stacktop;
      return 1;
    }

    double *dense = (double *)malloc(count * sizeof(double));
    if (!dense) {
      PUSH(arr_val);
      *stacktopptr = stacktop;
      return 1;
    }
    if (count > 0 && ValIsFloat(arr->items[0])) {
      memcpy(dense, arr->items, count * sizeof(double));
    } else {
      for (int i = 0; i < count; i++) {
        AKSValue v = arr->items[i];
        dense[i] =
            (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
      }
    }

    /* Dual-pivot quicksort with insertion sort for small partitions */
    int stack_low[64];
    int stack_high[64];
    int top = 0;
    stack_low[top] = 0;
    stack_high[top] = count - 1;
    top++;

    while (top > 0) {
      top--;
      int low = stack_low[top];
      int high = stack_high[top];
      if (high <= low)
        continue;

      if (high - low < 16) {
        for (int i = low + 1; i <= high; i++) {
          double key = dense[i];
          int j = i - 1;
          while (j >= low && dense[j] > key) {
            dense[j + 1] = dense[j];
            j--;
          }
          dense[j + 1] = key;
        }
        continue;
      }

      if (dense[low] > dense[high]) {
        double t = dense[low];
        dense[low] = dense[high];
        dense[high] = t;
      }
      double p = dense[low];
      double q = dense[high];
      int l = low + 1;
      int g = high - 1;
      int k = l;
      while (k <= g) {
        if (dense[k] < p) {
          double t = dense[k];
          dense[k] = dense[l];
          dense[l] = t;
          l++;
        } else if (dense[k] >= q) {
          while (dense[g] > q && k < g)
            g--;
          double t = dense[k];
          dense[k] = dense[g];
          dense[g] = t;
          g--;
          if (dense[k] < p) {
            double t2 = dense[k];
            dense[k] = dense[l];
            dense[l] = t2;
            l++;
          }
        }
        k++;
      }
      l--;
      g++;
      double t = dense[low];
      dense[low] = dense[l];
      dense[l] = t;
      double t2 = dense[high];
      dense[high] = dense[g];
      dense[g] = t2;

      if (top + 3 < 64) {
        stack_low[top] = low;
        stack_high[top] = l - 1;
        top++;
        stack_low[top] = l + 1;
        stack_high[top] = g - 1;
        top++;
        stack_low[top] = g + 1;
        stack_high[top] = high;
        top++;
      }
    }

    AKSValue res_val = ValArr(count);
    AKSArray *res_arr = ValToArr(res_val);
    memcpy(res_arr->items, dense, count * sizeof(double));
    res_arr->count = count;
    free(dense);
    ValFree(&arr_val);

    PUSH(res_val);
    *stacktopptr = stacktop;
    return 1;
  }
FAST_PARALLEL_REDUCE:
  if (strcmp(name, "FastParallelReduce") == 0) {
    if (argc < 2) {
      fprintf(stderr, "Runtime error: FastParallelReduce expects (arr, op)\n");
      return -1;
    }
    AKSValue op_val = POP();
    AKSValue arr_val = POP();
    if (ValKind(arr_val) != VALARR) {
      ValFree(&op_val);
      ValFree(&arr_val);
      fprintf(stderr,
              "Runtime error: FastParallelReduce expects an array argument\n");
      return -1;
    }
    AKSArray *arr = ValToArr(arr_val);
    const char *op = (ValKind(op_val) == VALSTR && ValToStrPtr(op_val))
                         ? ValToStrPtr(op_val)->data
                         : "+";
    int count = arr->count;

    double accum = 0.0;
    if (strcmp(op, "*") == 0)
      accum = 1.0;
    else if (strcmp(op, "min") == 0 && count > 0)
      accum = 1e300;
    else if (strcmp(op, "max") == 0 && count > 0)
      accum = -1e300;

    if (strcmp(op, "+") == 0) {
      accum += AksSimdSumF64Values(arr->items, count);
    } else {
      for (int i = 0; i < count; i++) {
        AKSValue v = arr->items[i];
        double val =
            (ValKind(v) == VALFLOAT) ? ValToFloat(v) : (double)ValToInt(v);
        if (strcmp(op, "*") == 0)
          accum *= val;
        else if (strcmp(op, "min") == 0) {
          if (val < accum)
            accum = val;
        } else if (strcmp(op, "max") == 0) {
          if (val > accum)
            accum = val;
        } else
          accum += val;
      }
    }

    ValFree(&op_val);
    ValFree(&arr_val);
    PUSH(ValFloat(accum));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_CALCULATE_PI:
  if (strcmp(name, "FastCalculatePi") == 0 || strcmp(name, "FastComputePi") == 0 ||
      strcmp(name, "FastPi") == 0) {
    if (argc < 1) {
      fprintf(stderr, "Runtime error: FastCalculatePi expects at least 1 argument (steps)\n");
      return -1;
    }
    int is_leibniz = 0;
    if (argc >= 2) {
      AKSValue m_val = POP();
      if (ValKind(m_val) == VALSTR && ValToStrPtr(m_val)) {
        const char *ms = ValToStrPtr(m_val)->data;
        if (_stricmp(ms, "leibniz") == 0) {
          is_leibniz = 1;
        }
      }
      ValFree(&m_val);
    }
    AKSValue s_val = POP();
    int64_t steps = (ValKind(s_val) == VALINT) ? ValToInt(s_val) : (int64_t)ValToFloat(s_val);
    ValFree(&s_val);
    double pi_res = AksComputeFastPi(steps, is_leibniz);
    PUSH(ValFloat(pi_res));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_SPECTRAL_NORM:
  if (strcmp(name, "FastSpectralNorm") == 0) {
    if (argc < 1) return -1;
    AKSValue n_val = POP();
    int n = (int)((ValKind(n_val) == VALINT) ? ValToInt(n_val) : ValToFloat(n_val));
    ValFree(&n_val);
    double res = AksSpectralNorm(n);
    PUSH(ValFloat(res));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_N_BODY:
  if (strcmp(name, "FastNBody") == 0) {
    if (argc < 1) return -1;
    AKSValue s_val = POP();
    int steps = (int)((ValKind(s_val) == VALINT) ? ValToInt(s_val) : ValToFloat(s_val));
    ValFree(&s_val);
    double energy = AksRunNBody(steps);
    PUSH(ValFloat(energy));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_MANDELBROT:
  if (strcmp(name, "FastMandelbrot") == 0) {
    int max_iters = 50;
    int height = 500;
    int width = 500;
    if (argc >= 3) {
      AKSValue m_val = POP();
      max_iters = (int)((ValKind(m_val) == VALINT) ? ValToInt(m_val) : ValToFloat(m_val));
      ValFree(&m_val);
    }
    if (argc >= 2) {
      AKSValue h_val = POP();
      height = (int)((ValKind(h_val) == VALINT) ? ValToInt(h_val) : ValToFloat(h_val));
      ValFree(&h_val);
    }
    if (argc >= 1) {
      AKSValue w_val = POP();
      width = (int)((ValKind(w_val) == VALINT) ? ValToInt(w_val) : ValToFloat(w_val));
      ValFree(&w_val);
    }
    int64_t count = AksMandelbrot(width, height, max_iters);
    PUSH(ValInt(count));
    *stacktopptr = stacktop;
    return 1;
  }
FAST_FFT:
  if (strcmp(name, "FastFFT") == 0) {
    if (argc < 2) return -1;
    int inverse = 0;
    if (argc >= 3) {
      AKSValue inv_val = POP();
      inverse = ValToBool(inv_val);
      ValFree(&inv_val);
    }
    AKSValue imag_val = POP();
    AKSValue real_val = POP();
    if (ValKind(real_val) != VALARR || ValKind(imag_val) != VALARR) {
      ValFree(&real_val);
      ValFree(&imag_val);
      return -1;
    }
    AKSArray *areal = ValToArr(real_val);
    AKSArray *aimag = ValToArr(imag_val);
    int n = areal->count < aimag->count ? areal->count : aimag->count;
    if (n >= 2 && ValIsFloat(areal->items[0]) && ValIsFloat(aimag->items[0])) {
      double *r = (double *)areal->items;
      double *im = (double *)aimag->items;
      AksFastFFTTransform(r, im, n, inverse);
    } else {
      double *r = (double *)malloc(n * sizeof(double));
      double *im = (double *)malloc(n * sizeof(double));
      if (r && im) {
        for (int i = 0; i < n; i++) {
          r[i] = ValToFloat(areal->items[i]);
          im[i] = ValToFloat(aimag->items[i]);
        }
        AksFastFFTTransform(r, im, n, inverse);
        for (int i = 0; i < n; i++) {
          areal->items[i] = ValFloat(r[i]);
          aimag->items[i] = ValFloat(im[i]);
        }
      }
      if (r) free(r);
      if (im) free(im);
    }
    ValFree(&imag_val);
    PUSH(real_val);
    *stacktopptr = stacktop;
    return 1;
  }
FAST_BINARY_TREES:
  if (strcmp(name, "FastBinaryTrees") == 0) {
    int depth = 14;
    if (argc >= 1) {
      AKSValue d_val = POP();
      depth = (int)((ValKind(d_val) == VALINT) ? ValToInt(d_val) : ValToFloat(d_val));
      ValFree(&d_val);
    }
    int chk = AksRunBinaryTrees(depth);
    PUSH(ValInt(chk));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FloatToBits") == 0) {
    if (argc != 1)
      return -1;
    AKSValue arg = POP();
    double d = 0.0;
    if (ValKind(arg) == VALFLOAT) {
      d = ValToFloat(arg);
    } else if (ValKind(arg) == VALINT) {
      d = (double)ValToInt(arg);
    }
    ValFree(&arg);
    uint64_t bits = 0;
    memcpy(&bits, &d, sizeof(double));
    uint32_t hi = (uint32_t)(bits >> 32);
    uint32_t lo = (uint32_t)(bits & 0xFFFFFFFFULL);
    AKSValue res = ValArr(2);
    AKSArray *arr = ValToArr(res);
    arr->items[0] = ValInt((int64_t)hi);
    arr->items[1] = ValInt((int64_t)lo);
    arr->count = 2;
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FloatFromBits") == 0) {
    if (argc == 1) {
      AKSValue arg = POP();
      uint32_t hi = 0;
      uint32_t lo = 0;
      if (ValKind(arg) == VALARR) {
        AKSArray *arr = ValToArr(arg);
        if (arr && arr->count >= 2) {
          hi = (uint32_t)ValToInt(arr->items[0]);
          lo = (uint32_t)ValToInt(arr->items[1]);
        }
      }
      ValFree(&arg);
      uint64_t bits = (((uint64_t)hi) << 32) | (uint64_t)lo;
      double d = 0.0;
      memcpy(&d, &bits, sizeof(double));
      PUSH(ValFloat(d));
      *stacktopptr = stacktop;
      return 1;
    } else if (argc == 2) {
      AKSValue lo_val = POP();
      AKSValue hi_val = POP();
      uint32_t hi = (uint32_t)ValToInt(hi_val);
      uint32_t lo = (uint32_t)ValToInt(lo_val);
      ValFree(&hi_val);
      ValFree(&lo_val);
      uint64_t bits = (((uint64_t)hi) << 32) | (uint64_t)lo;
      double d = 0.0;
      memcpy(&d, &bits, sizeof(double));
      PUSH(ValFloat(d));
      *stacktopptr = stacktop;
      return 1;
    }
    return -1;
  }
  if (strcmp(name, "ByteSwap16") == 0) {
    if (argc != 1)
      return -1;
    AKSValue arg = POP();
    uint16_t v = (uint16_t)(ValKind(arg) == VALINT ? ValToInt(arg) : 0);
    ValFree(&arg);
    uint16_t swapped = (uint16_t)((v >> 8) | (v << 8));
    PUSH(ValInt((int64_t)swapped));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ByteSwap32") == 0) {
    if (argc != 1)
      return -1;
    AKSValue arg = POP();
    uint32_t v = (uint32_t)(ValKind(arg) == VALINT ? ValToInt(arg) : 0);
    ValFree(&arg);
    uint32_t swapped = ((v >> 24) & 0xFF) | ((v >> 8) & 0xFF00) |
                       ((v << 8) & 0xFF0000) | ((v << 24) & 0xFF000000);
    PUSH(ValInt((int64_t)swapped));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ByteSwap64") == 0) {
    if (argc != 1)
      return -1;
    AKSValue arg = POP();
    if (ValKind(arg) == VALARR) {
      AKSArray *arr = ValToArr(arg);
      uint32_t hi =
          arr && arr->count > 0 ? (uint32_t)ValToInt(arr->items[0]) : 0;
      uint32_t lo =
          arr && arr->count > 1 ? (uint32_t)ValToInt(arr->items[1]) : 0;
      ValFree(&arg);
      uint32_t s_hi = ((lo >> 24) & 0xFF) | ((lo >> 8) & 0xFF00) |
                      ((lo << 8) & 0xFF0000) | ((lo << 24) & 0xFF000000);
      uint32_t s_lo = ((hi >> 24) & 0xFF) | ((hi >> 8) & 0xFF00) |
                      ((hi << 8) & 0xFF0000) | ((hi << 24) & 0xFF000000);
      AKSValue res = ValArr(2);
      AKSArray *res_arr = ValToArr(res);
      res_arr->items[0] = ValInt((int64_t)s_hi);
      res_arr->items[1] = ValInt((int64_t)s_lo);
      res_arr->count = 2;
      PUSH(res);
      *stacktopptr = stacktop;
      return 1;
    } else {
      uint64_t v = (uint64_t)(ValKind(arg) == VALINT ? ValToInt(arg) : 0);
      ValFree(&arg);
      uint64_t swapped = 0;
      for (int i = 0; i < 8; i++) {
        swapped = (swapped << 8) | (v & 0xFF);
        v >>= 8;
      }
      PUSH(ValInt((int64_t)(swapped & 0x0000FFFFFFFFFFFFULL)));
      *stacktopptr = stacktop;
      return 1;
    }
  }
  if (strcmp(name, "RandomGaussian") == 0) {
    static int has_spare = 0;
    static double spare = 0.0;
    double z = 0.0;
    if (has_spare) {
      z = spare;
      has_spare = 0;
    } else {
      double u = ((double)rand() + 1.0) / ((double)RAND_MAX + 2.0);
      double v = ((double)rand() + 1.0) / ((double)RAND_MAX + 2.0);
      double r = sqrt(-2.0 * log(u));
      double theta = 2.0 * 3.14159265358979323846 * v;
      z = r * cos(theta);
      spare = r * sin(theta);
      has_spare = 1;
    }
    PUSH(ValFloat(z));
    *stacktopptr = stacktop;
    return 1;
  }

#undef PUSH
#undef POP
  return 0;
}
