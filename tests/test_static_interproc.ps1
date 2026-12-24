$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmp = "build\static_interproc_test"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$passed = 0
$failed = 0

function Check($name, $cond, $detail = "") {
    if ($cond) {
        Write-Host "[PASS] $name $detail" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $name $detail" -ForegroundColor Red
        $script:failed++
    }
}

# 1. Fonksiyon ici static mut yerel degisken (-O0, -O2, x64, arm64)
$st = "$tmp\static_counter.rca"
Set-Content -Path $st -Encoding ASCII -Value @"
fn next_id() -> i64 {
    static mut counter: i64 = 10
    counter += 1
    return counter
}
fn main() -> i64 {
    let a = next_id()
    let b = next_id()
    let c = next_id()
    return a + b + c
}
"@
& $roca run $st -O0
Check "static_local_O0" ($LASTEXITCODE -eq 36) "(exit=$LASTEXITCODE)"
& $roca run $st -O2
Check "static_local_O2" ($LASTEXITCODE -eq 36) "(exit=$LASTEXITCODE)"
& $roca build $st --freestanding --target arctian-x64 -o "$tmp\st_x64.o" | Out-Null
Check "static_local_x64_elf64" ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\st_x64.o"))
& $roca build $st --freestanding --target arctian-arm64 -o "$tmp\st_arm64.o" | Out-Null
Check "static_local_arm64_elf64" ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\st_arm64.o"))

# 2. Interprocedural Use-After-Free (helper fonksiyon uzerinden free)
$ipUaf = "$tmp\interproc_uaf.rca"
Set-Content -Path $ipUaf -Encoding ASCII -Value @"
extern "C" fn free(p: *u8) -> void
fn drop_buf(p: *u8) {
    free(p)
}
fn main() -> i64 {
    let buf: *u8 = 0x1000 as *u8
    drop_buf(buf)
    let x = *buf
    return x as i64
}
"@
$prev = $ErrorActionPreference
$ErrorActionPreference = "Continue"
$out = & $roca check $ipUaf 2>&1 | Out-String
$rc = $LASTEXITCODE
$ErrorActionPreference = $prev
Check "interproc_use_after_free" ($rc -ne 0 -and $out -match "Use-after-free")

# 3. Interprocedural Double-Free
$ipDf = "$tmp\interproc_df.rca"
Set-Content -Path $ipDf -Encoding ASCII -Value @"
extern "C" fn free(p: *u8) -> void
fn drop_buf(p: *u8) {
    free(p)
}
fn main() -> i64 {
    let buf: *u8 = 0x1000 as *u8
    drop_buf(buf)
    free(buf)
    return 0
}
"@
$prev = $ErrorActionPreference
$ErrorActionPreference = "Continue"
$out2 = & $roca check $ipDf 2>&1 | Out-String
$rc2 = $LASTEXITCODE
$ErrorActionPreference = $prev
Check "interproc_double_free" ($rc2 -ne 0 -and $out2 -match "double-free")

Write-Host ""
Write-Host "Static & Interproc Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -ne 0) { exit 1 }
exit 0
