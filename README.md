<p align="center">
  <img src="assets/roca-logo.jpeg" alt="Roca Programming Language" width="360">
</p>

<h1 align="center">The Roca Programming Language (<code>v0.2.2</code>)</h1>

<p align="center">
  <strong>Security-first, zero-GC, direct machine-code systems programming language</strong><br>
  x86_64 (Linux SysV &amp; Windows x64) &bull; ARM64 (AArch64) &bull; Stage-3 Reproducible Self-Hosted &bull; Apache-2.0
</p>

---

**Roca** (`.rca`) is a low-level systems programming language with Python-like readability, zero garbage collection, and a **direct machine-code compiler** (no intermediate `.s` assembly files or external assembler required). Built for desktop systems software and bare-metal OS kernels (including **Arctian OS**), Roca targets **x86_64 (AMD64)** and **ARM64 (AArch64)** with a **bit-identical Stage-3 self-hosted** compiler.

* **Pure-Roca Self-Hosted Compiler (`v0.2`):** All safety, type-system, value-range proof, constant-time cryptography, ABI, and binary hardening features in `v0.2` are implemented purely in Roca ([`selfhost/src/`](selfhost/src/)) and bootstrapped `Stage-1 → Stage-2 → Stage-3` with **bit-identical (`Stage-2 == Stage-3`)** object output.
* **Direct Machine Code + Binary Hardening:** Emits **ELF64 `.o`** (`.note.GNU-stack` non-executable stack, `.note.gnu.property` Intel CET IBT / AArch64 BTI, `endbr64` / `bti c` landing pads, Linux x64 `%fs:0x28` stack canaries, DWARF `.debug_line`), **PE/COFF `.obj`** (Win64), and raw flat **`.bin`** without an external assembler.
* **Strict `safe` / `unsafe` Boundary & Sound Safety Engine:** Raw `*T` dereferences/indexing, `int as *T`, inline `asm`, `extern "C"`, `union`, `static mut`, and privileged hardware intrinsics are restricted to explicit `unsafe` blocks; `--forbid-unsafe` and `roca.pkg` (`allow_unsafe = false`) enforce zero-unsafe modules.
* **Zero Silent UB + Value-Range Proof Engine:** Checked overflow by default on `+`/`-`/`*` (with explicit wrapping `+%`/`-%`/`*%` and saturating `+|`/`-|`/`*|`), runtime bounds/division traps (`ud2` / `brk #0`), and zero-cost static proof elimination via range types (`u64[0..7]`), non-zero types (`i64 != 0`), and `for i in 0..N` (`--strict-proof`).
* **Constant-Time Cryptography (`secret T`):** Branching, array indexing, division, and implicit declassification on `secret` data are compile-time errors; secret locals are automatically zeroized on scope exit (`rep stosb` / zeroize loop).
* **Formal Specification:** See [SPEC.md](SPEC.md) for the complete language, memory safety, and security specification.

---

## Quick Start

### 1. Prebuilt Installers (Recommended)

