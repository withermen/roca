#!/usr/bin/env python3
"""
Roca v0.2.0 Deep Audit Regression Test Suite (Waves 1 - 7)
Covers all security, correctness, ABI, x86-64/Win64/ARM64 codegen, stdlib, kernel, and LSP fixes.
"""
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STAGE3 = os.path.join(ROOT, "build", "roca_v02_stage3")

passed = 0
failed = 0


def run_cmd(cmd, cwd=ROOT, timeout=15):
    return subprocess.run(
        cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout
    )


def compile_obj(src, extra_args=None, target="linux-x64", opt="-O2", legacy=False, td=None):
    own_td = td is None
    if own_td:
        td = tempfile.mkdtemp(prefix="roca_audit_")
    src_path = os.path.join(td, "test.rca")
    obj_path = os.path.join(td, "test.o")
    with open(src_path, "w") as f:
        f.write(src)
    cmd = [STAGE3, "build", src_path, "--target", target, opt, "-o", obj_path]
    if legacy:
        cmd.append("--legacy-unsafe")
    if extra_args:
        cmd.extend(extra_args)
    r = run_cmd(cmd)
    return r, obj_path, td, own_td


def compile_and_run(src, extra_args=None, opt="-O2", legacy=False, link_libs=None):
    r, obj_path, td, own_td = compile_obj(src, extra_args=extra_args, opt=opt, legacy=legacy)
    try:
        if r.returncode != 0:
            return None, f"compile failed ({r.returncode}): {r.stdout}"
        exe_path = os.path.join(td, "test_exe")
        link_cmd = ["gcc", "-no-pie", obj_path, "-o", exe_path]
        if link_libs:
            link_cmd.extend(link_libs)
        lr = run_cmd(link_cmd)
        if lr.returncode != 0:
            return None, f"link failed ({lr.returncode}): {lr.stdout}"
        rr = run_cmd([exe_path])
        return rr, ""
    finally:
        if own_td:
            shutil.rmtree(td, ignore_errors=True)


def check(name, cond, detail=""):
    global passed, failed
    if cond:
        print(f"  [PASS] {name}")
        passed += 1
    else:
        print(f"  [FAIL] {name}" + (f" :: {detail}" if detail else ""))
        failed += 1


def expect_reject(name, src, code_substr="", extra_args=None, target="linux-x64"):
    r, _, td, own_td = compile_obj(src, extra_args=extra_args, target=target)
    try:
        ok = (r.returncode != 0) and (code_substr in r.stdout if code_substr else True)
        check(name, ok, f"rc={r.returncode}, out={r.stdout.strip()!r}")
    finally:
        if own_td:
            shutil.rmtree(td, ignore_errors=True)


def expect_exit(name, src, expected_rc, opt="-O2", legacy=False, link_libs=None, extra_args=None):
    rr, info = compile_and_run(src, extra_args=extra_args, opt=opt, legacy=legacy, link_libs=link_libs)
    if rr is None:
        check(name, False, info)
        return
    check(name, rr.returncode == expected_rc, f"got rc={rr.returncode}, expected={expected_rc}, out={rr.stdout!r}")


def expect_sigill(name, src, opt="-O2"):
    rr, info = compile_and_run(src, opt=opt)
    if rr is None:
        check(name, False, info)
        return
    sig_ok = (rr.returncode == -signal.SIGILL) or (rr.returncode == 132) or (rr.returncode == -signal.SIGTRAP)
    check(name, sig_ok, f"expected SIGILL, got rc={rr.returncode}, out={rr.stdout!r}")


# ============================================================================
# WAVE 1: Frontend, Lexer, Parser, Pkg, Driver
# ============================================================================
print("=== Wave 1: Frontend, Lexer, Parser, Pkg & Driver ===")

