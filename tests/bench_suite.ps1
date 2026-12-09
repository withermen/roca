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
        NasmCode = @"
section .text
global main
main:
    xor eax, eax
    xor ecx, ecx
    mov r8d, 200000000
.loop:
    mov rdx, rcx
    xor rdx, 0x5A5A5A5A
    add rax, rdx
    and eax, 0x7FFFFFFF
    inc rcx
    cmp rcx, r8
    jl .loop
    and eax, 0xFF
    ret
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
        NasmCode = @"
section .text
global main

fib:
    cmp rcx, 1
    jle .base
    push rbx
    push rdi
    sub rsp, 40
    mov rbx, rcx
    lea rcx, [rbx - 1]
    call fib
    mov rdi, rax
    lea rcx, [rbx - 2]
    call fib
    add rax, rdi
    add rsp, 40
    pop rdi
    pop rbx
    ret
.base:
    mov rax, rcx
    ret

main:
    sub rsp, 40
    mov ecx, 38
    call fib
    add rsp, 40
    ret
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
        NasmCode = @"
section .text
global main

is_prime:
    cmp rcx, 2
    jl .not_prime
    je .prime
    test rcx, 1
    jz .not_prime
    mov r8, 3
.loop:
    mov rax, r8
    imul rax, r8
    cmp rax, rcx
    jg .prime
    mov rax, rcx
    cqo
    idiv r8
    test rdx, rdx
    jz .not_prime
    add r8, 2
    jmp .loop
.prime:
    mov eax, 1
    ret
.not_prime:
    xor eax, eax
    ret

main:
    push rbx
    push rdi
    sub rsp, 40
    xor edi, edi
    mov ebx, 2
.main_loop:
    mov rcx, rbx
    call is_prime
    add rdi, rax
    inc rbx
    cmp rbx, 100000
    jle .main_loop
    mov rax, rdi
    add rsp, 40
    pop rdi
    pop rbx
    ret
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
        NasmCode = @"
section .rdata align=8
    one:     dq 1.0
    million: dq 1000000.0

section .text
global main
main:
    xorpd xmm0, xmm0
    movsd xmm3, [rel one]
    mov ecx, 1
    mov edx, 50000000
.loop:
    cvtsi2sd xmm1, rcx
    mulsd xmm1, xmm1
    addsd xmm1, xmm3
    movsd xmm2, xmm3
    divsd xmm2, xmm1
    addsd xmm0, xmm2
    inc rcx
    cmp rcx, rdx
    jle .loop
    mulsd xmm0, [rel million]
    cvttsd2si rax, xmm0
    ret
"@
    }
)

$results = @()
$allMatch = $true

function Measure-BenchExe {
    param([string]$ExePath)
    # 1 warmup
    & $ExePath | Out-Null
    # 1 measured run
    $t = Measure-Command { & $ExePath }
    return @{
        Ms   = $t.TotalMilliseconds
        Exit = $LASTEXITCODE
    }
}

for ($idx = 0; $idx -lt $benchmarks.Count; $idx++) {
    $b = $benchmarks[$idx]
    $tag = "b$($idx + 1)"
    $rcaPath  = Join-Path $benchDir "$tag.rca"
    $cPath    = Join-Path $benchDir "$tag.c"
    $nasmPath = Join-Path $benchDir "${tag}_nasm.asm"
    $nasmObj  = Join-Path $benchDir "${tag}_nasm.obj"
    $rocaExe  = Join-Path $benchDir "${tag}_roca.exe"
    $cExe     = Join-Path $benchDir "${tag}_gcc.exe"
    $nasmExe  = Join-Path $benchDir "${tag}_nasm.exe"

    Set-Content -Path $rcaPath  -Value $b.RocaCode -Encoding ASCII
    Set-Content -Path $cPath    -Value $b.CCode    -Encoding ASCII
    Set-Content -Path $nasmPath -Value $b.NasmCode -Encoding ASCII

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

    $nasmPathWsl = $nasmPath -replace '\\', '/'
    $nasmObjWsl  = $nasmObj -replace '\\', '/'
    & wsl nasm -f win64 $nasmPathWsl -o $nasmObjWsl
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $($b.Name): NASM derleme hatasi" -ForegroundColor Red
        exit 1
    }
    & gcc $nasmObj -o $nasmExe
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[FAIL] $($b.Name): NASM link hatasi" -ForegroundColor Red
        exit 1
    }

    $mRoca = Measure-BenchExe $rocaExe
    $mGcc  = Measure-BenchExe $cExe
    $mNasm = Measure-BenchExe $nasmExe

    $match = ($mRoca.Exit -eq $mGcc.Exit) -and ($mRoca.Exit -eq $mNasm.Exit)
    if (-not $match) { $allMatch = $false }

    $vsGcc  = if ($mGcc.Ms -gt 0)  { $mRoca.Ms / $mGcc.Ms }  else { 0.0 }
    $vsNasm = if ($mNasm.Ms -gt 0) { $mRoca.Ms / $mNasm.Ms } else { 0.0 }

    $results += [PSCustomObject]@{
        Benchmark = $b.Name
        Roca_ms   = "{0:N1}" -f $mRoca.Ms
        GCC_ms    = "{0:N1}" -f $mGcc.Ms
        NASM_ms   = "{0:N1}" -f $mNasm.Ms
        vs_GCC    = "{0:N2}x" -f $vsGcc
        vs_NASM   = "{0:N2}x" -f $vsNasm
        Eslesme   = if ($match) { "OK ($($mRoca.Exit))" } else { "MISMATCH ($($mRoca.Exit)/$($mGcc.Exit)/$($mNasm.Exit))" }
    }
}

Write-Host ""
Write-Host "=== Roca (-O2) vs GCC (-O2) vs NASM (-f win64) Benchmark Sonuclari ===" -ForegroundColor Cyan
$results | Format-Table -AutoSize

if (-not $allMatch) {
    Write-Host "[FAIL] Cikis kodlari eslesmeyen benchmark var!" -ForegroundColor Red
    exit 1
}
Write-Host "[PASS] Tum benchmark cikis kodlari eslesti." -ForegroundColor Green
exit 0
