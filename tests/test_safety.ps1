$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\safety_tests"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Expect-Fail {
    param(
        [string]$Name,
        [string]$Code,
        [string]$ExpectedMsg
    )
    $path = Join-Path $tmpDir "$Name.rca"
    Set-Content -Path $path -Value $Code -Encoding ASCII
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $out = & $roca check $path 2>&1 | Out-String
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prev
    if ($rc -ne 0 -and $out -match $ExpectedMsg) {
        Write-Host "[PASS] $Name (hata yakalandi)" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $Name (rc=$rc, cikti: $out)" -ForegroundColor Red
        $script:failed++
    }
}

function Expect-Pass {
    param(
        [string]$Name,
        [string]$Code,
        [string]$ExtraFlag = ""
    )
    $path = Join-Path $tmpDir "$Name.rca"
    Set-Content -Path $path -Value $Code -Encoding ASCII
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    if ($ExtraFlag -ne "") {
        $out = & $roca check $path $ExtraFlag 2>&1 | Out-String
    } else {
        $out = & $roca check $path 2>&1 | Out-String
    }
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prev
    if ($rc -eq 0) {
        Write-Host "[PASS] $Name" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $Name (rc=$rc, cikti: $out)" -ForegroundColor Red
        $script:failed++
    }
}

# 1. Use-after-free
Expect-Fail "use_after_free" @"
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    free(p)
    let x = *p
    return x as i64
}
"@ "Use-after-free"

# 2. Double-free
Expect-Fail "double_free" @"
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    free(p)
    free(p)
    return 0
}
"@ "double-free"

# 3. Dangling pointer (return &local)
Expect-Fail "dangling_return" @"
fn bad() -> *i64 {
    let x: i64 = 42
    return &x
}
fn main() -> i64 { return 0 }
"@ "dangling pointer"

# 4. Dangling pointer (global = &local)
Expect-Fail "dangling_global" @"
mut g_ptr: *i64 = null
fn bad() {
    let x: i64 = 7
    g_ptr = &x
}
fn main() -> i64 { return 0 }
"@ "dangling pointer"

# 5. Uninitialized variable use
Expect-Fail "uninit_var" @"
fn main() -> i64 {
    mut x: i64
    return x
}
"@ "Baslatilmamis"

# 6. Null pointer dereference
Expect-Fail "null_deref" @"
fn main() -> i64 {
    let p: *u8 = null
    return (*p) as i64
}
"@ "Null pointer dereferans"

# 7. Division by constant zero
Expect-Fail "div_by_zero" @"
fn main() -> i64 {
    let x: i64 = 10
    return x / 0
}
"@ "Sifira bolme"

# 8. Array out-of-bounds
Expect-Fail "array_oob" @"
fn main() -> i64 {
    let arr: [4]i64 = [1, 2, 3, 4]
    return arr[4]
}
"@ "sinir asimi"

# 9. Valid null-guarded dereference (should PASS)
Expect-Pass "null_guard_ok" @"
fn oku(p: *u8) -> i64 {
    if p == null {
        return -1
    }
    return (*p) as i64
}
fn main() -> i64 { return oku(null) }
"@

# 10. Valid defer free (should PASS without leak warning)
Expect-Pass "defer_free_ok" @"
extern "C" fn alloc(n: u64) -> *u8
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let buf = alloc(64)
    defer free(buf)
    if buf == null { return 1 }
    return 0
}
"@

# 11. --no-safety flag allows bypassing when needed
Expect-Pass "no_safety_bypass" @"
fn main() -> i64 {
    let x: i64 = 10
    return x / 0
}
"@ "--no-safety"

Write-Host ""
Write-Host "Guvenlik Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -ne 0) { exit 1 }
exit 0
