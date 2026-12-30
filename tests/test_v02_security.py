#!/usr/bin/env python3
"""Roca v0.2.0 Red-Team Security, Type Safety, Runtime Trap, and Hardening Test Suite.

Runs exclusively against the pure-Roca Stage-3 self-hosted compiler (build/roca_v02_stage3).
"""
import os
import re
import signal
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ROCA = os.path.join(ROOT, "build", "roca_v02_stage3")

passed = 0
failed = 0


def run_cmd(cmd, cwd=None):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=15)


def record(ok: bool, name: str, detail: str = ""):
    global passed, failed
    if ok:
        passed += 1
        print(f"  [PASS] {name}")
    else:
        failed += 1
        print(f"  [FAIL] {name} :: {detail}")


def check_reject(name: str, code: str, expected_substr: str, extra_args=None):
    extra_args = extra_args or []
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "test.rca")
        with open(src, "w", encoding="utf-8") as f:
            f.write(code)
        res = run_cmd([ROCA, "check", src] + extra_args)
        out = (res.stdout + "\n" + res.stderr).strip()
        ok = (res.returncode != 0) and (expected_substr in out)
        record(ok, name, f"rc={res.returncode}, expected={expected_substr!r}, got={out!r}")


def build_and_run(name: str, code: str, opt="-O2", extra_args=None, expect_sigill=False, expect_rc=None, inspect_fn=None):
    extra_args = extra_args or []
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "prog.rca")
        obj = os.path.join(td, "prog.o")
        exe = os.path.join(td, "prog")
        with open(src, "w", encoding="utf-8") as f:
            f.write(code)
        bres = run_cmd([ROCA, "build", src, "--target", "linux-x64", opt, "-o", obj] + extra_args)
        if bres.returncode != 0:
            record(False, name, f"compile failed: {bres.stdout} {bres.stderr}")
            return
        lres = run_cmd(["gcc", "-no-pie", obj, "-o", exe])
        if lres.returncode != 0:
            record(False, name, f"link failed: {lres.stderr}")
            return
        if "missing .note.GNU-stack" in lres.stderr:
            record(False, name, f"linker warned about missing .note.GNU-stack: {lres.stderr}")
            return
        if inspect_fn is not None:
            err = inspect_fn(obj)
            if err:
                record(False, name, err)
                return
        rres = run_cmd([exe])
        if expect_sigill:
            ok = (rres.returncode == -signal.SIGILL) or (rres.returncode == 128 + signal.SIGILL)
            record(ok, name, f"expected SIGILL (-4/132), got rc={rres.returncode}")
        elif expect_rc is not None:
            record(rres.returncode == expect_rc, name, f"expected rc={expect_rc}, got rc={rres.returncode}")
        else:
            record(True, name)


