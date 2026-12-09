$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\match_spinlock_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Run-RocaTest {
    param(
        [string]$Name,
        [string]$Code,
        [int]$ExpectedExit
    )
    $srcPath = Join-Path $tmpDir "$Name.rca"
    Set-Content -Path $srcPath -Value $Code -Encoding ASCII

    & $roca run $srcPath
    $rc = $LASTEXITCODE
    if ($rc -eq $ExpectedExit) {
        Write-Host "[PASS] $Name (exit=$rc)" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $Name : beklenen=$ExpectedExit, alinan=$rc" -ForegroundColor Red
        $script:failed++
    }
}

# 1. match deyimi testi (blok kollar, tek deyimli kol, '_' joker, 'else' joker, dusme durumu)
Run-RocaTest -Name "test_match_basic" -ExpectedExit 0 -Code @"
fn classify(deger: i64) -> i64 {
    let mut sonuc: i64 = 0
    match deger {
        1 => { sonuc = 10 }
        2 => sonuc = 20
        3 => {
            sonuc = 30
        }
        _ => { sonuc = 99 }
    }
    return sonuc
}

fn classify_else(x: i64) -> i64 {
    match x {
        5 => return 50
        10 => return 100
        else => return -1
    }
    return 0
}

fn main() -> i64 {
    if classify(1) != 10 { return 1 }
    if classify(2) != 20 { return 2 }
    if classify(3) != 30 { return 3 }
    if classify(42) != 99 { return 4 }

    if classify_else(5) != 50 { return 5 }
    if classify_else(10) != 100 { return 6 }
    if classify_else(7) != -1 { return 7 }

    // Joker kolu olmadan eslesmezse hicbir kol calismamali
    let mut k: i64 = 77
    match 4 {
        1 => k = 1
        2 => k = 2
    }
    if k != 77 { return 8 }

    return 0
}
"@

# 2. std.core.spinlock calistirma testi
Run-RocaTest -Name "test_spinlock_run" -ExpectedExit 0 -Code @"
import std.core.spinlock

fn main() -> i64 {
    let mut lock: SpinLock
    spin_init(&lock)
    if lock.next != (0 as u32) or lock.owner != (0 as u32) {
        return 1
    }

    if not spin_trylock(&lock) {
        return 2
    }
    // Kilit tutulurken tekrar trylock basarisiz olmali
    if spin_trylock(&lock) {
        return 3
    }

    spin_unlock(&lock)
    if lock.owner != (1 as u32) or lock.next != (1 as u32) {
        return 4
    }

    spin_lock(&lock)
    if lock.next != (2 as u32) or lock.owner != (1 as u32) {
        return 5
    }
    spin_unlock(&lock)
    if lock.owner != (2 as u32) {
        return 6
    }

    return 0
}
"@

# 3. std/core/spinlock.rca -> freestanding arctian-x64 ELF64 .o derleme testi
$spinObj = Join-Path $tmpDir "spinlock.o"
if (Test-Path $spinObj) { Remove-Item $spinObj -Force }

& $roca --freestanding --target arctian-x64 -c "std\core\spinlock.rca" -o $spinObj
$rc = $LASTEXITCODE
if ($rc -eq 0 -and (Test-Path $spinObj)) {
    $absSpinObj = (Resolve-Path $spinObj).Path
    $bytes = [System.IO.File]::ReadAllBytes($absSpinObj)
    if ($bytes.Length -ge 64 -and $bytes[0] -eq 0x7F -and $bytes[1] -eq 0x45 -and $bytes[2] -eq 0x4C -and $bytes[3] -eq 0x46 -and $bytes[4] -eq 2) {
        Write-Host "[PASS] spinlock_elf64_obj (size=$($bytes.Length) bytes)" -ForegroundColor Green
        $passed++
    } else {
        Write-Host "[FAIL] spinlock_elf64_obj : Gecersiz ELF64 basligi" -ForegroundColor Red
        $failed++
    }
} else {
    Write-Host "[FAIL] spinlock_elf64_obj : Derleme basarisiz (exit=$rc)" -ForegroundColor Red
    $failed++
}

Write-Host ""
Write-Host "Sonuc: $passed gecti, $failed kaldi."
if ($failed -gt 0) { exit 1 }
exit 0