expect_exit(
    "Float literal 1e2000000000 does not hang & saturates to Inf; 0.3 has exact IEEE 754 bits",
    """
fn main() -> i64 {
    let huge: f64 = 1e2000000000
    let tiny: f64 = 1e-2000000000
    let d: f64 = 0.3
    mut bits: u64 = 0
    unsafe {
        bits = *(((&d) as u64) as *u64)
    }
    // IEEE 754 exact f64(0.3) = 0x3FD3333333333333
    if bits != 0x3FD3333333333333 { return 1 }
    if not (huge > 1e300) { return 2 }
    if tiny != 0.0 { return 3 }
    return 0
}
""",
    0,
)

expect_reject("Reject invalid hex suffix 0x123g", "fn main() -> i64 { return 0x123g }\n")
expect_reject("Reject hex u64 overflow 0x10000000000000000", "fn main() -> i64 { let x: u64 = 0x10000000000000000; return 0 }\n")
expect_reject("Reject decimal u64 overflow", "fn main() -> i64 { let x: u64 = 99999999999999999999999; return 0 }\n")

expect_exit(
    "Cast precedence (x as i64 != 0) & comma-separated match arms & unsafe extern C",
    """
unsafe extern "C" fn abs(x: i32) -> i32

fn classify(v: i64) -> i64 {
    let mut out: i64 = 0
    match v {
        1 => { out = 10 },
        2 => { out = 20 },
        _ => { out = 30 },
    }
    return out
}

fn main() -> i64 {
    let b: bool = (7 as i64 != 0)
    if not b { return 1 }
    if classify(1) != 10 or classify(2) != 20 or classify(9) != 30 { return 2 }
    mut a: i32 = 0
    unsafe { a = abs(-42 as i32) }
    if a != 42 { return 3 }
    return 0
}
""",
    0,
)

# roca.pkg inline comment + parent directory discovery + --no-safety lock
td_pkg = tempfile.mkdtemp(prefix="roca_pkg_audit_")
try:
    sub = os.path.join(td_pkg, "src")
    os.makedirs(sub)
    with open(os.path.join(td_pkg, "roca.pkg"), "w") as f:
        f.write('[package]\nname = "demo"\n[security]\nallow_unsafe = false # inline comment\n')
    app_path = os.path.join(sub, "app.rca")
    with open(app_path, "w") as f:
        f.write("fn main() -> i64 {\n    unsafe { let p = 0 as *u8 }\n    return 0\n}\n")
    r_parent = run_cmd([STAGE3, "check", app_path])
    check(
        "roca.pkg parent dir discovery + inline comment enforces allow_unsafe = false",
        r_parent.returncode != 0 and "R0100" in r_parent.stdout,
        r_parent.stdout.strip(),
    )
    r_nosaf = run_cmd([STAGE3, "build", app_path, "--no-safety", "-o", os.path.join(td_pkg, "a.o")])
    check(
        "roca.pkg allow_unsafe = false blocks --no-safety bypass",
        r_nosaf.returncode != 0,
        r_nosaf.stdout.strip(),
    )
finally:
    shutil.rmtree(td_pkg, ignore_errors=True)

expect_reject("Reject import path traversal (import .tmp.evil)", "import .tmp.evil\nfn main() -> i64 { return 0 }\n")

r_bad_tgt = run_cmd([STAGE3, "build", "std/core/result.rca", "--target", "riscv64-unknown", "-o", "/tmp/roca_bad_tgt.o"])
check("Reject unsupported --target riscv64-unknown", r_bad_tgt.returncode != 0, r_bad_tgt.stdout.strip())

r_bad_flag = run_cmd([STAGE3, "check", "std/core/result.rca", "--totally-unknown-flag"])
check("Reject unknown CLI flag", r_bad_flag.returncode != 0, r_bad_flag.stdout.strip())

# ============================================================================
# WAVE 2: Sema & Type System
# ============================================================================
print("=== Wave 2: Sema & Type System ===")

