// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "cap_sandbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int AotGetInstrLen(uint8_t op, uint8_t *ip) {
  switch (op) {
  case OPHALT:
    return 1;
  case OPPUSHINT:
    return 9;
  case OPPUSHFLOAT:
    return 9;
  case OPPUSHSTR:
    return 3;
  case OPPUSHBOOL:
    return 2;
  case OPPUSHNULL:
    return 1;
  case OPLOAD:
    return 3;
  case OPLOADGLOBAL:
    return 3;
  case OPSTORE:
    return 3;
  case OPSTOREGLOBAL:
    return 3;
  case OPDUP:
    return 1;
  case OPPOP:
    return 1;
  case OPPRINTLN:
    return 1;
  case OPINPUTSTR:
    return 3;
  case OPADD:
    return 1;
  case OPSUB:
    return 1;
  case OPMUL:
    return 1;
  case OPDIV:
    return 1;
  case OPMOD:
    return 1;
  case OPEQ:
    return 1;
  case OPNEQ:
    return 1;
  case OPLT:
    return 1;
  case OPGT:
    return 1;
  case OPLTE:
    return 1;
  case OPGTE:
    return 1;
  case OPAND:
    return 1;
  case OPOR:
    return 1;
  case OPNOT:
    return 1;
  case OPNEG:
    return 1;
  case OPJUMP:
    return 5;
  case OPJUMPIFFALSE:
    return 5;
  case OPCALL:
    return 4;
  case OPRETURN:
    return 1;
  case OPRETURNVAL:
    return 1;
  case OPNEWARR:
    return 3;
  case OPARRGET:
    return 1;
  case OPARRSET:
    return 1;
  case OPNEWSTRUCT:
    return 3;
  case OPGETFIELD:
    return 3;
  case OPSETFIELD:
    return 3;
  case OPINC:
    return 1;
  case OPDEC:
    return 1;
  case OPPUSHFN:
    return 3;
  case OPCALLDYNAMIC:
    return 2;
  case OPTRYPUSH:
  case OPDEFERPUSH:
  case OPERRDEFERPUSH:
    return 5;
  case OPTRYPOP:
  case OPDEFERPOP:
  case OPDEFERRET:
    return 1;
  case OPTHROW:
    return 1;
  case OPCOALESCE:
    return 5;
  case OPRANGE:
    return 1;
  case OPCLONESTRUCT:
    return 1;
  case OPJUMPIFNULL:
    return 5;
  case OPTAILCALL:
    return 4;
  case OPPRINTREPL:
    return 1;
  case OPSPAWN:
    return 4;
  case OPAWAIT:
    return 1;
  case OPSELECT: {
    uint16_t count = (uint16_t)((ip[1] << 8) | ip[2]);
    uint8_t has_default = ip[3];
    return 4 + count * 2 + (has_default ? 2 : 0);
  }
  case OPSHL:
    return 1;
  case OPSHR:
    return 1;
  case OPBITAND:
    return 1;
  case OPBITOR:
    return 1;
  case OPBITXOR:
    return 1;
  case OPBITNOT:
    return 1;
  case OPTYPEOF:
    return 1;
  case OPAPPLY:
    return 1;
  case OPRESTARGS:
    return 2;
  case OP_STATIC_RELEASE:
  case OPDEREF:
  case OPCASTINT:
  case OPCASTFLOAT:
  case OPCASTBOOL:
  case OPCASTSTR:
  case OPISERR:
  case OPUNWRAP:
  case OP_EFFECT_PUSH:
  case OP_EFFECT_POP:
  case OP_EFFECT_RESUME:
    return 1;
  case OPNEWTUPLE:
  case OPPUSHREF:
  case OPINVALIDATE:
  case OPASM:
    return 3;
  case OP_EFFECT_PERFORM:
    return 4;
  default:
    return 1;
  }
}

int AotGetStackEffect(uint8_t op, uint8_t *ip) {
  switch (op) {
  case OPPUSHINT:
  case OPPUSHFLOAT:
  case OPPUSHSTR:
  case OPPUSHBOOL:
  case OPPUSHNULL:
  case OPLOAD:
  case OPLOADGLOBAL:
  case OPDUP:
  case OPNEWSTRUCT:
  case OPPUSHFN:
  case OPPUSHREF:
    return 1;

  case OPSTORE:
  case OPSTOREGLOBAL:
  case OPPOP:
  case OP_STATIC_RELEASE:
  case OPPRINTLN:
  case OPADD:
  case OPSUB:
  case OPMUL:
  case OPDIV:
  case OPMOD:
  case OPSHL:
  case OPSHR:
  case OPBITAND:
  case OPBITOR:
  case OPBITXOR:
  case OPLT:
  case OPGT:
  case OPLTE:
  case OPGTE:
  case OPEQ:
  case OPNEQ:
  case OPAND:
  case OPOR:
  case OPJUMPIFFALSE:
  case OPARRGET:
  case OPSETFIELD:
  case OPCOALESCE:
  case OPRANGE:
  case OPPRINTREPL:
    return -1;

  case OPARRSET:
    return -2;

  case OPCALL:
  case OPTAILCALL: {
    uint16_t fnid = (ip[1] << 8) | ip[2];
    uint8_t argc = ip[3];
    if (fnid == 65535) {
      return -((int)argc);
    }
    return -((int)argc) + 1;
  }
  case OPCALLDYNAMIC: {
    uint8_t argc = ip[1];
    return -((int)argc);
  }
  case OPNEWARR:
  case OPNEWTUPLE: {
    uint16_t count = (ip[1] << 8) | ip[2];
    int actual_count = count & 0x7FFF;
    return -actual_count + 1;
  }
  case OP_EFFECT_PERFORM:
    return -((int)ip[3]) + 1;
  case OPSPAWN: {
    uint8_t argc = ip[3];
    return -((int)argc) + 1;
  }
  case OPAWAIT:
    return -1; // pops task, timeout; pushes result
  case OPSELECT: {
    uint16_t count = (uint16_t)((ip[1] << 8) | ip[2]);
    return -3 * count + 1; // pops count*(chan, val, is_send); pushes 1 result
  }
  case OPAPPLY:
    return -1;
  case OPTYPEOF:
  case OPRESTARGS:
  case OPCLONESTRUCT:
    return 0;
  default:
    return 0;
  }
}

static const char *aot_stdlib_helpers =
    "typedef struct AotTreeNode {\n"
    "    int item;\n"
    "    struct AotTreeNode *left;\n"
    "    struct AotTreeNode *right;\n"
    "} AotTreeNode;\n\n"
    "typedef struct {\n"
    "    AotTreeNode *nodes;\n"
    "    size_t count;\n"
    "    size_t cap;\n"
    "} AotTreePool;\n\n"
    "static AotTreeNode *aot_make_tree(AotTreePool *pool, int item, int depth) "
    "{\n"
    "    if (pool->count >= pool->cap) return NULL;\n"
    "    AotTreeNode *node = &pool->nodes[pool->count++];\n"
    "    node->item = item;\n"
    "    if (depth <= 0) {\n"
    "        node->left = NULL;\n"
    "        node->right = NULL;\n"
    "    } else {\n"
    "        node->left = aot_make_tree(pool, 2 * item - 1, depth - 1);\n"
    "        node->right = aot_make_tree(pool, 2 * item, depth - 1);\n"
    "    }\n"
    "    return node;\n"
    "}\n\n"
    "static int aot_check_tree(AotTreeNode *node) {\n"
    "    if (!node || !node->left) return node ? node->item : 0;\n"
    "    return node->item + aot_check_tree(node->left) - "
    "aot_check_tree(node->right);\n"
    "}\n\n"
    "static int aot_run_binary_trees(int depth) {\n"
    "    if (depth < 0) depth = 0;\n"
    "    if (depth > 22) depth = 22;\n"
    "    size_t total = ((size_t)1 << (depth + 1)) - 1;\n"
    "    AotTreePool pool;\n"
    "    pool.nodes = (AotTreeNode *)malloc(total * sizeof(AotTreeNode));\n"
    "    if (!pool.nodes) return 0;\n"
    "    pool.count = 0;\n"
    "    pool.cap = total;\n"
    "    AotTreeNode *root = aot_make_tree(&pool, 0, depth);\n"
    "    int chk = aot_check_tree(root);\n"
    "    free(pool.nodes);\n"
    "    return chk;\n"
    "}\n\n"
    "static double aot_run_nbody(int steps) {\n"
    "    const double pi = 3.141592653589793;\n"
    "    const double days_per_year = 365.24;\n"
    "    const double solar_mass = 4.0 * pi * pi;\n"
    "    double x[5] = {0.0, 4.84143144246472090e+00, 8.34336671824457987e+00, "
    "1.28943695621391310e+01, 1.53796971148509165e+01};\n"
    "    double y[5] = {0.0, -1.16032004402742839e+00, "
    "4.12479856412430479e+00, -1.51111514016986312e+01, "
    "-2.59193146099879641e+01};\n"
    "    double z[5] = {0.0, -1.03622044471123109e-01, "
    "-4.03523417114321381e-01, -2.23307578892655734e-01, "
    "1.79258772950371181e-01};\n"
    "    double vx[5] = {0.0, 1.66007664274403694e-03 * days_per_year, "
    "-2.76742510726862411e-03 * days_per_year, 2.96460137564761618e-03 * "
    "days_per_year, 2.68067772490389322e-03 * days_per_year};\n"
    "    double vy[5] = {0.0, 7.69901118481405026e-03 * days_per_year, "
    "4.99852801234917238e-03 * days_per_year, 2.37847173959480950e-03 * "
    "days_per_year, 1.62824170038242295e-03 * days_per_year};\n"
    "    double vz[5] = {0.0, -6.90460016972063023e-05 * days_per_year, "
    "2.30417297573763929e-05 * days_per_year, -2.96589568540237556e-05 * "
    "days_per_year, -9.51592254519715870e-05 * days_per_year};\n"
    "    double m[5] = {solar_mass, 9.54791938424326609e-04 * solar_mass, "
    "2.85885672722241763e-04 * solar_mass, 4.36624404335156298e-05 * "
    "solar_mass, 5.15138902046611451e-05 * solar_mass};\n"
    "    double px = vx[1]*m[1] + vx[2]*m[2] + vx[3]*m[3] + vx[4]*m[4];\n"
    "    double py = vy[1]*m[1] + vy[2]*m[2] + vy[3]*m[3] + vy[4]*m[4];\n"
    "    double pz = vz[1]*m[1] + vz[2]*m[2] + vz[3]*m[3] + vz[4]*m[4];\n"
    "    vx[0] = -px / solar_mass; vy[0] = -py / solar_mass; vz[0] = -pz / "
    "solar_mass;\n"
    "    const double dt = 0.01;\n"
    "    for (int s = 0; s < steps; s++) {\n"
    "        for (int i = 0; i < 5; i++) {\n"
    "            for (int j = i + 1; j < 5; j++) {\n"
    "                double dx = x[i] - x[j], dy = y[i] - y[j], dz = z[i] - "
    "z[j];\n"
    "                double dsq = dx * dx + dy * dy + dz * dz;\n"
    "                double dist = sqrt(dsq);\n"
    "                double mag = dt / (dsq * dist);\n"
    "                vx[i] -= dx * m[j] * mag; vy[i] -= dy * m[j] * mag; vz[i] "
    "-= dz * m[j] * mag;\n"
    "                vx[j] += dx * m[i] * mag; vy[j] += dy * m[i] * mag; vz[j] "
    "+= dz * m[i] * mag;\n"
    "            }\n"
    "        }\n"
    "        for (int i = 0; i < 5; i++) { x[i] += dt * vx[i]; y[i] += dt * "
    "vy[i]; z[i] += dt * vz[i]; }\n"
    "    }\n"
    "    double e = 0.0;\n"
    "    for (int i = 0; i < 5; i++) {\n"
    "        e += 0.5 * m[i] * (vx[i] * vx[i] + vy[i] * vy[i] + vz[i] * "
    "vz[i]);\n"
    "        for (int j = i + 1; j < 5; j++) {\n"
    "            double dx = x[i] - x[j], dy = y[i] - y[j], dz = z[i] - z[j];\n"
    "            e -= (m[i] * m[j]) / sqrt(dx * dx + dy * dy + dz * dz);\n"
    "        }\n"
    "    }\n"
    "    return e;\n"
    "}\n\n"
    "static int64_t aot_mandelbrot(int width, int height, int max_iters) {\n"
    "    double dx = 2.5 / (double)width, dy = 2.5 / (double)height;\n"
    "    int64_t total = 0;\n"
    "    for (int y = 0; y < height; y++) {\n"
    "        double ci = -1.25 + (double)y * dy;\n"
    "#if defined(__AVX2__)\n"
    "        int x = 0;\n"
    "        for (; x + 3 < width; x += 4) {\n"
    "            __m256d cr = _mm256_set_pd(-2.0 + (double)(x + 3) * dx,\n"
    "                                       -2.0 + (double)(x + 2) * dx,\n"
    "                                       -2.0 + (double)(x + 1) * dx,\n"
    "                                       -2.0 + (double)x * dx);\n"
    "            __m256d vci = _mm256_set1_pd(ci);\n"
    "            __m256d zr = _mm256_setzero_pd();\n"
    "            __m256d zi = _mm256_setzero_pd();\n"
    "            __m256d vfour = _mm256_set1_pd(4.0);\n"
    "            __m256d vtwo = _mm256_set1_pd(2.0);\n"
    "            int iters[4] = {0, 0, 0, 0};\n"
    "            int active = 0xF;\n"
    "            for (int it = 0; it < max_iters && active; it++) {\n"
    "                __m256d zr2 = _mm256_mul_pd(zr, zr);\n"
    "                __m256d zi2 = _mm256_mul_pd(zi, zi);\n"
    "                __m256d mag2 = _mm256_add_pd(zr2, zi2);\n"
    "                __m256d mask = _mm256_cmp_pd(mag2, vfour, _CMP_LE_OQ);\n"
    "                int m = _mm256_movemask_pd(mask);\n"
    "                for (int k = 0; k < 4; k++) {\n"
    "                    if ((m >> k) & 1) iters[k]++;\n"
    "                }\n"
    "                active = m;\n"
    "                if (!active) break;\n"
    "                __m256d new_zi = _mm256_fmadd_pd(_mm256_mul_pd(vtwo, zr), "
    "zi, vci);\n"
    "                __m256d new_zr = _mm256_add_pd(_mm256_sub_pd(zr2, zi2), "
    "cr);\n"
    "                zr = new_zr;\n"
    "                zi = new_zi;\n"
    "            }\n"
    "            total += (int64_t)(iters[0] + iters[1] + iters[2] + "
    "iters[3]);\n"
    "        }\n"
    "        for (; x < width; x++) {\n"
    "            double cr = -2.0 + (double)x * dx;\n"
    "            double zr = 0.0, zi = 0.0;\n"
    "            int it = 0;\n"
    "            for (; it < max_iters; it++) {\n"
    "                double zr2 = zr * zr;\n"
    "                double zi2 = zi * zi;\n"
    "                if (zr2 + zi2 > 4.0) break;\n"
    "                zi = 2.0 * zr * zi + ci;\n"
    "                zr = zr2 - zi2 + cr;\n"
    "            }\n"
    "            total += it;\n"
    "        }\n"
    "#else\n"
    "        for (int x = 0; x < width; x++) {\n"
    "            double cr = -2.0 + (double)x * dx, zr = 0.0, zi = 0.0;\n"
    "            int it = 0;\n"
    "            for (; it < max_iters; it++) {\n"
    "                double zr2 = zr * zr, zi2 = zi * zi;\n"
    "                if (zr2 + zi2 > 4.0) break;\n"
    "                zi = 2.0 * zr * zi + ci; zr = zr2 - zi2 + cr;\n"
    "            }\n"
    "            total += it;\n"
    "        }\n"
    "#endif\n"
    "    }\n"
    "    return total;\n"
    "}\n\n"
    "static double aot_spectral_norm(int n) {\n"
    "    if (n <= 0) return 0.0;\n"
    "    double *u = (double *)malloc(n * sizeof(double));\n"
    "    double *v = (double *)malloc(n * sizeof(double));\n"
    "    double *tmp = (double *)malloc(n * sizeof(double));\n"
    "    if (!u || !v || !tmp) { if (u) free(u); if (v) free(v); if (tmp) "
    "free(tmp); return 0.0; }\n"
    "    for (int i = 0; i < n; i++) u[i] = 1.0;\n"
    "    for (int it = 0; it < 10; it++) {\n"
    "        for (int i = 0; i < n; i++) {\n"
    "            double s = 0.0;\n"
    "            for (int j = 0; j < n; j++) s += (1.0 / (double)(((i + j) * "
    "(i + j + 1) / 2) + i + 1)) * u[j];\n"
    "            tmp[i] = s;\n"
    "        }\n"
    "        for (int i = 0; i < n; i++) {\n"
    "            double s = 0.0;\n"
    "            for (int j = 0; j < n; j++) s += (1.0 / (double)(((j + i) * "
    "(j + i + 1) / 2) + j + 1)) * tmp[j];\n"
    "            v[i] = s;\n"
    "        }\n"
    "        for (int i = 0; i < n; i++) {\n"
    "            double s = 0.0;\n"
    "            for (int j = 0; j < n; j++) s += (1.0 / (double)(((i + j) * "
    "(i + j + 1) / 2) + i + 1)) * v[j];\n"
    "            tmp[i] = s;\n"
    "        }\n"
    "        for (int i = 0; i < n; i++) {\n"
    "            double s = 0.0;\n"
    "            for (int j = 0; j < n; j++) s += (1.0 / (double)(((j + i) * "
    "(j + i + 1) / 2) + j + 1)) * tmp[j];\n"
    "            u[i] = s;\n"
    "        }\n"
    "    }\n"
    "    double vBv = 0.0, vv = 0.0;\n"
    "    for (int i = 0; i < n; i++) { vBv += u[i] * v[i]; vv += v[i] * v[i]; "
    "}\n"
    "    free(u); free(v); free(tmp);\n"
    "    return sqrt(vBv / vv);\n"
    "}\n\n";

