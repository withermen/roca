#!/usr/bin/env python3
"""
Roca v0.2.0 Comprehensive Regression Test Suite (Bugs #1 - #15)
Validates all 15 compiler/backend/optimizer/sema/safety fixes using Stage-3 selfhost binary.
"""
import os
import re
import signal
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STAGE3 = os.path.join(ROOT, "build", "roca_v02_stage3")

passed = 0
failed = 0


def run_cmd(cmd, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def compile_obj(src, extra_args=None, target="linux-x64", opt="-O2", legacy=False):
    td = tempfile.mkdtemp(prefix="roca_bf_")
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
    return r, obj_path, td


def compile_and_run(src, extra_args=None, opt="-O2", legacy=False):
    r, obj_path, td = compile_obj(src, extra_args=extra_args, opt=opt, legacy=legacy)
    if r.returncode != 0:
        return None, f"compile failed ({r.returncode}): {r.stdout}"
    exe_path = os.path.join(td, "test_exe")
    lr = run_cmd(["gcc", "-no-pie", obj_path, "-o", exe_path])
    if lr.returncode != 0:
        return None, f"link failed ({lr.returncode}): {lr.stdout}"
    rr = run_cmd([exe_path])
    return rr, obj_path


def check(name, cond, detail=""):
    global passed, failed
    if cond:
        print(f"  [PASS] {name}")
        passed += 1
    else:
        print(f"  [FAIL] {name}" + (f" :: {detail}" if detail else ""))
        failed += 1


def expect_reject(name, src, code_substr, extra_args=None):
    r, _, _ = compile_obj(src, extra_args=extra_args)
    ok = (r.returncode != 0) and (code_substr in r.stdout)
    check(name, ok, f"rc={r.returncode}, out={r.stdout.strip()!r}")


def expect_exit(name, src, expected_rc, opt="-O2", legacy=False):
    rr, info = compile_and_run(src, opt=opt, legacy=legacy)
    if rr is None:
        check(name, False, info)
        return
    check(name, rr.returncode == expected_rc, f"got rc={rr.returncode}, expected={expected_rc}, out={rr.stdout!r}")


def expect_sigill(name, src, opt="-O2"):
    rr, info = compile_and_run(src, opt=opt)
    if rr is None:
        check(name, False, info)
        return
    is_ill = (rr.returncode == -signal.SIGILL) or (rr.returncode == 128 + signal.SIGILL)
    check(name, is_ill, f"got rc={rr.returncode}, expected SIGILL (-4)")


def main():
    if not os.path.exists(STAGE3):
        print(f"ERROR: {STAGE3} not found. Build Stage-3 first.")
        sys.exit(1)

    print("=== #1: x86_64 OS Intrinsics & Atomics ===")
    expect_exit(
        "x86_64 atomic u32/u64 + rdtsc + cpuid_eax runtime",
        """
fn main() -> i64 {
    mut a32: u32 = 10
    mut a64: u64 = 100
    mut ok: i64 = 0
    unsafe {
        let old32 = atomic_add_u32(&a32, 5)
        if old32 != 10 { return 1 }
        if atomic_load_u32(&a32) != 15 { return 2 }
        let old32b = atomic_sub_u32(&a32, 3)
        if old32b != 15 { return 3 }
        if atomic_load_u32(&a32) != 12 { return 4 }
        let c1 = atomic_cas_u32(&a32, 12, 99)
        let c2 = atomic_cas_u32(&a32, 12, 77)
        if not c1 or c2 { return 5 }
        if atomic_load_u32(&a32) != 99 { return 6 }
        atomic_store_u32(&a32, 7)
        if atomic_load_u32(&a32) != 7 { return 7 }

        let old64 = atomic_add_u64(&a64, 50)
        if old64 != 100 { return 8 }
        let old64b = atomic_sub_u64(&a64, 25)
        if old64b != 150 { return 9 }
        let c3 = atomic_cas_u64(&a64, 125, 500)
        if not c3 { return 10 }
        if atomic_load_u64(&a64) != 500 { return 11 }
        atomic_store_u64(&a64, 42)
        if atomic_load_u64(&a64) != 42 { return 12 }

        let t1 = rdtsc()
        let t2 = rdtsc()
        if t2 < t1 { return 13 }
        let leaf = cpuid_eax(0, 0)
        if leaf == 0 { return 14 }
        ok = 42
    }
    return ok
}
""",
        42,
    )

    r_gdt = run_cmd([STAGE3, "build", "examples/arctian_kernel/gdt.rca", "--legacy-unsafe", "--target", "linux-x64", "-O2", "-o", "/tmp/bf_gdt.o"])
    nm_gdt = run_cmd(["nm", "-u", "/tmp/bf_gdt.o"])
    obj_gdt = run_cmd(["objdump", "-d", "/tmp/bf_gdt.o"])
    check(
        "examples/arctian_kernel/gdt.rca compiles with lgdt & 0 undef symbols",
        r_gdt.returncode == 0 and nm_gdt.stdout.strip() == "" and "lgdt" in obj_gdt.stdout,
        f"rc={r_gdt.returncode}, undef={nm_gdt.stdout!r}",
    )

    r_pic = run_cmd([STAGE3, "build", "examples/arctian_kernel/pic.rca", "--legacy-unsafe", "--target", "linux-x64", "-O2", "-o", "/tmp/bf_pic.o"])
    nm_pic = run_cmd(["nm", "-u", "/tmp/bf_pic.o"])
    obj_pic = run_cmd(["objdump", "-d", "/tmp/bf_pic.o"])
    check(
        "examples/arctian_kernel/pic.rca compiles with in/out & 0 undef symbols",
        r_pic.returncode == 0 and nm_pic.stdout.strip() == "" and "out" in obj_pic.stdout and "in" in obj_pic.stdout,
        f"rc={r_pic.returncode}, undef={nm_pic.stdout!r}",
    )

    print("\n=== #2: Struct & Array Literals (small, sret, array) ===")
    expect_exit(
        "Small struct literal, large sret struct literal, and array literal runtime",
        """
struct Small { a: i32, b: i32 }
struct Big { x: i64, y: i64, z: i64 }

fn make_small(a: i32, b: i32) -> Small {
    return Small { a: a, b: b }
}

fn make_big(x: i64, y: i64, z: i64) -> Big {
    return Big { x: x, y: y, z: z }
}

fn main() -> i64 {
    let s = make_small(10, 12)
    mut b = make_big(1, 2, 3)
    b = Big { x: 4, y: 5, z: 6 }
    let arr: [4]i64 = [2, 3, 4, 5]
    let sum = (s.a as i64) + (s.b as i64) + b.x + b.y + b.z + arr[0] + arr[1] + arr[2] + arr[3]
    // 10 + 12 + 4 + 5 + 6 + 2 + 3 + 4 + 5 = 51
    return sum
}
""",
        51,
    )

    expect_exit(
        "std.core.safe_lock MutexGuardI64 struct literal runtime",
        """
import std.core.safe_lock

fn main() -> i64 {
    mut m: SafeMutexI64
    safe_mutex_init(&m, 30)
    mut g = safe_mutex_lock(&m)
    let cur = safe_mutex_read(&g)
    safe_mutex_write(&g, cur + 12)
    let after = safe_mutex_read(&g)
    safe_mutex_unlock(g)
    return after
}
""",
        42,
        legacy=True,
    )

    print("\n=== #3: Non-Multiple-of-8 Packed Struct Copy OOB ===")
    expect_exit(
        "10-byte and 11-byte @packed struct copy preserves adjacent canary",
        """
@packed
struct Ten { a: u64, b: u16 }

@packed
struct Guard10 { dst: Ten, canary: u64 }

@packed
struct Eleven { a: u64, b: u16, c: u8 }

@packed
struct Guard11 { dst: Eleven, canary: u64 }

fn main() -> i64 {
    mut src10: Ten
    src10.a = 0x1122334455667788
    src10.b = 0x99AA as u16
    mut g10: Guard10
    g10.canary = 0xDEADBEEFCAFEBABE
    g10.dst = src10
    if g10.dst.a != 0x1122334455667788 { return 1 }
    if g10.dst.b != (0x99AA as u16) { return 2 }
    if g10.canary != 0xDEADBEEFCAFEBABE { return 3 }

    mut src11: Eleven
    src11.a = 0x0102030405060708
    src11.b = 0x090A as u16
    src11.c = 0x0B as u8
    mut g11: Guard11
    g11.canary = 0xCAFEBABE12345678
    g11.dst = src11
    if g11.dst.c != (0x0B as u8) { return 4 }
    if g11.canary != 0xCAFEBABE12345678 { return 5 }
    return 0
}
""",
        0,
    )

    print("\n=== #4: Width-Aware Narrow Globals (u8/u16/u32) ===")
    expect_exit(
        "Writing u8/u16/u32 globals does not clobber adjacent globals",
        """
mut g_a: u8 = 0x11 as u8
mut g_b: u8 = 0x22 as u8
mut g_c: u16 = 0x3344 as u16
mut g_d: u32 = 0x55667788 as u32
mut g_e: u64 = 0x123456789ABCDEF0

fn main() -> i64 {
    unsafe {
        g_a = 0xAA as u8
        if g_b != (0x22 as u8) { return 1 }
        if g_c != (0x3344 as u16) { return 2 }
        g_c = 0xBEEF as u16
        if g_a != (0xAA as u8) { return 3 }
        if g_b != (0x22 as u8) { return 4 }
        if g_d != (0x55667788 as u32) { return 5 }
        g_d = 0xCAFEBABE as u32
        if g_e != 0x123456789ABCDEF0 { return 6 }
    }
    return 0
}
""",
        0,
    )

    print("\n=== #5: *volatile MMIO Load/Store Preservation under -O2 ===")
    r_vol, obj_vol, _ = compile_obj(
        """
pub fn mmio_touch(p: *volatile u32) {
    unsafe {
        let unused = *p
        *p = 1 as u32
        *p = 2 as u32
    }
}
fn main() -> i64 {
    mut x: u32 = 9
    unsafe { mmio_touch(&x as *volatile u32) }
    return x as i64
}
""",
        opt="-O2",
    )
    dis_vol = run_cmd(["objdump", "-d", obj_vol]).stdout
    m_fn = re.search(r"<mmio_touch>:(.*?)(?:\n\n|\Z)", dis_vol, re.S)
    fn_asm = m_fn.group(1) if m_fn else ""
    # Check that there is a load from memory AND two distinct immediate stores (1 and 2)
    has_load = bool(re.search(r"mov\s+\(%r..\),%", fn_asm))
    has_st1 = "$0x1" in fn_asm
    has_st2 = "$0x2" in fn_asm
    check(
        "*volatile unused load & consecutive stores preserved at -O2",
        r_vol.returncode == 0 and has_load and has_st1 and has_st2,
        f"load={has_load}, st1={has_st1}, st2={has_st2}\n{fn_asm}",
    )

    print("\n=== #6: Dotted Imports & libs/ Resolution ===")
    r_qemu = run_cmd([STAGE3, "build", "tests/qemu/kernel.rca", "--legacy-unsafe", "--target", "linux-x64", "-O2", "-o", "/tmp/bf_qemu.o"])
    nm_qemu = run_cmd(["nm", "-u", "/tmp/bf_qemu.o"])
    check(
        "tests/qemu/kernel.rca resolves std.core.spinlock + rocaui with 0 undef symbols",
        r_qemu.returncode == 0 and nm_qemu.stdout.strip() == "",
        f"rc={r_qemu.returncode}, out={r_qemu.stdout!r}, undef={nm_qemu.stdout!r}",
    )

    print("\n=== #7: ARM64 Backend Completeness ===")
    arm_src = """
mut g_val: u64 = 123
fn arm_ops(a: u64, b: u64, p: *u8, ap: *u64) -> u64 {
    mut res: u64 = 0
    if a != 0 {
        let q = a / b
        let r = a % b
        let s = a >> 2
        let inv = ~b
        let flag = not (a < b)
        let msg = "hello arm64"
        let ch = *p
        *p = (ch +% 1) as u8
        let old = atomic_add_u64(ap, 1)
        let ok = atomic_cas_u64(ap, old +% 1, 99)
        g_val = q +% r +% s +% (inv & 7) +% (ch as u64) +% (msg as u64)
        if flag and ok { res = g_val }
    }
    return res
}
fn main() -> i64 { return 0 }
"""
    r_arm, obj_arm, _ = compile_obj(arm_src, target="linux-arm64", opt="-O2", legacy=True)
    re_arm = run_cmd(["readelf", "-W", "-h", "-S", "-r", obj_arm]).stdout
    # Parse .text raw bytes from ELF64 to verify actual AArch64 instructions emitted
    with open(obj_arm, "rb") as f:
        elf_bytes = f.read()
    # .text starts at offset 0x40 in our ARM64 emitter
    e_shoff = struct.unpack_from("<Q", elf_bytes, 40)[0]
    sh_off, sh_size = struct.unpack_from("<QQ", elf_bytes, e_shoff + 64 + 24)
    insns = [struct.unpack_from("<I", elf_bytes, sh_off + i)[0] for i in range(0, sh_size, 4)]
    has_bti = any(w == 0xD503245F for w in insns)
    has_udiv = any((w & 0xFFE0FC00) == 0x9AC00800 for w in insns)
    has_msub = any((w & 0xFFE08000) == 0x9B008000 for w in insns)
    has_lsrv = any((w & 0xFFE0FC00) == 0x9AC02400 for w in insns)
    has_mvn = any((w & 0xFFE0FFE0) == 0xAA2003E0 for w in insns)
    has_ldaxr = any((w & 0xFFFFFC00) == 0xC85FFC00 for w in insns)
    has_stlxr = any((w & 0xFFE0FC00) == 0xC800FC00 for w in insns)
    has_adrp_rel = "R_AARCH64_ADR_PREL" in re_arm
    has_add_rel = "R_AARCH64_ADD_ABS_" in re_arm
    check(
        "ARM64 ELF64 emits bti/udiv/msub/lsrv/mvn/ldaxr/stlxr + ADRP/ADD relocs",
        r_arm.returncode == 0
        and "AArch64" in re_arm
        and has_bti
        and has_udiv
        and has_msub
        and has_lsrv
        and has_mvn
        and has_ldaxr
        and has_stlxr
        and has_adrp_rel
        and has_add_rel,
        f"rc={r_arm.returncode}, bti={has_bti}, udiv={has_udiv}, msub={has_msub}, lsrv={has_lsrv}, mvn={has_mvn}, ldaxr={has_ldaxr}, stlxr={has_stlxr}, rel={has_adrp_rel}/{has_add_rel}",
    )

    r_armk = run_cmd([STAGE3, "build", "tests/qemu_arm64/kernel.rca", "--legacy-unsafe", "--target", "linux-arm64", "-O2", "-o", "/tmp/bf_armk.o"])
    nm_armk = run_cmd(["nm", "-u", "/tmp/bf_armk.o"])
    check(
        "tests/qemu_arm64/kernel.rca builds cleanly for ARM64 with 0 undef symbols",
        r_armk.returncode == 0 and nm_armk.stdout.strip() == "",
        f"rc={r_armk.returncode}, undef={nm_armk.stdout!r}",
    )

    print("\n=== #8: Optimizer Unsigned Folding, INT64_MIN/-1 Guard, Multi-Param TCO ===")
    opt_src = """
fn sum_acc(n: i64, acc: i64) -> i64 {
    if n <= 0 { return acc }
    return sum_acc(n - 1, acc + n)
}
fn main() -> i64 {
    let max_u: u64 = 0xFFFFFFFFFFFFFFFF
    let d: u64 = max_u / 2
    let m: u64 = max_u % 10
    let s: u64 = max_u >> 60
    if d != 0x7FFFFFFFFFFFFFFF { return 1 }
    if m != 5 { return 2 }
    if s != 15 { return 3 }
    if not (max_u > (0 as u64)) { return 4 }
    if max_u < (0 as u64) { return 5 }
    if sum_acc(10, 0) != 55 { return 6 }
    return 0
}
"""
    expect_exit("Unsigned ops + multi-param recursion at -O0", opt_src, 0, opt="-O0")
    expect_exit("Unsigned constant folding + multi-param TCO guard at -O2", opt_src, 0, opt="-O2")

    print("\n=== #9: Compound Assignments (+=, -=, *=, /=) Overflow & Div-by-Zero Traps ===")
    expect_sigill("Compound += signed overflow traps", "fn main() -> i64 { mut x: i64 = 9223372036854775807; x += 1; return x }")
    expect_sigill("Compound -= signed underflow traps", "fn main() -> i64 { mut x: i64 = -9223372036854775807 - 1; x -= 1; return x }")
    expect_sigill("Compound *= signed overflow traps", "fn main() -> i64 { mut x: i64 = 4611686018427387904; x *= 4; return x }")
    expect_sigill("Compound /= div-by-zero traps", "fn div_eq(a: i64, d: i64) -> i64 { mut x: i64 = a; x /= d; return x }\nfn main() -> i64 { return div_eq(10, 0) }")

    print("\n=== #10: Narrow Signed Overflow & Signed IR_MUL_SAT ===")
    expect_sigill("Narrow i8 signed overflow (100 + 100) traps", "fn main() -> i64 { mut a: i8 = 100 as i8; mut b: i8 = 100 as i8; let c: i8 = a + b; return c as i64 }")
    expect_sigill("Narrow i16 signed overflow (30000 + 10000) traps", "fn main() -> i64 { mut a: i16 = 30000 as i16; mut b: i16 = 10000 as i16; let c: i16 = a + b; return c as i64 }")
    expect_sigill("Narrow i32 signed overflow (2B + 2B) traps", "fn main() -> i64 { mut a: i32 = 2000000000 as i32; mut b: i32 = 2000000000 as i32; let c: i32 = a + b; return c as i64 }")
    expect_exit(
        "Signed IR_MUL_SAT & narrow i8 saturating arithmetic",
        """
fn main() -> i64 {
    mut p: i64 = 4611686018427387904
    mut n: i64 = -4611686018427387904
    mut four: i64 = 4
    mut mfour: i64 = -4
    if (p *| four) != 9223372036854775807 { return 1 }
    if (n *| four) != (-9223372036854775807 - 1) { return 2 }
    if (n *| mfour) != 9223372036854775807 { return 3 }
    mut a8: i8 = 100 as i8
    mut b8: i8 = 100 as i8
    if (a8 +| b8) != (127 as i8) { return 4 }
    mut c8: i8 = -100 as i8
    if (c8 -| b8) != (-128 as i8) { return 5 }
    return 0
}
""",
        0,
    )

    print("\n=== #11: break / continue Execute Loop-Scoped defer ===")
    expect_exit(
        "break and continue run loop-scoped defer without running outer defer early",
        """
fn main() -> i64 {
    mut acc: i64 = 0
    defer { acc += 1 }
    mut i: i64 = 0
    while i < 10 {
        defer { acc += 10 }
        i += 1
        if i <= 3 {
            continue
        }
        if i == 4 {
            break
        }
    }
    // 3 continues + 1 break = 4 loop defers -> acc == 40 before return
    return acc
}
""",
        40,
    )

    print("\n=== #12: Inline asm Multi-Insn/Operands, @section, Local static mut, Global @align ===")
    expect_exit(
        "Local static mut preserves state across calls & multi-insn inline asm",
        r"""
fn next_id() -> i64 {
    static mut cnt: i64 = 10
    cnt += 1
    return cnt
}

fn main() -> i64 {
    let a = next_id()
    let b = next_id()
    let c = next_id()
    unsafe {
        asm { "nop; nop\nnop" }
    }
    // 11 + 12 + 13 = 36
    return a + b + c
}
""",
        36,
        legacy=True,
    )

    r_sec, obj_sec, _ = compile_obj(
        """
@section(".multiboot")
pub mut g_mb_magic: u32 = 0x1BADB002 as u32

@align(64)
pub mut g_aligned_buf: [16]u8

fn main() -> i64 { return 0 }
""",
        legacy=True,
    )
    sec_out = run_cmd(["readelf", "-S", "-s", obj_sec]).stdout
    check(
        "@section('.multiboot') emitted in ELF64 section headers",
        r_sec.returncode == 0 and ".multiboot" in sec_out,
        f"rc={r_sec.returncode}, sections={sec_out}",
    )

    print("\n=== #13: f32 Arithmetic/Cast & DWARF .debug_line SLEB128 ===")
    expect_exit(
        "f32 load/store/arithmetic/comparison/cast runtime",
        """
fn add_f32(a: f32, b: f32) -> f32 {
    return (a + b) * (2.0 as f32)
}
fn main() -> i64 {
    mut x: f32 = 1.5 as f32
    mut y: f32 = 2.25 as f32
    let r: f32 = add_f32(x, y)
    let r64: f64 = r as f64
    if not (r > (7.0 as f32)) { return 1 }
    if not (r64 < 8.0) { return 2 }
    return (r as i64) * 10 + (r64 as i64)
}
""",
        77,
    )

    # >150 lines to test SLEB128 (>127 line delta)
    padding_lines = "\n" * 140
    dwarf_src = f"fn helper() -> i64 {{\n    return 1\n}}\n{padding_lines}fn main() -> i64 {{\n    let x = helper()\n    return x\n}}\n"
    r_dw, obj_dw, _ = compile_obj(dwarf_src)
    dw_out = run_cmd(["readelf", "--debug-dump=decodedline", obj_dw])
    check(
        "DWARF .debug_line decodes line > 140 via SLEB128 cleanly",
        r_dw.returncode == 0 and dw_out.returncode == 0 and "145" in dw_out.stdout and "Warning" not in dw_out.stdout,
        f"rc={r_dw.returncode}, dw={dw_out.stdout!r}",
    )

    print("\n=== #14: Sema Type & Arity Enforcement ([R0213] / [R0214]) ===")
    expect_reject("Reject let x: i64 = \"hello\"", 'fn main() -> i64 { let x: i64 = "hello"; return 0 }', "R0213")
    expect_reject("Reject let x: i64 = true", "fn main() -> i64 { let x: i64 = true; return 0 }", "R0213")
    expect_reject("Reject wrong call arity", "fn f(a: i64, b: i64) -> i64 { return a + b }\nfn main() -> i64 { return f(1) }", "R0214")
    expect_reject("Reject wrong call arg type", 'fn f(a: i64) -> i64 { return a }\nfn main() -> i64 { return f("bad") }', "R0213")
    expect_reject("Reject mismatched return type", 'fn main() -> i64 { return "nope" }', "R0213")
    expect_reject("Reject missing return value", "fn main() -> i64 { return }", "R0213")

    print("\n=== #15: Safety Engine Soundness (&x Uninit Bypass & &local.field / &local[0]) ===")
    expect_reject(
        "Reject &x uninit bypass (mut x: i64; let p = &x; return x)",
        "fn main() -> i64 {\n    mut x: i64\n    let p = &x\n    return x\n}\n",
        "R0103",
    )
    expect_reject(
        "Reject returning &local_struct.field (R0106)",
        "struct S { a: i64, b: i64 }\nfn bad() -> *i64 {\n    mut s: S\n    s.a = 1\n    s.b = 2\n    return &s.a\n}\nfn main() -> i64 { return 0 }\n",
        "R0106",
    )
    expect_reject(
        "Reject returning &local_arr[0] (R0106)",
        "fn bad() -> *i64 {\n    mut a: [4]i64 = [1, 2, 3, 4]\n    return &a[0]\n}\nfn main() -> i64 { return 0 }\n",
        "R0106",
    )
    expect_exit(
        "Allow legitimate out-param init via &x call argument",
        """
fn init_x(p: &mut i64) {
    *p = 42
}
fn main() -> i64 {
    mut x: i64
    init_x(&x)
    return x
}
""",
        42,
    )

    for tmpf in ["/tmp/bf_gdt.o", "/tmp/bf_pic.o", "/tmp/bf_qemu.o", "/tmp/bf_armk.o"]:
        if os.path.exists(tmpf):
            os.remove(tmpf)

    print(f"\n=== BUGFIX SUMMARY: {passed} passed, {failed} failed ===")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