expect_reject(
    "Reject mutating field of immutable let struct (R0211)",
    "struct S { a: i64 }\nfn main() -> i64 { let s = S { a: 1 }; s.a = 2; return s.a }\n",
    "R0211",
)
expect_reject(
    "Reject mutating element of immutable let array (R0211)",
    "fn main() -> i64 { let a: [2]i64 = [1, 2]; a[0] = 9; return a[0] }\n",
    "R0211",
)
expect_reject(
    "Reject passing &immutable_let to &mut parameter (R0213)",
    "fn inc(p: &mut i64) { *p = *p + 1 }\nfn main() -> i64 { let x: i64 = 1; inc(&x); return x }\n",
    "R0213",
)
expect_reject(
    "Reject raw *T coerced to &T (R0213)",
    "fn take_ref(r: &i64) -> i64 { return *r }\nfn main() -> i64 { let p: *i64 = null; return take_ref(p) }\n",
    "R0213",
)
expect_reject(
    "Reject cast to &T (R0213)",
    "fn main() -> i64 { let r = 4096 as &i64; return *r }\n",
    "R0213",
)
expect_reject(
    "Reject stripping secret via as cast (R0204)",
    "fn main() -> i64 { let k: secret i64 = 42; let x = k as i64; return x }\n",
    "R0204",
)
expect_reject(
    "Reject cyclic by-value struct definition",
    "struct A { b: B }\nstruct B { a: A }\nfn main() -> i64 { return 0 }\n",
)
expect_reject(
    "Secret propagates through struct fields (branching on secret field rejected with R0130)",
    """
struct KeyBox { k: secret i64, tag: i64 }
fn check_key(b: KeyBox) -> i64 {
    if b.k == 0 { return 1 }
    return 0
}
fn main() -> i64 { return 0 }
""",
    "R0130",
)
expect_exit(
    "Forward-referenced struct layout computes exact field offsets",
    """
struct Outer {
    inner: Inner
    tail: i64
}
struct Inner {
    a: i64
    b: i64
}
fn main() -> i64 {
    let o = Outer { inner: Inner { a: 10, b: 20 }, tail: 30 }
    if o.inner.a != 10 or o.inner.b != 20 or o.tail != 30 { return 1 }
    return 0
}
""",
    0,
)

# ============================================================================
# WAVE 3: Safety & Proof Engine
# ============================================================================
print("=== Wave 3: Safety & Proof Engine ===")

expect_reject(
    "Require unsafe for atomic_load_u64 (R0116)",
    "fn f(p: *u64) -> u64 { return atomic_load_u64(p) }\nfn main() -> i64 { return 0 }\n",
    "R0116",
)
expect_reject(
    "Require unsafe for read_cr0 (R0116)",
    "fn main() -> i64 { let v = read_cr0(); return v as i64 }\n",
    "R0116",
)
expect_reject(
    "Reject indirect call through unsafe fn pointer in safe code (R0113)",
    """
unsafe fn danger(x: i64) -> i64 { return x }
fn main() -> i64 {
    let fp = danger
    return fp(1)
}
""",
    "R0113",
)
expect_reject(
    "Detect double-free when defer free(p) and explicit free(p) both run (R0102)",
    """
unsafe extern "C" fn malloc(n: u64) -> *u8
unsafe extern "C" fn free(p: *u8)
fn main() -> i64 {
    unsafe {
        let p = malloc(16)
        defer free(p)
        free(p)
    }
    return 0
}
""",
    "R0102",
)
expect_reject(
    "Reject returning &param (stack parameter address escape, R0106)",
    "fn bad(x: i64) -> &i64 { return &x }\nfn main() -> i64 { return 0 }\n",
    "R0106",
)
expect_reject(
    "Reject @linear overwrite without consuming (R0105)",
    """
@linear
struct Token { id: i64 }
unsafe extern "C" fn drop_tok(t: Token)
fn main() -> i64 {
    mut t = Token { id: 1 }
    t = Token { id: 2 }
    unsafe { drop_tok(t) }
    return 0
}
""",
    "R0105",
)
expect_reject(
    "Reject passing unproven i64 to nonzero i64 != 0 parameter (R0122)",
    """
fn div_safe(a: i64, d: i64 != 0) -> i64 { return a / d }
fn f(x: i64) -> i64 { return div_safe(10, x) }
fn main() -> i64 { return f(2) }
""",
    "R0122",
)
expect_sigill(
    "Loop-modified index is NOT falsely bounds_proven (must trap at runtime on OOB)",
    """
fn main() -> i64 {
    let a: [4]i64 = [10, 20, 30, 40]
    mut idx: i64 = 0
    mut s: i64 = 0
    mut k: i64 = 0
    while k < 6 {
        s = s +% a[idx]
        idx = idx +% 1
        k = k +% 1
    }
    return s
}
""",
)