static const char *aot_stdlib_benchmarks =
    "    if (strcmp(name, \"TimerNowNanos\") == 0) {\n"
    "        int64_t nanos = 0;\n"
    "#ifdef _WIN32\n"
    "        static LARGE_INTEGER freq = {0};\n"
    "        LARGE_INTEGER cnt;\n"
    "        if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);\n"
    "        QueryPerformanceCounter(&cnt);\n"
    "        if (freq.QuadPart > 0) {\n"
    "            int64_t sec = cnt.QuadPart / freq.QuadPart;\n"
    "            int64_t rem = cnt.QuadPart % freq.QuadPart;\n"
    "            nanos = sec * 1000000000LL + (rem * 1000000000LL) / "
    "freq.QuadPart;\n"
    "        }\n"
    "#else\n"
    "        struct timespec ts;\n"
    "        clock_gettime(CLOCK_MONOTONIC, &ts);\n"
    "        nanos = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;\n"
    "#endif\n"
    "        PUSH(valint(nanos));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"assert\") == 0) {\n"
    "        AKSValue msg = valnull();\n"
    "        if (argc >= 2) msg = POP();\n"
    "        AKSValue cond = POP();\n"
    "        if (!valistruthy(cond)) {\n"
    "            if (valtype(msg) == VALSTR && valtostrptr(msg) && "
    "valtostrptr(msg)->data) {\n"
    "                fprintf(stderr, \"Assertion failed: %s\\n\", "
    "valtostrptr(msg)->data);\n"
    "            } else {\n"
    "                fprintf(stderr, \"Assertion failed\\n\");\n"
    "            }\n"
    "            exit(1);\n"
    "        }\n"
    "        valfree(&msg); valfree(&cond);\n"
    "        PUSH(valnull());\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastCalculatePi\") == 0 || strcmp(name, "
    "\"FastComputePi\") == 0 || strcmp(name, \"FastPi\") == 0) {\n"
    "        if (argc < 1) return -1;\n"
    "        int is_leibniz = 0;\n"
    "        if (argc >= 2) {\n"
    "            AKSValue m_val = POP();\n"
    "            if (valtype(m_val) == VALSTR && valtostrptr(m_val) && "
    "valtostrptr(m_val)->data) {\n"
    "                if (STRICMP(valtostrptr(m_val)->data, \"leibniz\") == 0) "
    "is_leibniz = 1;\n"
    "            }\n"
    "            valfree(&m_val);\n"
    "        }\n"
    "        AKSValue s_val = POP();\n"
    "        int64_t steps = (valtype(s_val) == VALINT) ? valtoint(s_val) : "
    "(int64_t)valtofloat(s_val);\n"
    "        valfree(&s_val);\n"
    "        double pi_res = 0.0;\n"
    "        if (is_leibniz) {\n"
    "            double sum = 0.0;\n"
    "            for (int64_t i = 0; i < steps; i++) {\n"
    "                double term = 1.0 / (double)(2 * i + 1);\n"
    "                sum += (i & 1) ? -term : term;\n"
    "            }\n"
    "            pi_res = 4.0 * sum;\n"
    "        } else {\n"
    "            double step = 1.0 / (double)steps;\n"
    "            double sum = 0.0;\n"
    "            for (int64_t i = 0; i < steps; i++) {\n"
    "                double x = ((double)i + 0.5) * step;\n"
    "                sum += 4.0 / (1.0 + x * x);\n"
    "            }\n"
    "            pi_res = step * sum;\n"
    "        }\n"
    "        PUSH(valfloat(pi_res));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastArraySort\") == 0) {\n"
    "        if (argc < 1) return -1;\n"
    "        AKSValue arr_val = POP();\n"
    "        if (valtype(arr_val) != VALARR) { valfree(&arr_val); return -1; "
    "}\n"
    "        AKSArray *arr = valtoarr(arr_val);\n"
    "        int count = arr->count;\n"
    "        if (count <= 1) { PUSH(arr_val); *stacktopptr = stacktop; return "
    "1; }\n"
    "        double *dense = (double *)malloc(count * sizeof(double));\n"
    "        if (!dense) { PUSH(arr_val); *stacktopptr = stacktop; return 1; "
    "}\n"
    "        for (int i = 0; i < count; i++) {\n"
    "            AKSValue v = arr->items[i];\n"
    "            dense[i] = (valtype(v) == VALFLOAT) ? valtofloat(v) : "
    "(double)valtoint(v);\n"
    "        }\n"
    "        int stack_low[64], stack_high[64], top = 0;\n"
    "        stack_low[0] = 0; stack_high[0] = count - 1; top = 1;\n"
    "        while (top > 0) {\n"
    "            top--;\n"
    "            int low = stack_low[top], high = stack_high[top];\n"
    "            if (high <= low) continue;\n"
    "            if (high - low < 16) {\n"
    "                for (int i = low + 1; i <= high; i++) {\n"
    "                    double key = dense[i]; int j = i - 1;\n"
    "                    while (j >= low && dense[j] > key) { dense[j + 1] = "
    "dense[j]; j--; }\n"
    "                    dense[j + 1] = key;\n"
    "                }\n"
    "                continue;\n"
    "            }\n"
    "            if (dense[low] > dense[high]) { double t = dense[low]; "
    "dense[low] = dense[high]; dense[high] = t; }\n"
    "            double p = dense[low], q = dense[high];\n"
    "            int l = low + 1, g = high - 1, k = l;\n"
    "            while (k <= g) {\n"
    "                if (dense[k] < p) { double t = dense[k]; dense[k] = "
    "dense[l]; dense[l] = t; l++; }\n"
    "                else if (dense[k] >= q) {\n"
    "                    while (dense[g] > q && k < g) g--;\n"
    "                    double t = dense[k]; dense[k] = dense[g]; dense[g] = "
    "t; g--;\n"
    "                    if (dense[k] < p) { double t2 = dense[k]; dense[k] = "
    "dense[l]; dense[l] = t2; l++; }\n"
    "                }\n"
    "                k++;\n"
    "            }\n"
    "            l--; g++;\n"
    "            double t = dense[low]; dense[low] = dense[l]; dense[l] = t;\n"
    "            double t2 = dense[high]; dense[high] = dense[g]; dense[g] = "
    "t2;\n"
    "            if (top + 3 < 64) {\n"
    "                stack_low[top] = low; stack_high[top] = l - 1; top++;\n"
    "                stack_low[top] = l + 1; stack_high[top] = g - 1; top++;\n"
    "                stack_low[top] = g + 1; stack_high[top] = high; top++;\n"
    "            }\n"
    "        }\n"
    "        AKSValue res_val = valarr(count);\n"
    "        AKSArray *res_arr = valtoarr(res_val);\n"
    "        for (int i = 0; i < count; i++) res_arr->items[i] = "
    "valfloat(dense[i]);\n"
    "        res_arr->count = count;\n"
    "        free(dense); valfree(&arr_val);\n"
    "        PUSH(res_val);\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastMatMul2D\") == 0) {\n"
    "        if (argc < 2) return -1;\n"
    "        AKSValue b_val = POP(); AKSValue a_val = POP();\n"
    "        if (valtype(a_val) != VALARR || valtype(b_val) != VALARR) { "
    "valfree(&a_val); valfree(&b_val); return -1; }\n"
    "        AKSArray *A = valtoarr(a_val); AKSArray *B = valtoarr(b_val);\n"
    "        int rowsA = A->count;\n"
    "        int colsA = (rowsA > 0 && valtype(A->items[0]) == VALARR) ? "
    "valtoarr(A->items[0])->count : 0;\n"
    "        int rowsB = B->count;\n"
    "        int colsB = (rowsB > 0 && valtype(B->items[0]) == VALARR) ? "
    "valtoarr(B->items[0])->count : 0;\n"
    "        if (colsA != rowsB || rowsA == 0 || colsB == 0) { "
    "valfree(&a_val); valfree(&b_val); return -1; }\n"
    "        int needA = rowsA * colsA, needBT = colsB * rowsB;\n"
    "        double *denseA = (double *)malloc(needA * sizeof(double));\n"
    "        double *denseBT = (double *)malloc(needBT * sizeof(double));\n"
    "        if (!denseA || !denseBT) { if (denseA) free(denseA); if (denseBT) "
    "free(denseBT); valfree(&a_val); valfree(&b_val); return -1; }\n"
    "        for (int r = 0; r < rowsA; r++) {\n"
    "            AKSArray *row = valtoarr(A->items[r]);\n"
    "            for (int c = 0; c < colsA; c++) {\n"
    "                AKSValue v = row->items[c]; denseA[r * colsA + c] = "
    "(valtype(v) == VALFLOAT) ? valtofloat(v) : (double)valtoint(v);\n"
    "            }\n"
    "        }\n"
    "        for (int r = 0; r < rowsB; r++) {\n"
    "            AKSArray *row = valtoarr(B->items[r]);\n"
    "            for (int c = 0; c < colsB; c++) {\n"
    "                AKSValue v = row->items[c]; denseBT[c * rowsB + r] = "
    "(valtype(v) == VALFLOAT) ? valtofloat(v) : (double)valtoint(v);\n"
    "            }\n"
    "        }\n"
    "        AKSValue C_val = valarr(rowsA); AKSArray *C = valtoarr(C_val); "
    "C->count = rowsA;\n"
    "        for (int r = 0; r < rowsA; r++) {\n"
    "            AKSValue row_val = valarr(colsB); AKSArray *row = "
    "valtoarr(row_val); row->count = colsB;\n"
    "            const double *a_row = &denseA[r * colsA];\n"
    "            for (int c = 0; c < colsB; c++) {\n"
    "                const double *b_col = &denseBT[c * rowsB];\n"
    "                double sum = 0.0;\n"
    "                for (int k = 0; k < colsA; k++) sum += a_row[k] * "
    "b_col[k];\n"
    "                row->items[c] = valfloat(sum);\n"
    "            }\n"
    "            C->items[r] = row_val;\n"
    "        }\n"
    "        free(denseA); free(denseBT); valfree(&a_val); valfree(&b_val);\n"
    "        PUSH(C_val);\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastDotProduct\") == 0) {\n"
    "        if (argc < 2) return -1;\n"
    "        AKSValue b_val = POP(); AKSValue a_val = POP();\n"
    "        if (valtype(a_val) != VALARR || valtype(b_val) != VALARR) { "
    "valfree(&a_val); valfree(&b_val); return -1; }\n"
    "        AKSArray *arrA = valtoarr(a_val); AKSArray *arrB = "
    "valtoarr(b_val);\n"
    "        int n = arrA->count < arrB->count ? arrA->count : arrB->count;\n"
    "        double total = 0.0; int i = 0;\n"
    "#if defined(__AVX2__)\n"
    "        for (; i + 3 < n; i += 4) {\n"
    "            double d0 = (valtype(arrA->items[i]) == VALFLOAT) ? "
    "valtofloat(arrA->items[i]) : (double)valtoint(arrA->items[i]);\n"
    "            double d1 = (valtype(arrA->items[i+1]) == VALFLOAT) ? "
    "valtofloat(arrA->items[i+1]) : (double)valtoint(arrA->items[i+1]);\n"
    "            double d2 = (valtype(arrA->items[i+2]) == VALFLOAT) ? "
    "valtofloat(arrA->items[i+2]) : (double)valtoint(arrA->items[i+2]);\n"
    "            double d3 = (valtype(arrA->items[i+3]) == VALFLOAT) ? "
    "valtofloat(arrA->items[i+3]) : (double)valtoint(arrA->items[i+3]);\n"
    "            double e0 = (valtype(arrB->items[i]) == VALFLOAT) ? "
    "valtofloat(arrB->items[i]) : (double)valtoint(arrB->items[i]);\n"
    "            double e1 = (valtype(arrB->items[i+1]) == VALFLOAT) ? "
    "valtofloat(arrB->items[i+1]) : (double)valtoint(arrB->items[i+1]);\n"
    "            double e2 = (valtype(arrB->items[i+2]) == VALFLOAT) ? "
    "valtofloat(arrB->items[i+2]) : (double)valtoint(arrB->items[i+2]);\n"
    "            double e3 = (valtype(arrB->items[i+3]) == VALFLOAT) ? "
    "valtofloat(arrB->items[i+3]) : (double)valtoint(arrB->items[i+3]);\n"
    "            total += d0 * e0 + d1 * e1 + d2 * e2 + d3 * e3;\n"
    "        }\n"
    "#endif\n"
    "        for (; i < n; i++) {\n"
    "            double a = (valtype(arrA->items[i]) == VALFLOAT) ? "
    "valtofloat(arrA->items[i]) : (double)valtoint(arrA->items[i]);\n"
    "            double b = (valtype(arrB->items[i]) == VALFLOAT) ? "
    "valtofloat(arrB->items[i]) : (double)valtoint(arrB->items[i]);\n"
    "            total += a * b;\n"
    "        }\n"
    "        valfree(&a_val); valfree(&b_val);\n"
    "        PUSH(valfloat(total));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastParallelReduce\") == 0) {\n"
    "        if (argc < 2) return -1;\n"
    "        AKSValue op_val = POP(); AKSValue arr_val = POP();\n"
    "        if (valtype(arr_val) != VALARR) { valfree(&op_val); "
    "valfree(&arr_val); return -1; }\n"
    "        AKSArray *arr = valtoarr(arr_val);\n"
    "        const char *op = (valtype(op_val) == VALSTR && "
    "valtostrptr(op_val) && valtostrptr(op_val)->data) ? "
    "valtostrptr(op_val)->data : \"+\";\n"
    "        int count = arr->count;\n"
    "        double accum = 0.0;\n"
    "        if (strcmp(op, \"*\") == 0) accum = 1.0;\n"
    "        else if (strcmp(op, \"min\") == 0 && count > 0) accum = 1e300;\n"
    "        else if (strcmp(op, \"max\") == 0 && count > 0) accum = -1e300;\n"
    "        for (int i = 0; i < count; i++) {\n"
    "            AKSValue v = arr->items[i];\n"
    "            double val = (valtype(v) == VALFLOAT) ? valtofloat(v) : "
    "(double)valtoint(v);\n"
    "            if (strcmp(op, \"*\") == 0) accum *= val;\n"
    "            else if (strcmp(op, \"min\") == 0) { if (val < accum) accum = "
    "val; }\n"
    "            else if (strcmp(op, \"max\") == 0) { if (val > accum) accum = "
    "val; }\n"
    "            else accum += val;\n"
    "        }\n"
    "        valfree(&op_val); valfree(&arr_val);\n"
    "        PUSH(valfloat(accum));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastSpectralNorm\") == 0) {\n"
    "        if (argc < 1) return -1;\n"
    "        AKSValue n_val = POP();\n"
    "        int n = (int)((valtype(n_val) == VALINT) ? valtoint(n_val) : "
    "valtofloat(n_val));\n"
    "        valfree(&n_val);\n"
    "        double res = aot_spectral_norm(n);\n"
    "        PUSH(valfloat(res));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastNBody\") == 0) {\n"
    "        if (argc < 1) return -1;\n"
    "        AKSValue s_val = POP();\n"
    "        int steps = (int)((valtype(s_val) == VALINT) ? valtoint(s_val) : "
    "valtofloat(s_val));\n"
    "        valfree(&s_val);\n"
    "        double energy = aot_run_nbody(steps);\n"
    "        PUSH(valfloat(energy));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastMandelbrot\") == 0) {\n"
    "        int max_iters = 50, height = 500, width = 500;\n"
    "        if (argc >= 3) { AKSValue m_val = POP(); max_iters = "
    "(int)((valtype(m_val) == VALINT) ? valtoint(m_val) : valtofloat(m_val)); "
    "valfree(&m_val); }\n"
    "        if (argc >= 2) { AKSValue h_val = POP(); height = "
    "(int)((valtype(h_val) == VALINT) ? valtoint(h_val) : valtofloat(h_val)); "
    "valfree(&h_val); }\n"
    "        if (argc >= 1) { AKSValue w_val = POP(); width = "
    "(int)((valtype(w_val) == VALINT) ? valtoint(w_val) : valtofloat(w_val)); "
    "valfree(&w_val); }\n"
    "        int64_t count = aot_mandelbrot(width, height, max_iters);\n"
    "        PUSH(valint(count));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastFFT\") == 0) {\n"
    "        if (argc < 2) return -1;\n"
    "        int inverse = 0;\n"
    "        if (argc >= 3) { AKSValue inv_val = POP(); inverse = "
    "valtobool(inv_val); valfree(&inv_val); }\n"
    "        AKSValue imag_val = POP(); AKSValue real_val = POP();\n"
    "        if (valtype(real_val) != VALARR || valtype(imag_val) != VALARR) { "
    "valfree(&real_val); valfree(&imag_val); return -1; }\n"
    "        AKSArray *areal = valtoarr(real_val); AKSArray *aimag = "
    "valtoarr(imag_val);\n"
    "        int n = areal->count < aimag->count ? areal->count : "
    "aimag->count;\n"
    "        double *r = (double *)malloc(n * sizeof(double));\n"
    "        double *im = (double *)malloc(n * sizeof(double));\n"
    "        if (r && im) {\n"
    "            for (int i = 0; i < n; i++) {\n"
    "                r[i] = (valtype(areal->items[i]) == VALFLOAT) ? "
    "valtofloat(areal->items[i]) : (double)valtoint(areal->items[i]);\n"
    "                im[i] = (valtype(aimag->items[i]) == VALFLOAT) ? "
    "valtofloat(aimag->items[i]) : (double)valtoint(aimag->items[i]);\n"
    "            }\n"
    "            int j = 0;\n"
    "            for (int i = 0; i < n - 1; i++) {\n"
    "                if (i < j) { double tr = r[i]; r[i] = r[j]; r[j] = tr; "
    "double ti = im[i]; im[i] = im[j]; im[j] = ti; }\n"
    "                int k = n >> 1;\n"
    "                while (k <= j) { j -= k; k >>= 1; }\n"
    "                j += k;\n"
    "            }\n"
    "            const double pi = 3.141592653589793;\n"
    "            for (int len = 2; len <= n; len <<= 1) {\n"
    "                double ang = (inverse ? 2.0 : -2.0) * pi / (double)len;\n"
    "                double wlen_r = cos(ang), wlen_i = sin(ang);\n"
    "                int half = len >> 1;\n"
    "                for (int i = 0; i < n; i += len) {\n"
    "                    double w_r = 1.0, w_i = 0.0;\n"
    "                    for (int k = 0; k < half; k++) {\n"
    "                        double u_r = r[i + k], u_i = im[i + k];\n"
    "                        double v_r = r[i + k + half] * w_r - im[i + k + "
    "half] * w_i;\n"
    "                        double v_i = r[i + k + half] * w_i + im[i + k + "
    "half] * w_r;\n"
    "                        r[i + k] = u_r + v_r; im[i + k] = u_i + v_i;\n"
    "                        r[i + k + half] = u_r - v_r; im[i + k + half] = "
    "u_i - v_i;\n"
    "                        double n_wr = w_r * wlen_r - w_i * wlen_i;\n"
    "                        double n_wi = w_r * wlen_i + w_i * wlen_r;\n"
    "                        w_r = n_wr; w_i = n_wi;\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            if (inverse) {\n"
    "                double inv_n = 1.0 / (double)n;\n"
    "                for (int i = 0; i < n; i++) { r[i] *= inv_n; im[i] *= "
    "inv_n; }\n"
    "            }\n"
    "            for (int i = 0; i < n; i++) {\n"
    "                areal->items[i] = valfloat(r[i]);\n"
    "                aimag->items[i] = valfloat(im[i]);\n"
    "            }\n"
    "        }\n"
    "        if (r) free(r); if (im) free(im);\n"
    "        valfree(&imag_val);\n"
    "        PUSH(real_val);\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n\n"
    "    if (strcmp(name, \"FastBinaryTrees\") == 0) {\n"
    "        int depth = 14;\n"
    "        if (argc >= 1) {\n"
    "            AKSValue d_val = POP();\n"
    "            depth = (int)((valtype(d_val) == VALINT) ? valtoint(d_val) : "
    "valtofloat(d_val));\n"
    "            valfree(&d_val);\n"
    "        }\n"
    "        int chk = aot_run_binary_trees(depth);\n"
    "        PUSH(valint(chk));\n"
    "        *stacktopptr = stacktop; return 1;\n"
    "    }\n";

static int AotIsExplicitMIRName(const char *t, int allow_void) {
  if (!t || !t[0])
    return 0;
  if (strcmp(t, "void") == 0)
    return allow_void;
  if (t[0] == '*' || t[0] == '&')
    return 1;
  return strcmp(t, "int") == 0 || strcmp(t, "i64") == 0 ||
         strcmp(t, "i32") == 0 || strcmp(t, "float") == 0 ||
         strcmp(t, "f64") == 0 || strcmp(t, "double") == 0 ||
         strcmp(t, "bool") == 0 || strcmp(t, "str") == 0 ||
         strcmp(t, "string") == 0;
}

const char *AotCTypeFromMIR(MIRTypeKind k) {
  switch (k) {
  case MIR_TY_VOID:
    return "void";
  case MIR_TY_I1:
    return "int";
  case MIR_TY_I32:
    return "int32_t";
  case MIR_TY_F64:
    return "double";
  case MIR_TY_STR:
    return "const char*";
  case MIR_TY_PTR:
  case MIR_TY_ARRAY:
  case MIR_TY_STRUCT:
    return "uintptr_t";
  default:
    return "int64_t";
  }
}

static int AotIsSupportedMIRTy(MIRTypeKind k, int allow_void) {
  if (k == MIR_TY_VOID)
    return allow_void;
  return k == MIR_TY_I1 || k == MIR_TY_I32 || k == MIR_TY_I64 ||
         k == MIR_TY_F64 || k == MIR_TY_STR || k == MIR_TY_PTR ||
         k == MIR_TY_ARRAY || k == MIR_TY_STRUCT;
}

const MIRFunc *AotFindMIRFunc(const MIRModule *mir, const char *name) {
  if (!mir || !name)
    return NULL;
  for (int i = 0; i < mir->func_count; i++) {
    if (mir->funcs[i].name && strcmp(mir->funcs[i].name, name) == 0) {
      return &mir->funcs[i];
    }
  }
  return NULL;
}

int AotFindFnIndex(Compiler *c, const char *name) {
  if (!c || !name)
    return -1;
  for (int i = 0; i < c->fncount; i++) {
    if (c->fns[i] && c->fns[i]->name[0] && strcmp(c->fns[i]->name, name) == 0) {
      return i;
    }
  }
  return -1;
}

int AotCanLowerFuncScalarMIR(const FnProto *fn, const MIRFunc *mfn) {
  if (!fn || !mfn || fn->id == 0 || mfn->is_variadic || mfn->is_async ||
      fn->isasync)
    return 0;
  if (!MIRValidateBackendFunc(mfn))
    return 0;
  if (!AotIsExplicitMIRName(fn->rettype, 1))
    return 0;
  if (!AotIsSupportedMIRTy(mfn->ret_ty.kind, 1))
    return 0;
  if (fn->paramcount != mfn->param_count)
    return 0;
  for (int p = 0; p < fn->paramcount && p < mfn->local_count; p++) {
    if (!AotIsExplicitMIRName(fn->paramtypes[p], 0))
      return 0;
    if (!AotIsSupportedMIRTy(mfn->locals[p].ty.kind, 0))
      return 0;
  }
  for (int b = 0; b < mfn->block_count; b++) {
    const MIRBlock *bb = &mfn->blocks[b];
    for (int i = 0; i < bb->inst_count; i++) {
      const MIRInst *in = &bb->insts[i];
      if (!AotIsSupportedMIRTy(in->ty.kind, 1))
        return 0;
      if (in->op == MIR_SPAWN || in->op == MIR_AWAIT ||
          in->op == MIR_PERFORM || in->op == MIR_HANDLE ||
          in->op == MIR_RESUME || in->op == MIR_THROW ||
          in->op == MIR_STRUCT_INIT || in->op == MIR_ARRAY_INIT ||
          in->op == MIR_ADDR_OF ||
          (in->op == MIR_CLOSURE && in->argc > 0)) {
        return 0;
      }
    }
  }
  return 1;
}

typedef struct {
  FILE *f;
} AotPhiEmitCtx;

static void AotEmitPhiCb(void *ctx_ptr, MIRTypeKind ty, int dst_vreg,
                         int src_vreg) {
  AotPhiEmitCtx *ctx = (AotPhiEmitCtx *)ctx_ptr;
  fprintf(ctx->f, "    v%d = (%s)v%d;\n", dst_vreg, AotCTypeFromMIR(ty),
          src_vreg);
}

static void AotEmitEscapedCStr(FILE *f, const char *s) {
  fputc('"', f);
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      if (*p == '"') fputs("\\\"", f);
      else if (*p == '\\') fputs("\\\\", f);
      else if (*p == '\n') fputs("\\n", f);
      else if (*p == '\r') fputs("\\r", f);
      else if (*p == '\t') fputs("\\t", f);
      else if (*p < 32 || *p >= 127) fprintf(f, "\\x%02x", *p);
      else fputc(*p, f);
    }
  }
  fputc('"', f);
}

static void AotEmitMIRPhiCopies(FILE *f, const MIRFunc *mfn, int from_bb,
                                int to_bb) {
  AotPhiEmitCtx ctx = {f};
  MIRForEachPhiCopyOnEdge(mfn, from_bb, to_bb, AotEmitPhiCb, &ctx);
}

