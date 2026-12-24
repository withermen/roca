$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmp = "build\pkg_test"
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

# 1. Bare-metal UI kutuphanesi olustur
& $roca new "$tmp\miniui" --lib | Out-Null
Check "new_lib_scaffold" ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\miniui\roca.pkg") -and (Test-Path "$tmp\miniui\src\lib.rca"))

# Ozel UI fonksiyonu ve alt modul ekle
Set-Content -Path "$tmp\miniui\src\lib.rca" -Encoding ASCII -Value @"
pub struct Rect {
    pub x: i32
    pub y: i32
    pub w: i32
    pub h: i32
}

pub fn rect_area(r: *Rect) -> i32 {
    if r == null { return 0 }
    return r.w * r.h
}
"@

# 2. Kutuphaneyi yerel ./roca_libs icine kur
& $roca install "$tmp\miniui" --local | Out-Null
Check "install_local_lib" ($LASTEXITCODE -eq 0 -and (Test-Path "roca_libs\miniui\src\lib.rca"))

# 3. Kurulu kutuphaneleri listele
$listOut = & $roca libs | Out-String
Check "libs_lists_miniui" ($LASTEXITCODE -eq 0 -and $listOut -match "miniui")

# 4. Kutuphaneyi kullanan uygulama (hem x64 run hem x64/arm64 bare-metal ELF64)
$app = "$tmp\app.rca"
Set-Content -Path $app -Encoding ASCII -Value @"
import miniui

fn main() -> i64 {
    mut r: Rect
    r.x = 0
    r.y = 0
    r.w = 6
    r.h = 7
    return rect_area(&r) as i64
}
"@

& $roca run $app
Check "run_with_installed_lib" ($LASTEXITCODE -eq 42) "(exit=$LASTEXITCODE)"

& $roca build $app --freestanding --target arctian-x64 -o "$tmp\app_x64.o" | Out-Null
$x64Ok = ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\app_x64.o"))
Check "freestanding_x64_with_lib" $x64Ok

& $roca build $app --freestanding --target arctian-arm64 -o "$tmp\app_arm64.o" | Out-Null
$armOk = ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\app_arm64.o"))
if ($armOk) {
    $bytes = [System.IO.File]::ReadAllBytes((Resolve-Path "$tmp\app_arm64.o").Path)
    $emach = [BitConverter]::ToUInt16($bytes, 18)
    $armOk = ($emach -eq 183)
}
Check "freestanding_arm64_with_lib" $armOk

# 5. Kutuphaneyi kaldir ve temizle
& $roca remove miniui --local | Out-Null
Check "remove_local_lib" ($LASTEXITCODE -eq 0 -and -not (Test-Path "roca_libs\miniui"))
if (Test-Path "roca_libs") {
    if ((Get-ChildItem "roca_libs").Count -eq 0) {
        Remove-Item -Force "roca_libs"
    }
}

Write-Host ""
Write-Host "Kutuphane Sistemi Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -ne 0) { exit 1 }
exit 0