# ============================================================================
# WAVE 4: IR Lowering & Optimizer
# ============================================================================
print("=== Wave 4: IR Lowering & Optimizer ===")

expect_exit(
    "3-byte @packed struct copy preserves adjacent canary & by-value big struct non-aliasing",
    """
@packed
struct Small3 { a: u8, b: u8, c: u8 }

struct Big { x: i64, y: i64, z: i64 }

fn make_big(v: i64) -> Big {
    return Big { x: v, y: v + 1, z: v + 2 }
}

fn mutate_copy(b: Big) -> i64 {
    mut local_b = b
    local_b.x = 999
    return local_b.x + local_b.y + local_b.z
}

fn main() -> i64 {
    let mut canary_hi: u64 = 0xDEADBEEFCAFEBABE
    let src = Small3 { a: 1 as u8, b: 2 as u8, c: 3 as u8 }
    let mut dst = Small3 { a: 0 as u8, b: 0 as u8, c: 0 as u8 }
    let mut canary_lo: u64 = 0x1122334455667788
    dst = src
    if canary_hi != 0xDEADBEEFCAFEBABE or canary_lo != 0x1122334455667788 { return 1 }
    if dst.a != (1 as u8) or dst.b != (2 as u8) or dst.c != (3 as u8) { return 2 }

    // Rvalue field projection on large struct
    if make_big(10).z != 12 { return 3 }

    // By-value aggregate parameter non-aliasing
    let orig = make_big(5)
    let m = mutate_copy(orig)
    if m != (999 + 6 + 7) { return 4 }
    if orig.x != 5 { return 5 }

    return 0
}
""",
    0,
)

expect_exit(
    "Function pointer & global fn-ptr indirect call, narrow u8 wrapping, inclusive MAX loop, block shadow",
    """
fn add1(x: i64) -> i64 { return x + 1 }
static mut g_fp: fn(i64) -> i64

fn main() -> i64 {
    let fp: fn(i64) -> i64 = add1
    if fp(41) != 42 { return 1 }
    unsafe {
        g_fp = add1
        if g_fp(99) != 100 { return 2 }
    }
    let w: u8 = (250 as u8) +% (20 as u8)
    if w != (14 as u8) { return 3 }

    // Inclusive for loop ending at u8::MAX (255) must terminate cleanly
    mut cnt: i64 = 0
    for i in (253 as u8)..=(255 as u8) {
        cnt += 1
    }
    if cnt != 3 { return 4 }

    // Block shadowing restores outer variable
    let v: i64 = 7
    {
        let v: i64 = 99
        if v != 99 { return 5 }
    }
    if v != 7 { return 6 }
    return 0
}
""",
    0,
)

expect_sigill(
    "INT64_MIN / -1 traps at runtime",
    """
fn div_it(a: i64, b: i64) -> i64 { return a / b }
fn main() -> i64 {
    let mn: i64 = (-9223372036854775807) - 1
    return div_it(mn, -1)
}
""",
)

expect_sigill(
    "@requires runtime trap triggers when precondition violated",
    """
@requires(x > 0)
fn positive_only(x: i64) -> i64 { return x + 1 }
fn main() -> i64 {
    mut z: i64 = -5
    return positive_only(z)
}
""",
)

expect_exit(
    "FP (x - x) with NaN is NOT folded to 0.0 under -O2",
    """
fn make_nan(z: f64) -> f64 { return z / z }
fn main() -> i64 {
    let n = make_nan(0.0)
    let diff = n - n
    // diff must still be NaN (diff != diff is true)
    if diff == diff { return 1 }
    if not (diff != diff) { return 2 }
    return 0
}
""",
    0,
    opt="-O2",
)