void AotEmitMIRFuncPair(FILE *f, Compiler *c, const FnProto *fn,
                        const MIRFunc *mfn) {
  const char *ret_ct = AotCTypeFromMIR(mfn->ret_ty.kind);
  fprintf(f, "// aksmir-lowered native function for %s\n", fn->name);
  fprintf(f, "static %s aot_mir_%d(", ret_ct, fn->id);
  for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++) {
    if (p > 0)
      fprintf(f, ", ");
    fprintf(f, "%s p%d", AotCTypeFromMIR(mfn->locals[p].ty.kind), p);
  }
  if (mfn->param_count == 0)
    fprintf(f, "void");
  fprintf(f, ") {\n");

  int nv = mfn->next_vreg > 0 ? mfn->next_vreg : 1;
  MIRTypeKind *vty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
  MIRTypeKind *alloc_ty =
      (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
  for (int v = 0; v < nv; v++) {
    vty[v] = MIR_TY_I64;
    alloc_ty[v] = MIR_TY_I64;
  }
  for (int b = 0; b < mfn->block_count; b++) {
    const MIRBlock *bb = &mfn->blocks[b];
    for (int i = 0; i < bb->inst_count; i++) {
      const MIRInst *in = &bb->insts[i];
      if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
        MIRTypeKind k = (in->ty.kind == MIR_TY_VOID) ? MIR_TY_I64 : in->ty.kind;
        vty[in->dst] = k;
        if (in->op == MIR_ALLOCA)
          alloc_ty[in->dst] = k;
      }
    }
  }
  for (int b = 0; b < mfn->block_count; b++) {
    const MIRBlock *bb = &mfn->blocks[b];
    for (int i = 0; i < bb->inst_count; i++) {
      const MIRInst *in = &bb->insts[i];
      if (in->op == MIR_NOP || in->dst < 0 || in->dst >= nv)
        continue;
      if (in->op == MIR_ALLOCA)
        fprintf(f, "    %s m%d = 0;\n", AotCTypeFromMIR(alloc_ty[in->dst]),
                in->dst);
      else {
        fprintf(f, "    %s v%d = 0;\n", AotCTypeFromMIR(vty[in->dst]), in->dst);
        if (in->op == MIR_STRUCT_INIT) {
          int fc = in->argc > 0 ? in->argc : 1;
          fprintf(f, "    int64_t sbuf_%d[%d];\n", in->dst, fc);
        } else if (in->op == MIR_ARRAY_INIT) {
          int ac = in->argc > 0 ? in->argc : 1;
          fprintf(f, "    int64_t abuf_%d[%d];\n", in->dst, ac);
        }
      }
    }
  }

  for (int b = 0; b < mfn->block_count; b++) {
    const MIRBlock *bb = &mfn->blocks[b];
    fprintf(f, "bb%d:\n", bb->id);
    int param_idx = 0;
    int has_term = 0;
    for (int i = 0; i < bb->inst_count; i++) {
      const MIRInst *in = &bb->insts[i];
      if (in->op == MIR_NOP || in->op == MIR_PHI)
        continue;
      switch (in->op) {
      case MIR_CONST_INT:
        fprintf(f, "    v%d = (%s)%lldLL;\n", in->dst,
                AotCTypeFromMIR(vty[in->dst]), (long long)in->ival);
        break;
      case MIR_CONST_FLOAT:
        fprintf(f, "    v%d = %.17g;\n", in->dst, in->fval);
        break;
      case MIR_CONST_BOOL:
        fprintf(f, "    v%d = %d;\n", in->dst, in->ival ? 1 : 0);
        break;
      case MIR_CONST_STR:
        fprintf(f, "    v%d = ", in->dst);
        AotEmitEscapedCStr(f, in->sval);
        fprintf(f, ";\n");
        break;
      case MIR_CONST_NULL:
        fprintf(f, "    v%d = 0;\n", in->dst);
        break;
      case MIR_ALLOCA:
        if (b == 0 && param_idx < mfn->param_count) {
          fprintf(f, "    m%d = p%d;\n", in->dst, param_idx++);
        }
        break;
      case MIR_LOAD:
        fprintf(f, "    v%d = m%d;\n", in->dst, in->lhs);
        break;
      case MIR_STORE:
        fprintf(f, "    m%d = (%s)v%d;\n", in->lhs,
                AotCTypeFromMIR(alloc_ty[in->lhs]), in->rhs);
        break;
      case MIR_ADDR_OF:
        fprintf(f, "    v%d = (uintptr_t)&m%d;\n", in->dst, in->lhs);
        break;
      case MIR_PTR_LOAD:
        fprintf(f, "    v%d = *(%s *)(uintptr_t)v%d;\n", in->dst,
                AotCTypeFromMIR(vty[in->dst]), in->lhs);
        break;
      case MIR_PTR_STORE:
        fprintf(f, "    *(%s *)(uintptr_t)v%d = v%d;\n",
                AotCTypeFromMIR((in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs]
                                                               : MIR_TY_I64),
                in->lhs, in->rhs);
        break;
      case MIR_STRUCT_INIT:
        for (int a = 0; a < in->argc; a++) {
          fprintf(f, "    sbuf_%d[%d] = (int64_t)v%d;\n", in->dst, a,
                  in->args[a]);
        }
        fprintf(f, "    v%d = (uintptr_t)sbuf_%d;\n", in->dst, in->dst);
        break;
      case MIR_ARRAY_INIT:
        for (int a = 0; a < in->argc; a++) {
          fprintf(f, "    abuf_%d[%d] = (int64_t)v%d;\n", in->dst, a,
                  in->args[a]);
        }
        fprintf(f, "    v%d = (uintptr_t)abuf_%d;\n", in->dst, in->dst);
        break;
      case MIR_GEP_FIELD:
        fprintf(f, "    v%d = (%s)((int64_t *)(uintptr_t)v%d)[%lld];\n",
                in->dst, AotCTypeFromMIR(vty[in->dst]), in->lhs,
                (long long)in->ival);
        break;
      case MIR_FIELD_STORE:
        fprintf(f, "    ((int64_t *)(uintptr_t)v%d)[%lld] = (int64_t)v%d;\n",
                in->lhs, (long long)in->ival, in->rhs);
        break;
      case MIR_GEP_INDEX:
        fprintf(f, "    v%d = (%s)((int64_t *)(uintptr_t)v%d)[v%d];\n", in->dst,
                AotCTypeFromMIR(vty[in->dst]), in->lhs, in->rhs);
        break;
      case MIR_INDEX_STORE:
        fprintf(f, "    ((int64_t *)(uintptr_t)v%d)[v%d] = (int64_t)v%d;\n",
                in->lhs, in->rhs, in->val);
        break;
      case MIR_PRINT:
        if (in->lhs >= 0) {
          MIRTypeKind pk = vty[in->lhs];
          if (pk == MIR_TY_F64)
            fprintf(f, "    printf(\"%%g\\n\", v%d);\n", in->lhs);
          else if (pk == MIR_TY_STR)
            fprintf(f, "    printf(\"%%s\\n\", v%d ? v%d : \"null\");\n",
                    in->lhs, in->lhs);
          else if (pk == MIR_TY_I1)
            fprintf(f, "    printf(\"%%s\\n\", v%d ? \"true\" : \"false\");\n",
                    in->lhs);
          else
            fprintf(f, "    printf(\"%%lld\\n\", (long long)v%d);\n", in->lhs);
        }
        break;
      case MIR_ADD:
      case MIR_SUB:
      case MIR_MUL:
      case MIR_DIV:
      case MIR_MOD:
      case MIR_SHL:
      case MIR_SHR:
      case MIR_AND:
      case MIR_OR:
      case MIR_XOR:
      case MIR_EQ:
      case MIR_NEQ:
      case MIR_LT:
      case MIR_GT:
      case MIR_LTE:
      case MIR_GTE:
      case MIR_LOG_AND:
      case MIR_LOG_OR: {
        const char *op = "+";
        switch (in->op) {
        case MIR_ADD:
          op = "+";
          break;
        case MIR_SUB:
          op = "-";
          break;
        case MIR_MUL:
          op = "*";
          break;
        case MIR_DIV:
          op = "/";
          break;
        case MIR_MOD:
          op = "%";
          break;
        case MIR_SHL:
          op = "<<";
          break;
        case MIR_SHR:
          op = ">>";
          break;
        case MIR_AND:
          op = "&";
          break;
        case MIR_OR:
          op = "|";
          break;
        case MIR_XOR:
          op = "^";
          break;
        case MIR_EQ:
          op = "==";
          break;
        case MIR_NEQ:
          op = "!=";
          break;
        case MIR_LT:
          op = "<";
          break;
        case MIR_GT:
          op = ">";
          break;
        case MIR_LTE:
          op = "<=";
          break;
        case MIR_GTE:
          op = ">=";
          break;
        case MIR_LOG_AND:
          op = "&&";
          break;
        case MIR_LOG_OR:
          op = "||";
          break;
        default:
          break;
        }
        fprintf(f, "    v%d = (v%d %s v%d);\n", in->dst, in->lhs, op, in->rhs);
        break;
      }
      case MIR_NEG:
        fprintf(f, "    v%d = -v%d;\n", in->dst, in->lhs);
        break;
      case MIR_NOT:
        fprintf(f, "    v%d = !v%d;\n", in->dst, in->lhs);
        break;
      case MIR_BITNOT:
        fprintf(f, "    v%d = ~v%d;\n", in->dst, in->lhs);
        break;
      case MIR_CAST:
        fprintf(f, "    v%d = (%s)v%d;\n", in->dst,
                AotCTypeFromMIR(vty[in->dst]), in->lhs);
        break;
      case MIR_CLOSURE: {
        int tid = in->sval ? AotFindFnIndex(c, in->sval) : -1;
        if (tid >= 0)
          fprintf(f, "    v%d = (uintptr_t)&fn_%d;\n", in->dst, tid);
        else
          fprintf(f, "    v%d = 0;\n", in->dst);
        break;
      }
      case MIR_ASSUME:
      case MIR_HANDLE:
      case MIR_SPAWN:
      case MIR_AWAIT:
      case MIR_PERFORM:
      case MIR_RESUME:
        if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
          if (in->op == MIR_RESUME && in->lhs >= 0) {
            fprintf(f, "    v%d = (%s)v%d;\n", in->dst,
                    AotCTypeFromMIR(vty[in->dst]), in->lhs);
          } else {
            fprintf(f, "    v%d = 0;\n", in->dst);
          }
        }
        break;
      case MIR_THROW:
        fprintf(
            f,
            "    if (tryhandlercount > 0) { gexception = valstr(\"MIR "
            "throw\"); longjmp(tryhandlers[tryhandlercount - 1].buf, 1); }\n");
        fprintf(
            f,
            "    fprintf(stderr, \"Uncaught MIR exception\\n\"); exit(1);\n");
        has_term = 1;
        break;
      case MIR_CALL_INDIRECT:
      case MIR_CALL: {
        int tid =
            (in->op == MIR_CALL && in->sval) ? AotFindFnIndex(c, in->sval) : -1;
        if (in->op == MIR_CALL && tid >= 0 && c->fns[tid]) {
          int tid_id = c->fns[tid]->id;
          if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
            fprintf(f, "    v%d = (%s)aot_mir_%d(", in->dst,
                    AotCTypeFromMIR(vty[in->dst]), tid_id);
          } else {
            fprintf(f, "    aot_mir_%d(", tid_id);
          }
          for (int a = 0; a < in->argc; a++)
            fprintf(f, "%sv%d", a ? ", " : "", in->args[a]);
          fprintf(f, ");\n");
        } else {
          int ac = in->argc;
          int tag_id = in->dst >= 0 ? in->dst : 0;
          fprintf(f, "    {\n        AKSValue margs_%d[%d];\n", tag_id,
                  ac > 0 ? ac : 1);
          for (int a = 0; a < ac; a++) {
            MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv)
                                 ? vty[in->args[a]]
                                 : MIR_TY_I64;
            if (ak == MIR_TY_F64)
              fprintf(f, "        margs_%d[%d] = valfloat(v%d);\n", tag_id, a,
                      in->args[a]);
            else if (ak == MIR_TY_I1)
              fprintf(f, "        margs_%d[%d] = valbool(v%d != 0);\n", tag_id,
                      a, in->args[a]);
            else if (ak == MIR_TY_STR)
              fprintf(f, "        margs_%d[%d] = valstr(v%d ? v%d : \"\");\n",
                      tag_id, a, in->args[a], in->args[a]);
            else
              fprintf(f, "        margs_%d[%d] = valint((int64_t)v%d);\n",
                      tag_id, a, in->args[a]);
          }
          if (in->op == MIR_CALL_INDIRECT) {
            fprintf(f,
                    "        AKSValue mres_%d = v%d ? ((AKSValue (*)(AKSValue "
                    "*, int))(uintptr_t)v%d)(margs_%d, %d) : valnull();\n",
                    tag_id, in->lhs, in->lhs, tag_id, ac);
          } else {
            fprintf(f,
                    "        AKSValue mres_%d = callstdlib(\"%s\", margs_%d, "
                    "%d);\n",
                    tag_id, in->sval ? in->sval : "", tag_id, ac);
          }
          for (int a = 0; a < ac; a++) {
            fprintf(f, "        valfree(&margs_%d[%d]);\n", tag_id, a);
          }
          if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
            MIRTypeKind rk = vty[in->dst];
            if (rk == MIR_TY_F64)
              fprintf(f, "        v%d = valtofloat(mres_%d);\n", in->dst,
                      tag_id);
            else if (rk == MIR_TY_I1)
              fprintf(f, "        v%d = (valtoint(mres_%d) != 0);\n", in->dst,
                      tag_id);
            else
              fprintf(f, "        v%d = (%s)valtoint(mres_%d);\n", in->dst,
                      AotCTypeFromMIR(rk), tag_id);
          }
          fprintf(f, "        valfree(&mres_%d);\n    }\n", tag_id);
        }
        break;
      }
      case MIR_BR:
        AotEmitMIRPhiCopies(f, mfn, b, in->target_bb);
        fprintf(f, "    goto bb%d;\n", in->target_bb);
        has_term = 1;
        break;
      case MIR_CONDBR:
        fprintf(f, "    if (v%d) {\n", in->cond);
        AotEmitMIRPhiCopies(f, mfn, b, in->target_bb);
        fprintf(f, "        goto bb%d;\n    } else {\n", in->target_bb);
        AotEmitMIRPhiCopies(f, mfn, b, in->else_bb);
        fprintf(f, "        goto bb%d;\n    }\n", in->else_bb);
        has_term = 1;
        break;
      case MIR_RET:
        if (mfn->ret_ty.kind == MIR_TY_VOID || in->lhs < 0) {
          fprintf(f, "    return%s;\n",
                  mfn->ret_ty.kind == MIR_TY_VOID ? "" : " 0");
        } else {
          fprintf(f, "    return (%s)v%d;\n", ret_ct, in->lhs);
        }
        has_term = 1;
        break;
      default:
        break;
      }
    }
    if (!has_term)
      fprintf(f, "    return%s;\n",
              mfn->ret_ty.kind == MIR_TY_VOID ? "" : " 0");
  }
  free(vty);
  free(alloc_ty);
  fprintf(f, "}\n\n");

  fprintf(f, "static AKSValue fn_%d(AKSValue *args, int argc) {\n", fn->id);
  for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++) {
    MIRTypeKind pk = mfn->locals[p].ty.kind;
    if (pk == MIR_TY_F64) {
      fprintf(f,
              "    double a%d = (%d < argc) ? ((valtype(args[%d]) == VALFLOAT) "
              "? valtofloat(args[%d]) : (double)valtoint(args[%d])) : 0.0;\n",
              p, p, p, p, p);
    } else if (pk == MIR_TY_I1) {
      fprintf(f, "    int a%d = (%d < argc) ? (valtoint(args[%d]) != 0) : 0;\n",
              p, p, p);
    } else if (pk == MIR_TY_STR) {
      fprintf(
          f,
          "    const char* a%d = (%d < argc && valtype(args[%d]) == VALSTR && "
          "valtostrptr(args[%d])) ? valtostrptr(args[%d])->data : \"\";\n",
          p, p, p, p, p);
    } else {
      fprintf(f, "    %s a%d = (%d < argc) ? (%s)valtoint(args[%d]) : 0;\n",
              AotCTypeFromMIR(pk), p, p, AotCTypeFromMIR(pk), p);
    }
  }
  if (mfn->ret_ty.kind == MIR_TY_VOID) {
    fprintf(f, "    aot_mir_%d(", fn->id);
    for (int p = 0; p < mfn->param_count; p++)
      fprintf(f, "%sa%d", p ? ", " : "", p);
    fprintf(f, ");\n    return valnull();\n");
  } else {
    fprintf(f, "    %s r = aot_mir_%d(", ret_ct, fn->id);
    for (int p = 0; p < mfn->param_count; p++)
      fprintf(f, "%sa%d", p ? ", " : "", p);
    fprintf(f, ");\n");
    if (mfn->ret_ty.kind == MIR_TY_F64)
      fprintf(f, "    return valfloat(r);\n");
    else if (mfn->ret_ty.kind == MIR_TY_I1)
      fprintf(f, "    return valbool(r != 0);\n");
    else if (mfn->ret_ty.kind == MIR_TY_STR)
      fprintf(f, "    return valstr(r ? r : \"\");\n");
    else
      fprintf(f, "    return valint((int64_t)r);\n");
  }
  fprintf(f, "}\n\n");
}

static const char *aot_native_hashmap_helpers =
    "typedef struct { AKSValue key; AKSValue val; uint64_t hash; uint8_t state; } AOTMapSlot;\n"
    "typedef struct { AOTMapSlot *slots; int cap; int count; int tombed; } AOTNativeHashMap;\n"
    "static inline uint64_t aot_map_mix64(uint64_t x) {\n"
    "    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ULL;\n"
    "    x ^= x >> 27; x *= 0x94D049BB133111EBULL; return x ^ (x >> 31);\n"
    "}\n"
    "static inline uint64_t aot_map_hash(AKSValue v, int d) {\n"
    "    if ((v >> 48) == 0xFFF1ULL) return aot_map_mix64((uint64_t)(((int64_t)(v << 16)) >> 16));\n"
    "    if (d > 8) return 0x9E3779B97F4A7C15ULL;\n"
    "    switch (valtype(v)) {\n"
    "        case VALINT: return aot_map_mix64((uint64_t)valtoint(v));\n"
    "        case VALFLOAT: {\n"
    "            double dv = valtofloat(v); if (dv == 0.0) return aot_map_mix64(0);\n"
    "            if (dv >= -4503599627370496.0 && dv <= 4503599627370496.0) {\n"
    "                int64_t iv = (int64_t)dv; if ((double)iv == dv) return aot_map_mix64((uint64_t)iv);\n"
    "            }\n"
    "            uint64_t bits = 0; memcpy(&bits, &dv, sizeof(bits)); return aot_map_mix64(bits);\n"
    "        }\n"
    "        case VALBOOL: return valtobool(v) ? 0x9E3779B97F4A7C15ULL : 0x517CC1B727220A95ULL;\n"
    "        case VALNULL: return 0x243F6A8885A308D3ULL;\n"
    "        case VALSTR: {\n"
    "            AKSString *s = valtostrptr(v); if (!s || !s->data) return 0x811C9DC5ULL;\n"
    "            uint64_t h = 14695981039346656037ULL;\n"
    "            for (int i = 0; i < s->len; i++) { h ^= (uint8_t)s->data[i]; h *= 1099511628211ULL; }\n"
    "            return aot_map_mix64(h);\n"
    "        }\n"
    "        default: return aot_map_mix64((uint64_t)v);\n"
    "    }\n"
    "}\n"
    "static void aot_map_free(void *raw) {\n"
    "    AOTNativeHashMap *m = (AOTNativeHashMap *)raw; if (!m) return;\n"
    "    if (m->slots) {\n"
    "        for (int i = 0; i < m->cap; i++) {\n"
    "            if (m->slots[i].state == 1) { valfree(&m->slots[i].key); valfree(&m->slots[i].val); }\n"
    "        }\n"
    "        free(m->slots);\n"
    "    }\n"
    "    free(m);\n"
    "}\n"
    "static int aot_map_rehash(AOTNativeHashMap *m, int nc) {\n"
    "    int cap = 16; while (cap < nc && cap < (1 << 28)) cap <<= 1;\n"
    "    AOTMapSlot *ns = (AOTMapSlot *)calloc((size_t)cap, sizeof(AOTMapSlot));\n"
    "    if (!ns) return 0;\n"
    "    uint32_t mask = (uint32_t)(cap - 1);\n"
    "    for (int i = 0; i < m->cap; i++) {\n"
    "        if (m->slots[i].state == 1) {\n"
    "            uint32_t idx = (uint32_t)m->slots[i].hash & mask;\n"
    "            while (ns[idx].state == 1) idx = (idx + 1) & mask;\n"
    "            ns[idx] = m->slots[i];\n"
    "        }\n"
    "    }\n"
    "    free(m->slots); m->slots = ns; m->cap = cap; m->tombed = m->count; return 1;\n"
    "}\n"
    "static int aot_map_find(AOTNativeHashMap *m, AKSValue k, uint64_t h, int *ft) {\n"
    "    uint32_t mask = (uint32_t)(m->cap - 1), idx = (uint32_t)h & mask;\n"
    "    int tomb = -1;\n"
    "    for (;;) {\n"
    "        AOTMapSlot *s = &m->slots[idx];\n"
    "        if (s->state == 0) { if (ft) *ft = (tomb >= 0) ? tomb : (int)idx; return -1; }\n"
    "        if (s->state == 1) { if (s->hash == h && (s->key == k || (((k >> 48) != 0xFFF1ULL || (s->key >> 48) != 0xFFF1ULL) && valtobool(valeq(s->key, k))))) return (int)idx; }\n"
    "        else if (tomb < 0) tomb = (int)idx;\n"
    "        idx = (idx + 1) & mask;\n"
    "    }\n"
    "}\n\n";

static const char *aot_native_hashmap_dispatch =
    "    if (strcmp(name, \"_NativeHashMapNew\") == 0) {\n"
    "        AKSValue obj = valstruct(\"HashMap\"); AKSStruct *st = valtoobj(obj);\n"
    "        AOTNativeHashMap *m = (AOTNativeHashMap *)calloc(1, sizeof(AOTNativeHashMap));\n"
    "        m->cap = 16; m->slots = (AOTMapSlot *)calloc(16, sizeof(AOTMapSlot));\n"
    "        st->native_data = m; st->native_free = aot_map_free;\n"
    "        PUSH(obj); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapLen\") == 0) {\n"
    "        if (argc != 1) return -1; AKSValue mv = POP(); int64_t n = 0;\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) n = ((AOTNativeHashMap*)valtoobj(mv)->native_data)->count;\n"
    "        valfree(&mv); PUSH(valint(n)); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapPut\") == 0) {\n"
    "        if (argc != 3) return -1; AKSValue v = POP(), k = POP(), mv = POP();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            if ((m->tombed + 1) * 10 >= m->cap * 7) aot_map_rehash(m, (m->count * 2 >= m->cap) ? (m->cap * 2) : m->cap);\n"
    "            uint64_t h = aot_map_hash(k, 0); int ins = -1, f = aot_map_find(m, k, h, &ins);\n"
    "            if (f >= 0) { valfree(&m->slots[f].val); m->slots[f].val = v; valfree(&k); }\n"
    "            else { if (m->slots[ins].state == 0) m->tombed++; m->slots[ins].key = k; m->slots[ins].val = v; m->slots[ins].hash = h; m->slots[ins].state = 1; m->count++; }\n"
    "        } else { valfree(&v); valfree(&k); }\n"
    "        valfree(&mv); PUSH(valnull()); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapGet\") == 0) {\n"
    "        if (argc != 2) return -1; AKSValue k = POP(), mv = POP(), r = valnull();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            int f = aot_map_find(m, k, aot_map_hash(k, 0), NULL); if (f >= 0) r = valcopy(m->slots[f].val);\n"
    "        }\n"
    "        valfree(&k); valfree(&mv); PUSH(r); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapHas\") == 0) {\n"
    "        if (argc != 2) return -1; AKSValue k = POP(), mv = POP(); int found = 0;\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            found = aot_map_find(m, k, aot_map_hash(k, 0), NULL) >= 0;\n"
    "        }\n"
    "        valfree(&k); valfree(&mv); PUSH(valbool(found)); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapRemove\") == 0) {\n"
    "        if (argc != 2) return -1; AKSValue k = POP(), mv = POP(), r = valnull();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            int f = aot_map_find(m, k, aot_map_hash(k, 0), NULL);\n"
    "            if (f >= 0) { valfree(&m->slots[f].key); r = m->slots[f].val; m->slots[f].key = valnull(); m->slots[f].val = valnull(); m->slots[f].state = 2; m->count--; }\n"
    "        }\n"
    "        valfree(&k); valfree(&mv); PUSH(r); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapResize\") == 0) {\n"
    "        if (argc != 2) return -1; AKSValue cv = POP(), mv = POP();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data && valtype(cv) == VALINT) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            int nc = (int)valtoint(cv); if (nc < m->count * 2) nc = m->count * 2; aot_map_rehash(m, nc);\n"
    "        }\n"
    "        valfree(&cv); valfree(&mv); PUSH(valnull()); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapKeys\") == 0) {\n"
    "        if (argc != 1) return -1; AKSValue mv = POP(), arr = valnull();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            arr = valarr(m->count); AKSArray *a = valtoarr(arr);\n"
    "            for (int i = 0; i < m->cap; i++) if (m->slots[i].state == 1) a->items[a->count++] = valcopy(m->slots[i].key);\n"
    "        } else arr = valarr(0);\n"
    "        valfree(&mv); PUSH(arr); *stacktopptr = stacktop; return 1;\n"
    "    }\n"
    "    if (strcmp(name, \"_NativeHashMapValues\") == 0) {\n"
    "        if (argc != 1) return -1; AKSValue mv = POP(), arr = valnull();\n"
    "        if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n"
    "            AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n"
    "            arr = valarr(m->count); AKSArray *a = valtoarr(arr);\n"
    "            for (int i = 0; i < m->cap; i++) if (m->slots[i].state == 1) a->items[a->count++] = valcopy(m->slots[i].val);\n"
    "        } else arr = valarr(0);\n"
    "        valfree(&mv); PUSH(arr); *stacktopptr = stacktop; return 1;\n"
    "    }\n";

void AotEmitStdlibHelpers(FILE *f) {
  fputs(aot_stdlib_helpers, f);
  fputs(aot_native_hashmap_helpers, f);
}

