// Helper math utilities for TTOS QuickJS (/share/js/lib/mathutil.js)

export function add(a, b) {
    return a + b;
}

export function mean(arr) {
    if (!Array.isArray(arr) || arr.length === 0) {
        throw new Error("mean() arg must be a non-empty array");
    }
    let total = 0;
    for (const item of arr) {
        total += item;
    }
    return total / arr.length;
}

export function clamp(x, lo, hi) {
    if (lo > hi) {
        throw new Error("clamp() lo must be <= hi");
    }
    if (x < lo) {
        return lo;
    }
    if (x > hi) {
        return hi;
    }
    return x;
}
