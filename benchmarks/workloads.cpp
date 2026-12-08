#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <unordered_map>
#include <vector>

static double bench_matmul(int n) {
    std::vector<double> a((size_t)n * n), b((size_t)n * n), c((size_t)n * n, 0.0);
    for (int i = 0; i < n * n; i++) {
        a[i] = static_cast<double>((i * 17) % 97) * 0.01;
        b[i] = static_cast<double>((i * 31) % 89) * 0.01;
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
    for (double v : c) sum += v;
    return sum;
}

struct NodeObj {
    int64_t x, y, z, w;
};

static int64_t bench_alloc(int iters) {
    int64_t acc = 0;
    for (int i = 0; i < iters; i++) {
        auto o = std::make_unique<NodeObj>();
        o->x = i;
        o->y = i * 3;
        o->z = i ^ 0x55;
        o->w = o->x + o->y + o->z;
        acc += o->w;
    }
    return acc;
}

static int64_t bench_hashmap(int n) {
    std::unordered_map<int64_t, int64_t> mp;
    mp.reserve((size_t)n * 2);
    for (int i = 0; i < n; i++) {
        int64_t k = static_cast<int64_t>(i) * 2654435761LL;
        mp[k] = i;
    }
    int64_t found = 0;
    for (int i = 0; i < n; i++) {
        int64_t k = static_cast<int64_t>(i) * 2654435761LL;
        auto it = mp.find(k);
        if (it != mp.end()) {
            found += it->second;
            if ((i & 1) == 0) mp.erase(it);
        }
    }
    return found;
}

int main() {
    using clk = std::chrono::steady_clock;
    auto t0 = clk::now();
    double m = bench_matmul(64);
    auto t1 = clk::now();
    int64_t a = bench_alloc(50000);
    auto t2 = clk::now();
    int64_t h = bench_hashmap(20000);
    auto t3 = clk::now();
    double m_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double a_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    double h_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
    std::printf("matmul=%.2f alloc=%lld hashmap=%lld\n", m, (long long)a, (long long)h);
    std::printf("TIMING matmul_ms=%.4f alloc_ms=%.4f hashmap_ms=%.4f\n", m_ms, a_ms, h_ms);
    return 0;
}
