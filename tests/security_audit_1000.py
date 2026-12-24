#!/usr/bin/env python3
"""
Roca 1000+ Security / Fuzz / Type / Bounds / Robustness Audit Suite.

Pure Python 3 stdlib only. Invokes build/roca.exe >= 1000 times concurrently
using ThreadPoolExecutor(max_workers=8) and stores temporary artifacts under
build/sec_audit_1000/, cleaning them up on completion.

Usage:
    python tests/security_audit_1000.py
"""

from __future__ import annotations

import concurrent.futures
import os
import random
import re
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

ROOT = Path(__file__).resolve().parent.parent
ROCA_EXE = ROOT / "build" / "roca.exe"
TMP_DIR = ROOT / "build" / "sec_audit_1000"

# Windows SEH crash exit codes (signed and unsigned representations)
CRASH_CODES = {
    -1073741819: "STATUS_ACCESS_VIOLATION (0xC0000005 / SIGSEGV)",
    3221225477: "STATUS_ACCESS_VIOLATION (0xC0000005 / SIGSEGV)",
    -1073741571: "STATUS_STACK_OVERFLOW (0xC00000FD)",
    3221225725: "STATUS_STACK_OVERFLOW (0xC00000FD)",
}

TIMEOUT_SEC = 15


@dataclass(frozen=True)
class AuditCase:
    idx: int
    category: str
    name: str
    cmd: str  # "check", "build", "fmt", "fmt_idem"
    code: str
    expect: str  # "reject_pattern", "reject_any", "allow", "no_crash", "fmt_idem"
    pattern: str = ""
    extra_args: Tuple[str, ...] = ()


@dataclass
class AuditResult:
    case: AuditCase
    status: str  # "PASS", "FAIL", "CRASH", "TIMEOUT"
    rc: int
    output: str
    detail: str = ""


