$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$benchDir = "build\bench_suite"
New-Item -ItemType Directory -Force -Path $benchDir | Out-Null

$benchmarks = @(
    @{
        Name = "1. Tight Loop 200M"
        RocaCode = @"
fn main() -> i64 {
    let mut acc: i64 = 0
    let mut i: i64 = 0
    while i < 200000000 {
        acc = (acc + (i ^ 0x5A5A5A5A)) & 0x7FFFFFFF
        i += 1
    }
    return acc & 0xFF
}
"@
        CCode = @"
#include <stdint.h>
int main(void) {
    int64_t acc = 0;
    for (int64_t i = 0; i < 200000000; i++) {
        acc = (acc + (i ^ 0x5A5A5A5A)) & 0x7FFFFFFF;
    }
    return (int)(acc & 0xFF);
}
"@
    },
    @{
        Name = "2. Recursive Fib 38"
        RocaCode = @"
fn fib(n: i64) -> i64 {
    if n <= 1 {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}

fn main() -> i64 {
    return fib(38)
}
"@
        CCode = @"
#include <stdint.h>
static int64_t fib(int64_t n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}
int main(void) {
    return (int)fib(38);
}
"@
    },
    @{
        Name = "3. Primes <= 100000"
        RocaCode = @"
fn is_prime(n: i64) -> i64 {
    if n < 2 { return 0 }
    if n == 2 { return 1 }
    if n % 2 == 0 { return 0 }
    let mut d: i64 = 3
    while d * d <= n {
        if n % d == 0 {
            return 0
        }
        d += 2
    }
    return 1
}

fn main() -> i64 {
    let mut count: i64 = 0
    let mut n: i64 = 2
    while n <= 100000 {
        count += is_prime(n)
        n += 1
    }
    return count
}
"@
        CCode = @"
#include <stdint.h>
static int64_t is_prime(int64_t n) {
    if (n < 2) return 0;
    if (n == 2) return 1;
    if (n % 2 == 0) return 0;
    for (int64_t d = 3; d * d <= n; d += 2) {
        if (n % d == 0) return 0;
    }
    return 1;
}
int main(void) {
    int64_t count = 0;
    for (int64_t n = 2; n <= 100000; n++) {
        count += is_prime(n);
    }
    return (int)count;
}
"@
    },
    @{
        Name = "4. Float f64 50M"
        RocaCode = @"
fn main() -> i64 {
    let mut sum: f64 = 0.0
    let mut i: i64 = 1
    while i <= 50000000 {
        let x: f64 = i as f64
        sum = sum + (1.0 / (x * x + 1.0))
        i += 1
    }
    return (sum * 1000000.0) as i64
}
"@
        CCode = @"
#include <stdint.h>
int main(void) {
    double sum = 0.0;
    for (int64_t i = 1; i <= 50000000; i++) {
        double x = (double)i;
        sum = sum + (1.0 / (x * x + 1.0));
    }
    return (int)(int64_t)(sum * 1000000.0);
}
"@
    }
)

$results = @()
$allMatch = $true

for ($idx = 0; $idx -lt $benchmarks.Count; $idx++) {
    $b = $benchmarks[$idx]
    $tag = "b$($idx + 1)"
    $rcaPath = Join-Path $benchDir "$tag.rca"
    $cPath   = Join-Path $benchDir "$tag.c"
    $rocaExe = Join-Path $benchDir "${tag}_roca.exe"
    $cExe    = Join-Path $benchDir "${tag}_gcc.exe"

    Set-Content -Path $rcaPath -Value $b.RocaCode -Encoding ASCII
    Set-Content -Path $cPath   -Value $b.CCode   -Encoding ASCII

    & $roca build $rcaPath -O2 -o $rocaExe | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $($b.Name): Roca derleme hatasi" -ForegroundColor Red
        exit 1
    }
    & gcc -O2 $cPath -o $cExe
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $($b.Name): GCC derleme hatasi" -ForegroundColor Red
        exit 1
    }

    # Warmup / run
    $tRoca = Measure-Command { & $rocaExe }
    $rcRoca = $LASTEXITCODE

    $tGcc = Measure-Command { & $cExe }
    $rcGcc = $LASTEXITCODE

    $match = ($rcRoca -eq $rcGcc)
    if (-not $match) { $allMatch = $false }

    $ratio = if ($tGcc.TotalMilliseconds -gt 0) { $tRoca.TotalMilliseconds / $tGcc.TotalMilliseconds } else { 0.0 }

    $results += [PSCustomObject]@{
        Benchmark = $b.Name
        Roca_ms   = "{0:N1}" -f $tRoca.TotalMilliseconds
        GCC_ms    = "{0:N1}" -f $tGcc.TotalMilliseconds
        Oran      = "{0:N2}x" -f $ratio
        Roca_Exit = $rcRoca
        GCC_Exit  = $rcGcc
        Eslesme   = if ($match) { "OK" } else { "MISMATCH" }
    }
}

Write-Host ""
Write-Host "=== Roca (-O2) vs GCC (-O2) Benchmark Sonuclari ===" -ForegroundColor Cyan
$results | Format-Table -AutoSize

if (-not $allMatch) {
    Write-Host "[FAIL] Cikis kodlari eslesmeyen benchmark var!" -ForegroundColor Red
    exit 1
}
Write-Host "[PASS] Tum benchmark cikis kodlari eslesti." -ForegroundColor Green
exit 0
