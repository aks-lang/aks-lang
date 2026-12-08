'use strict';

function benchMatmul(n) {
  const total = n * n;
  const a = new Float64Array(total);
  const b = new Float64Array(total);
  const c = new Float64Array(total);
  for (let i = 0; i < total; i++) {
    a[i] = ((i * 17) % 97) * 0.01;
    b[i] = ((i * 31) % 89) * 0.01;
  }
  for (let i = 0; i < n; i++) {
    const row = i * n;
    for (let k = 0; k < n; k++) {
      const aik = a[row + k];
      const krow = k * n;
      for (let j = 0; j < n; j++) {
        c[row + j] += aik * b[krow + j];
      }
    }
  }
  let sum = 0.0;
  for (let i = 0; i < total; i++) sum += c[i];
  return sum;
}

function benchAlloc(iters) {
  let acc = 0;
  for (let i = 0; i < iters; i++) {
    const o = { x: i, y: i * 3, z: i ^ 85, w: 0 };
    o.w = o.x + o.y + o.z;
    acc += o.w;
  }
  return acc;
}

function benchHashmap(n) {
  const mp = new Map();
  for (let i = 0; i < n; i++) {
    mp.set(i * 2654435761, i);
  }
  let found = 0;
  for (let i = 0; i < n; i++) {
    const k = i * 2654435761;
    const v = mp.get(k);
    if (v !== undefined) {
      found += v;
      if ((i & 1) === 0) mp.delete(k);
    }
  }
  return found;
}

const t0 = process.hrtime.bigint();
const m = benchMatmul(64);
const t1 = process.hrtime.bigint();
const a = benchAlloc(50000);
const t2 = process.hrtime.bigint();
const h = benchHashmap(20000);
const t3 = process.hrtime.bigint();

console.log(`matmul=${m.toFixed(2)} alloc=${a} hashmap=${h}`);
console.log(
  `TIMING matmul_ms=${(Number(t1 - t0) / 1e6).toFixed(4)} alloc_ms=${(Number(t2 - t1) / 1e6).toFixed(4)} hashmap_ms=${(Number(t3 - t2) / 1e6).toFixed(4)}`
);
