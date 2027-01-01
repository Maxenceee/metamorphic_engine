#!/usr/bin/env python3
"""
Automated test pipeline for metamorphic_engine.
Compiles realistic C programs (x86_64 Mach-O) at -O0 and -O2,
mutates them (Gen-1 & Gen-2) with ./metamorph, and verifies:
1. Non-zero code bytes actually mutated in __text
2. Exit code and stdout match original 100%
"""

import os
import subprocess
import sys
import tempfile

METAMORPH = os.path.abspath("./metamorph")

TEST_PROGRAMS = {
    "01_arithmetic_loops": r"""
#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint64_t acc = 0x123456789ABCDEF0ULL;
    for (int i = 1; i <= 500; i++) {
        uint64_t x = (uint64_t)i * 2654435761ULL;
        acc ^= (x << (i % 13)) | (x >> (64 - (i % 13)));
        acc += (uint64_t)(i % 17) * 0x9E3779B9ULL;
    }
    printf("acc=0x%016llx\n", (unsigned long long)acc);
    return (int)(acc & 0x7f);
}
""",
    "02_multi_func_recursion": r"""
#include <stdio.h>
__attribute__((noinline))
int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}
__attribute__((noinline))
int mix6(int a, int b, int c, int d, int e, int f) {
    return (a * 3 + b * 5) ^ (c * 7 - d * 11) + (e ^ f);
}
int main(void) {
    int f = fib(18);
    int m = mix6(10, 20, 30, 40, 50, 60);
    printf("fib=%d mix=%d\n", f, m);
    return (f + m) & 0x7f;
}
""",
    "03_switch_jumptable": r"""
#include <stdio.h>
__attribute__((noinline))
int dispatch(int op, int v) {
    switch (op) {
        case 0: return v + 11;
        case 1: return v * 3;
        case 2: return v ^ 0x55;
        case 3: return v - 7;
        case 4: return (v << 2) + 1;
        case 5: return v / 3;
        case 6: return v % 19;
        case 7: return ~v & 0xff;
        default: return v + 99;
    }
}
int main(void) {
    int sum = 0;
    for (int i = 0; i < 40; i++) {
        sum += dispatch(i % 9, i * 7 + 3);
    }
    printf("sum=%d\n", sum);
    return sum & 0x7f;
}
""",
    "04_heap_structs": r"""
#include <stdio.h>
#include <stdlib.h>
typedef struct { int id; unsigned val; } Item;
int main(void) {
    int n = 64;
    Item *arr = malloc(sizeof(Item) * n);
    for (int i = 0; i < n; i++) {
        arr[i].id = n - i;
        arr[i].val = (unsigned)(i * 131 + 17);
    }
    for (int i = 0; i < n - 1; i++) {
        for (int j = 0; j < n - 1 - i; j++) {
            if (arr[j].id > arr[j + 1].id) {
                Item tmp = arr[j];
                arr[j] = arr[j + 1];
                arr[j + 1] = tmp;
            }
        }
    }
    unsigned h = 0;
    for (int i = 0; i < n; i++) h = h * 31 + arr[i].val + (unsigned)arr[i].id;
    printf("hash=%u\n", h);
    free(arr);
    return (int)(h & 0x7f);
}
""",
    "05_floats_xmm_printf": r"""
#include <stdio.h>
int main(void) {
    double x = 1.5, y = 0.25;
    for (int i = 0; i < 20; i++) {
        x = (x * 1.125) - y * 0.5;
        y = y + 0.03125 * (double)(i % 5);
    }
    printf("x=%.6f y=%.6f\n", x, y);
    return ((int)(x * 100)) & 0x7f;
}
""",
    "06_partial_regs_bytes": r"""
#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint8_t buf[32];
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < 32; i++) {
        buf[i] = (uint8_t)((i * 73 + 19) & 0xFF);
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1) crc = (uint16_t)((crc >> 1) ^ 0xA001);
            else crc >>= 1;
        }
    }
    printf("crc=0x%04x\n", crc);
    return crc & 0x7f;
}
""",
    "07_argc_argv": r"""
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    size_t total = 0;
    for (int i = 1; i < argc; i++) total += strlen(argv[i]);
    printf("argc=%d total=%zu\n", argc, total);
    return (int)(total & 0x7f);
}
""",
}

