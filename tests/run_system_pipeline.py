#!/usr/bin/env python3
"""
System binary test pipeline for metamorphic_engine.
Extracts x86_64 slices of real macOS system binaries (ls, cp, mv, cat, echo, wc, sort),
mutates them with ./metamorph (Gen-1 & Gen-2), executes functional tests on both
original and mutated binaries, and checks for exact behavioral equivalence.
"""

import os
import shutil
import subprocess
import sys
import tempfile

METAMORPH = os.path.abspath("./metamorph")


def mutate_system_bin(src_bin, workdir, name, seed):
    thin = os.path.join(workdir, f"{name}.x86_64")
    mut1 = os.path.join(workdir, f"{name}.mut1")
    mut2 = os.path.join(workdir, f"{name}.mut2")

    subprocess.check_call(["lipo", src_bin, "-thin", "x86_64", "-output", thin])
    subprocess.run(["codesign", "-s", "-", "-f", thin], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    m1 = subprocess.run(
        [METAMORPH, thin, mut1, "--quiet", "--seed", str(seed)],
        capture_output=True, text=True, timeout=30
    )
    if m1.returncode != 0:
        raise RuntimeError(f"Gen-1 metamorph failed: {m1.stderr}")

    m2 = subprocess.run(
        [METAMORPH, mut1, mut2, "--quiet", "--seed", str(seed + 1)],
        capture_output=True, text=True, timeout=30
    )
    if m2.returncode != 0:
        raise RuntimeError(f"Gen-2 metamorph failed: {m2.stderr}")

    return thin, mut1, mut2


def run_cmd(cmd, cwd=None, stdin_data=None):
    res = subprocess.run(
        cmd, cwd=cwd, input=stdin_data,
        capture_output=True, text=True, timeout=10
    )
    return res.returncode, res.stdout, res.stderr


def test_echo(bin_path, workdir):
    r1 = run_cmd([bin_path, "hello", "metamorphic", "world"])
    r2 = run_cmd([bin_path, "-n", "no_newline"])
    return [r1, r2]


def test_cat(bin_path, workdir):
    f = os.path.join(workdir, "sample.txt")
    with open(f, "w") as fp:
        fp.write("line1\nline2\nline3\n")
    r1 = run_cmd([bin_path, f])
    r2 = run_cmd([bin_path, "-n", f])
    r3 = run_cmd([bin_path], stdin_data="from stdin\n")
    return [r1, r2, r3]


def test_ls(bin_path, workdir):
    sub = os.path.join(workdir, "ls_dir")
    os.makedirs(sub, exist_ok=True)
    for fname in ["alpha.txt", "beta.txt", ".hidden"]:
        open(os.path.join(sub, fname), "w").write("x")
    r1 = run_cmd([bin_path, "-1", sub])
    r2 = run_cmd([bin_path, "-a", "-1", sub])
    r3 = run_cmd([bin_path, "-l", sub])
    # Normalize total block line if needed, and verify exit code on missing path
    r4 = run_cmd([bin_path, os.path.join(sub, "does_not_exist")])
    # Normalize argv[0] in stderr for missing path
    r4_norm = (r4[0], r4[1], r4[2].split(":", 1)[-1] if ":" in r4[2] else r4[2])
    return [r1, r2, r3, r4_norm]


def test_cp(bin_path, workdir):
    src = os.path.join(workdir, "cp_src.txt")
    dst = os.path.join(workdir, "cp_dst.txt")
    if os.path.exists(dst):
        os.remove(dst)
    payload = "metamorphic cp test payload\n" * 50
    open(src, "w").write(payload)
    r1 = run_cmd([bin_path, src, dst])
    copied = open(dst, "r").read() if os.path.exists(dst) else None
    os.remove(dst)

    # Recursive directory copy
    dsrc = os.path.join(workdir, "cp_dir_src")
    ddst = os.path.join(workdir, "cp_dir_dst")
    shutil.rmtree(dsrc, ignore_errors=True)
    shutil.rmtree(ddst, ignore_errors=True)
    os.makedirs(os.path.join(dsrc, "nested"), exist_ok=True)
    open(os.path.join(dsrc, "nested", "f.txt"), "w").write("nested_ok")
    r2 = run_cmd([bin_path, "-R", dsrc, ddst])
    nested_ok = os.path.exists(os.path.join(ddst, "nested", "f.txt"))
    shutil.rmtree(dsrc, ignore_errors=True)
    shutil.rmtree(ddst, ignore_errors=True)
    return [r1, copied, r2, nested_ok]


def test_mv(bin_path, workdir):
    src = os.path.join(workdir, "mv_src.txt")
    dst = os.path.join(workdir, "mv_dst.txt")
    if os.path.exists(dst):
        os.remove(dst)
    open(src, "w").write("move_me_123")
    r1 = run_cmd([bin_path, src, dst])
    src_gone = not os.path.exists(src)
    dst_content = open(dst, "r").read() if os.path.exists(dst) else None
    if os.path.exists(dst):
        os.remove(dst)
    return [r1, src_gone, dst_content]


def test_wc(bin_path, workdir):
    f = os.path.join(workdir, "wc.txt")
    open(f, "w").write("one two three\nfour five\nsix\n")
    r1 = run_cmd([bin_path, "-l", "-w", "-c", f])
    r2 = run_cmd([bin_path], stdin_data="a b c\nd e\n")
    return [r1, r2]


def test_sort(bin_path, workdir):
    data = "10\n2\n30\n1\n20\n"
    r1 = run_cmd([bin_path, "-n"], stdin_data=data)
    r2 = run_cmd([bin_path, "-n", "-r"], stdin_data=data)
    return [r1, r2]


SYSTEM_TESTS = [
    ("/bin/echo", test_echo),
    ("/bin/cat", test_cat),
    ("/bin/ls", test_ls),
    ("/bin/cp", test_cp),
    ("/bin/mv", test_mv),
    ("/usr/bin/wc", test_wc),
    ("/usr/bin/sort", test_sort),
]


def main():
    if not os.path.exists(METAMORPH):
        print(f"[-] {METAMORPH} not found.")
        return 1

    total = 0
    passed = 0
    failures = []

    with tempfile.TemporaryDirectory() as tmpdir:
        for sys_bin, test_fn in SYSTEM_TESTS:
            name = os.path.basename(sys_bin)
            if not os.path.exists(sys_bin):
                print(f"[SKIP] {sys_bin} not found")
                continue

            for seed in [42, 1337]:
                total += 1
                label = f"{name} (seed={seed})"
                try:
                    orig, mut1, mut2 = mutate_system_bin(sys_bin, tmpdir, name, seed)
                except Exception as e:
                    failures.append((label, str(e)))
                    print(f"[FAIL] {label}: {e}")
                    continue

                try:
                    res_orig = test_fn(orig, tmpdir)
                    res_mut1 = test_fn(mut1, tmpdir)
                    res_mut2 = test_fn(mut2, tmpdir)
                except Exception as e:
                    failures.append((label, f"Execution error: {e}"))
                    print(f"[FAIL] {label}: {e}")
                    continue

                if res_mut1 != res_orig:
                    failures.append((label, f"Gen-1 divergence:\n    orig={res_orig}\n    mut1={res_mut1}"))
                    print(f"[FAIL] {label}: Gen-1 divergence")
                    continue

                if res_mut2 != res_orig:
                    failures.append((label, f"Gen-2 divergence:\n    orig={res_orig}\n    mut2={res_mut2}"))
                    print(f"[FAIL] {label}: Gen-2 divergence")
                    continue

                print(f"[PASS] {label} (Gen-1 & Gen-2)")
                passed += 1

    print(f"\n=== System Pipeline Summary: {passed}/{total} passed ===")
    if failures:
        for lbl, msg in failures:
            print(f"  - {lbl}: {msg}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
