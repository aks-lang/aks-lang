#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static double bench_matmul(int n) {
    double *a = (double *)malloc((size_t)n * (size_t)n * sizeof(double));
    double *b = (double *)malloc((size_t)n * (size_t)n * sizeof(double));
    double *c = (double *)calloc((size_t)n * (size_t)n, sizeof(double));
    for (int i = 0; i < n * n; i++) {
        a[i] = (double)((i * 17) % 97) * 0.01;
        b[i] = (double)((i * 31) % 89) * 0.01;
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < n; k++) {
            double aik = a[i * n + k];
            for (int j = 0; j < n; j++) {
                c[i * n + j] += aik * b[k * n + j];
            }
        }
    }
    double sum = 0.0;
    for (int i = 0; i < n * n; i++) sum += c[i];
    free(a);
    free(b);
    free(c);
    return sum;
}

typedef struct {
    int64_t x, y, z, w;
} NodeObj;

static int64_t bench_alloc(int iters) {
    int64_t acc = 0;
    for (int i = 0; i < iters; i++) {
        NodeObj * volatile o = (NodeObj *)malloc(sizeof(NodeObj));
        o->x = i;
        o->y = i * 3;
        o->z = i ^ 0x55;
        o->w = o->x + o->y + o->z;
        acc += o->w;
        free(o);
    }
    return acc;
}

typedef struct {
    int64_t key;
    int64_t val;
    uint8_t state; /* 0=empty, 1=used, 2=tomb */
} Slot;

static int64_t bench_hashmap(int n) {
    int cap = 131072;
    Slot *t = (Slot *)calloc((size_t)cap, sizeof(Slot));
    int mask = cap - 1;
    for (int i = 0; i < n; i++) {
        int64_t k = (int64_t)i * 2654435761LL;
        int idx = (int)((uint64_t)k & (uint64_t)mask);
        while (t[idx].state == 1 && t[idx].key != k) idx = (idx + 1) & mask;
        t[idx].key = k;
        t[idx].val = i;
        t[idx].state = 1;
    }
    int64_t found = 0;
    for (int i = 0; i < n; i++) {
        int64_t k = (int64_t)i * 2654435761LL;
        int idx = (int)((uint64_t)k & (uint64_t)mask);
        while (t[idx].state != 0) {
            if (t[idx].state == 1 && t[idx].key == k) {
                found += t[idx].val;
                if ((i & 1) == 0) t[idx].state = 2;
                break;
            }
            idx = (idx + 1) & mask;
        }
    }
    free(t);
    return found;
}

int main(void) {
    double t0 = now_ms();
    double m = bench_matmul(64);
    double t1 = now_ms();
    int64_t a = bench_alloc(50000);
    double t2 = now_ms();
    int64_t h = bench_hashmap(20000);
    double t3 = now_ms();
    printf("matmul=%.2f alloc=%lld hashmap=%lld\n", m, (long long)a, (long long)h);
    printf("TIMING matmul_ms=%.4f alloc_ms=%.4f hashmap_ms=%.4f\n",
           t1 - t0, t2 - t1, t3 - t2);
    return 0;
}