# ============================================================================
# WAVE 5: x86-64 Desktop Backend (SysV AMD64 & Win64)
# ============================================================================
print("=== Wave 5: x86-64 Desktop Backend (SysV & Win64) ===")

expect_exit(
    "SysV AMD64 C libm (sqrt/sin) FP ABI + NaN comparisons + FP neg + u64<->f64 + float->bool",
    """
unsafe extern "C" fn sqrt(x: f64) -> f64
unsafe extern "C" fn sin(x: f64) -> f64

fn div_f(a: f64, b: f64) -> f64 { return a / b }

fn main() -> i64 {
    mut r: f64 = 0.0
    mut s: f64 = 1.0
    unsafe {
        r = sqrt(9.0)
        s = sin(0.0)
    }
    if r != 3.0 { return 1 }
    if s != 0.0 { return 2 }

    // IEEE 754 NaN comparisons
    let nan = div_f(0.0, 0.0)
    if nan == nan { return 3 }
    if not (nan != nan) { return 4 }
    if nan < 1.0 { return 5 }
    if nan <= 1.0 { return 6 }
    if nan > 1.0 { return 7 }
    if nan >= 1.0 { return 8 }

    // FP negation
    let neg = -3.5
    if neg != (0.0 - 3.5) { return 9 }

    // Large u64 <-> f64 roundtrip above INT64_MAX
    let big_u: u64 = 12000000000000000000
    let big_f: f64 = big_u as f64
    let back_u: u64 = big_f as u64
    if back_u < 11999999999999000000 or back_u > 12000000000001000000 { return 10 }

    // float -> bool (0.5 -> true, 0.0 -> false)
    let b1: bool = 0.5 as bool
    let b0: bool = 0.0 as bool
    if (not b1) or b0 { return 11 }
    return 0
}
""",
    0,
    link_libs=["-lm"],
)

# Multi-object linking with string literals & local static mut (STB_LOCAL verification)
td_multi = tempfile.mkdtemp(prefix="roca_multi_")
try:
    a_src = """
pub fn helper_a() -> i64 {
    unsafe {
        static mut cnt: i64 = 10
        let s = "from_a"
        cnt += 1
        return cnt
    }
}
"""
    b_src = """
unsafe extern "C" fn helper_a() -> i64
fn main() -> i64 {
    mut a: i64 = 0
    mut c: i64 = 0
    let s = "from_b"
    unsafe {
        static mut cnt: i64 = 20
        a = helper_a()
        cnt += 1
        c = cnt
    }
    if a != 11 { return 1 }
    if c != 21 { return 2 }
    return 0
}
"""
    pa, oa = os.path.join(td_multi, "a.rca"), os.path.join(td_multi, "a.o")
    pb, ob = os.path.join(td_multi, "b.rca"), os.path.join(td_multi, "b.o")
    open(pa, "w").write(a_src)
    open(pb, "w").write(b_src)
    ra = run_cmd([STAGE3, "build", pa, "--target", "linux-x64", "-O2", "-o", oa])
    rb = run_cmd([STAGE3, "build", pb, "--target", "linux-x64", "-O2", "-o", ob])
    exe = os.path.join(td_multi, "multi_exe")
    rl = run_cmd(["gcc", "-no-pie", oa, ob, "-o", exe]) if (ra.returncode == 0 and rb.returncode == 0) else None
    rr = run_cmd([exe]) if (rl and rl.returncode == 0) else None
    check(
        "Multi-object link succeeds with colliding string literals & local static mut (STB_LOCAL)",
        rr is not None and rr.returncode == 0,
        f"ra={ra.returncode}, rb={rb.returncode}, rl={rl.stdout if rl else ''}, rr={rr.returncode if rr else ''}",
    )
finally:
    shutil.rmtree(td_multi, ignore_errors=True)

