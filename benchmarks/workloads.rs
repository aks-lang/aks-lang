use std::collections::HashMap;
use std::hint::black_box;
use std::time::Instant;

fn bench_matmul(n: usize) -> f64 {
    let total = n * n;
    let mut a = vec![0.0_f64; total];
    let mut b = vec![0.0_f64; total];
    let mut c = vec![0.0_f64; total];
    for i in 0..total {
        a[i] = ((i * 17) % 97) as f64 * 0.01;
        b[i] = ((i * 31) % 89) as f64 * 0.01;
    }
    for i in 0..n {
        for k in 0..n {
            let aik = a[i * n + k];
            for j in 0..n {
                c[i * n + j] += aik * b[k * n + j];
            }
        }
    }
    c.iter().sum()
}

struct NodeObj {
    x: i64,
    y: i64,
    z: i64,
    w: i64,
}

fn bench_alloc(iters: i64) -> i64 {
    let mut acc: i64 = 0;
    for i in 0..iters {
        let mut o = black_box(Box::new(NodeObj { x: i, y: i * 3, z: i ^ 0x55, w: 0 }));
        o.w = o.x + o.y + o.z;
        acc += o.w;
    }
    acc
}

fn bench_hashmap(n: i64) -> i64 {
    let mut mp: HashMap<i64, i64> = HashMap::with_capacity((n as usize) * 2);
    for i in 0..n {
        mp.insert(i * 2654435761, i);
    }
    let mut found: i64 = 0;
    for i in 0..n {
        let k = i * 2654435761;
        if let Some(&v) = mp.get(&k) {
            found += v;
            if (i & 1) == 0 {
                mp.remove(&k);
            }
        }
    }
    found
}

fn main() {
    let t0 = Instant::now();
    let m = black_box(bench_matmul(64));
    let t1 = Instant::now();
    let a = black_box(bench_alloc(50000));
    let t2 = Instant::now();
    let h = black_box(bench_hashmap(20000));
    let t3 = Instant::now();
    println!("matmul={:.2} alloc={} hashmap={}", m, a, h);
    println!(
        "TIMING matmul_ms={:.4} alloc_ms={:.4} hashmap_ms={:.4}",
        t1.duration_since(t0).as_secs_f64() * 1000.0,
        t2.duration_since(t1).as_secs_f64() * 1000.0,
        t3.duration_since(t2).as_secs_f64() * 1000.0
    );
}