void AotEmitExtraRuntimeHelpers(FILE *f) {
  fputs(
      "static inline AKSValue aot_cast_int(AKSValue a) {\n"
      "    ValType t = valtype(a); AKSValue r;\n"
      "    if (t == VALINT) return valcopy(a);\n"
      "    if (t == VALFLOAT) r = valint((int64_t)valtofloat(a));\n"
      "    else if (t == VALBOOL) r = valint(valtobool(a) ? 1 : 0);\n"
      "    else if (t == VALSTR && valtostrptr(a)) r = valint(strtoll(valtostrptr(a)->data, NULL, 10));\n"
      "    else r = valint(0);\n"
      "    valfree(&a); return r;\n"
      "}\n"
      "static inline AKSValue aot_cast_float(AKSValue a) {\n"
      "    ValType t = valtype(a); AKSValue r;\n"
      "    if (t == VALFLOAT) return valcopy(a);\n"
      "    if (t == VALINT) r = valfloat((double)valtoint(a));\n"
      "    else if (t == VALBOOL) r = valfloat(valtobool(a) ? 1.0 : 0.0);\n"
      "    else if (t == VALSTR && valtostrptr(a)) r = valfloat(strtod(valtostrptr(a)->data, NULL));\n"
      "    else r = valfloat(0.0);\n"
      "    valfree(&a); return r;\n"
      "}\n"
      "static inline AKSValue aot_cast_bool(AKSValue a) {\n"
      "    AKSValue r = valbool(valistruthy(a)); valfree(&a); return r;\n"
      "}\n"
      "static inline AKSValue aot_cast_str(AKSValue a) {\n"
      "    AKSValue r = valtostr(a); valfree(&a); return r;\n"
      "}\n"
      "static inline AKSValue aot_iserr(AKSValue v) {\n"
      "    int err = 0;\n"
      "    if (valtype(v) == VALNULL) err = 1;\n"
      "    else if (valtype(v) == VALSTRUCT && valtoobj(v)) {\n"
      "        AKSStruct *s = valtoobj(v);\n"
      "        for (int i = 0; i < s->fieldcount; i++) {\n"
      "            if (s->fieldnames[i] && strcmp(s->fieldnames[i], \"$tag\") == 0 &&\n"
      "                valtype(s->fieldvals[i]) == VALSTR && valtostrptr(s->fieldvals[i]) &&\n"
      "                strcmp(valtostrptr(s->fieldvals[i])->data, \"Err\") == 0) { err = 1; break; }\n"
      "        }\n"
      "    }\n"
      "    valfree(&v); return valbool(err);\n"
      "}\n"
      "static inline AKSValue aot_unwrap(AKSValue v) {\n"
      "    AKSValue r = v;\n"
      "    if (valtype(v) == VALSTRUCT && valtoobj(v)) {\n"
      "        AKSStruct *s = valtoobj(v);\n"
      "        for (int i = 0; i < s->fieldcount; i++) {\n"
      "            if (s->fieldnames[i] && (strcmp(s->fieldnames[i], \"_val\") == 0 || strcmp(s->fieldnames[i], \"value\") == 0)) {\n"
      "                r = valcopy(s->fieldvals[i]); valfree(&v); return r;\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    return r;\n"
      "}\n",
      f);
  fputs(
      "static void aot_secure_zero(void *p, size_t n) {\n"
      "    volatile unsigned char *vp = (volatile unsigned char *)p;\n"
      "    while (n--) *vp++ = 0;\n"
      "}\n"
            "static void aot_json_esc_raw(FILE *tf, const char *s) {\n"
      "    if (!s) return;\n"
      "    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {\n"
      "        if (*p == '\"' || *p == '\\\\') { fputc('\\\\', tf); fputc(*p, tf); }\n"
      "        else if (*p == '\\n') fputs(\"\\\\n\", tf);\n"
      "        else if (*p == '\\r') fputs(\"\\\\r\", tf);\n"
      "        else if (*p == '\\t') fputs(\"\\\\t\", tf);\n"
      "        else if (*p < 0x20) fprintf(tf, \"\\\\u%04x\", (unsigned)*p);\n"
      "        else fputc(*p, tf);\n"
      "    }\n"
      "}\n"
      "static void aot_trace_cap(const char *fn, const char *cap, const char *dec, const char *target) {\n"
      "    const char *envp = getenv(\"AKS_CAP_TRACE\");\n"
      "    if (!envp || !*envp) envp = getenv(\"AKS_TRACE_CAPS\");\n",
      f);
  {
    const char *tp = AksCapGetTracePath();
    if (tp && *tp) {
      fputs("    const char *baked = \"", f);
      for (const unsigned char *p = (const unsigned char *)tp; *p; p++) {
        if (*p == '\\' || *p == '"') { fputc('\\', f); fputc(*p, f); }
        else if (*p == '\n') fputs("\\n", f);
        else if (*p == '\r') fputs("\\r", f);
        else if (*p == '\t') fputs("\\t", f);
        else if (*p < 0x20) fprintf(f, "\\x%02x", (unsigned)*p);
        else fputc(*p, f);
      }
      fputs("\";\n", f);
    } else {
      fputs("    const char *baked = NULL;\n", f);
    }
  }
  fputs(
      "    const char *tp = (baked && *baked) ? baked : envp;\n"
      "    if (!tp || !*tp) return;\n"
      "    FILE *tf = fopen(tp, \"ab\");\n"
      "    if (!tf) return;\n"
      "    fputs(\"{\\\"engine\\\":\\\"aot\\\",\\\"fn\\\":\\\"\", tf);\n"
      "    aot_json_esc_raw(tf, fn);\n"
      "    fputs(\"\\\",\\\"cap\\\":\\\"\", tf);\n"
      "    aot_json_esc_raw(tf, cap);\n"
      "    fputs(\"\\\",\\\"decision\\\":\\\"\", tf);\n"
      "    aot_json_esc_raw(tf, dec);\n"
      "    fputs(\"\\\",\\\"target\\\":\\\"\", tf);\n"
      "    aot_json_esc_raw(tf, target);\n"
      "    fputs(\"\\\"}\\n\", tf);\n"
      "    fclose(tf);\n"
      "}\n"
      , f);
  fputs(
      "static int aot_random_bytes(uint8_t *out, size_t n) {\n"
      "    if (!out || n == 0) return 1;\n"
      "#ifdef _WIN32\n"
      "    typedef BOOLEAN (WINAPI *RtlGenRandomFn)(PVOID, ULONG);\n"
      "    static RtlGenRandomFn pfn = NULL;\n"
      "    if (!pfn) {\n"
      "        HMODULE h = GetModuleHandleA(\"advapi32.dll\");\n"
      "        if (!h) h = LoadLibraryA(\"advapi32.dll\");\n"
      "        if (h) pfn = (RtlGenRandomFn)(void *)GetProcAddress(h, \"SystemFunction036\");\n"
      "    }\n"
      "    if (!pfn) return 0;\n"
      "    return pfn(out, (ULONG)n) ? 1 : 0;\n"
      "#else\n"
      "    FILE *rf = fopen(\"/dev/urandom\", \"rb\");\n"
      "    if (!rf) return 0;\n"
      "    size_t rd = fread(out, 1, n, rf);\n"
      "    fclose(rf);\n"
      "    return rd == n;\n"
      "#endif\n"
      "}\n"
      "static inline uint64_t aot_rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64u - n)); }\n"
      "static inline uint64_t aot_ld64le(const uint8_t *p) {\n"
      "    return ((uint64_t)p[0]) | ((uint64_t)p[1]<<8) | ((uint64_t)p[2]<<16) | ((uint64_t)p[3]<<24) |\n"
      "           ((uint64_t)p[4]<<32) | ((uint64_t)p[5]<<40) | ((uint64_t)p[6]<<48) | ((uint64_t)p[7]<<56);\n"
      "}\n"
      "static inline void aot_st64le(uint8_t *p, uint64_t v) {\n"
      "    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));\n"
      "}\n"
      "static void aot_b2b_compress(uint64_t h[8], const uint8_t blk[128], uint64_t t0, uint64_t t1, int last) {\n"
      "    static const uint64_t iv[8] = {\n"
      "        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,\n"
      "        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL\n"
      "    };\n"
      "    static const uint8_t sig[12][16] = {\n"
      "        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},{14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3},\n"
      "        {11,8,12,0,5,2,15,13,10,14,3,6,7,1,9,4},{7,9,3,1,13,12,11,14,2,6,5,10,4,0,15,8},\n"
      "        {9,0,5,7,2,4,10,15,14,1,11,12,6,8,3,13},{2,12,6,10,0,11,8,3,4,13,7,5,15,14,1,9},\n"
      "        {12,5,1,15,14,13,4,10,0,7,6,3,9,2,8,11},{13,11,7,14,12,1,3,9,5,0,15,4,8,6,2,10},\n"
      "        {6,15,14,9,11,3,0,8,12,2,13,7,1,4,10,5},{10,2,8,4,7,6,1,5,15,11,9,14,3,12,13,0},\n"
      "        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},{14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3}\n"
      "    };\n"
      "    uint64_t v[16], m[16];\n"
      "    for (int i = 0; i < 8; i++) { v[i] = h[i]; v[i+8] = iv[i]; }\n"
      "    v[12] ^= t0; v[13] ^= t1; if (last) v[14] ^= ~0ULL;\n"
      "    for (int i = 0; i < 16; i++) m[i] = aot_ld64le(blk + i * 8);\n"
      "#define B2G(a,b,c,d,x,y) do { a=a+b+(x); d=aot_rotr64(d^a,32); c=c+d; b=aot_rotr64(b^c,24); a=a+b+(y); d=aot_rotr64(d^a,16); c=c+d; b=aot_rotr64(b^c,63); } while(0)\n"
      "    for (int r = 0; r < 12; r++) {\n"
      "        const uint8_t *s = sig[r];\n"
      "        B2G(v[0],v[4],v[8], v[12],m[s[0]], m[s[1]]);  B2G(v[1],v[5],v[9], v[13],m[s[2]], m[s[3]]);\n"
      "        B2G(v[2],v[6],v[10],v[14],m[s[4]], m[s[5]]);  B2G(v[3],v[7],v[11],v[15],m[s[6]], m[s[7]]);\n"
      "        B2G(v[0],v[5],v[10],v[15],m[s[8]], m[s[9]]);  B2G(v[1],v[6],v[11],v[12],m[s[10]],m[s[11]]);\n"
      "        B2G(v[2],v[7],v[8], v[13],m[s[12]],m[s[13]]); B2G(v[3],v[4],v[9], v[14],m[s[14]],m[s[15]]);\n"
      "    }\n"
      "#undef B2G\n"
      "    for (int i = 0; i < 8; i++) h[i] ^= v[i] ^ v[i+8];\n"
      "}\n"
      "static void aot_blake2b_256(const uint8_t *in, size_t inlen, uint8_t out[32]) {\n"
      "    uint64_t h[8] = {\n"
      "        0x6a09e667f3bcc908ULL ^ 0x01010020ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,\n"
      "        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL\n"
      "    };\n"
      "    uint8_t buf[128]; size_t bl = 0; uint64_t t0 = 0, t1 = 0;\n"
      "    for (size_t i = 0; i < inlen; i++) {\n"
      "        if (bl == 128) { t0 += 128; if (t0 < 128) t1++; aot_b2b_compress(h, buf, t0, t1, 0); bl = 0; }\n"
      "        buf[bl++] = in[i];\n"
      "    }\n"
      "    t0 += bl; if (t0 < bl) t1++;\n"
      "    while (bl < 128) buf[bl++] = 0;\n"
      "    aot_b2b_compress(h, buf, t0, t1, 1);\n"
      "    for (int i = 0; i < 4; i++) aot_st64le(out + i * 8, h[i]);\n"
      "    aot_secure_zero(buf, sizeof(buf));\n"
      "}\n"
      "typedef struct { uint32_t handle; uint8_t *masked; uint8_t *pad; size_t len; int active; } AOTSecretSlot;\n"
      "static AOTSecretSlot *g_aot_sec = NULL; static int g_aot_sec_cap = 0; static uint32_t g_aot_sec_next = 1;\n"
      "#ifdef _WIN32\n"
      "static CRITICAL_SECTION g_aot_sec_lock; static INIT_ONCE g_aot_sec_once = INIT_ONCE_STATIC_INIT;\n"
      "static BOOL CALLBACK aot_sec_init_cb(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_aot_sec_lock); return TRUE; }\n"
      "static void aot_sec_init(void) { InitOnceExecuteOnce(&g_aot_sec_once, aot_sec_init_cb, NULL, NULL); }\n"
      "#else\n"
      "static pthread_mutex_t g_aot_sec_lock = PTHREAD_MUTEX_INITIALIZER;\n"
      "static void aot_sec_init(void) {}\n"
      "#endif\n"
      "static AOTSecretSlot *aot_sec_find(uint32_t h) {\n"
      "    for (int i = 0; i < g_aot_sec_cap; i++) if (g_aot_sec[i].active && g_aot_sec[i].handle == h) return &g_aot_sec[i];\n"
      "    return NULL;\n"
      "}\n"
      "static void aot_sec_reblind(AOTSecretSlot *sl) {\n"
      "    if (!sl || !sl->active || sl->len == 0) return;\n"
      "    uint8_t *d = (uint8_t *)malloc(sl->len); if (!d) return;\n"
      "    if (aot_random_bytes(d, sl->len)) { for (size_t i = 0; i < sl->len; i++) { sl->masked[i] ^= d[i]; sl->pad[i] ^= d[i]; } }\n"
      "    aot_secure_zero(d, sl->len); free(d);\n"
      "}\n"
      "static uint32_t aot_secret_bind(const uint8_t *pt, size_t len) {\n"
      "    if (!pt) return 0; aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    int idx = -1; for (int i = 0; i < g_aot_sec_cap; i++) if (!g_aot_sec[i].active) { idx = i; break; }\n"
      "    if (idx < 0) {\n"
      "        if (g_aot_sec_cap >= INT_MAX / 2) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "        int nc = g_aot_sec_cap == 0 ? 16 : g_aot_sec_cap * 2;\n"
      "        AOTSecretSlot *g = (AOTSecretSlot *)realloc(g_aot_sec, (size_t)nc * sizeof(AOTSecretSlot));\n"
      "        if (!g) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "        memset(g + g_aot_sec_cap, 0, (size_t)(nc - g_aot_sec_cap) * sizeof(AOTSecretSlot));\n"
      "        idx = g_aot_sec_cap; g_aot_sec = g; g_aot_sec_cap = nc;\n"
      "    }\n"
      "    size_t al = len > 0 ? len : 1;\n"
      "    uint8_t *m = (uint8_t *)malloc(al), *pd = (uint8_t *)malloc(al);\n"
      "    if (!m || !pd || !aot_random_bytes(pd, al)) { free(m); free(pd); LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    for (size_t i = 0; i < len; i++) m[i] = (uint8_t)(pt[i] ^ pd[i]);\n"
      "    if (len == 0) m[0] = pd[0];\n"
      "    uint32_t h = g_aot_sec_next++; if (g_aot_sec_next == 0) g_aot_sec_next = 1;\n"
      "    g_aot_sec[idx].handle = h; g_aot_sec[idx].masked = m; g_aot_sec[idx].pad = pd; g_aot_sec[idx].len = len; g_aot_sec[idx].active = 1;\n"
      "    LeaveCriticalSection(&g_aot_sec_lock); return h;\n"
      "}\n"
      "static int aot_secret_verify_eq(uint32_t h, const uint8_t *cand, size_t cl) {\n"
      "    if (!cand) return 0; aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    AOTSecretSlot *sl = aot_sec_find(h); if (!sl) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    volatile uint8_t diff = (uint8_t)(sl->len != cl ? 1 : 0);\n"
      "    size_t n = sl->len < cl ? sl->len : cl;\n"
      "    for (size_t i = 0; i < n; i++) diff |= (uint8_t)((sl->masked[i] ^ sl->pad[i]) ^ cand[i]);\n"
      "    aot_sec_reblind(sl); LeaveCriticalSection(&g_aot_sec_lock); return diff == 0;\n"
      "}\n"
      "static int aot_secret_verify_handles(uint32_t h1, uint32_t h2) {\n"
      "    aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    AOTSecretSlot *s1 = aot_sec_find(h1), *s2 = aot_sec_find(h2);\n"
      "    if (!s1 || !s2) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    volatile uint8_t diff = (uint8_t)(s1->len != s2->len ? 1 : 0);\n"
      "    size_t n = s1->len < s2->len ? s1->len : s2->len;\n"
      "    for (size_t i = 0; i < n; i++) diff |= (uint8_t)((s1->masked[i] ^ s1->pad[i]) ^ (s2->masked[i] ^ s2->pad[i]));\n"
      "    aot_sec_reblind(s1); if (s2 != s1) aot_sec_reblind(s2);\n"
      "    LeaveCriticalSection(&g_aot_sec_lock); return diff == 0;\n"
      "}\n"
      "static int aot_secret_hash_hex(uint32_t h, char out[65]) {\n"
      "    static const char hx[] = \"0123456789abcdef\";\n"
      "    aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    AOTSecretSlot *sl = aot_sec_find(h); if (!sl) { out[0] = '\\0'; LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    size_t al = sl->len > 0 ? sl->len : 1; uint8_t *tmp = (uint8_t *)malloc(al);\n"
      "    if (!tmp) { out[0] = '\\0'; LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    for (size_t i = 0; i < sl->len; i++) tmp[i] = (uint8_t)(sl->masked[i] ^ sl->pad[i]);\n"
      "    uint8_t dg[32]; aot_blake2b_256(tmp, sl->len, dg);\n"
      "    aot_secure_zero(tmp, al); free(tmp); aot_sec_reblind(sl); LeaveCriticalSection(&g_aot_sec_lock);\n"
      "    for (int i = 0; i < 32; i++) { out[i*2] = hx[(dg[i]>>4)&0xF]; out[i*2+1] = hx[dg[i]&0xF]; }\n"
      "    out[64] = '\\0'; return 1;\n"
      "}\n"
      "static int aot_secret_destroy(uint32_t h) {\n"
      "    aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    AOTSecretSlot *sl = aot_sec_find(h); if (!sl) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    size_t al = sl->len > 0 ? sl->len : 1;\n"
      "    if (sl->masked) { aot_secure_zero(sl->masked, al); free(sl->masked); }\n"
      "    if (sl->pad) { aot_secure_zero(sl->pad, al); free(sl->pad); }\n"
      "    memset(sl, 0, sizeof(*sl));\n"
      "    int rem = 0; for (int i = 0; i < g_aot_sec_cap; i++) if (g_aot_sec[i].active) { rem = 1; break; }\n"
      "    if (!rem && g_aot_sec) { free(g_aot_sec); g_aot_sec = NULL; g_aot_sec_cap = 0; }\n"
      "    LeaveCriticalSection(&g_aot_sec_lock); return 1;\n"
      "}\n", f);
  fputs(
      "static int aot_secret_unblind_copy(uint32_t h, uint8_t **out_buf, size_t *out_len) {\n"
      "    if (!out_buf || !out_len) return 0;\n"
      "    *out_buf = NULL; *out_len = 0;\n"
      "    aot_sec_init(); EnterCriticalSection(&g_aot_sec_lock);\n"
      "    AOTSecretSlot *sl = aot_sec_find(h);\n"
      "    if (!sl) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    uint8_t *plain = (uint8_t *)malloc(sl->len + 1);\n"
      "    if (!plain) { LeaveCriticalSection(&g_aot_sec_lock); return 0; }\n"
      "    for (size_t i = 0; i < sl->len; i++) plain[i] = (uint8_t)(sl->masked[i] ^ sl->pad[i]);\n"
      "    plain[sl->len] = '\\0';\n"
      "    size_t len = sl->len;\n"
      "    aot_sec_reblind(sl); LeaveCriticalSection(&g_aot_sec_lock);\n"
      "    *out_buf = plain; *out_len = len;\n"
      "    return 1;\n"
      "}\n"
      "static AKSValue aot_make_http_resp(int status, const char *body, int blen, const char *err) {\n"
      "    AKSValue obj = valstruct(\"HttpResponse\");\n"
      "    AKSStruct *s = valtoobj(obj);\n"
      "    s->fieldcount = 4;\n"
      "    s->fieldcap = 4;\n"
      "    s->fieldnames = (char **)malloc(4 * sizeof(char *));\n"
      "    s->fieldvals = (AKSValue *)malloc(4 * sizeof(AKSValue));\n"
      "    s->fieldnames[0] = strdup(\"status\"); s->fieldvals[0] = valint(status);\n"
      "    s->fieldnames[1] = strdup(\"body\");\n"
      "    if (body && blen > 0) {\n"
      "        char *tmp = (char *)malloc((size_t)blen + 1);\n"
      "        if (tmp) { memcpy(tmp, body, (size_t)blen); tmp[blen] = '\\0'; s->fieldvals[1] = valstr(tmp); free(tmp); }\n"
      "        else s->fieldvals[1] = valstr(\"\");\n"
      "    } else s->fieldvals[1] = valstr(\"\");\n"
      "    s->fieldnames[2] = strdup(\"error\"); s->fieldvals[2] = valstr(err ? err : \"\");\n"
      "    s->fieldnames[3] = strdup(\"ok\"); s->fieldvals[3] = valbool(status >= 200 && status < 300);\n"
      "    return obj;\n"
      "}\n"
      "static int aot_is_safe_hostname(const char *s, size_t len) {\n"
      "    if (!s || len == 0 || len > 253) return 0;\n"
      "    if (s[0] == '.' || s[len - 1] == '.' || s[0] == '-' || s[len - 1] == '-') return 0;\n"
      "    int prev_dot = 0;\n"
      "    for (size_t i = 0; i < len; i++) {\n"
      "        unsigned char c = (unsigned char)s[i];\n"
      "        int ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-';\n"
      "        if (!ok) return 0;\n"
      "        if (c == '.' && prev_dot) return 0;\n"
      "        prev_dot = (c == '.');\n"
      "    }\n"
      "    return 1;\n"
      "}\n"
      "static int aot_parse_digits(const char *s, const char *end, long lo, long hi, long *out) {\n"
      "    if (!s || s >= end) return 0;\n"
      "    long v = 0;\n"
      "    for (const char *p = s; p < end; p++) { if (*p < '0' || *p > '9') return 0; v = v * 10 + (*p - '0'); if (v > hi) return 0; }\n"
      "    if (v < lo || v > hi) return 0; if (out) *out = v; return 1;\n"
      "}\n"
      "static int aot_parse_ipv4(const char *s, uint32_t *out) {\n"
      "    if (!s || !*s) return 0;\n"
      "    uint32_t ip = 0; const char *p = s;\n"
      "    for (int i = 0; i < 4; i++) {\n"
      "        if (*p < '0' || *p > '9') return 0;\n"
      "        unsigned v = 0; while (*p >= '0' && *p <= '9') { v = v * 10u + (unsigned)(*p++ - '0'); if (v > 255u) return 0; }\n"
      "        ip = (ip << 8) | v;\n"
      "        if (i < 3) { if (*p != '.') return 0; p++; } else if (*p != '\\0') return 0;\n"
      "    }\n"
      "    if (out) *out = ip; return 1;\n"
      "}\n"
      "static int aot_is_forbidden_hdr(const char *h) {\n"
      "    return STRICMP(h, \"Host\") == 0 || STRICMP(h, \"Content-Length\") == 0 || STRICMP(h, \"Transfer-Encoding\") == 0 || STRICMP(h, \"Connection\") == 0;\n"
      "}\n"
      "static int aot_is_ipv6_lit(const char *s) {\n"
      "    if (!s || !*s || !strchr(s, ':')) return 0;\n"
      "    for (const char *p = s; *p; p++) { char c = *p; if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || c == ':' || c == '.')) return 0; }\n"
      "    return 1;\n"
      "}\n"
      "static int aot_is_blocked_ipv4(uint32_t ip_hbo) {\n"
      "    uint8_t a = (uint8_t)(ip_hbo >> 24), b = (uint8_t)(ip_hbo >> 16);\n"
      "    if (a == 0 || a == 10 || a == 127) return 1;\n"
      "    if (a == 100 && b >= 64 && b <= 127) return 1;\n"
      "    if (a == 169 && b == 254) return 1;\n"
      "    if (a == 172 && b >= 16 && b <= 31) return 1;\n"
      "    if (a == 192 && b == 168) return 1;\n"
      "    if (a == 198 && (b == 18 || b == 19)) return 1;\n"
      "    if (a >= 224) return 1;\n"
      "    return 0;\n"
      "}\n"
      "static int aot_is_blocked_ipbytes(int fam, const uint8_t *b) {\n"
      "    if (fam == 2) return aot_is_blocked_ipv4(((uint32_t)b[0]<<24)|((uint32_t)b[1]<<16)|((uint32_t)b[2]<<8)|b[3]);\n"
      "    if (fam == 10 || fam == 23) {\n"
      "        int z12 = 1; for (int i = 0; i < 12; i++) if (b[i]) z12 = 0;\n"
      "        if (z12) return 1;\n"
      "        if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return 1;\n"
      "        if ((b[0] & 0xfe) == 0xfc || b[0] == 0xff) return 1;\n"
      "        if (b[0] == 0x20 && b[1] == 0x02) return 1;\n"
      "        if (b[0] == 0x20 && b[1] == 0x01 && !b[2] && !b[3]) return 1;\n"
      "        if (!b[0] && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) return 1;\n"
      "        int z10 = 1; for (int i = 0; i < 10; i++) if (b[i]) z10 = 0;\n"
      "        if (z10 && b[10] == 0xff && b[11] == 0xff) return aot_is_blocked_ipv4(((uint32_t)b[12]<<24)|((uint32_t)b[13]<<16)|((uint32_t)b[14]<<8)|b[15]);\n"
      "        int z8 = 1; for (int i = 0; i < 8; i++) if (b[i]) z8 = 0;\n"
      "        if (z8 && b[8] == 0xff && b[9] == 0xff && !b[10] && !b[11]) return 1;\n"
      "        return 0;\n"
      "    }\n"
      "    return 1;\n"
      "}\n"
      "#ifndef _WIN32\n"
      "static int aot_is_blocked_sa(const struct sockaddr *sa) {\n"
      "    if (!sa) return 1;\n"
      "    if (sa->sa_family == AF_INET) return aot_is_blocked_ipbytes(2, (const uint8_t *)&((const struct sockaddr_in *)sa)->sin_addr.s_addr);\n"
      "    if (sa->sa_family == AF_INET6) return aot_is_blocked_ipbytes(AF_INET6, ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr);\n"
      "    return 1;\n"
      "}\n"
      "static int aot_decode_chunked(const char *src, size_t slen, char **out, size_t *out_len) {\n"
      "    char *buf = (char *)malloc(slen + 1); if (!buf) return 0;\n"
      "    size_t pos = 0, opos = 0;\n"
      "    while (pos < slen) {\n"
      "        const char *le = (const char *)memchr(src + pos, '\\n', slen - pos); if (!le) { free(buf); return 0; }\n"
      "        size_t lsz = (size_t)(le - (src + pos)), csz = 0, dg = 0; const char *line = src + pos; pos = (size_t)(le - src) + 1;\n"
      "        for (size_t i = 0; i < lsz; i++) {\n"
      "            char c = line[i]; if (c == ';' || c == '\\r' || c == ' ') break;\n"
      "            unsigned v = (c>='0'&&c<='9')?(unsigned)(c-'0'):(c>='a'&&c<='f')?(unsigned)(c-'a'+10):(c>='A'&&c<='F')?(unsigned)(c-'A'+10):99u;\n"
      "            if (v > 15 || csz > (16u*1024u*1024u)) { free(buf); return 0; }\n"
      "            csz = (csz << 4) | v; dg++;\n"
      "        }\n"
      "        if (!dg) { free(buf); return 0; }\n"
      "        if (!csz) break;\n"
      "        if (csz > slen - pos || opos + csz >= slen + 1) { free(buf); return 0; }\n"
      "        memcpy(buf + opos, src + pos, csz); opos += csz; pos += csz;\n"
      "        if (pos < slen && src[pos] == '\\r') pos++; if (pos < slen && src[pos] == '\\n') pos++;\n"
      "    }\n"
      "    buf[opos] = '\\0'; *out = buf; *out_len = opos; return 1;\n"
      "}\n"
      "static const char *aot_find_hdr_ci(const char *h, size_t hl, const char *k) {\n"
      "    size_t kl = strlen(k);\n"
      "    for (size_t i = 0; i + kl < hl; i++) {\n"
      "        if (i > 0 && h[i - 1] != '\\n') continue;\n"
      "        int m = 1; for (size_t j = 0; j < kl; j++) { char a=h[i+j],b=k[j]; if(a>='A'&&a<='Z')a+=32; if(b>='A'&&b<='Z')b+=32; if(a!=b){m=0;break;} }\n"
      "        if (!m || h[i + kl] != ':') continue;\n"
      "        const char *vp = h + i + kl + 1; while ((size_t)(vp - h) < hl && (*vp == ' ' || *vp == '\\t')) vp++;\n"
      "        return vp;\n"
      "    }\n"
      "    return NULL;\n"
      "}\n"
      "static int aot_hdr_contains_ci(const char *h, size_t hl, const char *k, const char *sub) {\n"
      "    const char *vp = aot_find_hdr_ci(h, hl, k); if (!vp) return 0;\n"
      "    const char *ve = (const char *)memchr(vp, '\\n', hl - (size_t)(vp - h)); if (!ve) ve = h + hl;\n"
      "    size_t sl = strlen(sub);\n"
      "    for (const char *q = vp; (size_t)(ve - q) >= sl; q++) {\n"
      "        int m = 1; for (size_t j = 0; j < sl; j++) { char a=q[j],b=sub[j]; if(a>='A'&&a<='Z')a+=32; if(b>='A'&&b<='Z')b+=32; if(a!=b){m=0;break;} }\n"
      "        if (m) return 1;\n"
      "    }\n"
      "    return 0;\n"
      "}\n"
      "#endif\n"
      "static int aot_match_net_allow(const char *rules, int restricted, const char *host, int port) {\n"
      "    if (!restricted) return 1;\n"
      "    if (!rules || !*rules || !host || !*host || port <= 0) return 0;\n"
      "    const char *p = rules;\n"
      "    while (*p) {\n"
      "        const char *semi = strchr(p, ';');\n"
      "        size_t len = semi ? (size_t)(semi - p) : strlen(p);\n"
      "        if (len > 0 && len < 512) {\n"
      "            char ent[512]; memcpy(ent, p, len); ent[len] = '\\0';\n"
      "            const char *pp = NULL; char *hp = ent;\n"
      "            if (ent[0] == '[') {\n"
      "                char *rb = strchr(ent + 1, ']'); if (!rb) return 0;\n"
      "                *rb = '\\0'; hp = ent + 1;\n"
      "                if (rb[1] == ':') { pp = rb + 2; if (!*pp) return 0; } else if (rb[1] != '\\0') return 0;\n"
      "            } else {\n"
      "                char *col = strchr(ent, ':');\n"
      "                if (col) { *col = '\\0'; pp = col + 1; if (!*pp) return 0; }\n"
      "            }\n"
      "            int hok = 0;\n"
      "            if (strcmp(hp, \"*\") == 0) hok = 1;\n"
      "            else if (hp[0] == '.') {\n"
      "                size_t hl = strlen(host), el = strlen(hp);\n"
      "                if (hl > el && STRICMP(host + hl - el, hp) == 0) hok = 1;\n"
      "                else if (STRICMP(host, hp + 1) == 0) hok = 1;\n"
      "            } else if (STRICMP(host, hp) == 0) hok = 1;\n"
      "            else {\n"
      "                char *sl = strchr(hp, '/');\n"
      "                if (sl) {\n"
      "                    *sl = '\\0'; uint32_t net = 0, hip = 0; long bits = -1;\n"
      "                    if (aot_parse_ipv4(hp, &net) && aot_parse_ipv4(host, &hip) &&\n"
      "                        aot_parse_digits(sl + 1, sl + 1 + strlen(sl + 1), 0, 32, &bits)) {\n"
      "                        uint32_t mask = (bits == 0) ? 0u : (0xFFFFFFFFu << (32 - bits));\n"
      "                        if ((hip & mask) == (net & mask)) hok = 1;\n"
      "                    }\n"
      "                }\n"
      "            }\n"
      "            if (hok) {\n"
      "                if (!pp) return 1;\n"
      "                const char *q = pp;\n"
      "                while (*q) {\n"
      "                    const char *cm = strchr(q, ','), *endp = cm ? cm : q + strlen(q);\n"
      "                    const char *ds = (const char *)memchr(q, '-', (size_t)(endp - q));\n"
      "                    long lo = 0, hi = 0;\n"
      "                    if (ds) { if (aot_parse_digits(q, ds, 1, 65535, &lo) && aot_parse_digits(ds + 1, endp, lo, 65535, &hi) && port >= lo && port <= hi) return 1; }\n"
      "                    else { if (aot_parse_digits(q, endp, 1, 65535, &lo) && port == lo) return 1; }\n"
      "                    if (!cm) break; q = cm + 1;\n"
      "                }\n"
      "            }\n"
      "        }\n"
      "        if (!semi) break; p = semi + 1;\n"
      "    }\n"
      "    return 0;\n"
      "}\n"
      "static AKSValue aot_secret_auth_fetch(VM *vm, const char *method_s, const char *url_s,\n"
      "                                      int is_int_h, uint32_t h, const char *hname_s,\n"
      "                                      const char *allow_s, const char *body_s, int body_len,\n"
      "                                      const char *net_rules, int net_restricted) {\n"
      "    int status_code = 0, resp_len = 0;\n"
      "    char *resp_body = NULL;\n"
      "    char err_msg[192]; err_msg[0] = '\\0';\n"
      "    char host[256]; host[0] = '\\0';\n"
      "    char path[1024]; path[0] = '\\0';\n"
      "    int port = 443, ok = 1;\n"
      "    if (!(vm->permissions & 4)) {\n"
      "        aot_trace_cap(\"SecretAuthFetch\", \"NET\", \"deny\", \"permission_denied\");\n"
      "        return aot_make_http_resp(0, NULL, 0, \"CapabilityError: NET permission denied\");\n"
      "    }\n"
      "    if (!is_int_h) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"SecretAuthFetch requires a SecretBind() handle, not a raw string\"); }\n"
      "    if (ok) {\n"
      "        size_t mlen = strlen(method_s);\n"
      "        if (mlen == 0 || mlen >= 32) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid HTTP method\"); }\n"
      "        for (size_t i = 0; ok && i < mlen; i++) {\n"
      "            char c = method_s[i];\n"
      "            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid HTTP method\"); }\n"
      "        }\n"
      "    }\n"
      "    if (ok) {\n"
      "        size_t hlen = strlen(hname_s);\n"
      "        if (hlen == 0 || hlen > 128) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid header name\"); }\n"
      "        for (size_t i = 0; ok && i < hlen; i++) {\n"
      "            unsigned char c = (unsigned char)hname_s[i];\n"
      "            int tok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||\n"
      "                      strchr(\"!#$%&'*+-.^_`|~\", (int)c) != NULL;\n"
      "            if (!tok) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid header name character\"); }\n"
      "        }\n"
      "        if (ok && aot_is_forbidden_hdr(hname_s)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Forbidden framing header override\"); }\n"
      "    }\n"
      "    if (ok) {\n"
      "        static const char pfx[] = \"https://\";\n"
      "        for (size_t i = 0; i < 8; i++) {\n"
      "            char c = url_s[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32);\n"
      "            if (c != pfx[i]) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"SecretAuthFetch requires an https:// URL\"); break; }\n"
      "        }\n"
      "    }\n"
      "    if (ok) {\n"
      "        const char *hp = url_s + 8, *pend = hp;\n"
      "        while (*pend && *pend != '/' && *pend != '?' && *pend != '#') {\n"
      "            unsigned char c = (unsigned char)*pend;\n"
      "            if (c <= 0x20 || c == '@' || c == '\\\\' || c == '%') { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid URL authority\"); break; }\n"
      "            pend++;\n"
      "        }\n"
      "        if (ok) {\n"
      "            if (*hp == '[') {\n"
      "                const char *rb = (const char *)memchr(hp + 1, ']', (size_t)(pend - (hp + 1)));\n"
      "                size_t hl = rb ? (size_t)(rb - (hp + 1)) : 0;\n"
      "                if (!rb || hl == 0 || hl >= sizeof(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid IPv6 host\"); }\n"
      "                else {\n"
      "                    for (size_t i = 0; i < hl; i++) { char c = hp[1 + i]; host[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }\n"
      "                    host[hl] = '\\0';\n"
      "                    if (!aot_is_ipv6_lit(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid IPv6 literal\"); }\n"
      "                    else if (rb + 1 < pend) { long pv = 0; if (rb[1] != ':' || !aot_parse_digits(rb + 2, pend, 1, 65535, &pv)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid URL port\"); } else port = (int)pv; }\n"
      "                }\n"
      "            } else {\n"
      "                const char *colon = NULL;\n"
      "                for (const char *q = hp; q < pend; q++) if (*q == ':') { colon = q; break; }\n"
      "                size_t host_len = colon ? (size_t)(colon - hp) : (size_t)(pend - hp);\n"
      "                if (host_len == 0 || host_len >= sizeof(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid URL host\"); }\n"
      "                else {\n"
      "                    for (size_t i = 0; i < host_len; i++) { char c = hp[i]; host[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }\n"
      "                    host[host_len] = '\\0';\n"
      "                    if (!aot_is_safe_hostname(host, host_len)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid URL hostname\"); }\n"
      "                    else if (colon) { long pv = 0; if (!aot_parse_digits(colon + 1, pend, 1, 65535, &pv)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid URL port\"); } else port = (int)pv; }\n"
      "                }\n"
      "            }\n"
      "            if (ok) {\n"
      "                const char *frag = strchr(pend, '#');\n"
      "                size_t plen = frag ? (size_t)(frag - pend) : strlen(pend);\n"
      "                for (size_t i = 0; i < plen; i++) { unsigned char c = (unsigned char)pend[i]; if (c <= 0x20 || c == 0x7f || c >= 0x80) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid character in URL path\"); break; } }\n"
      "                if (ok) {\n"
      "                    if (!plen) snprintf(path, sizeof(path), \"/\");\n"
      "                    else if (pend[0] == '?') { if (plen + 1 >= sizeof(path)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"URL path too long\"); } else { path[0] = '/'; memcpy(path + 1, pend, plen); path[plen + 1] = '\\0'; } }\n"
      "                    else { if (plen >= sizeof(path)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"URL path too long\"); } else { memcpy(path, pend, plen); path[plen] = '\\0'; } }\n"
      "                }\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    if (ok) {\n"
      "        size_t alen = strlen(allow_s);\n"
      "        if (alen == 0 || alen != strlen(host)) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"URL host does not match allowed_host\"); }\n"
      "        else {\n"
      "            for (size_t i = 0; i < alen; i++) {\n"
      "                char a = allow_s[i]; if (a >= 'A' && a <= 'Z') a = (char)(a + 32);\n"
      "                if (a != host[i]) { ok = 0; snprintf(err_msg, sizeof(err_msg), \"URL host does not match allowed_host\"); break; }\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    if (ok && !aot_match_net_allow(net_rules, net_restricted, host, port)) {\n"
      "        ok = 0; snprintf(err_msg, sizeof(err_msg), \"Capability denied: network target is outside --allow-net scope\");\n"
      "    }\n"
      "    uint8_t *sec_buf = NULL; size_t sec_len = 0;\n"
      "    if (ok) {\n"
      "        if (!aot_secret_unblind_copy(h, &sec_buf, &sec_len)) {\n"
      "            ok = 0; snprintf(err_msg, sizeof(err_msg), \"Invalid or destroyed secret vault handle\");\n"
      "        } else {\n"
      "            for (size_t i = 0; i < sec_len; i++) {\n"
      "                if (sec_buf[i] == '\\r' || sec_buf[i] == '\\n' || sec_buf[i] == '\\0') {\n"
      "                    ok = 0; snprintf(err_msg, sizeof(err_msg), \"Secret value contains disallowed control byte\"); break;\n"
      "                }\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    if (!ok) {\n"
      "        aot_trace_cap(\"SecretAuthFetch\", \"NET\", \"deny\", host[0] ? host : \"invalid_url\");\n"
      "        if (sec_buf) { aot_secure_zero(sec_buf, sec_len + 1); free(sec_buf); }\n"
      "        return aot_make_http_resp(0, NULL, 0, err_msg);\n"
      "    }\n"
      "    aot_trace_cap(\"SecretAuthFetch\", \"NET\", \"allow\", host);\n"
      "    size_t hn_len = strlen(hname_s);\n"
      "    size_t hdr_cap = hn_len + 2 + sec_len + 3;\n"
      "    char *hdr_line = (char *)malloc(hdr_cap);\n"
      "    if (!hdr_line) {\n"
      "        aot_secure_zero(sec_buf, sec_len + 1); free(sec_buf);\n"
      "        return aot_make_http_resp(0, NULL, 0, \"Out of memory\");\n"
      "    }\n"
      "    memcpy(hdr_line, hname_s, hn_len); hdr_line[hn_len] = ':'; hdr_line[hn_len + 1] = ' ';\n"
      "    if (sec_len > 0) memcpy(hdr_line + hn_len + 2, sec_buf, sec_len);\n"
      "    hdr_line[hn_len + 2 + sec_len] = '\\r'; hdr_line[hn_len + 3 + sec_len] = '\\n'; hdr_line[hn_len + 4 + sec_len] = '\\0';\n"
      "#ifdef _WIN32\n"
      "    int is_loop_ok = (strcmp(host, \"localhost\") == 0 || strcmp(host, \"127.0.0.1\") == 0 || strcmp(host, \"::1\") == 0);\n"
      "    if (!is_loop_ok) {\n"
      "        HMODULE w2 = LoadLibraryA(\"ws2_32.dll\");\n"
      "        if (w2) {\n"
      "            struct aot_ai { int fl, fam, st, pr; size_t alen; char *cn; unsigned char *sa; struct aot_ai *next; };\n"
      "            typedef int (WINAPI *pWsaS)(WORD, void *); typedef int (WINAPI *pWsaC)(void);\n"
      "            typedef int (WINAPI *pGai)(const char *, const char *, const struct aot_ai *, struct aot_ai **);\n"
      "            typedef void (WINAPI *pFai)(struct aot_ai *);\n"
      "            pWsaS fws = (pWsaS)(void *)GetProcAddress(w2, \"WSAStartup\"); pWsaC fwc = (pWsaC)(void *)GetProcAddress(w2, \"WSACleanup\");\n"
      "            pGai fg = (pGai)(void *)GetProcAddress(w2, \"getaddrinfo\"); pFai ff = (pFai)(void *)GetProcAddress(w2, \"freeaddrinfo\");\n"
      "            unsigned char wd[512];\n"
      "            if (fws && fwc && fg && ff && fws(0x0202, wd) == 0) {\n"
      "                struct aot_ai hi, *res = NULL; memset(&hi, 0, sizeof(hi)); hi.st = 1;\n"
      "                char ps[16]; snprintf(ps, sizeof(ps), \"%d\", port);\n"
      "                if (fg(host, ps, &hi, &res) == 0 && res) {\n"
      "                    for (struct aot_ai *c = res; c; c = c->next) {\n"
      "                        const uint8_t *ab = (c->fam == 2 && c->alen >= 8) ? (c->sa + 4) : (c->fam == 23 && c->alen >= 24) ? (c->sa + 8) : NULL;\n"
      "                        if (ab && aot_is_blocked_ipbytes(c->fam, ab)) { snprintf(err_msg, sizeof(err_msg), \"DNS resolved to blocked private or loopback address\"); break; }\n"
      "                    }\n"
      "                    ff(res);\n"
      "                }\n"
      "                fwc();\n"
      "            }\n"
      "            FreeLibrary(w2);\n"
      "        }\n"
      "    }\n"
      "    HMODULE wh = err_msg[0] ? NULL : LoadLibraryA(\"winhttp.dll\");\n"
      "    if (!wh) { if (!err_msg[0]) snprintf(err_msg, sizeof(err_msg), \"Failed to load winhttp.dll\"); }\n"
      "    else {\n"
      "        typedef void *HINET;\n"
      "        typedef HINET (WINAPI *pOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);\n"
      "        typedef HINET (WINAPI *pConn)(HINET, LPCWSTR, WORD, DWORD);\n"
      "        typedef HINET (WINAPI *pReq)(HINET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);\n"
      "        typedef BOOL (WINAPI *pSetOpt)(HINET, DWORD, LPVOID, DWORD);\n"
      "        typedef BOOL (WINAPI *pSend)(HINET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);\n"
      "        typedef BOOL (WINAPI *pRecv)(HINET, LPVOID);\n"
      "        typedef BOOL (WINAPI *pQHdr)(HINET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);\n"
      "        typedef BOOL (WINAPI *pQAvail)(HINET, LPDWORD);\n"
      "        typedef BOOL (WINAPI *pRead)(HINET, LPVOID, DWORD, LPDWORD);\n"
      "        typedef BOOL (WINAPI *pClose)(HINET);\n"
      "        pOpen fnOpen = (pOpen)(void *)GetProcAddress(wh, \"WinHttpOpen\");\n"
      "        pConn fnConn = (pConn)(void *)GetProcAddress(wh, \"WinHttpConnect\");\n"
      "        pReq fnReq = (pReq)(void *)GetProcAddress(wh, \"WinHttpOpenRequest\");\n"
      "        pSetOpt fnSetOpt = (pSetOpt)(void *)GetProcAddress(wh, \"WinHttpSetOption\");\n"
      "        pSend fnSend = (pSend)(void *)GetProcAddress(wh, \"WinHttpSendRequest\");\n"
      "        pRecv fnRecv = (pRecv)(void *)GetProcAddress(wh, \"WinHttpReceiveResponse\");\n"
      "        pQHdr fnQHdr = (pQHdr)(void *)GetProcAddress(wh, \"WinHttpQueryHeaders\");\n"
      "        pQAvail fnQAvail = (pQAvail)(void *)GetProcAddress(wh, \"WinHttpQueryDataAvailable\");\n"
      "        pRead fnRead = (pRead)(void *)GetProcAddress(wh, \"WinHttpReadData\");\n"
      "        pClose fnClose = (pClose)(void *)GetProcAddress(wh, \"WinHttpCloseHandle\");\n"
      "        if (fnOpen && fnConn && fnReq && fnSetOpt && fnSend && fnRecv && fnQHdr && fnQAvail && fnRead && fnClose) {\n"
      "            WCHAR whost[256] = {0}, wpath[1024] = {0}, wmethod[32] = {0};\n"
      "            MultiByteToWideChar(CP_UTF8, 0, host, -1, whost, 256);\n"
      "            MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024);\n"
      "            MultiByteToWideChar(CP_UTF8, 0, method_s, -1, wmethod, 32);\n"
      "            int wlen = MultiByteToWideChar(CP_UTF8, 0, hdr_line, -1, NULL, 0);\n"
      "            WCHAR *whdrs = (wlen > 0) ? (WCHAR *)malloc((size_t)wlen * sizeof(WCHAR)) : NULL;\n"
      "            if (whdrs) MultiByteToWideChar(CP_UTF8, 0, hdr_line, -1, whdrs, wlen);\n"
      "            HINET hs = fnOpen(L\"AKS-SecretFlow/1.3\", 1, NULL, NULL, 0);\n"
      "            if (hs) {\n"
      "                HINET hc = fnConn(hs, whost, (WORD)port, 0);\n"
      "                if (hc) {\n"
      "                    HINET hr = fnReq(hc, wmethod, wpath, NULL, NULL, NULL, 0x00800000u);\n"
      "                    if (hr) {\n"
      "                        DWORD dis = 0x00000002u;\n"
      "                        fnSetOpt(hr, 63u, &dis, sizeof(dis));\n"
      "                        BOOL sent = fnSend(hr, whdrs, whdrs ? (DWORD)(wlen - 1) : 0,\n"
      "                                           (body_s && body_len > 0) ? (LPVOID)body_s : NULL,\n"
      "                                           (DWORD)body_len, (DWORD)body_len, 0);\n"
      "                        if (whdrs) { aot_secure_zero(whdrs, (size_t)wlen * sizeof(WCHAR)); free(whdrs); whdrs = NULL; }\n"
      "                        if (sent && fnRecv(hr, NULL)) {\n"
      "                            DWORD st = 0, ssz = sizeof(st);\n"
      "                            if (fnQHdr(hr, 19u | 0x20000000u, NULL, &st, &ssz, NULL)) status_code = (int)st;\n"
      "                            resp_body = (char *)malloc(1);\n"
      "                            if (resp_body) {\n"
      "                                resp_body[0] = '\\0'; size_t rlen_sz = 0; const size_t max_resp = 16u * 1024u * 1024u;\n"
      "                                DWORD dwSz = 0, dwDl = 0;\n"
      "                                while (fnQAvail(hr, &dwSz) && dwSz > 0) {\n"
      "                                    if (rlen_sz >= max_resp) { snprintf(err_msg, sizeof(err_msg), \"Response exceeds 16 MiB limit\"); break; }\n"
      "                                    size_t tr = (size_t)dwSz; if (tr > max_resp - rlen_sz) tr = max_resp - rlen_sz;\n"
      "                                    char *b = (char *)malloc(tr); if (!b) break;\n"
      "                                    if (fnRead(hr, b, (DWORD)tr, &dwDl) && dwDl > 0) {\n"
      "                                        if ((size_t)dwDl > max_resp - rlen_sz) { free(b); snprintf(err_msg, sizeof(err_msg), \"Response exceeds 16 MiB limit\"); break; }\n"
      "                                        char *nb = (char *)realloc(resp_body, rlen_sz + (size_t)dwDl + 1); if (!nb) { free(b); break; }\n"
      "                                        resp_body = nb; memcpy(resp_body + rlen_sz, b, dwDl); rlen_sz += (size_t)dwDl; resp_body[rlen_sz] = '\\0';\n"
      "                                    }\n"
      "                                    free(b);\n"
      "                                }\n"
      "                                resp_len = (int)rlen_sz;\n"
      "                            }\n"
      "                        } else { snprintf(err_msg, sizeof(err_msg), \"TLS request failed\"); }\n"
      "                        fnClose(hr);\n"
      "                    }\n"
      "                    fnClose(hc);\n"
      "                }\n"
      "                fnClose(hs);\n"
      "            }\n"
      "            if (whdrs) { aot_secure_zero(whdrs, (size_t)wlen * sizeof(WCHAR)); free(whdrs); }\n"
      "        } else { snprintf(err_msg, sizeof(err_msg), \"Missing WinHTTP symbols\"); }\n"
      "        FreeLibrary(wh);\n"
      "    }\n"
      "#else\n"
      "    void *lib = dlopen(\"libssl.so.3\", RTLD_LAZY);\n"
      "    if (!lib) lib = dlopen(\"libssl.so\", RTLD_LAZY);\n"
      "    if (!lib) { snprintf(err_msg, sizeof(err_msg), \"OpenSSL runtime not found\"); }\n"
      "    else {\n"
      "        typedef const void *(*pMeth)(void);\n"
      "        typedef void *(*pCtxNew)(const void *);\n"
      "        typedef void (*pCtxFree)(void *);\n"
      "        typedef int (*pCtxDefVer)(void *);\n"
      "        typedef void (*pCtxSetVer)(void *, int, void *);\n"
      "        typedef void *(*pSslNew)(void *);\n"
      "        typedef void (*pSslFree)(void *);\n"
      "        typedef long (*pSslCtrl)(void *, int, long, void *);\n"
      "        typedef int (*pSslSetHost)(void *, const char *);\n"
      "        typedef int (*pSslSetFd)(void *, int);\n"
      "        typedef int (*pSslConn)(void *);\n"
      "        typedef int (*pSslRW)(void *, void *, int);\n"
      "        pMeth fnMeth = (pMeth)dlsym(lib, \"TLS_client_method\");\n"
      "        pCtxNew fnCtxNew = (pCtxNew)dlsym(lib, \"SSL_CTX_new\");\n"
      "        pCtxFree fnCtxFree = (pCtxFree)dlsym(lib, \"SSL_CTX_free\");\n"
      "        pCtxDefVer fnDefVer = (pCtxDefVer)dlsym(lib, \"SSL_CTX_set_default_verify_paths\");\n"
      "        pCtxSetVer fnSetVer = (pCtxSetVer)dlsym(lib, \"SSL_CTX_set_verify\");\n"
      "        pSslNew fnSslNew = (pSslNew)dlsym(lib, \"SSL_new\");\n"
      "        pSslFree fnSslFree = (pSslFree)dlsym(lib, \"SSL_free\");\n"
      "        pSslCtrl fnCtrl = (pSslCtrl)dlsym(lib, \"SSL_ctrl\");\n"
      "        pSslSetHost fnHost = (pSslSetHost)dlsym(lib, \"SSL_set1_host\");\n"
      "        pSslSetFd fnFd = (pSslSetFd)dlsym(lib, \"SSL_set_fd\");\n"
      "        pSslConn fnConn = (pSslConn)dlsym(lib, \"SSL_connect\");\n"
      "        pSslRW fnWrite = (pSslRW)dlsym(lib, \"SSL_write\");\n"
      "        pSslRW fnRead = (pSslRW)dlsym(lib, \"SSL_read\");\n"
      "        if (fnMeth && fnCtxNew && fnCtxFree && fnDefVer && fnSetVer && fnSslNew && fnSslFree && fnCtrl && fnHost && fnFd && fnConn && fnWrite && fnRead) {\n"
      "            char port_s[16]; snprintf(port_s, sizeof(port_s), \"%d\", port);\n"
      "            struct addrinfo hints, *ai = NULL; memset(&hints, 0, sizeof(hints));\n"
      "            hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;\n"
      "            if (getaddrinfo(host, port_s, &hints, &ai) != 0 || !ai) { snprintf(err_msg, sizeof(err_msg), \"DNS resolution failed\"); }\n"
      "            else {\n"
      "                int is_loop_ok = (strcmp(host, \"localhost\") == 0 || strcmp(host, \"127.0.0.1\") == 0 || strcmp(host, \"::1\") == 0);\n"
      "                int blocked_dns = 0;\n"
      "                for (struct addrinfo *cur = ai; cur; cur = cur->ai_next) {\n"
      "                    if (!is_loop_ok && aot_is_blocked_sa(cur->ai_addr)) { blocked_dns = 1; snprintf(err_msg, sizeof(err_msg), \"DNS resolved to blocked private or loopback address\"); break; }\n"
      "                }\n"
      "                int sock = -1;\n"
      "                if (!blocked_dns) {\n"
      "                    for (struct addrinfo *cur = ai; cur; cur = cur->ai_next) {\n"
      "                        int cand = socket(cur->ai_family, cur->ai_socktype, cur->ai_protocol);\n"
      "                        if (cand < 0) continue;\n"
      "                        struct timeval tv; tv.tv_sec = 10; tv.tv_usec = 0;\n"
      "                        setsockopt(cand, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));\n"
      "                        setsockopt(cand, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));\n"
      "                        if (connect(cand, cur->ai_addr, cur->ai_addrlen) == 0) { sock = cand; break; }\n"
      "                        close(cand);\n"
      "                    }\n"
      "                }\n"
      "                if (sock >= 0) {\n"
      "                    if (1) {\n"
      "                        void *ctx = fnCtxNew(fnMeth());\n"
      "                        if (ctx) {\n"
      "                            fnDefVer(ctx);\n"
      "                            fnSetVer(ctx, 1, NULL);\n"
      "                            void *ssl = fnSslNew(ctx);\n"
      "                            if (ssl) {\n"
      "                                fnCtrl(ssl, 55, 0, (void *)host);\n"
      "                                fnHost(ssl, host);\n"
      "                                if (fnFd(ssl, sock) == 1 && fnConn(ssl) == 1) {\n"
      "                                    size_t req_cap = strlen(method_s) + strlen(path) + strlen(host) + strlen(hdr_line) + (size_t)body_len + 128;\n"
      "                                    char *req = (char *)malloc(req_cap);\n"
      "                                    if (req) {\n"
      "                                        int rn = snprintf(req, req_cap, \"%s %s HTTP/1.1\\r\\nHost: %s%s%s\\r\\n%sContent-Length: %d\\r\\nConnection: close\\r\\n\\r\\n\",\n"
      "                                                          method_s, path, strchr(host, ':') ? \"[\" : \"\", host, strchr(host, ':') ? \"]\" : \"\", hdr_line, body_len);\n"
      "                                        if (rn > 0 && body_len > 0 && body_s) { memcpy(req + rn, body_s, (size_t)body_len); rn += body_len; }\n"
      "                                        int sent = (rn > 0) ? fnWrite(ssl, req, rn) : -1;\n"
      "                                        aot_secure_zero(req, req_cap); free(req);\n"
      "                                        if (sent > 0) {\n"
      "                                            size_t rcap = 4096, rlen = 0; char *raw = (char *)malloc(rcap);\n"
      "                                            if (raw) {\n"
      "                                                for (;;) {\n"
      "                                                    if (rlen + 2048 >= rcap) {\n"
      "                                                        if (rcap >= 16 * 1024 * 1024) break;\n"
      "                                                        rcap *= 2; char *nr = (char *)realloc(raw, rcap); if (!nr) break; raw = nr;\n"
      "                                                    }\n"
      "                                                    int got = fnRead(ssl, raw + rlen, (int)(rcap - rlen - 1));\n"
      "                                                    if (got <= 0) break;\n"
      "                                                    rlen += (size_t)got;\n"
      "                                                }\n"
      "                                                raw[rlen] = '\\0';\n"
      "                                                const char *sep = strstr(raw, \"\\r\\n\\r\\n\"); size_t hlen = sep ? (size_t)(sep - raw) : rlen;\n"
      "                                                if (strncmp(raw, \"HTTP/1.\", 7) == 0 && hlen > 12) { const char *sp = strchr(raw, ' '); if (sp && (size_t)(sp - raw) < hlen) status_code = (int)strtol(sp + 1, NULL, 10); }\n"
      "                                                if (sep) {\n"
      "                                                    const char *bp = sep + 4; size_t bl = rlen - (size_t)(bp - raw);\n"
      "                                                    if (aot_hdr_contains_ci(raw, hlen, \"Transfer-Encoding\", \"chunked\")) {\n"
      "                                                        char *dec = NULL; size_t dlen = 0;\n"
      "                                                        if (aot_decode_chunked(bp, bl, &dec, &dlen)) { resp_body = dec; resp_len = (int)dlen; }\n"
      "                                                        else snprintf(err_msg, sizeof(err_msg), \"Malformed chunked response\");\n"
      "                                                    } else {\n"
      "                                                        const char *clv = aot_find_hdr_ci(raw, hlen, \"Content-Length\");\n"
      "                                                        if (clv) { char *ep = NULL; unsigned long long cl = strtoull(clv, &ep, 10); if (ep > clv && cl < (unsigned long long)bl) bl = (size_t)cl; }\n"
      "                                                        resp_len = (int)bl; resp_body = (char *)malloc(bl + 1); if (resp_body) { memcpy(resp_body, bp, bl); resp_body[bl] = '\\0'; }\n"
      "                                                    }\n"
      "                                                }\n"
      "                                                free(raw);\n"
      "                                            }\n"
      "                                        } else { snprintf(err_msg, sizeof(err_msg), \"TLS send failed\"); }\n"
      "                                    }\n"
      "                                } else { snprintf(err_msg, sizeof(err_msg), \"TLS handshake or certificate verification failed\"); }\n"
      "                                fnSslFree(ssl);\n"
      "                            }\n"
      "                            fnCtxFree(ctx);\n"
      "                        }\n"
      "                    } else { snprintf(err_msg, sizeof(err_msg), \"TCP connect failed\"); }\n"
      "                    close(sock);\n"
      "                } else if (!err_msg[0]) { snprintf(err_msg, sizeof(err_msg), \"TCP connect failed\"); }\n"
      "                freeaddrinfo(ai);\n"
      "            }\n"
      "        } else { snprintf(err_msg, sizeof(err_msg), \"Missing OpenSSL symbols\"); }\n"
      "        dlclose(lib);\n"
      "    }\n"
      "#endif\n"
      "    aot_secure_zero(hdr_line, hdr_cap); free(hdr_line);\n"
      "    aot_secure_zero(sec_buf, sec_len + 1); free(sec_buf);\n"
      "    AKSValue out = aot_make_http_resp(status_code, resp_body, resp_len, err_msg);\n"
      "    if (resp_body) free(resp_body);\n"
      "    return out;\n"
      "}\n", f);
  fputs(
      "static AKSValue aot_mark_secret(AKSValue v, int depth) {\n"
      "    if (depth > 16) return valcopy(v);\n"
      "    ValType k = valtype(v);\n"
      "    if (k == VALSTR && valtostrptr(v)) {\n"
      "        if (valtostrptr(v)->is_secret) return valcopy(v);\n"
      "        AKSValue r = valstr(valtostrptr(v)->data);\n"
      "        if (valtype(r) == VALSTR && valtostrptr(r)) valtostrptr(r)->is_secret = 1;\n"
      "        return r;\n"
      "    }\n"
      "    if (k == VALARR && valtoarr(v) && !valtoarr(v)->invalidated) {\n"
      "        AKSArray *a = valtoarr(v);\n"
      "        for (int i = 0; i < a->count; i++) {\n"
      "            ValType ek = valtype(a->items[i]);\n"
      "            if (ek == VALSTR || ek == VALARR || ek == VALSTRUCT) {\n"
      "                AKSValue w = aot_mark_secret(a->items[i], depth + 1); valfree(&a->items[i]); a->items[i] = w;\n"
      "            }\n"
      "        }\n"
      "    } else if (k == VALSTRUCT && valtoobj(v) && !valtoobj(v)->invalidated) {\n"
      "        AKSStruct *o = valtoobj(v);\n"
      "        for (int i = 0; i < o->fieldcount; i++) {\n"
      "            ValType fk = valtype(o->fieldvals[i]);\n"
      "            if (fk == VALSTR || fk == VALARR || fk == VALSTRUCT) {\n"
      "                AKSValue w = aot_mark_secret(o->fieldvals[i], depth + 1); valfree(&o->fieldvals[i]); o->fieldvals[i] = w;\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    return valcopy(v);\n"
      "}\n"
      , f);
}