# x86-64 ELF64: .note.gnu.property CET IBT + @align(4096) sh_addralign
r_x64, obj_x64, td_x64, _ = compile_obj(
    '@align(4096)\nstatic mut page: [64]u8\nfn main() -> i64 { return 0 }\n', target="linux-x64"
)
try:
    re_out = run_cmd(["readelf", "-W", "-S", "-n", obj_x64]).stdout
    check("x86-64 ELF64 emits .note.gnu.property (Intel CET IBT)", "x86 feature: IBT" in re_out, re_out)
    check("x86-64 ELF64 honors @align(4096) in .bss sh_addralign", "4096" in re_out, re_out)
finally:
    shutil.rmtree(td_x64, ignore_errors=True)

expect_reject(
    "x86-64 rejects unknown inline asm mnemonic instead of silently dropping it",
    'fn main() -> i64 { unsafe { asm { "not_a_real_insn_xyz" } }; return 0 }\n',
    target="linux-x64",
)

# Win64 COFF: verify IMAGE_SYM_CLASS_STATIC (3) for string literals and valid COFF header
r_w64, obj_w64, td_w64, _ = compile_obj(
    'fn main() -> i64 { let s = "win64_str"; return 0 }\n', target="win-x64"
)
try:
    raw = open(obj_w64, "rb").read() if r_w64.returncode == 0 else b""
    mach, nsec, _, sym_off, nsyms, _, _ = struct.unpack_from("<HHIIIHH", raw, 0) if len(raw) >= 20 else (0, 0, 0, 0, 0, 0, 0)
    has_static_str = False
    for si in range(nsyms):
        ent = raw[sym_off + si * 18 : sym_off + (si + 1) * 18]
        nm = ent[:8].rstrip(b"\x00")
        sclass = ent[16]
        if nm.startswith(b"__s") and sclass == 3:
            has_static_str = True
    check("Win64 PE/COFF emits IMAGE_SYM_CLASS_STATIC (3) for string symbols", mach == 0x8664 and has_static_str, f"mach={hex(mach)}, nsyms={nsyms}")
finally:
    shutil.rmtree(td_w64, ignore_errors=True)

# ============================================================================
# WAVE 6: ARM64 (AArch64) Backend
# ============================================================================
print("=== Wave 6: ARM64 (AArch64) Backend ===")

arm64_src = """
@align(4096)
static mut a64_page: [64]u8

fn sum10(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {
    return a +% b +% c +% d +% e +% f +% g +% h +% i +% j
}

fn fp_calc(x: f64, y: f64, z: f32) -> f64 {
    let s = x + y
    let t = (z as f64) * 2.0
    if s < t { return -s }
    return s / t
}

fn barriers() {
    unsafe {
        asm { "dmb ish; dmb ishst; dmb ishld; dsb ish; isb sy; msr daifset, #2; msr daifclr, #2" }
    }
}

fn sat_i8(a: i8, b: i8) -> i8 {
    return a +| b
}

fn main() -> i64 {
    let msg = "arm64_local"
    let r = sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
    let f = fp_calc(1.5, 2.5, 0.5 as f32)
    barriers()
    let c = sat_i8(100 as i8, 100 as i8)
    return r +% (f as i64) +% (c as i64)
}
"""
r_a64, obj_a64, td_a64, _ = compile_obj(arm64_src, target="linux-arm64")
try:
    check("ARM64 ELF64 builds FP + >8-arg + barriers + narrow sat cleanly", r_a64.returncode == 0, r_a64.stdout)
    if r_a64.returncode == 0:
        re_a64 = run_cmd(["readelf", "-W", "-S", "-s", "-r", "-n", obj_a64]).stdout
        check("ARM64 ELF64 emits .note.gnu.property (AArch64 BTI)", "AArch64 feature: BTI" in re_a64, re_a64)
        check("ARM64 ELF64 sets STB_LOCAL on string symbol __as0", "LOCAL" in re_a64 and "__as0" in re_a64, re_a64)
        check("ARM64 ELF64 honors @align(4096) in .bss", "4096" in re_a64, re_a64)
        # Inspect .text words directly for AArch64 FP & barrier opcodes
        raw = open(obj_a64, "rb").read()
        e_shoff = struct.unpack_from("<Q", raw, 40)[0]
        e_shentsize, e_shnum = struct.unpack_from("<HH", raw, 58)
        # Section 1 is .text
        sh_off, sh_size = struct.unpack_from("<QQ", raw, e_shoff + e_shentsize + 24)
        words = set(struct.unpack_from(f"<{sh_size // 4}I", raw, sh_off))
        # fadd d0, d0, d1 = 0x1E612800; fcmp d0, d1 = 0x1E612000; dmb ish = 0xD5033BBF; msr daifset,#2 = 0xD50342DF
        check("ARM64 emits real AArch64 FP instructions (fadd d0, fcmp d0, fneg d0)",
              (0x1E612800 in words) and (0x1E612000 in words) and (0x1E614000 in words))
        check("ARM64 emits real barrier & DAIF instructions (dmb ish, dsb ish, msr daifset/clr)",
              (0xD5033BBF in words) and (0xD5033B9F in words) and (0xD50342DF in words) and (0xD50342FF in words))