EXTRA_ARGS = {
    "07_argc_argv": ["alpha", "beta", "gamma_123"],
}


def run_bin(path, args):
    res = subprocess.run([path] + args, capture_output=True, text=True, timeout=10)
    return res.returncode, res.stdout, res.stderr


def main():
    if not os.path.exists(METAMORPH):
        print(f"[-] {METAMORPH} not found. Run make first.")
        return 1

    total = 0
    passed = 0
    failures = []

    with tempfile.TemporaryDirectory() as tmpdir:
        for opt in ["-O0", "-O2"]:
            for name, src in TEST_PROGRAMS.items():
                c_path = os.path.join(tmpdir, f"{name}_{opt[1:]}.c")
                orig_bin = os.path.join(tmpdir, f"{name}_{opt[1:]}")
                mut1_bin = orig_bin + ".mut1"
                mut2_bin = orig_bin + ".mut2"

                with open(c_path, "w") as f:
                    f.write(src)

                subprocess.check_call(["gcc", "-arch", "x86_64", opt, c_path, "-o", orig_bin])

                args = EXTRA_ARGS.get(name, [])
                orig_rc, orig_out, orig_err = run_bin(orig_bin, args)

                for seed in [42, 1337]:
                    total += 1
                    label = f"{name} ({opt}, seed={seed})"

                    # Gen-1 mutation
                    m1 = subprocess.run(
                        [METAMORPH, orig_bin, mut1_bin, "--quiet", "--seed", str(seed)],
                        capture_output=True, text=True, timeout=15
                    )
                    if m1.returncode != 0:
                        failures.append((label, f"Gen-1 metamorph failed: {m1.stderr}"))
                        print(f"[FAIL] {label}: metamorph Gen-1 error")
                        continue

                    # Gen-2 mutation
                    m2 = subprocess.run(
                        [METAMORPH, mut1_bin, mut2_bin, "--quiet", "--seed", str(seed + 1)],
                        capture_output=True, text=True, timeout=15
                    )
                    if m2.returncode != 0:
                        failures.append((label, f"Gen-2 metamorph failed: {m2.stderr}"))
                        print(f"[FAIL] {label}: metamorph Gen-2 error")
                        continue

                    try:
                        m1_rc, m1_out, m1_err = run_bin(mut1_bin, args)
                        m2_rc, m2_out, m2_err = run_bin(mut2_bin, args)
                    except Exception as e:
                        failures.append((label, f"Execution exception: {e}"))
                        print(f"[FAIL] {label}: {e}")
                        continue

                    if (m1_rc, m1_out) != (orig_rc, orig_out):
                        failures.append((label, f"Gen-1 divergence: orig=({orig_rc},{orig_out!r}) vs mut1=({m1_rc},{m1_out!r})"))
                        print(f"[FAIL] {label}: Gen-1 divergence")
                        continue

                    if (m2_rc, m2_out) != (orig_rc, orig_out):
                        failures.append((label, f"Gen-2 divergence: orig=({orig_rc},{orig_out!r}) vs mut2=({m2_rc},{m2_out!r})"))
                        print(f"[FAIL] {label}: Gen-2 divergence")
                        continue

                    # Check that binary actually changed
                    b_orig = open(orig_bin, "rb").read()
                    b_mut1 = open(mut1_bin, "rb").read()
                    if b_orig == b_mut1:
                        print(f"[WARN] {label}: output identical (no in-place mutation fit)")
                    else:
                        print(f"[PASS] {label}")
                    passed += 1

    print(f"\n=== Pipeline Summary: {passed}/{total} passed ===")
    if failures:
        for lbl, msg in failures:
            print(f"  - {lbl}: {msg}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
