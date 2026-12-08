package main

import (
	"fmt"
	"time"
)

type NodeObj struct {
	x, y, z, w int64
}

func benchMatmul(n int) float64 {
	a := make([]float64, n*n)
	b := make([]float64, n*n)
	c := make([]float64, n*n)
	for i := 0; i < n*n; i++ {
		a[i] = float64((i*17)%97) * 0.01
		b[i] = float64((i*31)%89) * 0.01
	}
	for i := 0; i < n; i++ {
		for k := 0; k < n; k++ {
			aik := a[i*n+k]
			for j := 0; j < n; j++ {
				c[i*n+j] += aik * b[k*n+j]
			}
		}
	}
	sum := 0.0
	for _, v := range c {
		sum += v
	}
	return sum
}

//go:noinline
func allocOne(i int64) *NodeObj {
	return &NodeObj{x: i, y: i * 3, z: i ^ 0x55}
}

func benchAlloc(iters int) int64 {
	var acc int64
	for i := 0; i < iters; i++ {
		o := allocOne(int64(i))
		o.w = o.x + o.y + o.z
		acc += o.w
	}
	return acc
}

func benchHashmap(n int) int64 {
	mp := make(map[int64]int64, n)
	for i := 0; i < n; i++ {
		k := int64(i) * 2654435761
		mp[k] = int64(i)
	}
	var found int64
	for i := 0; i < n; i++ {
		k := int64(i) * 2654435761
		if v, ok := mp[k]; ok {
			found += v
			if (i & 1) == 0 {
				delete(mp, k)
			}
		}
	}
	return found
}

func main() {
	t0 := time.Now()
	m := benchMatmul(64)
	t1 := time.Now()
	a := benchAlloc(50000)
	t2 := time.Now()
	h := benchHashmap(20000)
	t3 := time.Now()
	fmt.Printf("matmul=%.2f alloc=%d hashmap=%d\n", m, a, h)
	fmt.Printf("TIMING matmul_ms=%.4f alloc_ms=%.4f hashmap_ms=%.4f\n",
		float64(t1.Sub(t0).Nanoseconds())/1e6,
		float64(t2.Sub(t1).Nanoseconds())/1e6,
		float64(t3.Sub(t2).Nanoseconds())/1e6)
}
