const std = @import("std");

const NodeObj = struct {
    x: i64,
    y: i64,
    z: i64,
    w: i64,
};

fn benchMatmul(alloc: std.mem.Allocator, n: usize) !f64 {
    const total = n * n;
    var a = try alloc.alloc(f64, total);
    defer alloc.free(a);
    var b = try alloc.alloc(f64, total);
    defer alloc.free(b);
    var c = try alloc.alloc(f64, total);
    defer alloc.free(c);
    @memset(c, 0.0);

    for (0..total) |i| {
        a[i] = @as(f64, @floatFromInt((i * 17) % 97)) * 0.01;
        b[i] = @as(f64, @floatFromInt((i * 31) % 89)) * 0.01;
    }
    for (0..n) |i| {
        for (0..n) |k| {
            const aik = a[i * n + k];
            for (0..n) |j| {
                c[i * n + j] += aik * b[k * n + j];
            }
        }
    }
    var sum: f64 = 0.0;
    for (c) |v| sum += v;
    return sum;
}

fn benchAlloc(alloc: std.mem.Allocator, iters: i64) !i64 {
    var acc: i64 = 0;
    var i: i64 = 0;
    while (i < iters) : (i += 1) {
        const o = try alloc.create(NodeObj);
        std.mem.doNotOptimizeAway(o);
        o.x = i;
        o.y = i * 3;
        o.z = i ^ 0x55;
        o.w = o.x + o.y + o.z;
        acc += o.w;
        alloc.destroy(o);
    }
    return acc;
}

fn benchHashmap(alloc: std.mem.Allocator, n: i64) !i64 {
    var mp = std.AutoHashMap(i64, i64).init(alloc);
    defer mp.deinit();
    try mp.ensureTotalCapacity(@intCast(n * 2));
    var i: i64 = 0;
    while (i < n) : (i += 1) {
        try mp.put(i * 2654435761, i);
    }
    var found: i64 = 0;
    i = 0;
    while (i < n) : (i += 1) {
        const k = i * 2654435761;
        if (mp.get(k)) |v| {
            found += v;
            if ((i & 1) == 0) _ = mp.remove(k);
        }
    }
    return found;
}

pub fn main() !void {
    var gpa = std.heap.GeneralPurposeAllocator(.{}){};
    defer _ = gpa.deinit();
    const alloc = gpa.allocator();

    var timer = try std.time.Timer.start();
    const t0 = timer.read();
    const m = try benchMatmul(alloc, 64);
    const t1 = timer.read();
    const a = try benchAlloc(alloc, 50000);
    const t2 = timer.read();
    const h = try benchHashmap(alloc, 20000);
    const t3 = timer.read();

    const stdout = std.io.getStdOut().writer();
    try stdout.print("matmul={d:.2} alloc={d} hashmap={d}\n", .{ m, a, h });
    try stdout.print(
        "TIMING matmul_ms={d:.4} alloc_ms={d:.4} hashmap_ms={d:.4}\n",
        .{
            @as(f64, @floatFromInt(t1 - t0)) / 1e6,
            @as(f64, @floatFromInt(t2 - t1)) / 1e6,
            @as(f64, @floatFromInt(t3 - t2)) / 1e6,
        },
    );
}
