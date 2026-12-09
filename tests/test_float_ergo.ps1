$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\float_ergo_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Assert-Pass {
    param([string]$Name, [bool]$Ok, [string]$Detail = "")
    if ($Ok) {
        Write-Host "[PASS] $Name $Detail" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $Name $Detail" -ForegroundColor Red
        $script:failed++
    }
}

# 1. f64 ve f32 aritmetik, karsilastirma ve cast testleri (roca run -> exit=0)
$floatSrc = Join-Path $tmpDir "test_float.rca"
Set-Content -Path $floatSrc -Encoding ASCII -Value @"
fn main() -> i64 {
    // f64 aritmetik (+, -, *, /, unary -)
    let a: f64 = 12.5
    let b: f64 = 2.5
    let s64: f64 = a + b       // 15.0
    let d64: f64 = a - b       // 10.0
    let m64: f64 = a * b       // 31.25
    let q64: f64 = a / b       // 5.0
    let neg64: f64 = -b        // -2.5

    if s64 != 15.0 { return 1 }
    if d64 != 10.0 { return 2 }
    if m64 != 31.25 { return 3 }
    if q64 != 5.0 { return 4 }
    if neg64 != -2.5 { return 5 }

    // f64 karsilastirmalar (<, <=, >, >=, ==, !=)
    if not (b < a) { return 6 }
    if not (b <= a) { return 7 }
    if not (a <= a) { return 8 }
    if not (a > b) { return 9 }
    if not (a >= b) { return 10 }
    if not (a >= a) { return 11 }
    if not (q64 == 5.0) { return 12 }
    if not (q64 != 6.0) { return 13 }

    // f32 aritmetik (+, -, *, /, unary -)
    let x: f32 = 9.0 as f32
    let y: f32 = 3.0 as f32
    let s32: f32 = x + y       // 12.0
    let d32: f32 = x - y       // 6.0
    let m32: f32 = x * y       // 27.0
    let q32: f32 = x / y       // 3.0
    let neg32: f32 = -y        // -3.0

    if s32 != (12.0 as f32) { return 14 }
    if d32 != (6.0 as f32) { return 15 }
    if m32 != (27.0 as f32) { return 16 }
    if q32 != (3.0 as f32) { return 17 }
    if neg32 != (-3.0 as f32) { return 18 }

    // f32 karsilastirmalar (<, <=, >, >=, ==, !=)
    if not (y < x) { return 19 }
    if not (y <= x) { return 20 }
    if not (x <= x) { return 21 }
    if not (x > y) { return 22 }
    if not (x >= y) { return 23 }
    if not (x >= x) { return 24 }
    if not (q32 == (3.0 as f32)) { return 25 }
    if not (q32 != (4.0 as f32)) { return 26 }

    // i64 <-> f64 castleri
    let iv: i64 = 42
    let f_from_i: f64 = iv as f64
    if f_from_i != 42.0 { return 27 }
    let i_from_f: i64 = (m64 + 0.75) as i64   // 32.0 -> 32
    if i_from_f != 32 { return 28 }
    let neg_i: i64 = (-7.5) as i64            // -7
    if neg_i != -7 { return 29 }

    // f32 <-> f64 castleri
    let f64_from_32: f64 = s32 as f64         // 12.0
    if f64_from_32 != 12.0 { return 30 }
    let f32_from_64: f32 = d64 as f32         // 10.0f
    if f32_from_64 != (10.0 as f32) { return 31 }

    return 0
}
"@

& $roca run $floatSrc
$rc = $LASTEXITCODE
Assert-Pass -Name "float_f64_f32_arith_cmp_cast" -Ok ($rc -eq 0) -Detail "(exit=$rc)"

# 2. roca check examples/merhaba.rca
& $roca check "examples\merhaba.rca"
$rc = $LASTEXITCODE
Assert-Pass -Name "roca_check_merhaba" -Ok ($rc -eq 0) -Detail "(exit=$rc)"

# 3. roca new build/tmp_proj + roca run build/tmp_proj/src/main.rca + temizlik
$projDir = "build\tmp_proj"
if (Test-Path $projDir) {
    Remove-Item -Recurse -Force $projDir
}
& $roca new $projDir
$newRc = $LASTEXITCODE
$mainRca = Join-Path $projDir "src\main.rca"
$projExists = Test-Path $mainRca
$runRc = -1
if ($newRc -eq 0 -and $projExists) {
    & $roca run $mainRca
    $runRc = $LASTEXITCODE
}
$cleanOk = $false
if (Test-Path $projDir) {
    Remove-Item -Recurse -Force $projDir
    $cleanOk = -not (Test-Path $projDir)
}
Assert-Pass -Name "roca_new_run_cleanup" -Ok ($newRc -eq 0 -and $projExists -and $runRc -eq 0 -and $cleanOk) -Detail "(new=$newRc, run=$runRc, cleaned=$cleanOk)"

# 4. Freestanding arctian-x64 kernel intrinsics -> ELF64 .o
$fsSrc = Join-Path $tmpDir "test_kernel_intrinsics.rca"
$fsObj = Join-Path $tmpDir "test_kernel_intrinsics.o"
if (Test-Path $fsObj) { Remove-Item -Force $fsObj }

Set-Content -Path $fsSrc -Encoding ASCII -Value @"
@export
pub fn kernel_hw_init(gdt_ptr: u64, idt_ptr: u64, tss_sel: u16) -> u64 {
    let flags: u64 = irq_save()

    lgdt(gdt_ptr)
    lidt(idt_ptr)
    ltr(tss_sel)

    let cr0: u64 = read_cr0()
    let cr2: u64 = read_cr2()
    let cr4: u64 = read_cr4()

    write_cr0(cr0 | 1)
    write_cr4(cr4 | 0x20)

    let apic_base: u64 = rdmsr(0x1B as u32)
    wrmsr(0x1B as u32, apic_base)

    irq_restore(flags)
    return cr0 ^ cr2 ^ apic_base
}
"@

& $roca build $fsSrc -c --freestanding --target arctian-x64 -o $fsObj
$buildRc = $LASTEXITCODE
$elf64Ok = $false
$sz = 0
if ($buildRc -eq 0 -and (Test-Path $fsObj)) {
    $absObj = (Resolve-Path $fsObj).Path
    $bytes = [System.IO.File]::ReadAllBytes($absObj)
    $sz = $bytes.Length
    # ELF magic 0x7F 'E' 'L' 'F' + EI_CLASS=2 (ELF64)
    $elf64Ok = ($sz -ge 64 -and $bytes[0] -eq 0x7F -and $bytes[1] -eq 0x45 -and $bytes[2] -eq 0x4C -and $bytes[3] -eq 0x46 -and $bytes[4] -eq 2)
    if ($elf64Ok -and (Get-Command objdump -ErrorAction SilentlyContinue)) {
        $disOut = & objdump -d $absObj 2>&1
        if ($LASTEXITCODE -ne 0 -or -not ($disOut -match "kernel_hw_init")) {
            $elf64Ok = $false
        }
    }
}
Assert-Pass -Name "freestanding_arctian_x64_intrinsics_elf64" -Ok $elf64Ok -Detail "(build=$buildRc, size=$sz)"

Write-Host ""
Write-Host "Float & Ergo Test Ozeti: $passed gecti, $failed kaldi." -ForegroundColor Cyan
if ($failed -ne 0) {
    exit 1
}
exit 0
