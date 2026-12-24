$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmp = "build\sec_audit"
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$passed = 0
$failed = 0

function Run-RocaCheck($path, $extra = "") {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    if ($extra -ne "") {
        $out = & $roca check $path $extra 2>&1 | Out-String
    } else {
        $out = & $roca check $path 2>&1 | Out-String
    }
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prev
    return @{ Code = $rc; Output = $out }
}

function Audit-Reject($name, $code, $pattern, $extra = "") {
    $p = Join-Path $tmp "$name.rca"
    Set-Content -Path $p -Value $code -Encoding ASCII
    $r = Run-RocaCheck $p $extra
    if ($r.Code -eq -1073741819 -or $r.Code -eq -1073741571) {
        Write-Host "[CRASH!] $name (exit=$($r.Code))" -ForegroundColor Red
        $script:failed++
    } elseif ($r.Code -ne 0 -and $r.Output -match $pattern) {
        Write-Host "[PASS] $name" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $name (rc=$($r.Code), out=$($r.Output.Trim()))" -ForegroundColor Red
        $script:failed++
    }
}

function Audit-NoCrash($name, $code) {
    $p = Join-Path $tmp "$name.rca"
    Set-Content -Path $p -Value $code -Encoding ASCII
    $r = Run-RocaCheck $p
    if ($r.Code -eq -1073741819 -or $r.Code -eq -1073741571) {
        Write-Host "[CRASH!] $name (exit=$($r.Code))" -ForegroundColor Red
        $script:failed++
    } else {
        Write-Host "[PASS] no_crash_$name (rc=$($r.Code))" -ForegroundColor Green
        $script:passed++
    }
}

function Audit-Allow($name, $code) {
    $p = Join-Path $tmp "$name.rca"
    Set-Content -Path $p -Value $code -Encoding ASCII
    $r = Run-RocaCheck $p
    if ($r.Code -eq 0) {
        Write-Host "[PASS] $name" -ForegroundColor Green
        $script:passed++
    } else {
        Write-Host "[FAIL] $name (rc=$($r.Code), out=$($r.Output.Trim()))" -ForegroundColor Red
        $script:failed++
    }
}

# --- Bellek Guvenligi ---
Audit-Reject "uaf_direct" @"
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    free(p)
    return (*p) as i64
}
"@ "Use-after-free"

Audit-Reject "uaf_interproc" @"
extern "C" fn free(p: *u8) -> void
fn release(p: *u8) { free(p) }
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    release(p)
    return (*p) as i64
}
"@ "Use-after-free"

Audit-Reject "double_free_direct" @"
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    free(p)
    free(p)
    return 0
}
"@ "double-free"

Audit-Reject "double_free_interproc" @"
extern "C" fn free(p: *u8) -> void
fn release(p: *u8) { free(p) }
fn main() -> i64 {
    let p: *u8 = 0x1000 as *u8
    release(p)
    free(p)
    return 0
}
"@ "double-free"

Audit-Reject "dangling_return_local" @"
fn bad() -> *i64 {
    let x: i64 = 10
    return &x
}
fn main() -> i64 { return 0 }
"@ "dangling pointer"

Audit-Reject "dangling_global_local" @"
mut g: *i64 = null
fn bad() {
    let x: i64 = 10
    g = &x
}
fn main() -> i64 { return 0 }
"@ "dangling pointer"

Audit-Reject "dangling_out_param" @"
fn bad(out: **i64) {
    let x: i64 = 10
    *out = &x
}
fn main() -> i64 { return 0 }
"@ "dangling pointer"

# --- Deger / Tip / Sinir Guvenligi ---
Audit-Reject "uninit_read" @"
fn main() -> i64 {
    mut x: i64
    return x
}
"@ "Baslatilmamis"

Audit-Reject "uninit_compound_assign" @"
fn main() -> i64 {
    mut x: i64
    x += 1
    return x
}
"@ "Baslatilmamis"

Audit-Reject "null_deref_direct" @"
fn main() -> i64 {
    let p: *u8 = null
    return (*p) as i64
}
"@ "Null pointer dereferans"

Audit-Reject "div_by_zero" @"
fn main() -> i64 {
    let x: i64 = 99
    return x / 0
}
"@ "Sifira bolme"

Audit-Reject "mod_by_zero" @"
fn main() -> i64 {
    let x: i64 = 99
    return x % 0
}
"@ "Sifira bolme"

Audit-Reject "array_oob_high" @"
fn main() -> i64 {
    let a: [4]i64 = [1, 2, 3, 4]
    return a[4]
}
"@ "sinir asimi"

Audit-Reject "array_oob_neg" @"
fn main() -> i64 {
    let a: [4]i64 = [1, 2, 3, 4]
    return a[-1]
}
"@ "sinir asimi"

Audit-Reject "strict_pub_reject" @"
fn gizli() -> i64 { return 1 }
fn main() -> i64 { return gizli() }
"@ "Pub Uyarisi" "--strict-pub"

# --- Gecerli Guvenli Kaliplar ---
Audit-Allow "null_guard_early_return" @"
fn safe_read(p: *u8) -> i64 {
    if p == null { return -1 }
    return (*p) as i64
}
fn main() -> i64 { return safe_read(null) }
"@

Audit-Allow "defer_free_clean" @"
extern "C" fn alloc(n: u64) -> *u8
extern "C" fn free(p: *u8) -> void
fn main() -> i64 {
    let b = alloc(32)
    defer free(b)
    return 0
}
"@

# --- Fuzz / Parser & Sema Cokme Testleri (ASLA SIGSEGV/0xC0000005 olmamali) ---
Audit-NoCrash "empty_file" ""
Audit-NoCrash "unclosed_string" 'fn main() -> i64 { let s = "abc'
Audit-NoCrash "unclosed_comment" '/* yorum kapanmiyor fn main() { return 0 }'
Audit-NoCrash "huge_int" 'fn main() -> i64 { return 99999999999999999999999999999999999999 }'
Audit-NoCrash "unmatched_braces" 'fn main() -> i64 { { { { { return 0'
Audit-NoCrash "bad_tokens" '@#$ ??? !!! ((( ))) ]]] [[['
Audit-NoCrash "deep_parens" ('fn main() -> i64 { return ' + ('(' * 40) + '1' + (')' * 40) + ' }')
Audit-NoCrash "missing_fn_body" 'fn a(x: i64, y: *u8, z: fn() -> void) -> i64'

Write-Host ""
Write-Host "=== GUVENLIK DENETIM OZETI: $passed gecti, $failed kaldi ===" -ForegroundColor Cyan
if ($failed -ne 0) { exit 1 }
exit 0