def main():
    if not os.path.exists(ROCA):
        print(f"ERROR: {ROCA} not found. Run 3-stage bootstrap first.")
        sys.exit(2)

    print("=== 1. Compile-Time Safety, Safe/Unsafe Boundary, and Type Rejections ===")
    check_reject("Safe boundary: raw *T deref", "fn f(p: *i64) -> i64 { return *p }\n", "R0110")
    check_reject("Safe boundary: raw *T index", "fn f(p: *i64) -> i64 { return p[0] }\n", "R0110")
    check_reject(
        "Safe boundary: raw *T field",
        "struct S { x: i64 }\nfn f(p: *S) -> i64 { return p.x }\n",
        "R0110",
    )
    check_reject("Safe boundary: int as *T", "fn f(a: u64) -> *u8 { return a as *u8 }\n", "R0111")
    check_reject("Safe boundary: inline asm", 'fn f() { asm { "nop" } }\n', "R0112")
    check_reject(
        "Safe boundary: extern C call",
        'extern "C" fn puts(s: *u8) -> i32\nfn f() { puts("hi") }\n',
        "R0113",
    )
    check_reject(
        "Safe boundary: unsafe fn call",
        "unsafe fn danger() -> i64 { return 1 }\nfn f() -> i64 { return danger() }\n",
        "R0113",
    )
    check_reject(
        "Safe boundary: union field access",
        "union U { a: i64, b: u64 }\nfn f(u: U) -> i64 { return u.a }\n",
        "R0114",
    )
    check_reject(
        "Safe boundary: global mut write",
        "mut g: i64 = 0\nfn f() { g = 1 }\n",
        "R0115",
    )
    check_reject(
        "Policy: --forbid-unsafe blocks unsafe block",
        "fn f() -> i64 { unsafe { return 1 } }\n",
        "R0100",
        extra_args=["--forbid-unsafe"],
    )
    check_reject(
        "Memory: alias UAF (let q = p; free(p); *q)",
        'extern "C" fn malloc(n: u64) -> *i64\nextern "C" fn free(p: *i64)\n'
        "fn f() -> i64 {\n  unsafe {\n    let p = malloc(8)\n    let q = p\n    free(p)\n    return *q\n  }\n}\n",
        "R0101",
    )
    check_reject(
        "Memory: branch-merge UAF (if c { free(p) }; *p)",
        'extern "C" fn malloc(n: u64) -> *i64\nextern "C" fn free(p: *i64)\n'
        "fn f(c: bool) -> i64 {\n  unsafe {\n    let p = malloc(8)\n    if c { free(p) }\n    return *p\n  }\n}\n",
        "R0101",
    )
    check_reject(
        "Memory: loop double-free (while c { free(p) })",
        'extern "C" fn malloc(n: u64) -> *i64\nextern "C" fn free(p: *i64)\n'
        "fn f(c: bool) {\n  unsafe {\n    let p = malloc(8)\n    while c { free(p) }\n  }\n}\n",
        "R0102",
    )
    check_reject(
        "Memory: branch-merge uninit variable",
        "fn f(c: bool) -> i64 {\n  mut x: i64\n  if c { x = 1 }\n  return x\n}\n",
        "R0103",
    )
    check_reject(
        "Memory: uninitialized struct field read",
        "struct Pair { a: i64, b: i64 }\nfn f() -> i64 {\n  mut p: Pair\n  p.a = 1\n  return p.b\n}\n",
        "R0103",
    )
    check_reject(
        "Memory: indirect dangling &local return",
        "fn f() -> *i64 {\n  let x: i64 = 7\n  let p = &x\n  return p\n}\n",
        "R0106",
    )
    check_reject(
        "Linear type: unconsumed @linear resource leak",
        "@linear\nstruct Token { id: i64 }\nfn f() {\n  let t = Token { id: 1 }\n}\n",
        "R0105",
    )
    check_reject(
        "Non-null ref: null assigned to &i64",
        "fn f() {\n  let r: &i64 = null\n}\n",
        "R0203",
    )
    check_reject(
        "Immutability: assigning to immutable let",
        "fn f() {\n  let x: i64 = 1\n  x = 2\n}\n",
        "R0211",
    )
    check_reject(
        "Immutability: mutating through &T reference",
        "struct S { v: i64 }\nfn f(r: &S) {\n  r.v = 9\n}\n",
        "R0212",
    )
    check_reject(
        "Exhaustive match: missing enum variant",
        "enum Color { Red, Green, Blue }\nfn f(c: Color) -> i64 {\n  match c {\n    Color::Red => { return 1 }\n    Color::Green => { return 2 }\n  }\n  return 0\n}\n",
        "R0201",
    )
    check_reject(
        "Must-use: discarding @must_use return value",
        "@must_use\nfn check_op() -> i64 { return 0 }\nfn f() {\n  check_op()\n}\n",
        "R0202",
    )
    check_reject(
        "Refinement: range type violation (u64[0..7] = 9)",
        "fn f() -> u64 {\n  let idx: u64[0..7] = 9\n  return idx\n}\n",
        "R0125",
    )
    check_reject(
        "Refinement: passing 0 to nonzero parameter (i64 != 0)",
        "fn safe_div(a: i64, b: i64 != 0) -> i64 { return a / b }\nfn f() -> i64 { return safe_div(10, 0) }\n",
        "R0122",
    )
    check_reject(
        "Constant-time: secret branch forbidden",
        "fn f(s: secret u64) -> i64 {\n  if s == 1 { return 1 }\n  return 0\n}\n",
        "R0130",
    )
    check_reject(
        "Constant-time: secret array index forbidden",
        "fn f(s: secret u64) -> i64 {\n  let a: [4]i64 = [1, 2, 3, 4]\n  return a[s]\n}\n",
        "R0131",
    )
    check_reject(
        "Constant-time: secret division forbidden",
        "fn f(a: u64, s: secret u64) -> secret u64 {\n  return a / s\n}\n",
        "R0132",
    )
    check_reject(
        "Constant-time: implicit secret declassification forbidden",
        "fn f(s: secret u64) -> u64 {\n  let pub_v: u64 = s\n  return pub_v\n}\n",
        "R0204",
    )
    check_reject(
        "Strict-proof: unproven dynamic array index rejected",
        "fn f(k: i64) -> i64 {\n  let a: [4]i64 = [1, 2, 3, 4]\n  return a[k]\n}\n",
        "R0121",
        extra_args=["--strict-proof"],
    )
    check_reject(
        "Strict-proof: unproven dynamic division rejected",
        "fn f(a: i64, d: i64) -> i64 { return a / d }\n",
        "R0123",
        extra_args=["--strict-proof"],
    )

    print("\n=== 2. Runtime Execution, Zero-Cost Proofs, Traps, and Hardening ===")

    def assert_no_ud2_in_proven(obj):
        dis = run_cmd(["objdump", "-d", obj]).stdout
        sec = dis.split("<proven_sum>:")[1].split("\n\n")[0]
        if "endbr64" not in sec:
            return "missing endbr64 in proven_sum"
        if "%fs:0x28" not in sec:
            return "missing stack canary in proven_sum"
        # Canary epilogue has 1-2 ud2s; loop body before canary must have NO ud2
        body_before_canary = sec.split("xor    %fs:0x28")[0]
        if "\tud2" in body_before_canary:
            return "proven_sum unexpectedly emitted bounds/overflow ud2 in proven loop body"
        return ""

    build_and_run(
        "Zero-cost proven loop & range index (no ud2 in loop, canary + CET present)",
        "fn proven_sum(idx: u64[0..7]) -> i64 {\n"
        "  mut arr: [8]i64 = [0, 0, 0, 0, 0, 0, 0, 0]\n"
        "  for i in 0..8 {\n"
        "    arr[i] = i +% 10\n"
        "  }\n"
        "  return arr[idx]\n"
        "}\n"
        "fn main() -> i64 {\n"
        "  let idx: u64[0..7] = 5\n"
        "  return proven_sum(idx)\n"
        "}\n",
        expect_rc=15,
        inspect_fn=assert_no_ud2_in_proven,
    )

    build_and_run(
        "Runtime trap: dynamic out-of-bounds positive index -> SIGILL",
        "fn get(k: i64) -> i64 {\n"
        "  let a: [4]i64 = [10, 20, 30, 40]\n"
        "  return a[k]\n"
        "}\n"
        "fn main() -> i64 { return get(4) }\n",
        expect_sigill=True,
    )

    build_and_run(
        "Runtime trap: dynamic out-of-bounds negative index (-1) -> SIGILL",
        "fn get(k: i64) -> i64 {\n"
        "  let a: [4]i64 = [10, 20, 30, 40]\n"
        "  return a[k]\n"
        "}\n"
        "fn main() -> i64 { return get(-1) }\n",
        expect_sigill=True,
    )

    build_and_run(
        "Runtime trap: dynamic div-by-zero -> SIGILL",
        "fn div_dyn(a: i64, b: i64) -> i64 { return a / b }\n"
        "fn main() -> i64 { return div_dyn(42, 0) }\n",
        expect_sigill=True,
    )

    build_and_run(
        "Runtime trap: signed i64 overflow -> SIGILL",
        "fn add_ovf(a: i64, b: i64) -> i64 { return a + b }\n"
        "fn main() -> i64 {\n"
        "  let big: i64 = 9000000000000000000\n"
        "  return add_ovf(big, big)\n"
        "}\n",
        expect_sigill=True,
    )

    build_and_run(
        "Runtime trap: narrow u8 unsigned overflow (250 + 20) -> SIGILL",
        "fn add_u8(a: u8, b: u8) -> u8 { return a + b }\n"
        "fn main() -> i64 { return add_u8(250 as u8, 20 as u8) as i64 }\n",
        expect_sigill=True,
    )

    build_and_run(
        "Explicit wrapping arithmetic (+%, -%, *%) does not trap",
        "fn wrap_test(a: u64, b: u64) -> i64 {\n"
        "  let x = a +% b\n"
        "  let y = x -% 5\n"
        "  let z = (3 as u64) *% (4 as u64)\n"
        "  if x == 1 and z == 12 { return 42 }\n"
        "  return 1\n"
        "}\n"
        "fn main() -> i64 {\n"
        "  let maxu: u64 = 0xFFFFFFFFFFFFFFFF\n"
        "  return wrap_test(maxu, 2)\n"
        "}\n",
        expect_rc=42,
    )

    build_and_run(
        "Explicit saturating arithmetic (+|, -|, *|) clamps cleanly",
        "fn sat_test(a: u8, b: u8, c: u8) -> i64 {\n"
        "  let s1 = a +| b\n"
        "  let s2 = c -| b\n"
        "  if s1 == (255 as u8) and s2 == (0 as u8) { return 33 }\n"
        "  return 1\n"
        "}\n"
        "fn main() -> i64 { return sat_test(240 as u8, 50 as u8, 10 as u8) }\n",
        expect_rc=33,
    )

    build_and_run(
        "Tagged payload enum + exhaustive match destructuring",
        "enum Res { Ok(i64), Err(i64) }\n"
        "fn make_ok(v: i64) -> Res { return Res::Ok(v) }\n"
        "fn unwrap(r: Res) -> i64 {\n"
        "  match r {\n"
        "    Res::Ok(v) => { return v +% 10 }\n"
        "    Res::Err(e) => { return e }\n"
        "  }\n"
        "}\n"
        "fn main() -> i64 { return unwrap(make_ok(32)) }\n",
        expect_rc=42,
    )

    def assert_secret_zeroize(obj):
        dis = run_cmd(["objdump", "-d", obj]).stdout
        sec = dis.split("<use_key>:")[1].split("\n\n")[0]
        if "rep stos" not in sec:
            return "missing rep stosb automatic zeroization for secret local"
        return ""

    build_and_run(
        "Constant-time secret local automatic zeroization (rep stosb)",
        "fn use_key(a: u64) -> i64 {\n"
        "  let key: secret u64 = 0xDEADBEEF\n"
        "  let mixed: secret u64 = key ^ (a as secret u64)\n"
        "  return 7\n"
        "}\n"
        "fn main() -> i64 { return use_key(123) }\n",
        expect_rc=7,
        inspect_fn=assert_secret_zeroize,
    )

    # Differential -O0 vs -O2 execution (including negative signed modulo -3 % 2 == -1)
    diff_code = (
        "fn neg_mod(a: i64) -> i64 {\n"
        "  let r = a % 2\n"
        "  if r == -1 { return 29 }\n"
        "  return 1\n"
        "}\n"
        "fn main() -> i64 { return neg_mod(-3) }\n"
    )
    build_and_run("Differential semantics (-O0): negative modulo -3 % 2 == -1", diff_code, opt="-O0", expect_rc=29)
    build_and_run("Differential semantics (-O2): negative modulo -3 % 2 == -1", diff_code, opt="-O2", expect_rc=29)

    print("\n=== 3. Supply-Chain (roca.pkg + SHA-256), ARM64 Hardening, Stdlib, and LSP ===")

    # roca.pkg allow_unsafe = false & sha256 verification
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "mod.rca")
        pkg = os.path.join(td, "roca.pkg")
        with open(src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { unsafe { return 1 } }\n")
        with open(pkg, "w", encoding="utf-8") as f:
            f.write('name = "pure-mod"\nversion = "0.2.0"\nallow_unsafe = false\n')
        res = run_cmd([ROCA, "check", src])
        record(res.returncode != 0 and "R0100" in res.stdout, "roca.pkg policy: allow_unsafe = false blocks unsafe", res.stdout)

        # Valid safe file + valid sha256 passes; tampered file fails R0301
        with open(src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { return 0 }\n")
        h = run_cmd([ROCA, "hash", src]).stdout.strip()
        with open(pkg, "w", encoding="utf-8") as f:
            f.write(f'name = "pure-mod"\nversion = "0.2.0"\nallow_unsafe = false\nsha256 = "{h}"\n')
        ok_res = run_cmd([ROCA, "check", src])
        record(ok_res.returncode == 0, "roca.pkg integrity: valid sha256 passes", ok_res.stdout)

        with open(src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { return 99 }\n")
        tamper_res = run_cmd([ROCA, "check", src])
        record(tamper_res.returncode != 0 and "R0301" in tamper_res.stdout, "roca.pkg integrity: tampered source rejected (R0301)", tamper_res.stdout)

    # ARM64 ELF64 .note.GNU-stack + bti c (0xD503245F)
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "a64.rca")
        obj = os.path.join(td, "a64.o")
        with open(src, "w", encoding="utf-8") as f:
            f.write("fn main() -> i64 { return 42 }\n")
        res = run_cmd([ROCA, "build", src, "--target", "linux-arm64", "-O2", "-o", obj])
        sec_out = run_cmd(["readelf", "-S", obj]).stdout if res.returncode == 0 else ""
        raw_bytes = open(obj, "rb").read() if res.returncode == 0 else b""
        # bti c in little-endian: 5f 24 03 d5
        has_bti = b"\x5f\x24\x03\xd5" in raw_bytes
        has_nx = ".note.GNU-stack" in sec_out
        record(res.returncode == 0 and has_nx and has_bti, "ARM64 ELF64 hardening: .note.GNU-stack + bti c present", f"rc={res.returncode}, nx={has_nx}, bti={has_bti}")

    # Stdlib verification
    r_res = run_cmd([ROCA, "check", os.path.join(ROOT, "std", "core", "result.rca"), "--forbid-unsafe"])
    record(r_res.returncode == 0, "Stdlib: std/core/result.rca passes --forbid-unsafe", r_res.stdout)
    l_res = run_cmd([ROCA, "check", os.path.join(ROOT, "std", "core", "safe_lock.rca")])
    record(l_res.returncode == 0, "Stdlib: std/core/safe_lock.rca passes safety check", l_res.stdout)

    # LSP regex compatibility check
    sys.path.insert(0, os.path.join(ROOT, "editors", "lsp"))
    import roca_lsp
    sample_diag = "Guvenlik Hatasi [R0110] [2:12]: Ham pointer dereferansi"
    m = roca_lsp.DIAG_RE.match(sample_diag)
    record(m is not None and m.groups()[1] == "R0110" and m.groups()[2] == "2", "LSP: DIAG_RE parses v0.2 [Rxxxx] diagnostic format", str(m))

    print(f"\n=== SUMMARY: {passed} passed, {failed} failed ===")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