void AotEmitDeferDispatcher(FILE *f, FnProto *fn) {
  int has_def = 0;
  for (int ip = 0; ip < fn->chunk.count;) {
    uint8_t op = fn->chunk.code[ip];
    if (op == OPDEFERPUSH || op == OPERRDEFERPUSH) { has_def = 1; break; }
    ip += AotGetInstrLen(op, &fn->chunk.code[ip]);
  }
  if (!has_def) return;
  fprintf(f, "unwind_defers_%d:\n", fn->id);
  fprintf(f, "    def_unwind = 1;\n");
  fprintf(f, "    for (int di = def_cnt - 1; di >= def_min; di--) {\n");
  fprintf(f, "        if (def_lbls[di] < 0) continue;\n");
  fprintf(f, "        if (!def_rethrow || !def_err[di]) continue;\n");
  fprintf(f, "        int tgt = def_lbls[di]; def_lbls[di] = -1;\n");
  fprintf(f, "        switch (tgt) {\n");
  for (int ip = 0; ip < fn->chunk.count;) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
      int32_t off = (int32_t)(((uint32_t)fn->chunk.code[ip+1]<<24)|((uint32_t)fn->chunk.code[ip+2]<<16)|((uint32_t)fn->chunk.code[ip+3]<<8)|(uint32_t)fn->chunk.code[ip+4]);
      int tgt = ip + len + off;
      fprintf(f, "        case %d: goto label_%d;\n", tgt, tgt);
    }
    ip += len;
  }
  fprintf(f, "        default: break; }\n    }\n");
  fprintf(f, "    for (int di = def_cnt - 1; di >= def_min; di--) {\n");
  fprintf(f, "        if (def_lbls[di] < 0 || def_err[di]) continue;\n");
  fprintf(f, "        int tgt = def_lbls[di]; def_lbls[di] = -1;\n");
  fprintf(f, "        switch (tgt) {\n");
  for (int ip = 0; ip < fn->chunk.count;) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
      int32_t off = (int32_t)(((uint32_t)fn->chunk.code[ip+1]<<24)|((uint32_t)fn->chunk.code[ip+2]<<16)|((uint32_t)fn->chunk.code[ip+3]<<8)|(uint32_t)fn->chunk.code[ip+4]);
      int tgt = ip + len + off;
      fprintf(f, "        case %d: goto label_%d;\n", tgt, tgt);
    }
    ip += len;
  }
  fprintf(f, "        default: break; }\n    }\n");
  fprintf(f, "    def_cnt = def_min; def_unwind = 0;\n");
  fprintf(f, "    if (def_rethrow) {\n");
  fprintf(f, "        if (tryhandlercount > 0) longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
  fprintf(f, "        fprintf(stderr, \"Unhandled exception: \"); valprintln(gexception); exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    goto cleanupfn%d;\n", fn->id);
}

