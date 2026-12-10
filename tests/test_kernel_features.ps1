$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\kernel_feat_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Run-KernelTest {
    param(
        [string]$Name,
        [string]$Code,
        [int]$ExpectedExit,
        [string]$ExtraFlags = "-O2"
    )
    $srcPath = Join-Path $tmpDir "$Name.rca"
    $exePath = Join-Path $tmpDir "$Name.exe"
    Set-Content -Path $srcPath -Value $Code -Encoding ASCII

    & $roca build $srcPath -o $exePath $ExtraFlags
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $Name : derleme basarisiz (kod=$LASTEXITCODE)" -ForegroundColor Red
        $script:failed++
        return
    }

    & $exePath
    $rc = $LASTEXITCODE
    if ($rc -eq $ExpectedExit) {
        Write-Host "[PASS] $Name (exit=$rc)" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $Name : beklenen=$ExpectedExit, alinan=$rc" -ForegroundColor Red
        $script:failed++
    }
}

# 1. fn pointer: degisken + struct alani callback + coklu arguman (-O0 ve -O2)
$fnPtrCode = @'
type BinOp = fn(i64, i64) -> i64
type ManyOp = fn(i64, i64, i64, i64, i64, i64) -> i64

fn add2(a: i64, b: i64) -> i64 {
    return a + b
}

fn mul2(a: i64, b: i64) -> i64 {
    return a * b
}

fn sum6(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64) -> i64 {
    return a + b + c + d + e + f
}

struct Handler {
    op: BinOp
    bias: i64
}

fn apply(cb: BinOp, x: i64, y: i64) -> i64 {
    return cb(x, y)
}

fn main() -> i32 {
    let f1: BinOp = add2
    let r1: i64 = f1(10, 5)
    let h: Handler = Handler { op: mul2, bias: 3 }
    let r2: i64 = h.op(4, 5) + h.bias
    let r3: i64 = apply(add2, r1, r2)
    let f6: ManyOp = sum6
    let r4: i64 = f6(1, 2, 3, 4, 5, 6)
    return (r3 + r4) as i32
}
'@
# r1 = 15, r2 = 23, r3 = 38, r4 = 21 -> 59
Run-KernelTest -Name "fn_ptr_O0" -Code $fnPtrCode -ExpectedExit 59 -ExtraFlags "-O0"
Run-KernelTest -Name "fn_ptr_O2" -Code $fnPtrCode -ExpectedExit 59 -ExtraFlags "-O2"

# 2. union + type alias + ifade ici if/else
$unionIfExprCode = @'
type Word = u32

union RegVal {
    full: u64
    low: Word
}

fn main() -> i32 {
    let mut r: RegVal
    r.full = 0x000000010000002A
    let lo: u32 = r.low
    let bonus: i32 = if lo == 42 { 10 } else { 99 }
    let cond: bool = false
    let sub_val: i32 = if cond { 5 } else { 2 }
    return (lo as i32) + bonus - sub_val
}
'@
# 42 + 10 - 2 = 50
Run-KernelTest -Name "union_type_ifexpr_O0" -Code $unionIfExprCode -ExpectedExit 50 -ExtraFlags "-O0"
Run-KernelTest -Name "union_type_ifexpr_O2" -Code $unionIfExprCode -ExpectedExit 50 -ExtraFlags "-O2"

# 3. 64-bit ve sub atomik intrinsics
$atomicCode = @'
fn main() -> i32 {
    let mut val64: u64 = 100
    atomic_store_u64(&val64, 1000)
    let v1: u64 = atomic_load_u64(&val64)
    let prev_add64: u64 = atomic_add_u64(&val64, 250)
    let prev_sub64: u64 = atomic_sub_u64(&val64, 50)
    let cas_ok64: bool = atomic_cas_u64(&val64, 1200, 77)
    let cas_fail64: bool = atomic_cas_u64(&val64, 999, 88)
    let final64: u64 = atomic_load_u64(&val64)

    let mut val32: u32 = 40
    let prev_sub32: u32 = atomic_sub_u32(&val32, 15)
    let final32: u32 = atomic_load_u32(&val32)

    if v1 != 1000 {
        return 1
    }
    if prev_add64 != 1000 {
        return 2
    }
    if prev_sub64 != 1250 {
        return 3
    }
    if not cas_ok64 or cas_fail64 {
        return 4
    }
    if final64 != 77 {
        return 5
    }
    if prev_sub32 != 40 or final32 != 25 {
        return 6
    }
    return (final64 as i32) + (final32 as i32)
}
'@
# 77 + 25 = 102
Run-KernelTest -Name "atomic_u64_sub_O0" -Code $atomicCode -ExpectedExit 102 -ExtraFlags "-O0"
Run-KernelTest -Name "atomic_u64_sub_O2" -Code $atomicCode -ExpectedExit 102 -ExtraFlags "-O2"

# 4. Freestanding arctian-x64 ELF64 .o testi (SysV ABI: fn ptr + atomic_u64 + atomic_sub)
$elfSrc = Join-Path $tmpDir "arctian_kernel_feat.rca"
$elfObj = Join-Path $tmpDir "arctian_kernel_feat.o"
$elfCode = @'
type Handler = fn(u64, u64, u64, u64, u64, u64, u64) -> u64

fn helper(a: u64, b: u64, c: u64, d: u64, e: u64, f: u64, g: u64) -> u64 {
    return a + b + c + d + e + f + g
}

fn kernel_entry(ptr64: *u64, ptr32: *u32) -> u64 {
    let h: Handler = helper
    let s: u64 = h(1, 2, 3, 4, 5, 6, 7)
    atomic_store_u64(ptr64, s)
    let old64: u64 = atomic_sub_u64(ptr64, 8)
    let _old32: u32 = atomic_sub_u32(ptr32, 1)
    let _ok: bool = atomic_cas_u64(ptr64, 20, 99)
    return old64
}
'@
Set-Content -Path $elfSrc -Value $elfCode -Encoding ASCII
& $roca build $elfSrc --target arctian-x64 -O2 -o $elfObj
if ($LASTEXITCODE -eq 0 -and (Test-Path $elfObj)) {
    $bytes = [System.IO.File]::ReadAllBytes((Resolve-Path $elfObj).Path)
    if ($bytes.Length -gt 64 -and $bytes[0] -eq 0x7F -and $bytes[1] -eq 0x45 -and $bytes[2] -eq 0x4C -and $bytes[3] -eq 0x46) {
        Write-Host "[PASS] arctian_kernel_feat ELF64 .o uretildi ($($bytes.Length) bayt)" -ForegroundColor Green
        $passed++
    } else {
        Write-Host "[FAIL] arctian_kernel_feat ELF64 baslik hatali" -ForegroundColor Red
        $failed++
    }
} else {
    Write-Host "[FAIL] arctian_kernel_feat derleme basarisiz (kod=$LASTEXITCODE)" -ForegroundColor Red
    $failed++
}

Remove-Item -Recurse -Force $tmpDir

Write-Host ""
Write-Host "Kernel Features Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -gt 0) {
    exit 1
}
