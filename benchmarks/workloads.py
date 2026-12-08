import time

def bench_matmul(n: int) -> float:
    total = n * n
    a = [((i * 17) % 97) * 0.01 for i in range(total)]
    b = [((i * 31) % 89) * 0.01 for i in range(total)]
    c = [0.0] * total
    for i in range(n):
        row = i * n
        for k in range(n):
            aik = a[row + k]
            krow = k * n
            for j in range(n):
                c[row + j] += aik * b[krow + j]
    return sum(c)

class NodeObj:
    __slots__ = ("x", "y", "z", "w")
    def __init__(self, x: int, y: int, z: int):
        self.x = x
        self.y = y
        self.z = z
        self.w = 0

def bench_alloc(iters: int) -> int:
    acc = 0
    for i in range(iters):
        o = NodeObj(i, i * 3, i ^ 85)
        o.w = o.x + o.y + o.z
        acc += o.w
    return acc

def bench_hashmap(n: int) -> int:
    mp = {}
    for i in range(n):
        mp[i * 2654435761] = i
    found = 0
    for i in range(n):
        k = i * 2654435761
        v = mp.get(k)
        if v is not None:
            found += v
            if (i & 1) == 0:
                del mp[k]
    return found

if __name__ == "__main__":
    t0 = time.perf_counter_ns()
    m = bench_matmul(64)
    t1 = time.perf_counter_ns()
    a = bench_alloc(50000)
    t2 = time.perf_counter_ns()
    h = bench_hashmap(20000)
    t3 = time.perf_counter_ns()
    print(f"matmul={m:.2f} alloc={a} hashmap={h}")
    print(f"TIMING matmul_ms={(t1-t0)/1e6:.4f} alloc_ms={(t2-t1)/1e6:.4f} hashmap_ms={(t3-t2)/1e6:.4f}")