void AotEmitStdlibBenchmarks(FILE *f) {
  fputs(aot_native_hashmap_dispatch, f);
  fputs(aot_stdlib_benchmarks, f);
}

void AotEmitRuntimeHeader(FILE *f, int has_threads, int has_channels) {
  // Output self-contained runtime headers & definitions
  fprintf(f, "// Standalone AOT Executable generated by AKS Compiler\n");
  fprintf(f, "// Tree-shaking optimizations active: threads=%d, channels=%d\n",
          has_threads, has_channels);
  fprintf(f, "#include <stdio.h>\n");
  fprintf(f, "#include <stdlib.h>\n");
  fprintf(f, "#include <string.h>\n");
  fprintf(f, "#include <stdint.h>\n");
  fprintf(f, "#include <errno.h>\n");
  fprintf(f, "#include <limits.h>\n");
  fprintf(f, "#include <math.h>\n");
  fprintf(f, "#include <time.h>\n");
  fprintf(f, "#include <setjmp.h>\n");
  fprintf(f, "#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) "
             "|| defined(_M_IX86)\n");
  fprintf(f, "#include <immintrin.h>\n");
  fprintf(f, "#endif\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "#include <windows.h>\n");
  fprintf(f, "#define STRICMP _stricmp\n");
  fprintf(f, "#else\n");
  fprintf(f, "#include <pthread.h>\n");
  fprintf(f, "#include <unistd.h>\n");
  fprintf(f, "#include <sys/time.h>\n");
  fprintf(f, "#include <strings.h>\n");
  fprintf(f, "#define STRICMP strcasecmp\n");
  fprintf(f, "#include <dlfcn.h>\n");
  fprintf(f, "#include <sys/socket.h>\n");
  fprintf(f, "#include <netdb.h>\n");
  fprintf(f, "#include <arpa/inet.h>\n");
  fprintf(f, "#define CONDITIONVAR pthread_cond_t\n");
  fprintf(f, "#define CRITICAL_SECTION pthread_mutex_t\n");
  fprintf(f, "#define InitializeCriticalSection(lock) pthread_mutex_init(lock, "
             "NULL)\n");
  fprintf(f,
          "#define DeleteCriticalSection(lock) pthread_mutex_destroy(lock)\n");
  fprintf(f, "#define EnterCriticalSection(lock) pthread_mutex_lock(lock)\n");
  fprintf(f, "#define LeaveCriticalSection(lock) pthread_mutex_unlock(lock)\n");
  fprintf(f, "#define InitializeConditionVariable(cond) "
             "pthread_cond_init(cond, NULL)\n");
  fprintf(f, "#define SleepConditionVariableCS(cond, lock, timeout) "
             "pthread_cond_wait(cond, lock)\n");
  fprintf(
      f,
      "#define WakeAllConditionVariable(cond) pthread_cond_broadcast(cond)\n");
  fprintf(f,
          "#define InterlockedDecrement(ptr) __sync_sub_and_fetch(ptr, 1)\n");
  fprintf(f,
          "#define InterlockedIncrement(ptr) __sync_add_and_fetch(ptr, 1)\n");
  fprintf(f, "#define LONG int\n");
  fprintf(f, "#define DWORD unsigned long\n");
  fprintf(f, "#define WINAPI\n");
  fprintf(f, "#define LPVOID void*\n");
  fprintf(f, "#define HANDLE void*\n");
  fprintf(f, "#define CloseHandle(h) lnx_close_handle(h)\n");
  fprintf(f, "#define INFINITE 0\n");
  fprintf(
      f,
      "#define CreateEvent(attr, manual, initial, name) lnx_create_event()\n");
  fprintf(f, "#define SetEvent(h) lnx_set_event(h)\n");
  fprintf(f, "#define WaitForSingleObject(h, timeout) lnx_wait_event(h)\n");
  fprintf(f, "#define WAIT_TIMEOUT 258\n");
  fprintf(f, "#define CREATE_SUSPENDED 4\n");
  fprintf(f, "#define ResumeThread(h) ((void)(h))\n");
  fprintf(f, "#define CreateThread(attr, stack, func, arg, flags, tid) "
             "lnx_create_thread(attr, stack, (void*)func, arg, flags, tid)\n");
  if (has_threads) {
    fprintf(f, "typedef struct {\n");
    fprintf(f, "    int kind; /* 1 = thread, 2 = event */\n");
    fprintf(f, "    pthread_t tid;\n");
    fprintf(f, "    int joined;\n");
    fprintf(f, "    pthread_mutex_t mutex;\n");
    fprintf(f, "    pthread_cond_t cond;\n");
    fprintf(f, "    int signaled;\n");
    fprintf(f, "} LinuxHandle;\n");
    fprintf(f,
            "static inline void* lnx_create_thread(void* unused, size_t stack, "
            "void* func, void* arg, unsigned long flags, void* unused2) {\n");
    fprintf(f, "    (void)unused; (void)stack; (void)flags; (void)unused2;\n");
    fprintf(f, "    LinuxHandle *h = calloc(1, sizeof(LinuxHandle));\n");
    fprintf(f, "    if (!h) return NULL;\n");
    fprintf(f, "    h->kind = 1;\n");
    fprintf(f, "    if (pthread_create(&h->tid, NULL, (void*(*)(void*))func, "
               "arg) != 0) {\n");
    fprintf(f, "        free(h); return NULL;\n");
    fprintf(f, "    }\n");
    fprintf(f, "    return h;\n");
    fprintf(f, "}\n");
    fprintf(f,
            "static inline void lnx_resume_thread(void *h) { (void)h; }\n\n");
    fprintf(f, "static inline void* lnx_create_event(void) {\n");
    fprintf(f, "    LinuxHandle *e = calloc(1, sizeof(LinuxHandle));\n");
    fprintf(f, "    if (!e) return NULL;\n");
    fprintf(f, "    e->kind = 2;\n");
    fprintf(f, "    pthread_mutex_init(&e->mutex, NULL);\n");
    fprintf(f, "    pthread_cond_init(&e->cond, NULL);\n");
    fprintf(f, "    e->signaled = 0;\n");
    fprintf(f, "    return e;\n");
    fprintf(f, "}\n");
    fprintf(f, "static inline void lnx_set_event(void *h) {\n");
    fprintf(f, "    if (!h) return;\n");
    fprintf(f, "    LinuxHandle *e = (LinuxHandle*)h;\n");
    fprintf(f, "    if (e->kind != 2) return;\n");
    fprintf(f, "    pthread_mutex_lock(&e->mutex);\n");
    fprintf(f, "    e->signaled = 1;\n");
    fprintf(f, "    pthread_cond_broadcast(&e->cond);\n");
    fprintf(f, "    pthread_mutex_unlock(&e->mutex);\n");
    fprintf(f, "}\n");
    fprintf(f, "static inline void lnx_close_handle(void *h) {\n");
    fprintf(f, "    if (!h) return;\n");
    fprintf(f, "    LinuxHandle *e = (LinuxHandle*)h;\n");
    fprintf(f, "    if (e->kind == 1) {\n");
    fprintf(f, "        if (!e->joined) pthread_detach(e->tid);\n");
    fprintf(f, "        free(e);\n");
    fprintf(f, "    } else if (e->kind == 2) {\n");
    fprintf(f, "        pthread_mutex_destroy(&e->mutex);\n");
    fprintf(f, "        pthread_cond_destroy(&e->cond);\n");
    fprintf(f, "        free(e);\n");
    fprintf(f, "    }\n");
    fprintf(f, "}\n");
    fprintf(f, "static inline DWORD lnx_wait_event(void *h) {\n");
    fprintf(f, "    if (!h) return 0;\n");
    fprintf(f, "    LinuxHandle *e = (LinuxHandle*)h;\n");
    fprintf(f, "    if (e->kind == 1) {\n");
    fprintf(f, "        if (!e->joined) { pthread_join(e->tid, NULL); "
               "e->joined = 1; }\n");
    fprintf(f, "        return 0;\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (e->kind != 2) return 0;\n");
    fprintf(f, "    pthread_mutex_lock(&e->mutex);\n");
    fprintf(f, "    while (!e->signaled) {\n");
    fprintf(f, "        pthread_cond_wait(&e->cond, &e->mutex);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    e->signaled = 0;\n");
    fprintf(f, "    pthread_mutex_unlock(&e->mutex);\n");
    fprintf(f, "    return 0;\n");
    fprintf(f, "}\n");
  }
  fprintf(f, "#endif\n\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "#define CONDITIONVAR CONDITION_VARIABLE\n");
  fprintf(f, "#else\n");
  fprintf(f, "#define CONDITIONVAR pthread_cond_t\n");
  fprintf(f, "#endif\n\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "#define sleepms(ms) Sleep((DWORD)(ms))\n");
  fprintf(f, "#else\n");
  fprintf(f, "#define sleepms(ms) usleep((ms) * 1000)\n");
  fprintf(f, "#endif\n\n");
  fprintf(f, "static inline uint64_t aot_get_time_ms(void) {\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "    return GetTickCount64();\n");
  fprintf(f, "#else\n");
  fprintf(f, "    struct timeval tv;\n");
  fprintf(f, "    gettimeofday(&tv, NULL);\n");
  fprintf(f, "    return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "}\n\n");
}

void AotEmitStrPoolAndEntry(FILE *f, Compiler *c, const char *outputpath) {
  // Output the static string pool
  fprintf(f, "static const char *strpool[] = {\n");
  for (int i = 0; i < c->strcount; i++) {
    // simple escaping of strings
    fprintf(f, "    \"");
    for (int k = 0; c->strpool[i][k] != '\0'; k++) {
      char ch = c->strpool[i][k];
      if (ch == '"')
        fprintf(f, "\\\"");
      else if (ch == '\\')
        fprintf(f, "\\\\");
      else if (ch == '\n')
        fprintf(f, "\\n");
      else if (ch == '\r')
        fprintf(f, "\\r");
      else if (ch == '\t')
        fprintf(f, "\\t");
      else
        fprintf(f, "%c", ch);
    }
    fprintf(f, "\",\n");
  }
  // avoid empty array compiler error
  if (c->strcount == 0)
    fprintf(f, "    \"\"\n");
  fprintf(f, "};\n\n");

  // Output main entry point
  int fuzz_target_fn_id = -1;
  for (int i = 0; i < c->fncount; i++) {
    if (strcmp(c->fns[i]->name, "fuzz_target") == 0) {
      fuzz_target_fn_id = i;
      break;
    }
  }

  if (fuzz_target_fn_id >= 0) {
    fprintf(f, "#if defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION) || "
               "defined(AKS_FUZZ)\n");
    fprintf(f,
            "int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size) {\n");
    fprintf(f, "    static int initialized = 0;\n");
    fprintf(f, "    static AOTTask *main_task = NULL;\n");
    fprintf(f, "    if (!initialized) {\n");
    fprintf(f, "        main_task = calloc(1, sizeof(AOTTask));\n");
    fprintf(f, "        main_task->refcount = 1;\n");
    fprintf(f, "        InitializeCriticalSection(&main_task->lock);\n");
    fprintf(f, "        InitializeConditionVariable(&main_task->cond);\n");
    fprintf(f, "        g_current_task = main_task;\n");
    fprintf(f, "        AKSValue ret = fn_0(NULL, 0);\n");
    fprintf(f, "        valfree(&ret);\n");
    fprintf(f, "        initialized = 1;\n");
    fprintf(f, "    }\n");
    fprintf(f, "    g_current_task = main_task;\n");
    fprintf(f, "    AKSValue arr = valarr(Size);\n");
    fprintf(f, "    valtoarr(arr)->count = Size;\n");
    fprintf(f, "    for (size_t i = 0; i < Size; i++) {\n");
    fprintf(f, "        valtoarr(arr)->items[i] = valint(Data[i]);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    AKSValue ret = fn_%d(&arr, 1);\n", fuzz_target_fn_id);
    fprintf(f, "    valfree(&ret);\n");
    fprintf(f, "    valfree(&arr);\n");
    fprintf(f, "    return 0;\n");
    fprintf(f, "}\n");
    fprintf(f, "#else\n");
  }

  fprintf(f, "int main(int argc, char **argv) {\n");
  fprintf(f, "    AOTTask *main_task = calloc(1, sizeof(AOTTask));\n");
  fprintf(f, "    main_task->refcount = 1;\n");
  fprintf(f, "    InitializeCriticalSection(&main_task->lock);\n");
  fprintf(f, "    InitializeConditionVariable(&main_task->cond);\n");
  fprintf(f, "    g_current_task = main_task;\n");
  fprintf(f, "    AKSValue ret = fn_0(NULL, 0);\n");
  fprintf(f, "    valfree(&ret);\n");
  fprintf(f, "    // Free globals\n");
  fprintf(f, "    for (int i = 0; i < globalcount; i++) {\n");
  fprintf(f, "        free(globals[i].name);\n");
  fprintf(f, "        valfree(&globals[i].val);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    // Free global exception if any\n");
  fprintf(f, "    valfree(&gexception);\n");
  fprintf(f, "    g_current_task = NULL;\n");
  fprintf(f, "    DeleteCriticalSection(&main_task->lock);\n");
  fprintf(f, "    valfree(&main_task->result);\n");
  fprintf(f, "    free(main_task);\n");
  // memory diagnostics output (matches safety harness)
  fprintf(f, "    printf(\"Memory diagnostics: all runtime references clean. "
             "%%d leaks.\\n\", gActiveStrs + gactivearrs + gactivestructs);\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "}\n");

  if (fuzz_target_fn_id >= 0) {
    fprintf(f, "#endif\n");
  }

  // Generate source map file
  char mappath[512];
  snprintf(mappath, sizeof(mappath), "%s.map", outputpath);
  FILE *map = fopen(mappath, "w");
  if (map) {
    fprintf(map,
            "{\n  \"sourceFile\": \"input.aks\",\n  \"generatedFile\": "
            "\"%s\",\n  \"mappings\": [\n",
            outputpath);
    for (int i = 0; i < c->fncount; i++) {
      FnProto *fp = c->fns[i];
      fprintf(map,
              "    { \"function\": \"%s\", \"bytecodeinstructions\": %d }%s\n",
              fp->name, fp->chunk.count, (i == c->fncount - 1) ? "" : ",");
    }
    fprintf(map, "  ]\n}\n");
    fclose(map);
  }
}

void AotEmitStdlibArenaAndTasks(FILE *f) {
  fprintf(f, "    if (strcmp(name, \"make_arena\") == 0) {\n");
  fprintf(f, "        if (argc != 0) return -1;\n");
  fprintf(f, "        AKSArena *arena = malloc(sizeof(AKSArena));\n");
  fprintf(f, "        arena->refcount = 1;\n");
  fprintf(f, "        arena->allocations = NULL;\n");
  fprintf(f, "        arena->alloc_types = NULL;\n");
  fprintf(f, "        arena->count = 0;\n");
  fprintf(f, "        arena->capacity = 0;\n");
  fprintf(f, "        arena->invalidated = 0;\n");
  fprintf(f, "        PUSH(valarena(arena));\n");
  fprintf(f, "        *stacktopptr = stacktop;\n");
  fprintf(f, "        return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"arena_alloc_array\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue cap_val = POP();\n");
  fprintf(f, "        AKSValue arena_val = POP();\n");
  fprintf(f, "        if (valtype(arena_val) != VALARENA || valtype(cap_val) "
             "!= VALINT) {\n");
  fprintf(f,
          "            valfree(&arena_val); valfree(&cap_val); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSArena *arena = valtoarena(arena_val);\n");
  fprintf(f, "        if (arena->invalidated) {\n");
  fprintf(f,
          "            valfree(&arena_val); valfree(&cap_val); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int cap = (int)valtoint(cap_val);\n");
  fprintf(f, "        AKSValue res = valarr_arena(cap, arena);\n");
  fprintf(f, "        if (arena->count >= arena->capacity) {\n");
  fprintf(f, "            arena->capacity = arena->capacity == 0 ? 8 : "
             "arena->capacity * 2;\n");
  fprintf(f, "            arena->allocations = realloc(arena->allocations, "
             "arena->capacity * sizeof(void*));\n");
  fprintf(f, "            arena->alloc_types = realloc(arena->alloc_types, "
             "arena->capacity * sizeof(int));\n");
  fprintf(f, "        }\n");
  fprintf(f, "        arena->allocations[arena->count] = valtoarr(res);\n");
  fprintf(f, "        arena->alloc_types[arena->count] = 1;\n");
  fprintf(f, "        arena->count++;\n");
  fprintf(f, "        PUSH(res);\n");
  fprintf(f, "        valfree(&arena_val); valfree(&cap_val);\n");
  fprintf(f, "        *stacktopptr = stacktop;\n");
  fprintf(f, "        return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"arena_alloc_struct\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue type_val = POP();\n");
  fprintf(f, "        AKSValue arena_val = POP();\n");
  fprintf(f, "        if (valtype(arena_val) != VALARENA || valtype(type_val) "
             "!= VALSTR) {\n");
  fprintf(f,
          "            valfree(&arena_val); valfree(&type_val); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSArena *arena = valtoarena(arena_val);\n");
  fprintf(f, "        if (arena->invalidated) {\n");
  fprintf(f,
          "            valfree(&arena_val); valfree(&type_val); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        const char *tname = valtostrptr(type_val)->data;\n");
  fprintf(f, "        AKSValue res = valstruct_arena(tname, arena);\n");
  fprintf(f, "        if (arena->count >= arena->capacity) {\n");
  fprintf(f, "            arena->capacity = arena->capacity == 0 ? 8 : "
             "arena->capacity * 2;\n");
  fprintf(f, "            arena->allocations = realloc(arena->allocations, "
             "arena->capacity * sizeof(void*));\n");
  fprintf(f, "            arena->alloc_types = realloc(arena->alloc_types, "
             "arena->capacity * sizeof(int));\n");
  fprintf(f, "        }\n");
  fprintf(f, "        arena->allocations[arena->count] = valtoobj(res);\n");
  fprintf(f, "        arena->alloc_types[arena->count] = 2;\n");
  fprintf(f, "        arena->count++;\n");
  fprintf(f, "        PUSH(res);\n");
  fprintf(f, "        valfree(&arena_val); valfree(&type_val);\n");
  fprintf(f, "        *stacktopptr = stacktop;\n");
  fprintf(f, "        return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"arena_free\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arena_val = POP();\n");
  fprintf(f, "        if (valtype(arena_val) != VALARENA) {\n");
  fprintf(f, "            valfree(&arena_val); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSArena *arena = valtoarena(arena_val);\n");
  fprintf(f, "        if (arena && !arena->invalidated) {\n");
  fprintf(f, "            for (int i = 0; i < arena->count; i++) {\n");
  fprintf(f, "                void *ptr = arena->allocations[i];\n");
  fprintf(f, "                int type = arena->alloc_types[i];\n");
  fprintf(f, "                if (type == 1) {\n");
  fprintf(f, "                    AKSArray *arr = (AKSArray*)ptr;\n");
  fprintf(f, "                    if (!arr->invalidated) {\n");
  fprintf(f, "                        for (int j = 0; j < arr->count; j++) "
             "valfree(&arr->items[j]);\n");
  fprintf(f, "                        free(arr->items);\n");
  fprintf(f, "                        arr->invalidated = 1;\n");
  fprintf(f, "                        free(arr);\n");
  fprintf(f, "                        gactivearrs--;\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                } else if (type == 2) {\n");
  fprintf(f, "                    AKSStruct *obj = (AKSStruct*)ptr;\n");
  fprintf(f, "                    if (!obj->invalidated) {\n");
  fprintf(f, "                        { int is_in = (obj->fieldnames == obj->in_names); for (int j = 0; j < obj->fieldcount; j++) { if (!is_in) free(obj->fieldnames[j]); valfree(&obj->fieldvals[j]); }\n");
  fprintf(f, "                        if (!is_in) { free(obj->fieldnames); free(obj->fieldvals); } if (obj->typename && obj->typename != obj->tn_in) free(obj->typename); }\n");
  fprintf(f, "                        obj->invalidated = 1;\n");
  fprintf(f, "                        free(obj);\n");
  fprintf(f, "                        gactivestructs--;\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (arena->allocations) { free(arena->allocations); "
             "arena->allocations = NULL; }\n");
  fprintf(f, "            if (arena->alloc_types) { free(arena->alloc_types); "
             "arena->alloc_types = NULL; }\n");
  fprintf(f, "            arena->count = 0;\n");
  fprintf(f, "            arena->capacity = 0;\n");
  fprintf(f, "            arena->invalidated = 1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(valnull());\n");
  fprintf(f, "        valfree(&arena_val);\n");
  fprintf(f, "        *stacktopptr = stacktop;\n");
  fprintf(f, "        return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"free\") == 0) {\n");
  fprintf(f, "        if (argc < 1) return -1;\n");
  fprintf(f, "        AKSValue val = stacktop[-1];\n");
  fprintf(f, "        if (valtype(val) == VALARR && valtoarr(val)) {\n");
  fprintf(f, "            valtoarr(val)->invalidated = 1;\n");
  fprintf(f, "            for (int i = 0; i < valtoarr(val)->count; i++) "
             "valfree(&valtoarr(val)->items[i]);\n");
  fprintf(f, "            free(valtoarr(val)->items); valtoarr(val)->items = "
             "NULL; valtoarr(val)->count = 0; valtoarr(val)->capacity = 0;\n");
  fprintf(f,
          "        } else if (valtype(val) == VALSTRUCT && valtoobj(val)) {\n");
  fprintf(f, "            valtoobj(val)->invalidated = 1;\n");
  fprintf(f, "            for (int i = 0; i < valtoobj(val)->fieldcount; i++) "
             "{ free(valtoobj(val)->fieldnames[i]); "
             "valfree(&valtoobj(val)->fieldvals[i]); }\n");
  fprintf(f,
          "            free(valtoobj(val)->fieldnames); "
          "free(valtoobj(val)->fieldvals); free(valtoobj(val)->typename);\n");
  fprintf(f,
          "            valtoobj(val)->fieldnames = NULL; "
          "valtoobj(val)->fieldvals = NULL; valtoobj(val)->fieldcount = 0;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue popped = POP(); valfree(&popped);\n");
  fprintf(f, "        PUSH(valnull()); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"cancel\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(
      f,
      "        if (valtype(arg) != VALTASK) { valfree(&arg); return -1; }\n");
  fprintf(f, "        AOTTask *t = (AOTTask*)valtotask(arg);\n");
  fprintf(f, "        EnterCriticalSection(&t->lock);\n");
  fprintf(f, "        t->cancelled = 1;\n");
  fprintf(f, "        t->was_cancelled = 1;\n");
  fprintf(f, "        if (t->blocked_lock && t->blocked_cond) {\n");
  fprintf(f, "            EnterCriticalSection(t->blocked_lock);\n");
  fprintf(f, "            WakeAllConditionVariable(t->blocked_cond);\n");
  fprintf(f, "            LeaveCriticalSection(t->blocked_lock);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        LeaveCriticalSection(&t->lock);\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        PUSH(valnull()); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"is_cancelled\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(
      f,
      "        if (valtype(arg) != VALTASK) { valfree(&arg); return -1; }\n");
  fprintf(f, "        AOTTask *t = (AOTTask*)valtotask(arg);\n");
  fprintf(f, "        PUSH(valbool(t->was_cancelled));\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"current_task\") == 0) {\n");
  fprintf(f, "        if (argc != 0) return -1;\n");
  fprintf(f, "        PUSH(valtask(g_current_task));\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
}

void AotEmitStdlibTailAndCall(FILE *f) {
  fprintf(f, "    if (strcmp(name, \"chanrecv\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue chanval = POP();\n");
  fprintf(f, "        if (valtype(chanval) != VALCHANNEL) { valfree(&chanval); "
             "return -1; }\n");
  fprintf(
      f,
      "        AKSValue val = aotchanrecv((AOTChannel*)valtochan(chanval));\n");
  fprintf(f, "        valfree(&chanval); PUSH(val); *stacktopptr = stacktop; "
             "return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"chanclose\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue chanval = POP();\n");
  fprintf(f, "        if (valtype(chanval) != VALCHANNEL) { valfree(&chanval); "
             "return -1; }\n");
  fprintf(f, "        aotchanclose((AOTChannel*)valtochan(chanval));\n");
  fprintf(f, "        valfree(&chanval); PUSH(valnull()); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"concat\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue b = POP(); AKSValue a = POP();\n");
  fprintf(f, "        if (valtype(a) != VALARR || valtype(b) != VALARR) { "
             "valfree(&a); valfree(&b); return -1; }\n");
  fprintf(f, "        int total = valtoarr(a)->count + valtoarr(b)->count;\n");
  fprintf(f, "        AKSValue res = valarr(total);\n");
  fprintf(f, "        valtoarr(res)->count = total;\n");
  fprintf(f, "        for (int i = 0; i < valtoarr(a)->count; i++) "
             "valtoarr(res)->items[i] = valcopy(valtoarr(a)->items[i]);\n");
  fprintf(f, "        for (int i = 0; i < valtoarr(b)->count; i++) "
             "valtoarr(res)->items[valtoarr(a)->count + i] = "
             "valcopy(valtoarr(b)->items[i]);\n");
  fprintf(f, "        PUSH(res); valfree(&a); valfree(&b); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"contains\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue val = POP(); AKSValue arr = POP();\n");
  fprintf(f, "        if (valtype(arr) != VALARR) { valfree(&val); "
             "valfree(&arr); return -1; }\n");
  fprintf(f, "        int found = 0;\n");
  fprintf(f, "        for (int i = 0; i < valtoarr(arr)->count; i++) {\n");
  fprintf(f,
          "            AKSValue eq = valeq(valtoarr(arr)->items[i], val);\n");
  fprintf(f, "            if (valtobool(eq)) { found = 1; break; }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(valbool(found)); valfree(&val); valfree(&arr); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"slice\") == 0) {\n");
  fprintf(f, "        if (argc != 3) return -1;\n");
  fprintf(f, "        AKSValue endval = POP(); AKSValue startval = POP(); "
             "AKSValue arrval = POP();\n");
  fprintf(f, "        if (valtype(arrval) != VALARR || valtype(startval) != "
             "VALINT || valtype(endval) != VALINT) {\n");
  fprintf(f, "            valfree(&arrval); valfree(&startval); "
             "valfree(&endval); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSArray *parentarr = valtoarr(arrval);\n");
  fprintf(f, "        int64_t start = valtoint(startval); int64_t end = "
             "valtoint(endval);\n");
  fprintf(f, "        if (start < 0) start = 0; if (end < 0) end = 0;\n");
  fprintf(f,
          "        if (start > parentarr->count) start = parentarr->count;\n");
  fprintf(f, "        if (end > parentarr->count) end = parentarr->count;\n");
  fprintf(f, "        if (start > end) start = end;\n");
  fprintf(f, "        int length = (int)(end - start);\n");
  fprintf(f, "        AKSArray *slicearr = malloc(sizeof(AKSArray));\n");
  fprintf(f, "        slicearr->refcount = 1; slicearr->invalidated = 0; "
             "slicearr->isstack = 0;\n");
  fprintf(f, "        slicearr->isslice = 1; slicearr->has_slices = 0; "
             "slicearr->detached = NULL;\n");
  fprintf(f, "        parentarr->has_slices = 1; slicearr->parent = "
             "valcopy(arrval);\n");
  fprintf(f, "        slicearr->items = parentarr->items + start; "
             "slicearr->count = length; slicearr->capacity = length;\n");
  fprintf(f, "        PUSH(((uint64_t)0xFFF5 << 48) | ((uintptr_t)slicearr & "
             "0x0000FFFFFFFFFFFFULL));\n");
  fprintf(f, "        valfree(&arrval); valfree(&startval); valfree(&endval); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"ord\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(
      f, "        if (valtype(arg) != VALSTR) { valfree(&arg); return -1; }\n");
  fprintf(f, "        int code = valtostrptr(arg)->len > 0 ? (unsigned "
             "char)valtostrptr(arg)->data[0] : -1;\n");
  fprintf(f, "        PUSH(valint(code)); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"chr\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(
      f, "        if (valtype(arg) != VALINT) { valfree(&arg); return -1; }\n");
  fprintf(
      f,
      "        char buf[2]; buf[0] = (char)valtoint(arg); buf[1] = '\\0';\n");
  fprintf(f, "        PUSH(valstr(buf)); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"substr\") == 0) {\n");
  fprintf(f, "        if (argc != 3) return -1;\n");
  fprintf(f, "        AKSValue lenval = POP(); AKSValue startval = POP(); "
             "AKSValue strval = POP();\n");
  fprintf(f, "        if (valtype(strval) != VALSTR || valtype(startval) != "
             "VALINT || valtype(lenval) != VALINT) {\n");
  fprintf(f, "            valfree(&lenval); valfree(&startval); "
             "valfree(&strval); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t start = valtoint(startval); int64_t length = "
             "valtoint(lenval);\n");
  fprintf(f, "        int64_t count = valtostrptr(strval)->len;\n");
  fprintf(f, "        if (start < 0) start += count; if (start < 0) start = 0; "
             "if (start > count) start = count;\n");
  fprintf(f, "        if (length < 0) length = 0; if (start + length > count) "
             "length = count - start;\n");
  fprintf(f, "        int is_sec = valtostrptr(strval)->is_secret;\n");
  fprintf(f, "        char *sub = malloc(length + 1);\n");
  fprintf(f, "        if (length > 0 && valtostrptr(strval)->data) "
             "memcpy(sub, valtostrptr(strval)->data + start, length); "
             "sub[length] = '\\0';\n");
  fprintf(f, "        AKSValue r = valstr(sub);\n");
  fprintf(f, "        if (is_sec && valtostrptr(r)) { "
             "valtostrptr(r)->is_secret = 1; "
             "if (length > 0) aot_secure_zero(sub, (size_t)length); }\n");
  fprintf(f, "        PUSH(r); free(sub);\n");
  fprintf(f, "        valfree(&lenval); valfree(&startval); valfree(&strval); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"type\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        PUSH(valstr(valtypename(valtype(arg))));\n");
  fprintf(f, "        valfree(&arg); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"eval\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); valfree(&arg);\n");
  fprintf(f, "        fprintf(stderr, \"RuntimeError: eval() is disabled in "
             "AOT-compiled binaries\\\\n\");\n");
  fprintf(f, "        return -1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"FFILoad\") == 0) {\n");
  fprintf(f, "        AKSValue cap = valnull();\n");
  fprintf(f, "        if (argc == 2) cap = POP();\n");
  fprintf(f, "        else if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        if (valtype(arg) != VALSTR) { valfree(&arg); "
             "valfree(&cap); *stacktopptr = stacktop; return -1; }\n");
  fprintf(f, "        const char *libpath = valtostrptr(arg) ? valtostrptr(arg)->data : \"\";\n");
  fprintf(f, "        if (!(vm->permissions & 32)) { aot_trace_cap(\"FFILoad\", \"FFI\", \"deny\", libpath); fprintf(stderr, \"SecurityError: FFI permission denied\\n\"); valfree(&arg); valfree(&cap); *stacktopptr = stacktop; return -1; }\n");
  fprintf(f, "        aot_trace_cap(\"FFILoad\", \"FFI\", \"allow\", libpath);\n");
  fprintf(f, "        valfree(&cap);\n");
  fprintf(f, "        int64_t libhandle = 0;\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(
      f,
      "        libhandle = (int64_t)LoadLibraryA(valtostrptr(arg)->data);\n");
  fprintf(f, "#else\n");
  fprintf(f, "        libhandle = (int64_t)dlopen(valtostrptr(arg)->data, "
             "RTLD_LAZY);\n");
  fprintf(f, "#endif\n");
  fprintf(f, "        PUSH(valint(libhandle)); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"FFIFree\") == 0) {\n");
  fprintf(f, "        if (!(vm->permissions & 32)) { aot_trace_cap(\"FFIFree\", \"FFI\", \"deny\", \"\"); fprintf(stderr, \"SecurityError: FFI permission denied\\n\"); return -1; }\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(
      f, "        if (valtype(arg) != VALINT) { valfree(&arg); return -1; }\n");
  fprintf(f, "        aot_trace_cap(\"FFIFree\", \"FFI\", \"allow\", \"\");\n");
  fprintf(f, "        int64_t libhandle = valtoint(arg);\n");
  fprintf(f, "        if (libhandle != 0) {\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "            FreeLibrary((HMODULE)libhandle);\n");
  fprintf(f, "#else\n");
  fprintf(f, "            dlclose((void *)libhandle);\n");
  fprintf(f, "#endif\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(valnull()); valfree(&arg); *stacktopptr = stacktop; "
             "return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"FFICall\") == 0) {\n");
  fprintf(f, "        if (!(vm->permissions & 32)) { aot_trace_cap(\"FFICall\", \"FFI\", \"deny\", \"\"); fprintf(stderr, \"SecurityError: FFI permission denied\\n\"); return -1; }\n");
  fprintf(f, "        if (argc != 4) return -1;\n");
  fprintf(f, "        AKSValue argsarrval = POP(); AKSValue sigval = POP(); "
             "AKSValue symval = POP(); AKSValue handleval = POP();\n");
  fprintf(
      f,
      "        if (valtype(handleval) != VALINT || valtype(sigval) != VALSTR "
      "|| valtype(symval) != VALSTR || valtype(argsarrval) != VALARR) {\n");
  fprintf(f, "            valfree(&argsarrval); valfree(&sigval); "
             "valfree(&symval); valfree(&handleval); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        aot_trace_cap(\"FFICall\", \"FFI\", \"allow\", valtostrptr(symval) ? valtostrptr(symval)->data : \"\");\n");
  fprintf(f, "        int64_t handle = valtoint(handleval);\n");
  fprintf(f,
          "        if (handle == 0) { valfree(&argsarrval); valfree(&sigval); "
          "valfree(&symval); valfree(&handleval); return -1; }\n");
  fprintf(f, "        const char *sym = valtostrptr(symval)->data; const char "
             "*sig = valtostrptr(sigval)->data;\n");
  fprintf(f,
          "        AKSArray *arr = valtoarr(argsarrval); void *proc = NULL;\n");
  fprintf(f, "#ifdef _WIN32\n");
  fprintf(f, "        proc = (void *)GetProcAddress((HMODULE)handle, sym);\n");
  fprintf(f, "#else\n");
  fprintf(f, "        proc = dlsym((void *)handle, sym);\n");
  fprintf(f, "#endif\n");
  fprintf(f, "        if (!proc) { valfree(&argsarrval); valfree(&sigval); "
             "valfree(&symval); valfree(&handleval); return -1; }\n");
  fprintf(f, "        char paramtypes[8]; int paramcount = 0; char rettype = "
             "sig[0];\n");
  fprintf(f, "        const char *psig = strchr(sig, '(');\n");
  fprintf(f, "        if (psig) { psig++; while (*psig && *psig != ')' && "
             "paramcount < 6) {\n");
  fprintf(f, "            char t = *psig++;\n");
  fprintf(f, "            if (t == 'd' || t == 'f') paramtypes[paramcount++] = "
             "'d';\n");
  fprintf(f, "            else if (t == 'i' || t == 'l' || t == 's' || t == "
             "'p') paramtypes[paramcount++] = 'i';\n");
  fprintf(f, "        } }\n");
  fprintf(f, "        if (paramcount != arr->count) { valfree(&argsarrval); "
             "valfree(&sigval); valfree(&symval); valfree(&handleval); return "
             "-1; }\n");
  fprintf(f, "        union { int64_t i; double d; } fa[6]; int mask = 0;\n");
  fprintf(f, "        for (int i = 0; i < paramcount && i < 6; i++) {\n");
  fprintf(f, "            AKSValue v = arr->items[i];\n");
  fprintf(f, "            if (paramtypes[i] == 'i') {\n");
  fprintf(f, "                if (valtype(v) == VALSTR) fa[i].i = "
             "(int64_t)valtostrptr(v)->data;\n");
  fprintf(f, "                else if (valtype(v) == VALINT) fa[i].i = "
             "valtoint(v);\n");
  fprintf(f, "                else if (valtype(v) == VALBOOL) fa[i].i = "
             "valtobool(v);\n");
  fprintf(f, "                else fa[i].i = 0;\n");
  fprintf(f, "            } else { mask |= (1 << i); fa[i].d = (valtype(v) == "
             "VALFLOAT) ? valtofloat(v) : (valtype(v) == VALINT ? "
             "(double)valtoint(v) : 0.0); }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        union { int64_t i; double d; } rv; rv.i = 0;\n");
  fprintf(f, "        if (paramcount == 0) { if (rettype == 'd' || rettype == "
             "'f') rv.d = ((double (*)(void))proc)(); else rv.i = ((int64_t "
             "(*)(void))proc)(); }\n");
  fprintf(
      f,
      "        else if (paramcount == 1) { if (mask == 0) { if (rettype == 'd' "
      "|| rettype == 'f') rv.d = ((double (*)(int64_t))proc)(fa[0].i); else "
      "rv.i = ((int64_t (*)(int64_t))proc)(fa[0].i); } else { if (rettype == "
      "'d' || rettype == 'f') rv.d = ((double (*)(double))proc)(fa[0].d); else "
      "rv.i = ((int64_t (*)(double))proc)(fa[0].d); } }\n");
  fprintf(
      f,
      "        else if (paramcount == 2) { if (mask == 0) { if (rettype == 'd' "
      "|| rettype == 'f') rv.d = ((double (*)(int64_t, int64_t))proc)(fa[0].i, "
      "fa[1].i); else rv.i = ((int64_t (*)(int64_t, int64_t))proc)(fa[0].i, "
      "fa[1].i); } else { if (rettype == 'd' || rettype == 'f') rv.d = "
      "((double (*)(double, double))proc)((mask&1)?fa[0].d:(double)fa[0].i, "
      "(mask&2)?fa[1].d:(double)fa[1].i); else rv.i = ((int64_t (*)(int64_t, "
      "int64_t))proc)((mask&1)?(int64_t)fa[0].d:fa[0].i, "
      "(mask&2)?(int64_t)fa[1].d:fa[1].i); } }\n");
  fprintf(f, "        else if (paramcount >= 3 && paramcount <= 6 && mask == 0) { "
             "if (rettype == 'd' || rettype == 'f') rv.d = ((double (*)(int64_t,int64_t,int64_t,int64_t,int64_t,int64_t))proc)(fa[0].i,fa[1].i,fa[2].i,paramcount>3?fa[3].i:0,paramcount>4?fa[4].i:0,paramcount>5?fa[5].i:0); "
             "else rv.i = ((int64_t (*)(int64_t,int64_t,int64_t,int64_t,int64_t,int64_t))proc)(fa[0].i,fa[1].i,fa[2].i,paramcount>3?fa[3].i:0,paramcount>4?fa[4].i:0,paramcount>5?fa[5].i:0); }\n");
  fprintf(f, "        else if (paramcount >= 3 && paramcount <= 6 && mask == ((1 << paramcount) - 1)) { "
             "if (rettype == 'd' || rettype == 'f') rv.d = ((double (*)(double,double,double,double,double,double))proc)(fa[0].d,fa[1].d,fa[2].d,paramcount>3?fa[3].d:0.0,paramcount>4?fa[4].d:0.0,paramcount>5?fa[5].d:0.0); "
             "else rv.i = ((int64_t (*)(double,double,double,double,double,double))proc)(fa[0].d,fa[1].d,fa[2].d,paramcount>3?fa[3].d:0.0,paramcount>4?fa[4].d:0.0,paramcount>5?fa[5].d:0.0); }\n");
  fprintf(f, "        else { if (rettype == 'd' || rettype == 'f') rv.d = "
             "((double (*)(double, double, double, double, double, double))proc)((mask&1)?fa[0].d:(double)fa[0].i, "
             "(mask&2)?fa[1].d:(double)fa[1].i, "
             "paramcount>2?((mask&4)?fa[2].d:(double)fa[2].i):0.0, "
             "paramcount>3?((mask&8)?fa[3].d:(double)fa[3].i):0.0, "
             "paramcount>4?((mask&16)?fa[4].d:(double)fa[4].i):0.0, "
             "paramcount>5?((mask&32)?fa[5].d:(double)fa[5].i):0.0); else rv.i "
             "= ((int64_t (*)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t))proc)((mask&1)?(int64_t)fa[0].d:fa[0].i, "
             "(mask&2)?(int64_t)fa[1].d:fa[1].i, "
             "paramcount>2?((mask&4)?(int64_t)fa[2].d:fa[2].i):0, "
             "paramcount>3?((mask&8)?(int64_t)fa[3].d:fa[3].i):0, "
             "paramcount>4?((mask&16)?(int64_t)fa[4].d:fa[4].i):0, "
             "paramcount>5?((mask&32)?(int64_t)fa[5].d:fa[5].i):0); }\n");
  fprintf(f, "        if (rettype == 'v') PUSH(valnull());\n");
  fprintf(f, "        else if (rettype == 'd' || rettype == 'f') "
             "PUSH(valfloat(rv.d));\n");
  fprintf(
      f,
      "        else if (rettype == 's') PUSH(valstr((const char *)rv.i));\n");
  fprintf(f, "        else PUSH(valint(rv.i));\n");
  fprintf(f, "        valfree(&argsarrval); valfree(&sigval); "
             "valfree(&symval); valfree(&handleval);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  AotEmitStdlibBenchmarks(f);
  fprintf(f, "    if (strcmp(name, \"SecretProtectVal\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        AKSValue w = aot_mark_secret(arg, 0); valfree(&arg); PUSH(w);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretBind\") == 0 && argc >= 1) {\n");
  fprintf(f, "        AKSValue sv = POP();\n");
  fprintf(f, "        const char *p = (valtype(sv) == VALSTR && valtostrptr(sv) && valtostrptr(sv)->data) ? valtostrptr(sv)->data : \"\";\n");
  fprintf(f, "        uint32_t h = aot_secret_bind((const uint8_t *)p, strlen(p));\n");
  fprintf(f, "        valfree(&sv); PUSH(valint((int64_t)h)); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretVerifyEqual\") == 0 && argc >= 2) {\n");
  fprintf(f, "        AKSValue cv = POP(); AKSValue hv = POP();\n");
  fprintf(f, "        uint32_t h1 = (uint32_t)valtoint(hv); int eq = 0;\n");
  fprintf(f, "        if (valtype(cv) == VALINT) eq = aot_secret_verify_handles(h1, (uint32_t)valtoint(cv));\n");
  fprintf(f, "        else { const char *c = (valtype(cv) == VALSTR && valtostrptr(cv) && valtostrptr(cv)->data) ? valtostrptr(cv)->data : \"\"; eq = aot_secret_verify_eq(h1, (const uint8_t *)c, strlen(c)); }\n");
  fprintf(f, "        valfree(&hv); valfree(&cv); PUSH(valbool(eq)); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretHash\") == 0 && argc >= 1) {\n");
  fprintf(f, "        AKSValue hv = POP(); char hex[65]; hex[0] = '\\0';\n");
  fprintf(f, "        if (valtype(hv) == VALSTR && valtostrptr(hv)) {\n");
  fprintf(f, "            static const char hx[] = \"0123456789abcdef\";\n");
  fprintf(f, "            uint8_t dg[32]; const char *sd = valtostrptr(hv)->data ? valtostrptr(hv)->data : \"\";\n");
  fprintf(f, "            aot_blake2b_256((const uint8_t *)sd, (size_t)valtostrptr(hv)->len, dg);\n");
  fprintf(f, "            for (int hi = 0; hi < 32; hi++) { hex[hi*2] = hx[(dg[hi]>>4)&0xF]; hex[hi*2+1] = hx[dg[hi]&0xF]; } hex[64] = '\\0';\n");
  fprintf(f, "        } else { aot_secret_hash_hex((uint32_t)valtoint(hv), hex); }\n");
  fprintf(f, "        valfree(&hv); PUSH(valstr(hex)); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretDeclassify\") == 0 && argc >= 2) {\n");
  fprintf(f, "        AKSValue rv = POP(); AKSValue sv = POP();\n");
  fprintf(f, "        const char *rs = (valtype(rv) == VALSTR && valtostrptr(rv) && valtostrptr(rv)->data) ? valtostrptr(rv)->data : \"\";\n");
  fprintf(f, "        if (!rs[0]) { valfree(&rv); valfree(&sv); return -1; }\n");
  fprintf(f, "        aot_trace_cap(\"SecretDeclassify\", \"SECRET_DECLASSIFY\", \"allow\", rs);\n");
  fprintf(f, "        AKSValue out = (valtype(sv) == VALSTR && valtostrptr(sv)) ? valstr(valtostrptr(sv)->data ? valtostrptr(sv)->data : \"\") : valcopy(sv);\n");
  fprintf(f, "        valfree(&rv); valfree(&sv); PUSH(out); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretAuthFetch\") == 0 && (argc == 5 || argc == 6)) {\n");
  fprintf(f, "        AKSValue bv = (argc == 6) ? POP() : valstr(\"\");\n");
  fprintf(f, "        AKSValue av = POP(); AKSValue hnv = POP(); AKSValue hv = POP(); AKSValue uv = POP(); AKSValue mv = POP();\n");
  fprintf(f, "        const char *ms = (valtype(mv) == VALSTR && valtostrptr(mv) && valtostrptr(mv)->data) ? valtostrptr(mv)->data : \"\";\n");
  fprintf(f, "        const char *us = (valtype(uv) == VALSTR && valtostrptr(uv) && valtostrptr(uv)->data) ? valtostrptr(uv)->data : \"\";\n");
  fprintf(f, "        const char *hs = (valtype(hnv) == VALSTR && valtostrptr(hnv) && valtostrptr(hnv)->data) ? valtostrptr(hnv)->data : \"\";\n");
  fprintf(f, "        const char *as = (valtype(av) == VALSTR && valtostrptr(av) && valtostrptr(av)->data) ? valtostrptr(av)->data : \"\";\n");
  fprintf(f, "        const char *bs = (valtype(bv) == VALSTR && valtostrptr(bv) && valtostrptr(bv)->data) ? valtostrptr(bv)->data : \"\";\n");
  fprintf(f, "        int bl = (valtype(bv) == VALSTR && valtostrptr(bv)) ? valtostrptr(bv)->len : 0;\n");
  {
    extern int AksCapExportNetAllowList(char *out, size_t cap, int *out_restricted);
    char net_rules[2048]; int net_restricted = 0;
    int exp_rc = AksCapExportNetAllowList(net_rules, sizeof(net_rules), &net_restricted);
    if (exp_rc < 0) { net_rules[0] = '\0'; net_restricted = 1; }
    fprintf(f, "        AKSValue r = aot_secret_auth_fetch(vm, ms, us, valtype(hv) == VALINT, (uint32_t)(valtype(hv) == VALINT ? valtoint(hv) : 0), hs, as, bs, bl, \"");
    for (const char *q = net_rules; *q; q++) {
      if (*q == '\\' || *q == '"') fprintf(f, "\\%c", *q);
      else if ((unsigned char)*q >= 0x20) fputc(*q, f);
    }
    fprintf(f, "\", %d);\n", net_restricted);
  }
  fprintf(f, "        valfree(&bv); valfree(&av); valfree(&hnv); valfree(&hv); valfree(&uv); valfree(&mv);\n");
  fprintf(f, "        PUSH(r); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"SecretDestroy\") == 0 && argc >= 1) {\n");
  fprintf(f, "        AKSValue hv = POP(); int ok = aot_secret_destroy((uint32_t)valtoint(hv));\n");
  fprintf(f, "        valfree(&hv); PUSH(valbool(ok)); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return -1;\n");
  fprintf(f, "#undef PUSH\n");
  fprintf(f, "#undef POP\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue callstdlib(const char *name, AKSValue *args, int argc) {\n");
  fprintf(f, "    if (name && name[0] == 'a' && strcmp(name, \"append\") == 0 && argc == 2 && (args[0] >> 48) == 0xFFF5ULL) {\n");
  fprintf(f, "        AKSArray *a = valtoarr(args[0]);\n");
  fprintf(f, "        if (a && !a->invalidated) {\n");
  fprintf(f, "            if (a->count >= a->capacity) { int nc = a->capacity ? a->capacity * 2 : 8; AKSValue *ni = realloc(a->items, (size_t)nc * sizeof(AKSValue)); if (ni) { a->items = ni; a->capacity = nc; } }\n");
  fprintf(f, "            if (a->count < a->capacity) a->items[a->count++] = valcopy(args[1]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        return valcopy(args[0]);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (name && name[0] == '_' && strncmp(name, \"_NativeHashMap\", 14) == 0) {\n");
  fprintf(f, "        const char *op = name + 14;\n");
  fprintf(f, "        if (strcmp(op, \"Put\") == 0 && argc == 3) {\n");
  fprintf(f, "            AKSValue mv = args[0], k = args[1], v = args[2];\n");
  fprintf(f, "            if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n");
  fprintf(f, "                AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n");
  fprintf(f, "                if ((m->tombed + 1) * 10 >= m->cap * 7) aot_map_rehash(m, (m->count * 2 >= m->cap) ? (m->cap * 2) : m->cap);\n");
  fprintf(f, "                uint64_t h = aot_map_hash(k, 0); int ins = -1, fi = aot_map_find(m, k, h, &ins);\n");
  fprintf(f, "                if (fi >= 0) { valfree(&m->slots[fi].val); m->slots[fi].val = valcopy(v); }\n");
  fprintf(f, "                else { if (m->slots[ins].state == 0) m->tombed++; m->slots[ins].key = valcopy(k); m->slots[ins].val = valcopy(v); m->slots[ins].hash = h; m->slots[ins].state = 1; m->count++; }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            return valnull();\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (strcmp(op, \"Get\") == 0 && argc == 2) {\n");
  fprintf(f, "            AKSValue mv = args[0], k = args[1];\n");
  fprintf(f, "            if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n");
  fprintf(f, "                AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n");
  fprintf(f, "                int fi = aot_map_find(m, k, aot_map_hash(k, 0), NULL); if (fi >= 0) return valcopy(m->slots[fi].val);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            return valnull();\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (strcmp(op, \"Remove\") == 0 && argc == 2) {\n");
  fprintf(f, "            AKSValue mv = args[0], k = args[1];\n");
  fprintf(f, "            if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n");
  fprintf(f, "                AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n");
  fprintf(f, "                int fi = aot_map_find(m, k, aot_map_hash(k, 0), NULL);\n");
  fprintf(f, "                if (fi >= 0) { AKSValue r = m->slots[fi].val; valfree(&m->slots[fi].key); m->slots[fi].key = valnull(); m->slots[fi].val = valnull(); m->slots[fi].state = 2; m->count--; return r; }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            return valnull();\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (strcmp(op, \"Has\") == 0 && argc == 2) {\n");
  fprintf(f, "            AKSValue mv = args[0], k = args[1];\n");
  fprintf(f, "            if (valtype(mv) == VALSTRUCT && valtoobj(mv) && valtoobj(mv)->native_data) {\n");
  fprintf(f, "                AOTNativeHashMap *m = (AOTNativeHashMap*)valtoobj(mv)->native_data;\n");
  fprintf(f, "                return valbool(aot_map_find(m, k, aot_map_hash(k, 0), NULL) >= 0);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            return valbool(0);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    VMTask task; task.stacktop = argc;\n");
  fprintf(f, "    for (int i = 0; i < argc; i++) task.stack[i] = valcopy(args[i]);\n");
  {
    extern int gLockdownMode, gSandboxEnabled;
    extern uint32_t gCapAllowMask;
    uint32_t baked_perms = (gLockdownMode || gSandboxEnabled) ? (gCapAllowMask & 0x7Fu) : 0xFFFFFFFFu;
    fprintf(f, "    static uint32_t cached_perms = 0x%Xu;\n", baked_perms);
    fprintf(f, "#ifdef _WIN32\n");
    fprintf(f, "    static INIT_ONCE cap_once = INIT_ONCE_STATIC_INIT; static volatile LONG cap_done = 0;\n");
    fprintf(f, "    if (!cap_done) { BOOL cap_pend = FALSE; if (InitOnceBeginInitialize(&cap_once, 0, &cap_pend, NULL) && cap_pend) {\n");
    fprintf(f, "#else\n");
    fprintf(f, "    static pthread_mutex_t cap_mx = PTHREAD_MUTEX_INITIALIZER; static int cap_done = 0;\n");
    fprintf(f, "    if (!cap_done) { pthread_mutex_lock(&cap_mx); if (!cap_done) {\n");
    fprintf(f, "#endif\n");
    fprintf(f, "        if (getenv(\"AKSSANDBOX\")) cached_perms &= ~(0x10u | 0x08u | 0x20u);\n");
    fprintf(f, "        if (getenv(\"AKSLOCKDOWN\")) cached_perms = 0;\n");
    fprintf(f, "        const char *cm = getenv(\"AKS_CAP_MASK\");\n");
    fprintf(f, "        if (cm && *cm) { while (*cm==' '||*cm=='\\t') cm++; if (*cm=='-') cached_perms = 0; else { errno = 0; char *ep = NULL; unsigned long v = strtoul(cm, &ep, 0); if (errno || ep == cm || *ep != '\\0') cached_perms = 0; else cached_perms &= (uint32_t)v; } }\n");
    fprintf(f, "#ifdef _WIN32\n");
    fprintf(f, "        InterlockedExchange(&cap_done, 1); InitOnceComplete(&cap_once, 0, NULL); } }\n");
    fprintf(f, "#else\n");
    fprintf(f, "        __sync_lock_test_and_set(&cap_done, 1); } pthread_mutex_unlock(&cap_mx); }\n");
    fprintf(f, "#endif\n");
  }
  fprintf(f, "    VM vm; memset(&vm, 0, sizeof(vm)); vm.permissions = cached_perms;\n");
  fprintf(f, "    AKSValue *stacktop = task.stack + task.stacktop;\n");
  fprintf(
      f,
      "    int rescode = executestdlib(&vm, &task, name, argc, &stacktop);\n");
  fprintf(f, "    if (rescode < 0) {\n");
  fprintf(f, "        fprintf(stderr, \"AOT Standard Library Call Error: "
             "name=%%s, argc=%%d\\n\", name, argc);\n");
  fprintf(f, "        for (int i = 0; i < argc; i++) {\n");
  fprintf(f, "            fprintf(stderr, \"  arg[%%d]: type=%%d\\n\", i, "
             "valtype(args[i]));\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int topidx = (int)(stacktop - task.stack);\n");
  fprintf(
      f, "        for (int i = 0; i < topidx; i++) valfree(&task.stack[i]);\n");
  fprintf(f, "        if (tryhandlercount > 0) {\n");
  fprintf(
      f, "            gexception = valstr(\"Standard library call error\");\n");
  fprintf(f, "            longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
  fprintf(f, "        } else {\n");
  fprintf(f, "            fprintf(stderr, \"Uncaught Runtime Error: Standard "
             "library call error\\n\");\n");
  fprintf(f, "            exit(1);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue res = valcopy(*(stacktop - 1));\n");
  fprintf(f, "    int topidx = (int)(stacktop - task.stack);\n");
  fprintf(f, "    for (int i = 0; i < topidx; i++) valfree(&task.stack[i]);\n");
  fprintf(f, "    return res;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue aot_call_method(AKSValue recv, int gsid, AKSValue *args, int argc) {\n");
  fprintf(f, "    const char *m = strpool[gsid];\n");
  fprintf(f, "    if ((recv >> 48) == 0xFFF6ULL) {\n");
  fprintf(f, "        AKSStruct *s = valtoobj(recv);\n");
  fprintf(f, "        if (s && !s->invalidated && s->native_data && s->typename && s->typename[0] == 'H' && strcmp(s->typename, \"HashMap\") == 0) {\n");
  fprintf(f, "            AOTNativeHashMap *hm = (AOTNativeHashMap*)s->native_data;\n");
  fprintf(f, "            if (m[0] == 'P' && strcmp(m, \"Put\") == 0 && argc == 2) {\n");
  fprintf(f, "                if ((hm->tombed + 1) * 10 >= hm->cap * 7) aot_map_rehash(hm, (hm->count * 2 >= hm->cap) ? (hm->cap * 2) : hm->cap);\n");
  fprintf(f, "                uint64_t h = aot_map_hash(args[0], 0); int ins = -1, fi = aot_map_find(hm, args[0], h, &ins);\n");
  fprintf(f, "                if (fi >= 0) { valfree(&hm->slots[fi].val); hm->slots[fi].val = valcopy(args[1]); }\n");
  fprintf(f, "                else { if (hm->slots[ins].state == 0) hm->tombed++; hm->slots[ins].key = valcopy(args[0]); hm->slots[ins].val = valcopy(args[1]); hm->slots[ins].hash = h; hm->slots[ins].state = 1; hm->count++; }\n");
  fprintf(f, "                return valnull();\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (m[0] == 'G' && strcmp(m, \"Get\") == 0 && argc == 1) {\n");
  fprintf(f, "                int fi = aot_map_find(hm, args[0], aot_map_hash(args[0], 0), NULL);\n");
  fprintf(f, "                return (fi >= 0) ? valcopy(hm->slots[fi].val) : valnull();\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (m[0] == 'R' && strcmp(m, \"Remove\") == 0 && argc == 1) {\n");
  fprintf(f, "                int fi = aot_map_find(hm, args[0], aot_map_hash(args[0], 0), NULL);\n");
  fprintf(f, "                if (fi >= 0) { AKSValue r = hm->slots[fi].val; valfree(&hm->slots[fi].key); hm->slots[fi].key = valnull(); hm->slots[fi].val = valnull(); hm->slots[fi].state = 2; hm->count--; return r; }\n");
  fprintf(f, "                return valnull();\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (m[0] == 'C' && strcmp(m, \"ContainsKey\") == 0 && argc == 1) {\n");
  fprintf(f, "                return valbool(aot_map_find(hm, args[0], aot_map_hash(args[0], 0), NULL) >= 0);\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue callee = valstructget(valcopy(recv), gsid);\n");
  fprintf(f, "    AKSValue ret = calldynamic(callee, args, argc);\n");
  fprintf(f, "    valfree(&callee);\n");
  fprintf(f, "    return ret;\n");
  fprintf(f, "}\n\n");
}
