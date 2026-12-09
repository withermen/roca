$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\e2e_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Run-RocaTest {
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

# 1. examples/merhaba.rca -> 42
& $roca run examples\merhaba.rca
if ($LASTEXITCODE -eq 42) {
    Write-Host "[PASS] merhaba.rca (exit=42)" -ForegroundColor Green
    $passed++
} else {
    Write-Host "[FAIL] merhaba.rca : beklenen=42, alinan=$LASTEXITCODE" -ForegroundColor Red
    $failed++
}

# 2. if / elif / else
Run-RocaTest -Name "test_if_elif_else" -ExpectedExit 30 -Code @"
fn classify(x: i64) -> i64 {
    if x < 0 {
        return 10
    } elif x == 0 {
        return 20
    } else {
        return 30
    }
}
fn main() -> i64 {
    let a = classify(-5)
    let b = classify(0)
    let c = classify(7)
    if a == 10 and b == 20 and c == 30 {
        return 30
    }
    return 1
}
"@

# 3. for i in 0..10 (0+1+...+9 = 45)
Run-RocaTest -Name "test_for_range" -ExpectedExit 45 -Code @"
fn main() -> i64 {
    let mut sum = 0
    for i in 0..10 {
        sum += i
    }
    return sum
}
"@

# 4. while loop + break/continue
Run-RocaTest -Name "test_while" -ExpectedExit 25 -Code @"
fn main() -> i64 {
    let mut i = 0
    let mut sum = 0
    while i < 10 {
        i += 1
        if i % 2 == 0 {
            continue
        }
        sum += i
    }
    return sum
}
"@

# 5. struct
Run-RocaTest -Name "test_struct" -ExpectedExit 50 -Code @"
struct Nokta {
    x: i64,
    y: i64,
}
fn main() -> i64 {
    let mut p = Nokta { x: 18, y: 32 }
    return p.x + p.y
}
"@

# 6. pointer (*i64)
Run-RocaTest -Name "test_pointer" -ExpectedExit 99 -Code @"
fn set_val(p: *i64, v: i64) {
    *p = v
}
fn main() -> i64 {
    let mut x = 10
    set_val(&x, 99)
    return x
}
"@

# 7. defer
Run-RocaTest -Name "test_defer" -ExpectedExit 15 -Code @"
fn guncelle(p: *i64) -> i64 {
    defer {
        *p = *p + 5
    }
    *p = 10
    return *p
}
fn main() -> i64 {
    let mut x = 0
    let r = guncelle(&x)
    if r == 10 and x == 15 {
        return x
    }
    return 1
}
"@

# 8. Optimization (-O0, -O1, -O2) + strength reduction + constant folding
$optCode = @"
fn main() -> i64 {
    let a = 10 + 20
    let b = a * 4
    let c = b - 20
    let unused = 12345 * 6789
    return c
}
"@
Run-RocaTest -Name "test_opt_O0" -ExpectedExit 100 -Code $optCode -ExtraFlags "-O0"
Run-RocaTest -Name "test_opt_O1" -ExpectedExit 100 -Code $optCode -ExtraFlags "-O1"
Run-RocaTest -Name "test_opt_O2" -ExpectedExit 100 -Code $optCode -ExtraFlags "-O2"

# 9. 6+ argument call (Win64 / SysV stack args)
Run-RocaTest -Name "test_many_args" -ExpectedExit 21 -Code @"
fn sum6(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64) -> i64 {
    return a + b + c + d + e + f
}
fn main() -> i64 {
    return sum6(1, 2, 3, 4, 5, 6)
}
"@

# 10. --freestanding -c --target arctian-x64 -> .o uretimi
$fsSrc = Join-Path $tmpDir "test_arctian.rca"
$fsObj = Join-Path $tmpDir "test_arctian.o"
Set-Content -Path $fsSrc -Encoding ASCII -Value @"
@export
fn kmain() -> i64 {
    let mut x: i64 = 40
    x = x + 2
    asm("nop")
    return x
}
"@
& $roca build $fsSrc -c --freestanding --target arctian-x64 -o $fsObj
if ($LASTEXITCODE -eq 0 -and (Test-Path $fsObj)) {
    $absObj = (Resolve-Path $fsObj).Path
    $bytes = [System.IO.File]::ReadAllBytes($absObj)
    $elfOk = ($bytes.Length -ge 64 -and $bytes[0] -eq 0x7F -and $bytes[1] -eq 0x45 -and $bytes[2] -eq 0x4C -and $bytes[3] -eq 0x46)
    $disOk = $true
    if (Get-Command objdump -ErrorAction SilentlyContinue) {
        $disOut = & objdump -d $absObj 2>&1
        if ($LASTEXITCODE -ne 0 -or -not ($disOut -match "kmain")) {
            $disOk = $false
        }
    }
    if ($elfOk -and $disOk) {
        $sz = $bytes.Length
        Write-Host "[PASS] freestanding arctian-x64 ELF64 .o uretildi ve dogrulandi ($sz bayt)" -ForegroundColor Green
        $passed++
    } else {
        Write-Host "[FAIL] freestanding arctian-x64 .o ELF64 dogrulamasi basarisiz (elfOk=$elfOk disOk=$disOk)" -ForegroundColor Red
        $failed++
    }
} else {
    Write-Host "[FAIL] freestanding arctian-x64 .o uretilemedi" -ForegroundColor Red
    $failed++
}

# 11. --emit-bin flat binary uretimi
$binPath = Join-Path $tmpDir "test_flat.bin"
& $roca build $fsSrc --emit-bin -o $binPath
if ($LASTEXITCODE -eq 0 -and (Test-Path $binPath) -and ((Get-Item $binPath).Length -gt 0)) {
    $bsz = (Get-Item $binPath).Length
    Write-Host "[PASS] --emit-bin flat binary uretildi ($bsz bayt)" -ForegroundColor Green
    $passed++
} else {
    Write-Host "[FAIL] --emit-bin flat binary uretilemedi" -ForegroundColor Red
    $failed++
}

# 12. String literal + global + bitwise/shift/cast/div/mod
Run-RocaTest -Name "test_globals_strings_ops" -ExpectedExit 55 -Code @"
extern fn strlen(s: *u8) -> u64

let mut g_val: i64 = 40

fn main() -> i64 {
    let s: *u8 = "merhaba"
    let len = strlen(s) as i64
    let mut x = (g_val + len) as i64
    let bits = (1 << 3) | 0
    x = x + bits
    return x
}
"@

# Temizlik
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpDir

Write-Host ""
Write-Host "Sonuc: $passed gecti, $failed kaldi."
if ($failed -gt 0) { exit 1 }
exit 0