def make_cases() -> List[AuditCase]:
    cases: List[AuditCase] = []
    seq = 0

    def add(
        category: str,
        name: str,
        code: str,
        expect: str,
        cmd: str = "check",
        pattern: str = "",
        extra_args: Tuple[str, ...] = (),
    ) -> None:
        nonlocal seq
        seq += 1
        cases.append(
            AuditCase(
                idx=seq,
                category=category,
                name=f"{seq:04d}_{name}",
                cmd=cmd,
                code=code,
                expect=expect,
                pattern=pattern,
                extra_args=extra_args,
            )
        )

    # ------------------------------------------------------------------
    # 1. Use-After-Free & Double-Free (120 cases)
    # ------------------------------------------------------------------
    cat1 = "1_UAF_DoubleFree"
    free_fns = ["free", "kfree", "heap_free", "pmm_free"]
    ptr_types = [
        ("u8", "*u8", "(*p) as i64"),
        ("i32", "*i32", "(*p) as i64"),
        ("i64", "*i64", "*p"),
        ("u64", "*u64", "(*p) as i64"),
        ("Node", "*Node", "p.val"),
    ]
    struct_def = "struct Node { val: i64, next: *Node }\n"

    # 60 UAF cases (4 free_fns * 5 ptr_types * 3 variants)
    for fn_name in free_fns:
        for tname, ptype, read_expr in ptr_types:
            sdef = struct_def if tname == "Node" else ""
            # direct
            add(
                cat1,
                f"uaf_direct_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x1000 as {ptype}\n"
                f"    {fn_name}(p)\n"
                f"    return {read_expr}\n"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"Use-after-free",
            )
            # interprocedural
            add(
                cat1,
                f"uaf_interproc_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn release_it(q: {ptype}) {{ {fn_name}(q) }}\n"
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x2000 as {ptype}\n"
                f"    release_it(p)\n"
                f"    return {read_expr}\n"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"Use-after-free",
            )
            # inside control flow (rotate if / while / for)
            cf_idx = (len(fn_name) + len(tname)) % 3
            if cf_idx == 0:
                body = f"    if true {{\n        {fn_name}(p)\n        return {read_expr}\n    }}\n    return 0\n"
                cf_tag = "if"
            elif cf_idx == 1:
                body = f"    mut i: i64 = 0\n    while i < 1 {{\n        {fn_name}(p)\n        return {read_expr}\n    }}\n    return 0\n"
                cf_tag = "while"
            else:
                body = f"    for i in 0..1 {{\n        {fn_name}(p)\n        return {read_expr}\n    }}\n    return 0\n"
                cf_tag = "for"
            add(
                cat1,
                f"uaf_{cf_tag}_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x3000 as {ptype}\n"
                f"{body}"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"Use-after-free",
            )

    # 60 Double-Free cases (4 free_fns * 5 ptr_types * 3 variants)
    for fn_name in free_fns:
        for tname, ptype, _ in ptr_types:
            sdef = struct_def if tname == "Node" else ""
            # direct
            add(
                cat1,
                f"df_direct_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x4000 as {ptype}\n"
                f"    {fn_name}(p)\n"
                f"    {fn_name}(p)\n"
                f"    return 0\n"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"double-free",
            )
            # interprocedural
            add(
                cat1,
                f"df_interproc_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn release_it(q: {ptype}) {{ {fn_name}(q) }}\n"
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x5000 as {ptype}\n"
                f"    release_it(p)\n"
                f"    {fn_name}(p)\n"
                f"    return 0\n"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"double-free",
            )
            # inside control flow
            cf_idx = (len(fn_name) + len(tname) + 1) % 3
            if cf_idx == 0:
                body = f"    if true {{\n        {fn_name}(p)\n        {fn_name}(p)\n    }}\n"
                cf_tag = "if"
            elif cf_idx == 1:
                body = f"    mut i: i64 = 0\n    while i < 1 {{\n        {fn_name}(p)\n        {fn_name}(p)\n        i += 1\n    }}\n"
                cf_tag = "while"
            else:
                body = f"    for i in 0..1 {{\n        {fn_name}(p)\n        {fn_name}(p)\n    }}\n"
                cf_tag = "for"
            add(
                cat1,
                f"df_{cf_tag}_{fn_name}_{tname}",
                f'{sdef}extern "C" fn {fn_name}(p: {ptype}) -> void\n'
                f"fn main() -> i64 {{\n"
                f"    let p: {ptype} = 0x6000 as {ptype}\n"
                f"{body}"
                f"    return 0\n"
                f"}}\n",
                expect="reject_pattern",
                pattern=r"double-free",
            )

    # ------------------------------------------------------------------
    # 2. Dangling Pointer (80 cases)
    # ------------------------------------------------------------------
    cat2 = "2_DanglingPointer"
    scalar_types = [
        ("i8", "1"),
        ("i16", "2"),
        ("i32", "3"),
        ("i64", "4"),
        ("u8", "5"),
        ("u16", "6"),
        ("u32", "7"),
        ("u64", "8"),
        ("bool", "true"),
        ("f64", "1.5"),
    ]
    # 30 return &local (direct, cast *u8, inside if)
    for t, init in scalar_types:
        add(
            cat2,
            f"dangling_ret_{t}",
            f"fn bad() -> *{t} {{\n    let x: {t} = {init}\n    return &x\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
        add(
            cat2,
            f"dangling_ret_cast_{t}",
            f"fn bad() -> *u8 {{\n    let x: {t} = {init}\n    return &x as *u8\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
        add(
            cat2,
            f"dangling_ret_if_{t}",
            f"fn bad(flag: bool) -> *{t} {{\n    let x: {t} = {init}\n    if flag {{ return &x }}\n    return null\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )

    # 25 global = &local
    for t, init in scalar_types:
        add(
            cat2,
            f"dangling_global_{t}",
            f"mut g: *{t} = null\nfn bad() {{\n    let x: {t} = {init}\n    g = &x\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
        add(
            cat2,
            f"dangling_global_cast_{t}",
            f"mut g: *u8 = null\nfn bad() {{\n    let x: {t} = {init}\n    g = &x as *u8\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
    for i in range(5):
        add(
            cat2,
            f"dangling_global_mut_{i}",
            f"mut g_{i}: *i64 = null\nfn bad_{i}() {{\n    mut x: i64 = {i + 1}\n    if true {{ g_{i} = &x }}\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )

    # 25 *out = &local
    for t, init in scalar_types:
        add(
            cat2,
            f"dangling_out_{t}",
            f"fn bad(out: **{t}) {{\n    let x: {t} = {init}\n    *out = &x\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
        add(
            cat2,
            f"dangling_out_cast_{t}",
            f"fn bad(out: **u8) {{\n    let x: {t} = {init}\n    *out = &x as *u8\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )
    for i in range(5):
        add(
            cat2,
            f"dangling_out_struct_{i}",
            f"struct Box{i} {{ v: i64 }}\nfn bad(out: **Box{i}) {{\n    mut b: Box{i}\n    b.v = {i}\n    *out = &b\n}}\nfn main() -> i64 {{ return 0 }}\n",
            expect="reject_pattern",
            pattern=r"dangling pointer",
        )

    # ------------------------------------------------------------------
    # 3. Uninitialized Variable (80 cases)
    # ------------------------------------------------------------------
    cat3 = "3_Uninitialized"
    int_types = ["i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64"]
    # 16 direct scalar reads
    for t in int_types:
        add(
            cat3,
            f"uninit_ret_{t}",
            f"fn main() -> i64 {{\n    mut x: {t}\n    return x as i64\n}}\n",
            expect="reject_pattern",
            pattern=r"Baslatilmamis",
        )
        add(
            cat3,
            f"uninit_assign_{t}",
            f"fn main() -> i64 {{\n    mut x: {t}\n    let y: {t} = x\n    return y as i64\n}}\n",
            expect="reject_pattern",
            pattern=r"Baslatilmamis",
        )
    # 20 arithmetic
    arith_ops = ["+", "-", "*", "/", "%"]
    for i, op in enumerate(arith_ops):
        for j in range(4):
            t = int_types[(i + j) % len(int_types)]
            rhs = 2 + j
            add(
                cat3,
                f"uninit_arith_{i}_{j}_{t}",
                f"fn main() -> i64 {{\n    mut x: {t}\n    let y: {t} = x {op} ({rhs} as {t})\n    return y as i64\n}}\n",
                expect="reject_pattern",
                pattern=r"Baslatilmamis",
            )
    # 20 comparisons
    cmp_ops = ["==", "!=", "<", ">", "<=", ">="]
    for i in range(20):
        op = cmp_ops[i % len(cmp_ops)]
        t = int_types[i % len(int_types)]
        add(
            cat3,
            f"uninit_cmp_{i}_{t}",
            f"fn main() -> i64 {{\n    mut x: {t}\n    if x {op} (1 as {t}) {{ return 1 }}\n    return 0\n}}\n",
            expect="reject_pattern",
            pattern=r"Baslatilmamis",
        )
    # 24 compound assignments (+=, -=, *=)
    cops = ["+=", "-=", "*="]
    for t in int_types:
        for cop in cops:
            cname = cop.replace("+", "add").replace("-", "sub").replace("*", "mul").replace("=", "eq")
            add(
                cat3,
                f"uninit_compound_{cname}_{t}",
                f"fn main() -> i64 {{\n    mut x: {t}\n    x {cop} (3 as {t})\n    return x as i64\n}}\n",
                expect="reject_pattern",
                pattern=r"Baslatilmamis",
            )

    # ------------------------------------------------------------------
    # 4. Null Pointer Dereference & Null Guard (80 cases)
    # ------------------------------------------------------------------
    cat4 = "4_NullPtr"
    # 50 reject cases
    for i in range(10):
        tname, ptype, read_expr = ptr_types[i % len(ptr_types)]
        sdef = struct_def if tname == "Node" else ""
        # direct read
        add(
            cat4,
            f"null_read_{i}_{tname}",
            f"{sdef}fn main() -> i64 {{\n    let p: {ptype} = null\n    return {read_expr}\n}}\n",
            expect="reject_pattern",
            pattern=r"Null pointer dereferans",
        )
        # direct write
        if tname == "Node":
            wstmt = "p.val = 1"
        else:
            wstmt = f"*p = 1 as {tname}"
        add(
            cat4,
            f"null_write_{i}_{tname}",
            f"{sdef}fn main() -> i64 {{\n    let p: {ptype} = null\n    {wstmt}\n    return 0\n}}\n",
            expect="reject_pattern",
            pattern=r"Null pointer dereferans",
        )
        # field / index access
        if tname == "Node":
            astmt = "return p.val"
        else:
            astmt = f"return p[{i % 3}] as i64"
        add(
            cat4,
            f"null_idx_field_{i}_{tname}",
            f"{sdef}fn main() -> i64 {{\n    let p: {ptype} = null\n    {astmt}\n}}\n",
            expect="reject_pattern",
            pattern=r"Null pointer dereferans",
        )
        # mutable reassigned to null
        add(
            cat4,
            f"null_mut_assign_{i}_{tname}",
            f"{sdef}fn main() -> i64 {{\n    mut p: {ptype} = 0x1000 as {ptype}\n    p = null\n    return {read_expr}\n}}\n",
            expect="reject_pattern",
            pattern=r"Null pointer dereferans",
        )
        # inside if block
        add(
            cat4,
            f"null_in_if_{i}_{tname}",
            f"{sdef}fn main() -> i64 {{\n    let p: {ptype} = null\n    if true {{ return {read_expr} }}\n    return 0\n}}\n",
            expect="reject_pattern",
            pattern=r"Null pointer dereferans",
        )

    # 30 valid null guard allow cases
    for i in range(10):
        tname, ptype, read_expr = ptr_types[i % len(ptr_types)]
        sdef = struct_def if tname == "Node" else ""
        # early return guard
        add(
            cat4,
            f"null_guard_early_{i}_{tname}",
            f"{sdef}fn safe_{i}(p: {ptype}) -> i64 {{\n    if p == null {{ return -1 }}\n    return {read_expr}\n}}\nfn main() -> i64 {{ return safe_{i}(null) }}\n",
            expect="allow",
        )
        # p != null guard
        add(
            cat4,
            f"null_guard_neq_{i}_{tname}",
            f"{sdef}fn safe_{i}(p: {ptype}) -> i64 {{\n    if p != null {{ return {read_expr} }}\n    return 0\n}}\nfn main() -> i64 {{ return safe_{i}(null) }}\n",
            expect="allow",
        )
        # if/else guard
        add(
            cat4,
            f"null_guard_else_{i}_{tname}",
            f"{sdef}fn safe_{i}(p: {ptype}) -> i64 {{\n    if p == null {{ return 0 }} else {{ return {read_expr} }}\n}}\nfn main() -> i64 {{ return safe_{i}(null) }}\n",
            expect="allow",
        )

    # ------------------------------------------------------------------
    # 5. Division/Mod by Zero & Array Out-of-Bounds (120 cases)
    # ------------------------------------------------------------------
    cat5 = "5_DivZero_ArrayOOB"
    # 30 div by zero
    for i in range(30):
        t = int_types[i % len(int_types)]
        val = (i * 7) + 1
        add(
            cat5,
            f"div_zero_{i}_{t}",
            f"fn main() -> i64 {{\n    let x: {t} = {val} as {t}\n    return (x / (0 as {t})) as i64\n}}\n",
            expect="reject_pattern",
            pattern=r"Sifira bolme",
        )
    # 30 mod by zero
    for i in range(30):
        t = int_types[i % len(int_types)]
        val = (i * 11) + 3
        add(
            cat5,
            f"mod_zero_{i}_{t}",
            f"fn main() -> i64 {{\n    let x: {t} = {val} as {t}\n    return (x % (0 as {t})) as i64\n}}\n",
            expect="reject_pattern",
            pattern=r"Sifira bolme",
        )
    # 20 array OOB high exact: a[len]
    for i in range(20):
        ln = (i % 8) + 1
        elems = ", ".join(str(k + 1) for k in range(ln))
        add(
            cat5,
            f"arr_oob_exact_{i}_len{ln}",
            f"fn main() -> i64 {{\n    let a: [{ln}]i64 = [{elems}]\n    return a[{ln}]\n}}\n",
            expect="reject_pattern",
            pattern=r"sinir asimi",
        )
    # 15 array OOB high + k
    for i in range(15):
        ln = (i % 6) + 2
        idx_val = ln + 1 + (i % 5)
        elems = ", ".join(str(k) for k in range(ln))
        add(
            cat5,
            f"arr_oob_high_{i}_len{ln}_idx{idx_val}",
            f"fn main() -> i64 {{\n    let a: [{ln}]i64 = [{elems}]\n    return a[{idx_val}]\n}}\n",
            expect="reject_pattern",
            pattern=r"sinir asimi",
        )
    # 15 array OOB negative
    for i in range(15):
        ln = (i % 6) + 2
        neg = -(i % 5 + 1)
        elems = ", ".join(str(k) for k in range(ln))
        add(
            cat5,
            f"arr_oob_neg_{i}_len{ln}_{abs(neg)}",
            f"fn main() -> i64 {{\n    let a: [{ln}]i64 = [{elems}]\n    return a[{neg}]\n}}\n",
            expect="reject_pattern",
            pattern=r"sinir asimi",
        )
    # 10 valid array bounds
    for i in range(10):
        ln = (i % 5) + 2
        elems = ", ".join(str(k + 1) for k in range(ln))
        valid_idx = i % ln
        add(
            cat5,
            f"arr_valid_{i}_len{ln}_idx{valid_idx}",
            f"fn main() -> i64 {{\n    let a: [{ln}]i64 = [{elems}]\n    return a[{valid_idx}]\n}}\n",
            expect="allow",
        )

    # ------------------------------------------------------------------
    # 6. Type & Semantic Rejection (120 cases)
    # ------------------------------------------------------------------
    cat6 = "6_Type_Sema_Reject"
    # 20 assign to immutable let
    for i in range(20):
        t = int_types[i % len(int_types)]
        add(
            cat6,
            f"sema_let_immut_{i}_{t}",
            f"fn main() -> i64 {{\n    let x: {t} = 1 as {t}\n    x = 2 as {t}\n    return x as i64\n}}\n",
            expect="reject_any",
        )
    # 20 break / continue outside loop
    for i in range(10):
        add(
            cat6,
            f"sema_break_outside_{i}",
            f"fn f_{i}() -> i64 {{\n    if true {{ break }}\n    return {i}\n}}\nfn main() -> i64 {{ return f_{i}() }}\n",
            expect="reject_any",
        )
        add(
            cat6,
            f"sema_continue_outside_{i}",
            f"fn f_{i}() -> i64 {{\n    if true {{ continue }}\n    return {i}\n}}\nfn main() -> i64 {{ return f_{i}() }}\n",
            expect="reject_any",
        )
    # 25 undefined variable / function
    for i in range(13):
        add(
            cat6,
            f"sema_undef_var_{i}",
            f"fn main() -> i64 {{\n    return bilinmeyen_degisken_{i}\n}}\n",
            expect="reject_any",
        )
    for i in range(12):
        add(
            cat6,
            f"sema_undef_fn_{i}",
            f"fn main() -> i64 {{\n    return olmayan_fonk_{i}(1, 2)\n}}\n",
            expect="reject_any",
        )
    # 20 wrong argument count
    for i in range(20):
        if i % 2 == 0:
            add(
                cat6,
                f"sema_argc_few_{i}",
                f"fn add_{i}(a: i64, b: i64) -> i64 {{ return a + b }}\nfn main() -> i64 {{ return add_{i}(1) }}\n",
                expect="reject_any",
            )
        else:
            add(
                cat6,
                f"sema_argc_many_{i}",
                f"fn id_{i}(a: i64) -> i64 {{ return a }}\nfn main() -> i64 {{ return id_{i}(1, 2, 3) }}\n",
                expect="reject_any",
            )
    # 20 wrong return type
    for i in range(20):
        if i % 2 == 0:
            add(
                cat6,
                f"sema_ret_str_as_i64_{i}",
                f'fn bad_{i}() -> i64 {{ return "yanlis_{i}" }}\nfn main() -> i64 {{ return 0 }}\n',
                expect="reject_any",
            )
        else:
            add(
                cat6,
                f"sema_ret_bool_as_i64_{i}",
                f"fn bad_{i}() -> i64 {{ return true }}\nfn main() -> i64 {{ return 0 }}\n",
                expect="reject_any",
            )
    # 15 --strict-pub rejections
    for i in range(15):
        add(
            cat6,
            f"sema_strict_pub_{i}",
            f"fn gizli_{i}() -> i64 {{ return {i} }}\nfn main() -> i64 {{ return gizli_{i}() }}\n",
            expect="reject_pattern",
            pattern=r"Pub Uyarisi",
            extra_args=("--strict-pub",),
        )

    # ------------------------------------------------------------------
    # 7. Fuzzing & Malformed Input (300 cases, deterministic seed=42)
    # ------------------------------------------------------------------
    cat7 = "7_Fuzz_Malformed"
    rng = random.Random(42)

    # 10 empty / whitespace / comments
    empties = [
        "",
        " ",
        "\n\n\n",
        "\t\r\n",
        "// only comment",
        "// c1\n// c2\n",
        "/* block comment */",
        "/* a */ /* b */",
        "/// doc comment",
        " \t // trailing ",
    ]
    for i, s in enumerate(empties):
        add(cat7, f"fuzz_empty_{i}", s, expect="no_crash")

    # 25 unclosed strings / chars / comments
    for i in range(25):
        kind = i % 5
        if kind == 0:
            code = f'fn main() -> i64 {{ let s = "unclosed_{i}'
        elif kind == 1:
            code = f"fn main() -> i64 {{ let c = 'a"
        elif kind == 2:
            code = f"/* unclosed comment {i} fn main() {{ return 0 }}"
        elif kind == 3:
            code = f'fn main() -> i64 {{ let s = "escaped \\" {i}'
        else:
            code = f'let x = "' + ("\\" * (i % 10 + 1))
        add(cat7, f"fuzz_unclosed_{i}", code, expect="no_crash")

    # 20 huge integers
    for i in range(20):
        digits = "9" * (20 + i * 5)
        prefix = rng.choice(["", "0x", "0b", "-"])
        if prefix == "0x":
            digits = "F" * (16 + i * 4)
        elif prefix == "0b":
            digits = "1" * (32 + i * 4)
        add(cat7, f"fuzz_hugeint_{i}", f"fn main() -> i64 {{ return {prefix}{digits} }}\n", expect="no_crash")

    # 25 deep parens / braces / brackets / pointer chains
    for i in range(25):
        depth = 15 + (i * 4)
        kind = i % 5
        if kind == 0:
            code = "fn main() -> i64 { return " + ("(" * depth) + "1" + (")" * depth) + " }"
        elif kind == 1:
            code = "fn main() -> i64 " + ("{ " * depth) + "return 0" + (" }" * depth)
        elif kind == 2:
            code = "fn main() -> i64 { let x: " + ("*" * depth) + "u8 = null return 0 }"
        elif kind == 3:
            code = "fn main() -> i64 { let a: " + ("[2]" * min(depth, 40)) + "i64 return 0 }"
        else:
            code = "fn main() -> i64 { return " + ("-" * depth) + "1 }"
        add(cat7, f"fuzz_deep_{i}", code, expect="no_crash")

    # 25 broken @attribute
    attr_samples = [
        "@",
        "@(",
        "@()",
        "@(foo)",
        "@packed",
        "@align(",
        "@align(abc)",
        "@align(-1)",
        "@align(999999999999999999999)",
        "@section(",
        "@section(123)",
        '@section("unclosed',
        "@unknown_attr fn main() {}",
        "@a @b @c @d @e",
        "@(x=1, y=)",
        "@noreturn let x = 1",
        "@interrupt fn",
        "@link_name() fn a()",
        "@export(",
        "@deprecated(",
        "@inline @noinline @packed",
        "@align(0) struct S { x: i64 }",
        "@align(4) @align(8) struct S {}",
        "@foo(bar(baz(1)))",
        "@12345 fn main() {}",
    ]
    for i, s in enumerate(attr_samples):
        add(cat7, f"fuzz_attr_{i}", s, expect="no_crash")

    # 25 broken asm
    asm_samples = [
        "asm",
        "asm {",
        "asm {}",
        'asm("nop")',
        'asm("unclosed',
        "asm { mov rax, }",
        "asm { 123 456 789 }",
        'fn main() -> i64 { asm("cli" }',
        "fn main() -> i64 { asm { } return 0 }",
        'fn main() -> i64 { asm("" : : : ) return 0 }',
        "fn main() -> i64 { asm(123) return 0 }",
        'fn main() -> i64 { __asm__("hlt") }',
        "asm volatile {",
        "asm volatile ()",
        'fn f() { asm("nop" : "=r"(x) : "r"(y)) }',
        "fn f() { asm { ((( }}}",
        'fn f() { asm("a\nb\nc") }',
        'fn f() { asm("' + "A" * 200 + '") }',
        "fn f() { asm(x) }",
        "fn f() { asm(null) }",
        "fn f() { asm() }",
        "asm { @@@ ### $$$ }",
        "fn main() -> i64 { asm { nop; nop } return 0 }",
        'asm("mov %0, %1" ::)',
        "fn f() { if asm { } {} }",
    ]
    for i, s in enumerate(asm_samples):
        add(cat7, f"fuzz_asm_{i}", s, expect="no_crash")

    # 25 broken match
    match_samples = [
        "match",
        "match {",
        "match x {",
        "match x { 1 => }",
        "match x { => 1 }",
        "match x { 1 => 2, }",
        "fn main() -> i64 { match 1 { } return 0 }",
        "fn main() -> i64 { match { 1 => 2 } return 0 }",
        "fn main() -> i64 { match 1 { _ => _ => 1 } return 0 }",
        "fn main() -> i64 { match 1 { 1 => { 2 => 3 } } return 0 }",
        "fn main() -> i64 { match 1 { else => } return 0 }",
        "fn main() -> i64 { match 1 { a b c => d } return 0 }",
        "fn main() -> i64 { match 1 { (1) => { return } } }",
        "fn main() -> i64 { match 1 { 1 => 2 3 => 4 } }",
        "fn main() -> i64 { match x + { 1 => 0 } }",
        "fn main() -> i64 { match true { 1 => return } }",
        "fn main() -> i64 { match (((( { } }",
        "fn main() -> i64 { match 1 { _ => { break } } }",
        "fn main() -> i64 { match 1 { 1 => continue } }",
        "fn main() -> i64 { match 1 { 1..2 => 3 } }",
        'fn main() -> i64 { match "hi" { "hi" => return 1 } }',
        "fn main() -> i64 { match null { null => return 0 } }",
        "fn main() -> i64 { let y = match 1 { } return y }",
        "fn main() -> i64 { match 1 { 1 => { 1 => { 1 => 2 } } } }",
        "fn main() -> i64 { match 1 { 1 => ; ; ; } }",
    ]
    for i, s in enumerate(match_samples):
        add(cat7, f"fuzz_match_{i}", s, expect="no_crash")

    # 30 broken union / type / enum / struct
    type_samples = [
        "union",
        "union {",
        "union U {",
        "union U { a: }",
        "union U { a: i64, b: * }",
        "union U { U }",
        "union U { self: U }",
        "type",
        "type =",
        "type A =",
        "type A = A",
        "type A = fn(",
        "type A = fn() ->",
        "type A = fn(i64, ,) -> void",
        "type = i64",
        "enum",
        "enum {",
        "enum E {",
        "enum E { A = }",
        "enum E { A = 1, A = 2 }",
        "enum E { = 1 }",
        "enum E { A, B, C, }",
        "struct",
        "struct {",
        "struct S { x }",
        "struct S { x: }",
        "struct S { : i64 }",
        "struct S { a: [ ]i64 }",
        "struct S { a: [-1]i64 }",
        "struct S { a: [999999999]i64 }",
    ]
    for i, s in enumerate(type_samples):
        add(cat7, f"fuzz_types_{i}", s, expect="no_crash")

    # 115 random keyword + operator + punctuation mixes (seed=42)
    keywords = [
        "fn", "let", "mut", "static", "return", "if", "else", "while", "for",
        "match", "struct", "union", "enum", "type", "import", "extern", "pub",
        "defer", "break", "continue", "as", "and", "or", "not", "true", "false",
        "null", "i8", "i32", "i64", "u8", "u32", "u64", "f64", "bool", "void",
        "asm", "volatile",
    ]
    ops = [
        "+", "-", "*", "/", "%", "=", "==", "!=", "<", ">", "<=", ">=",
        "+=", "-=", "*=", "/=", "&", "|", "^", "<<", ">>", "->", "=>",
        ":", ";", ",", ".", "(", ")", "{", "}", "[", "]", "@", "#", "?", "!",
    ]
    idents = ["a", "b", "x", "y", "main", "p", "q", "foo", "bar", "S", "T"]
    lits = ["0", "1", "42", "0xFF", "0b101", '"s"', "'c'", "3.14"]
    vocab = keywords + ops + idents + lits

    for i in range(115):
        n_tokens = rng.randint(5, 45)
        toks = [rng.choice(vocab) for _ in range(n_tokens)]
        if i % 3 == 0:
            code = "fn main() -> i64 {\n" + " ".join(toks) + "\n}\n"
        else:
            code = " ".join(toks)
        add(cat7, f"fuzz_rand_{i}", code, expect="no_crash")

    # ------------------------------------------------------------------
    # 8. Valid Program Stress Test (120 cases)
    # ------------------------------------------------------------------
    cat8 = "8_Valid_Stress"

    basic_prog = (
        "fn add(a: i64, b: i64) -> i64 { return a + b }\n"
        "fn main() -> i64 { return add(20, 22) }\n"
    )
    static_prog = (
        "fn next_id() -> i64 {\n"
        "    static mut counter: i64 = 10\n"
        "    counter += 1\n"
        "    return counter\n"
        "}\n"
        "fn main() -> i64 { return next_id() + next_id() }\n"
    )
    fn_ptr_prog = (
        "type BinOp = fn(i64, i64) -> i64\n"
        "fn mul2(a: i64, b: i64) -> i64 { return a * b }\n"
        "fn apply(op: BinOp, x: i64, y: i64) -> i64 { return op(x, y) }\n"
        "fn main() -> i64 { return apply(mul2, 6, 7) }\n"
    )
    union_prog = (
        "type Word = u32\n"
        "union RegVal { full: u64, low: Word }\n"
        "fn main() -> i64 {\n"
        "    mut r: RegVal\n"
        "    r.full = 0x000000010000002A\n"
        "    return r.low as i64\n"
        "}\n"
    )
    defer_prog = (
        'extern "C" fn alloc(n: u64) -> *u8\n'
        'extern "C" fn free(p: *u8) -> void\n'
        "fn main() -> i64 {\n"
        "    let b = alloc(64)\n"
        "    defer free(b)\n"
        "    if b == null { return 1 }\n"
        "    return 0\n"
        "}\n"
    )
    match_prog = (
        "fn classify(v: i64) -> i64 {\n"
        "    match v {\n"
        "        1 => return 10\n"
        "        2 => return 20\n"
        "        _ => return 99\n"
        "    }\n"
        "    return 0\n"
        "}\n"
        "fn main() -> i64 { return classify(2) }\n"
    )
    spinlock_prog = (
        "import std.core.spinlock\n"
        "fn main() -> i64 {\n"
        "    mut lk: SpinLock\n"
        "    spin_init(&lk)\n"
        "    if not spin_trylock(&lk) { return 1 }\n"
        "    spin_unlock(&lk)\n"
        "    return 0\n"
        "}\n"
    )
    bits_prog = (
        "import std.core.bits\n"
        "fn main() -> i64 {\n"
        "    mut reg: u64 = 0\n"
        "    reg = bits_insert(reg, 0x5, 4, 4)\n"
        "    if bits_extract(reg, 4, 4) != 0x5 { return 1 }\n"
        "    return 0\n"
        "}\n"
    )
    fmt_prog = (
        "import std.core.fmt\n"
        "import std.core.str\n"
        "fn main() -> i64 {\n"
        "    mut buf: [64]u8\n"
        "    mut fb: FmtBuf\n"
        "    fmt_init(&fb, &buf[0], 64)\n"
        '    fmt_puts(&fb, "OK=")\n'
        "    fmt_u64(&fb, 42)\n"
        '    if str_cmp(&buf[0], "OK=42") != 0 { return 1 }\n'
        "    return 0\n"
        "}\n"
    )
    rocaui_prog = (
        "import rocaui\n"
        "mut g_fb: [1024]u32\n"
        "fn main() -> i64 {\n"
        "    mut c: Canvas\n"
        "    canvas_init(&c, &g_fb[0], 32, 32, 32)\n"
        "    canvas_clear(&c, 0xFF000000 as u32)\n"
        "    mut n: UiNode\n"
        '    ui_node_init(&n, 1, "background: #1E222A; width: 20px; height: 10px;")\n'
        "    ui_draw_node(&c, &n)\n"
        "    return 0\n"
        "}\n"
    )

    stress_programs = [
        ("basic", basic_prog, True),
        ("static_mut", static_prog, True),
        ("fn_ptr", fn_ptr_prog, True),
        ("union_type", union_prog, True),
        ("defer_free", defer_prog, False),  # extern alloc/free -> freestanding obj ok, host link skipped
        ("match_stmt", match_prog, True),
        ("std_spinlock", spinlock_prog, True),
        ("std_bits", bits_prog, True),
        ("std_fmt_str", fmt_prog, True),
        ("rocaui", rocaui_prog, True),
    ]

    # 10 programs * 3 opt levels (host build) = 30
    for pname, pcode, host_build in stress_programs:
        for opt in ("-O0", "-O1", "-O2"):
            if host_build:
                add(cat8, f"build_host_{pname}_{opt[1:]}", pcode, expect="allow", cmd="build", extra_args=(opt,))
            else:
                add(cat8, f"check_{pname}_{opt[1:]}", pcode, expect="allow", cmd="check", extra_args=(opt,))

    # 10 programs * 2 freestanding targets * 2 opt levels = 40
    for pname, pcode, _ in stress_programs:
        for target in ("arctian-x64", "arctian-arm64"):
            for opt in ("-O0", "-O2"):
                add(
                    cat8,
                    f"build_{target}_{pname}_{opt[1:]}",
                    pcode,
                    expect="allow",
                    cmd="build",
                    extra_args=("--freestanding", "--target", target, opt),
                )

    # 30 extra check variations (loops, structs, arithmetic, arrays)
    for i in range(30):
        n = (i % 10) + 1
        add(
            cat8,
            f"valid_loop_struct_{i}",
            f"struct Item{i} {{ a: i64, b: i64 }}\n"
            f"fn calc_{i}(it: *Item{i}) -> i64 {{\n"
            f"    if it == null {{ return 0 }}\n"
            f"    mut acc: i64 = 0\n"
            f"    for k in 0..{n} {{\n"
            f"        acc += it.a + it.b + k\n"
            f"    }}\n"
            f"    return acc\n"
            f"}}\n"
            f"fn main() -> i64 {{\n"
            f"    let it = Item{i} {{ a: {i + 1}, b: {n} }}\n"
            f"    return calc_{i}(&it)\n"
            f"}}\n",
            expect="allow",
            cmd="check",
        )

    # 20 roca fmt idempotency tests
    fmt_samples = [
        ("fmt_basic", "fn   main( )  ->  i64 {   return   0  }"),
        ("fmt_nested", "fn foo(a:i64,b:i64)->i64{if a>b{return a}else{return b}}"),
        ("fmt_struct", "struct Point{x:i64,y:i64}\nfn main()->i64{return 0}"),
        ("fmt_match", "fn m(x:i64)->i64{match x{1=>return 1,_=>return 0}}"),
        ("fmt_loop", "fn main()->i64{mut s:i64=0\nfor i in 0..5{s+=i}\nreturn s}"),
    ]
    for i in range(20):
        base_name, base_code = fmt_samples[i % len(fmt_samples)]
        add(cat8, f"fmt_idem_{i}_{base_name}", base_code, expect="fmt_idem", cmd="fmt_idem")

    return cases


def run_proc(args: List[str]) -> Tuple[int, str]:
    try:
        proc = subprocess.run(
            args,
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=TIMEOUT_SEC,
            encoding="utf-8",
            errors="replace",
        )
        return proc.returncode, proc.stdout or ""
    except subprocess.TimeoutExpired:
        return -999999, f"TIMEOUT after {TIMEOUT_SEC}s"


def is_crash(rc: int) -> Optional[str]:
    return CRASH_CODES.get(rc)


def execute_case(case: AuditCase) -> AuditResult:
    src_path = TMP_DIR / f"{case.name}.rca"
    src_path.write_text(case.code, encoding="utf-8")

    if case.cmd == "fmt_idem":
        rc1, out1 = run_proc([str(ROCA_EXE), "fmt", str(src_path)])
        crash1 = is_crash(rc1)
        if crash1:
            return AuditResult(case, "CRASH", rc1, out1, crash1)
        if rc1 == -999999:
            return AuditResult(case, "TIMEOUT", rc1, out1, out1)
        if rc1 != 0:
            return AuditResult(case, "FAIL", rc1, out1, f"fmt pass 1 exited {rc1}")
        first = src_path.read_text(encoding="utf-8", errors="replace")

        rc2, out2 = run_proc([str(ROCA_EXE), "fmt", str(src_path)])
        crash2 = is_crash(rc2)
        if crash2:
            return AuditResult(case, "CRASH", rc2, out2, crash2)
        if rc2 == -999999:
            return AuditResult(case, "TIMEOUT", rc2, out2, out2)
        if rc2 != 0:
            return AuditResult(case, "FAIL", rc2, out2, f"fmt pass 2 exited {rc2}")
        second = src_path.read_text(encoding="utf-8", errors="replace")

        if first != second:
            return AuditResult(case, "FAIL", rc2, out2, "fmt is not idempotent")
        return AuditResult(case, "PASS", rc2, out2)

    if case.cmd == "build":
        ext = ".o" if "--freestanding" in case.extra_args else ".exe"
        out_path = TMP_DIR / f"{case.name}{ext}"
        cmd_args = [str(ROCA_EXE), "build", str(src_path), *case.extra_args, "-o", str(out_path)]
    elif case.cmd == "fmt":
        cmd_args = [str(ROCA_EXE), "fmt", str(src_path), *case.extra_args]
    else:
        cmd_args = [str(ROCA_EXE), "check", str(src_path), *case.extra_args]

    rc, out = run_proc(cmd_args)
    crash = is_crash(rc)
    if crash:
        return AuditResult(case, "CRASH", rc, out, crash)
    if rc == -999999:
        return AuditResult(case, "TIMEOUT", rc, out, out)

    if case.expect == "no_crash":
        return AuditResult(case, "PASS", rc, out)
    if case.expect == "allow":
        if rc == 0:
            return AuditResult(case, "PASS", rc, out)
        return AuditResult(case, "FAIL", rc, out, f"expected rc=0, got rc={rc}")
    if case.expect == "reject_any":
        if rc != 0:
            return AuditResult(case, "PASS", rc, out)
        return AuditResult(case, "FAIL", rc, out, "expected non-zero exit code, got rc=0")
    if case.expect == "reject_pattern":
        if rc != 0 and re.search(case.pattern, out, re.IGNORECASE):
            return AuditResult(case, "PASS", rc, out)
        return AuditResult(
            case,
            "FAIL",
            rc,
            out,
            f"expected rc!=0 and pattern /{case.pattern}/, got rc={rc}",
        )

    return AuditResult(case, "FAIL", rc, out, f"unknown expect mode: {case.expect}")


def main() -> int:
    if not ROCA_EXE.exists():
        print(f"ERROR: {ROCA_EXE} not found.", file=sys.stderr)
        return 2

    if TMP_DIR.exists():
        shutil.rmtree(TMP_DIR, ignore_errors=True)
    TMP_DIR.mkdir(parents=True, exist_ok=True)

    cases = make_cases()
    total = len(cases)
    print(f"Running {total} Roca security audit cases with max_workers=8 ...")
    t0 = time.perf_counter()

    results: List[AuditResult] = []
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
            results = list(ex.map(execute_case, cases))
    finally:
        shutil.rmtree(TMP_DIR, ignore_errors=True)

    elapsed = time.perf_counter() - t0

    # Aggregate stats per category
    cat_stats: Dict[str, Dict[str, int]] = {}
    crashes: List[AuditResult] = []
    timeouts: List[AuditResult] = []
    fails: List[AuditResult] = []

    for r in results:
        st = cat_stats.setdefault(r.case.category, {"TOTAL": 0, "PASS": 0, "FAIL": 0, "CRASH": 0, "TIMEOUT": 0})
        st["TOTAL"] += 1
        st[r.status] += 1
        if r.status == "CRASH":
            crashes.append(r)
        elif r.status == "TIMEOUT":
            timeouts.append(r)
        elif r.status == "FAIL":
            fails.append(r)

    print("")
    print("=== CATEGORY SUMMARY ===")
    for cat in sorted(cat_stats):
        st = cat_stats[cat]
        print(
            f"  {cat:<22} total={st['TOTAL']:>4}  pass={st['PASS']:>4}  "
            f"fail={st['FAIL']:>4}  crash={st['CRASH']:>3}  timeout={st['TIMEOUT']:>3}"
        )

    passed = sum(1 for r in results if r.status == "PASS")
    print("")
    print(
        f"=== TOTAL: {total} cases | PASS={passed} | FAIL={len(fails)} | "
        f"CRASH={len(crashes)} | TIMEOUT={len(timeouts)} | TIME={elapsed:.2f}s ==="
    )

    if crashes:
        print("\n--- CRASHES (sample up to 15) ---")
        for r in crashes[:15]:
            snippet = r.case.code.strip().replace("\n", "\\n")[:160]
            print(f"  [CRASH] {r.case.name} ({r.case.category}) rc={r.rc} {r.detail}")
            print(f"          code: {snippet}")

    if timeouts:
        print("\n--- TIMEOUTS (sample up to 10) ---")
        for r in timeouts[:10]:
            snippet = r.case.code.strip().replace("\n", "\\n")[:160]
            print(f"  [TIMEOUT] {r.case.name} ({r.case.category}) {r.detail}")
            print(f"            code: {snippet}")

    if fails:
        print("\n--- FAILURES (sample up to 25) ---")
        for r in fails[:25]:
            out_line = " | ".join(line.strip() for line in r.output.strip().splitlines()[:3])[:180]
            code_snip = r.case.code.strip().replace("\n", "\\n")[:140]
            print(f"  [FAIL] {r.case.name} ({r.case.category}) {r.detail}")
            print(f"         code: {code_snip}")
            if out_line:
                print(f"         out : {out_line}")

    return 0 if (not crashes and not timeouts and not fails) else 1


if __name__ == "__main__":
    sys.exit(main())
