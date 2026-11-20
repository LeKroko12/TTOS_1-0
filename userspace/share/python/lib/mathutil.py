# Helper math utilities for TTOS MicroPython (/share/python/lib/mathutil.py)


def add(a, b):
    return a + b


def mean(seq):
    total = 0.0
    count = 0
    for item in seq:
        total += item
        count += 1
    if count == 0:
        raise ValueError("mean() arg is an empty sequence")
    return total / count


def clamp(x, lo, hi):
    if lo > hi:
        raise ValueError("clamp() lo must be <= hi")
    if x < lo:
        return lo
    if x > hi:
        return hi
    return x