finally:
    shutil.rmtree(td_a64, ignore_errors=True)

expect_reject(
    "ARM64 rejects unknown inline asm mnemonic",
    'fn main() -> i64 { unsafe { asm { "bogus_arm64_insn" } }; return 0 }\n',
    target="linux-arm64",
)

# ============================================================================
# WAVE 7: Stdlib, Kernel Paging & LSP
# ============================================================================
print("=== Wave 7: Stdlib, Kernel Paging & LSP ===")

std_files = sorted(f for f in os.listdir(os.path.join(ROOT, "std", "core")) if f.endswith(".rca"))
all_std_ok = True
bad_std = []
for sf in std_files:
    rs = run_cmd([STAGE3, "check", os.path.join("std", "core", sf)])
    if rs.returncode != 0:
        all_std_ok = False
        bad_std.append(f"{sf}: {rs.stdout.strip()}")
check(f"All {len(std_files)} std/core/*.rca modules pass strict v0.2 check without --legacy-unsafe", all_std_ok, "; ".join(bad_std))

expect_exit(
    "std.core.str (i64_to_dec) & std.core.fmt (fmt_i64) handle INT64_MIN without trapping + bits_extract width=63",
    """
import std.core.str
import std.core.fmt
import std.core.bits

fn main() -> i64 {
    let mn: i64 = (-9223372036854775807) - 1
    mut buf1: [32]u8 = [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]
    let n1 = i64_to_dec(mn, &buf1[0])
    if n1 != 20 { return 1 }
    if str_cmp(&buf1[0], "-9223372036854775808") != 0 { return 2 }

    mut buf2: [32]u8 = [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]
    mut fb: FmtBuf
    fmt_init(&fb, &buf2[0], 32)
    fmt_i64(&fb, mn)
    if str_cmp(&buf2[0], "-9223372036854775808") != 0 { return 3 }

    // bits_extract width=63 must not overflow signed 1 << 63
    let ex = bits_extract(0xFFFFFFFFFFFFFFFF, 0, 63)
    if ex != 0x7FFFFFFFFFFFFFFF { return 4 }

    // align_up near UINT64_MAX wraps cleanly instead of trapping
    let au = align_up(0xFFFFFFFFFFFFFFF8, 16)
    if au != 0 { return 5 }
    return 0
}
""",
    0,
)

with open(os.path.join(ROOT, "examples", "arctian_kernel", "paging.rca")) as f:
    paging_src = f.read()
check("examples/arctian_kernel/paging.rca preserves NX bit (0x8000000000000FFF)", "0x8000000000000FFF" in paging_src)

r_lsp = run_cmd([sys.executable, "-m", "py_compile", "editors/lsp/roca_lsp.py"])
check("editors/lsp/roca_lsp.py compiles cleanly", r_lsp.returncode == 0, r_lsp.stdout)

print(f"\n=== AUDIT FIXES SUMMARY: {passed} passed, {failed} failed ===")
sys.exit(0 if failed == 0 else 1)