Prebuilt packages for **Debian/Ubuntu (`.deb`)** and **Windows x64 (`.exe`)** are published on the [GitHub Releases](https://github.com/withermen/roca/releases) page:

* **Debian / Ubuntu (`x86_64`):**
  ```bash
  sudo dpkg -i roca_0.2.2_amd64.deb
  roca --version
  ```
* **Windows (`x86_64`):** Download and run `roca-0.2.2-win64-setup.exe`. It installs `roca.exe` + `std\` into `%LOCALAPPDATA%\Roca` and adds it to your user `PATH`.

> [!NOTE]
> **Windows SmartScreen ("Windows protected your PC"):**
> Roca is an independent, community-driven open-source project and does not currently have a paid commercial code-signing certificate. Because of this, Windows Defender SmartScreen will show a *"Windows protected your PC"* popup on unsigned `.exe` downloads — this is completely normal for independent open-source binaries.
>
> You can verify the SHA-256 checksum listed in the release notes (`certutil -hashfile roca-0.2.2-win64-setup.exe SHA256`), then click **More info → Run anyway** (or build directly from source below).

### 2. Build from Source (`Stage-1` → `Stage-2` → `Stage-3`)
```bash
# Stage-0: Build the frozen C11 v0.1 bootstrap compiler
make

# Stage-1: Frozen v0.1 bootstrap -> Pure-Roca v0.2 Stage-1
./build/roca build selfhost/src/main.rca --target linux-x64 -O2 -c -o build/roca_v02_s1.o
gcc -no-pie build/roca_v02_s1.o -o build/roca_v02_stage1

# Stage-2: v0.2 Stage-1 compiles itself (zero linker warnings!)
./build/roca_v02_stage1 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s2.o
gcc -no-pie build/roca_v02_s2.o -o build/roca_v02_stage2

# Stage-3: v0.2 Stage-2 compiles itself again and proves Stage-2 == Stage-3 bit-identity
./build/roca_v02_stage2 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s3.o
gcc -no-pie build/roca_v02_s3.o -o build/roca_v02_stage3
./build/roca_v02_stage3              # Built-in v0.2 security + SHA-256 + ELF64/COFF/ARM64 self-test
sha256sum build/roca_v02_s2.o build/roca_v02_s3.o
```

### 3. Check and Compile Safe Roca `v0.2` Code
```bash
# 100% safe (zero-unsafe) verification + static proof telemetry
./build/roca_v02_stage3 check std/core/result.rca --forbid-unsafe

# Compile a hardened ELF64 object file and link (zero executable-stack warnings)
./build/roca_v02_stage3 build program.rca --target linux-x64 -O2 -o program.o
gcc -no-pie program.o -o program

# Pure-Roca FIPS 180-4 SHA-256 digest (for roca.pkg integrity locking)
./build/roca_v02_stage3 hash program.rca
```

---

## Table of Contents
1. [CLI Usage and Security Policies](#cli-usage-and-security-policies)
2. [Language Reference](#language-reference)
   - [Variables, `static`, Constants, and Type Aliases](#variables-static-constants-and-type-aliases)
   - [Data Types](#data-types)
   - [Control Flow, `if` Expressions, and `match`](#control-flow-if-expressions-and-match)
   - [Resource Cleanup with `defer`](#resource-cleanup-with-defer)
   - [Functions, `extern "C"`, and Function Pointers](#functions-extern-c-and-function-pointers)
   - [`struct`, `union`, `enum`, and Decorators](#struct-union-enum-and-decorators)
   - [Inline Assembly (`asm`) and Hardware Intrinsics](#inline-assembly-asm-and-hardware-intrinsics)
   - [Module System (`import`)](#module-system-import)
3. [Compile-Time Safety Analysis](#compile-time-safety-analysis)
4. [Standard Libraries and `rocaui`](#standard-libraries-and-rocaui)
5. [Compiler Architecture (C11 Bootstrap and Self-Host)](#compiler-architecture-c11-bootstrap-and-self-host)
6. [Editor, LSP, and Installer Support](#editor-lsp-and-installer-support)
7. [Tests, Security Audits, QEMU, and Benchmarks](#tests-security-audits-qemu-and-benchmarks)
8. [License and Notes](#license-and-notes)

---

## CLI Usage and Security Policies

```text
roca build <file.rca> [options]    Generate hardened machine code (.o / .obj / .bin)
roca check <file.rca> [options]    Run type, safety, and proof analysis without codegen
roca hash  <file>                  Print pure-Roca FIPS 180-4 SHA-256 digest
roca help | --help | -h            Display help information
roca --version                     Print compiler version (roca-selfhost 0.2.2)
```

| Option | Description |
| :--- | :--- |
| `-o <output>` | Set the output file path |
| `--target <target>` | `host`, `linux-x64`, `arctian-x64`, `arctian-arm64`, `linux-arm64`, `win-x64` |
| `--forbid-unsafe` | Forbid all `unsafe` blocks, `unsafe fn`, and `extern` declarations (`R0100`) |
| `--strict-proof` | Turn statically unproven dynamic bounds/division checks into compile errors (`R0121`/`R0123`) |
| `--freestanding` / `--no-canary` | Disable TLS `%fs:0x28` stack canaries for bare-metal kernels |
| `--legacy-unsafe` | Backward-compatibility mode for `v0.1` bootstrap sources |
| `--emit-bin` | Emit raw flat machine code (`.bin`) |
| `--no-safety` | Disable compile-time/runtime safety checks (benchmarking only; blocked when `roca.pkg` sets `allow_unsafe = false`) |
| `-O0` / `-O1` / `-O2` | Optimization level (default: `-O2`) |

**Examples:**
```bash
# Arctian OS x86_64 bare-metal kernel object file
./build/roca_v02_stage3 build examples/arctian_kernel/gdt.rca --freestanding --legacy-unsafe --target arctian-x64 -o build/gdt.o

# Arctian OS ARM64 (AArch64) kernel object file (.note.GNU-stack + .note.gnu.property BTI + bti c)
./build/roca_v02_stage3 build tests/qemu_arm64/kernel.rca --freestanding --legacy-unsafe --target arctian-arm64 -o build/kernel_arm64.o
```

---

## Language Reference

### Variables, `static`, Constants, and Type Aliases
* Semicolons (`;`) are optional; newlines terminate statements.
* `let` bindings are **immutable** by default; use `mut` for mutable locals and `static mut` (inside `unsafe`) for persistent function-local state.

```roca
const PAGE_SIZE: u64 = 4096
type PhysAddr = u64

fn next_id() -> u64 {
    unsafe {
        static mut counter: u64 = 0
        counter += 1
        return counter
    }
}
```

### Data Types

| Category | Types |
| :--- | :--- |
| **Signed Integers** | `i8`, `i16`, `i32`, `i64` |
| **Unsigned Integers** | `u8`, `u16`, `u32`, `u64`, `usize` |
| **Floating-Point (SSE2 / NEON)** | `f32`, `f64` (IEEE 754 NaN-safe) |
| **Boolean / Void** | `bool` (`true` / `false`), `void` |
| **References / Pointers / Arrays / Slices** | `&T`, `&mut T`, `*T`, `*volatile T`, `[N]T`, `[]T` |
| **Refinement & Security Types** | `u64[lo..hi]`, `i64 != 0`, `secret T` |
| **Function Pointers** | `fn(T1, T2) -> Ret` |
| **User-Defined Types** | `struct`, `union`, `enum` (unit and tagged payload enums) |

Large `struct` value copies (`let y = x`, `z = y`) are lowered directly via width-aware `GEP + LOAD + STORE` loops (zero `memcpy` dependency, safe for non-multiple-of-8 `@packed` structs).

### Control Flow, `if` Expressions, and `match`
```roca
if x > 10 and y != 0 {
    x -= 1
} elif x == 10 or not ready {
    x += 2
} else {
    x = 0
}

let largest = if a > b { a } else { b }

for i in 0..10 {
    total += i
}
for i in 1..=5 {
    product *= i
}

match irq_no {
    0 => tick_handler()
    1 => kbd_handler()
    _ => default_handler()
}
```

> **Note:** Write `and` / `or` expressions on a single line (short-circuit evaluation is safe for guards such as `p != null and p.field`).

### Resource Cleanup with `defer`
Deferred statements execute in **LIFO** order on every scope exit (`return`, `break`, `continue`, and normal fallthrough):
```roca
fn critical_section(lock: *SpinLock) -> i64 {
    spin_lock(lock)
    defer spin_unlock(lock)
    return 1
}
```

### Functions, `extern "C"`, and Function Pointers
```roca
unsafe extern "C" fn puts(s: *u8) -> i32

type BdevReadFn = fn(*void, u64, u32, *void) -> i32

struct BdevOps {
    read: BdevReadFn
    ctx: *void
}
```

### `struct`, `union`, `enum`, and Decorators
* `@packed`: 1-byte packing (GDT/IDT/hardware descriptors).
* `@align(N)`: Align to an `N`-byte boundary (e.g. `@align(4096)`).
* `@linear`: Linear resource type that must be explicitly consumed before scope exit or overwrite.
* `@must_use`: Disallow silently discarding a function's return value.
* `@requires(cond)`: Function precondition verified at runtime.
* `@export`: Export symbol globally.
* `@inline`: Hint to inline at call sites.
* `@section("...")`: Place symbol in a custom ELF/COFF section.
* `@likely` / `@unlikely`: Branch probability hint.

```roca
@packed
struct GdtEntry {
    limit_low: u16
    base_low: u16
    base_mid: u8
    access: u8
    granularity: u8
    base_high: u8
}

union RegValue {
    raw: u64
    low32: u32
}
```

### Inline Assembly (`asm`) and Hardware Intrinsics
* **x86_64 `asm`:** `cli`, `sti`, `hlt`, `nop`, `pause`, `swapgs`, `lfence`, `mfence`, `sfence`, `syscall`, `iretq`, `ud2`, plus operand binding (`%0..%3` → `rax, rcx, rdx, r8`). Unknown mnemonics are rejected at compile time.
* **ARM64 `asm`:** `nop`, `yield`, `wfe`, `wfi`, `sev`, `sevl`, `isb`, `isb sy`, `clrex`, `dmb` (`sy`/`ish`/`ishst`/`ishld`), `dsb` (`sy`/`ish`/`ishst`), `msr daifset, #2`, `msr daifclr, #2`, `eret`, `svc #0`, `brk #0`. Unknown mnemonics are rejected at compile time.
* **Atomics:** `atomic_load/store/add/sub/cas_u32` and `atomic_load/store/add/sub/cas_u64`.
* **Port I/O & CPU:** `inb/w/l`, `outb/w/l`, `rdtsc`, `rdmsr`, `wrmsr`, `read/write_cr0/2/3/4`, `invlpg`, `lgdt`, `lidt`, `ltr`, `sgdt`, `sidt`, `swapgs`, `fxsave`, `fxrstor`, `rdfsbase`, `wrfsbase`, `irq_save`, `irq_restore`, `cpuid_eax/b/c/d`, `xgetbv`, `xsetbv`.

### Module System (`import`)
```roca
import std.core.mem
import std.core.cpu
```
Protected against circular imports, duplicate imports, and path traversal.

---

## Compile-Time Safety Analysis

Runs with **zero runtime overhead** and is enabled by default:
* **Use-after-free (UAF)** and **double-free** detection (including interprocedural `FnSummary`, alias tracking, and `defer free(p)` conflicts)
* **Dangling reference / pointer escape** (`&local`, `&param`, `&local.field`, `&local_arr[i]` escaping via `return`, globals, or out-parameters)
* **Definite initialization** across all control-flow paths (`R0103`)
* **Null pointer dereference** with null-guard path narrowing
* **Compile-time & runtime division-by-zero / overflow protection** (`/` and `/=`, `INT_MIN / -1`, checked narrow & 64-bit arithmetic)
* **Static & dynamic array bounds checking** with value-range interval proofs
* **`@linear` resource leak & overwrite detection** (`R0105`)
* **Constant-time `secret` taint enforcement** (`R0130` / `R0204`)

---

## Standard Libraries and `rocaui`

* **`std/core/`** (zero-libc, bare-metal, all 8 modules pass strict `v0.2` `roca check`):
  * `mem.rca`: `mem_copy`, `mem_move`, `mem_set`, `mem_zero`, `mem_cmp`
  * `str.rca`: `str_len`, `str_cmp`, `str_ncmp`, `str_chr`, `u64_to_hex`, `i64_to_dec`
  * `bits.rca`: `align_up/down`, `is_pow2`, `min/max/clamp_u64`, `bswap16/32/64`, `rotl64/rotr64`, `bits_extract/insert/test/set/clear`
  * `cpu.rca`: `irq_disable/enable`, `cpu_halt/pause`, `cpu_mfence/lfence/sfence`, `mmio_read/write8..64`
  * `spinlock.rca`: `SpinLock`, `spin_init`, `spin_lock`, `spin_unlock`, `spin_trylock`
  * `safe_lock.rca`: `SafeMutexI64`, `MutexGuardI64` (`@linear` RAII lock guard)
  * `result.rca`: `ResultI64` (`--forbid-unsafe` clean tagged result type)
  * `fmt.rca`: `FmtBuf` (dependency-free bare-metal string formatter)
* **`std/mobile/`**: `touch.rca`, `ui.rca`, `wlf.rca`
* **`libs/rocaui/`**: OS-independent, CSS-inspired bare-metal UI library (rounded rectangle renderer, 5x7 + Turkish bitmap font, ARGB8888 alpha blending, hover/press/click/focus/keyboard events).
* **`examples/arctian_kernel/`**: `gdt.rca`, `idt.rca`, `pic.rca`, `paging.rca`, `blockdev.rca`, `isr.rca`.

---

## Compiler Architecture (C11 Bootstrap and Self-Host)

```text
[.rca Source] -> Lexer -> Parser (AST) -> Sema -> Safety -> Roca IR -> Optimizer (-O1/-O2)
                                                                          ├── mc_x64   -> ELF64 .o (+CET IBT, DWARF) / PE/COFF .obj / .bin
                                                                          └── mc_arm64 -> ELF64 .o (EM_AARCH64=183, +BTI) / .bin
```

| Layer | C11 Bootstrap (`src/`) | Pure-Roca Self-Host (`selfhost/src/`) |
| :--- | :--- | :--- |
| Memory & Arena | libc `malloc`/`free` | `mem.rca` (`ShArena`, `ShBuf`, string/FNV-1a) |
| Token & Lexer | `lexer.c` | `token.rca`, `lexer.rca` (exact 18-digit `f64`, overflow validation) |
| AST & Parser | `ast.c`, `parser.c` | `ast.rca`, `parser.rca` |
| Sema & Safety | `sema.c`, `safety.c` | `sema.rca`, `safety.rca` (interval proofs, `@linear`, `secret`, `FnSummary`) |
| IR & Optimizer | `ir.c`, `opt.c` | `ir.rca`, `opt.rca` (inlining, TCO, LICM, NaN-safe folding, copy prop, DCE) |
| x86_64 Backend | `mc_x64.c` | `mc_x64.rca` (SysV AMD64 & Win64 FP/GPR ABI, SSE2 `f32`/`f64`, DWARF `.debug_line`, CET IBT, ELF64 & PE/COFF) |
| ARM64 Backend | `mc_arm64.c` | `mc_arm64.rca` (AAPCS64 GPR/FP/stack ABI, NEON `f32`/`f64`, barriers, atomics, BTI, ELF64 `EM_AARCH64=183`) |
| Package & CLI | `pkg.c`, `main.c` | `pkg.rca`, `main.rca` (recursive multi-file `import`, `roca.pkg` SHA-256 lock, 512 MB dynamic arena) |

> **Reproducible Stage-3 Self-Hosting:** `build/roca` → `build/roca_v02_stage1` → `build/roca_v02_stage2` → `build/roca_v02_stage3` (`sha256sum build/roca_v02_s2.o build/roca_v02_s3.o` is bit-for-bit identical).
> The original C11 bootstrap snapshot is archived in `bootstrap/` and tagged as `v0.1.0-bootstrap`.

---

## Editor, LSP, and Installer Support

* **VS Code extension:** [`editors/vscode/`](editors/vscode/) (`package.json`, `language-configuration.json`, `syntaxes/roca.tmLanguage.json`).
* **LSP server:** [`editors/lsp/roca_lsp.py`](editors/lsp/roca_lsp.py) (stdio JSON-RPC live diagnostics backed by `roca check`).
* **Installers & packaging:** [`installer/`](installer/) includes a Windows dark-theme Win32 GUI installer (`win_installer.c`), Linux CLI/GTK installer (`install_linux.sh`, `linux_installer.c`), Debian/Ubuntu `.deb` builder (`build_linux_pkgs.sh`), and Arch Linux `PKGBUILD` (`installer/arch/PKGBUILD`).

---

## Tests, Security Audits, QEMU, and Benchmarks

### Pure-Roca `v0.2` Test Suites (Linux / Stage-3)
```bash
# Built-in Stage-3 self-test (ELF64 x64, PE/COFF Win64, ELF64 ARM64, SHA-256, safety)
./build/roca_v02_stage3

# v0.2 security, safety, constant-time, proof, and supply-chain suite (49/49)
python3 tests/test_v02_security.py

# v0.2 compiler & backend regression suite (36/36)
python3 tests/test_v02_bugfixes.py

# v0.2.2 deep audit regression suite — x86_64/Win64/ARM64 ABI, sema, safety, IR, stdlib (49/49)
python3 tests/test_v02_audit_fixes.py
```

### Additional Windows / QEMU / Fuzz / Benchmark Suites
```powershell
# Build & legacy regression tests
.\build.ps1
.\tests\test_e2e.ps1
.\tests\test_safety.ps1
.\tests\test_pkg.ps1
.\tests\test_rocaui.ps1
.\tests\test_stdlib.ps1
.\tests\test_match_spinlock.ps1
.\tests\test_float_ergo.ps1
.\tests\test_kernel_features.ps1
.\tests\test_static_interproc.ps1
.\tests\test_extras.ps1

# 1,020-case security, fuzzing, and compiler stress audit (1020/1020 passed, 0 crashes)
python .\tests\security_audit_1000.py

# Bare-metal QEMU boot verifications
.\tests\test_qemu_boot.ps1         # x86_64: ROCA_KERNEL_OK:42
.\tests\test_qemu_arm64_boot.ps1   # AArch64: ROCA_ARM64_OK:42

# Performance benchmark suite (Roca -O2 vs GCC -O2 vs WSL NASM)
.\tests\bench_suite.ps1
```

**Benchmark Results (`tests/bench_suite.ps1`):**

| Benchmark | Roca `-O2` | GCC `-O2` | WSL NASM |
| :--- | ---: | ---: | ---: |
| Tight Loop | 196.0 ms | 201.3 ms | 180.2 ms |
| Fib 38 | 169.8 ms | 102.0 ms | 250.4 ms |
| Primes | 23.9 ms | 25.2 ms | 37.8 ms |
| Float `f64` | 357.0 ms | 111.6 ms | 386.8 ms |

---

## License and Notes
* Licensed under the **Apache License 2.0**. See [LICENSE](LICENSE) for full details (`Copyright 2026 Bekir Kerem Örki`).
* Roca is under active development (`v0.2.2`).
* GitHub Linguist rules can be configured in `.gitattributes` so `.rca` files are highlighted and recognized as **Roca**.
