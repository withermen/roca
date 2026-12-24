$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmp = "build\rocaui_test"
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

# 1. rocaui kutuphanesini global ve yerel kur
& $roca install libs\rocaui | Out-Null
Check "install_global_rocaui" ($LASTEXITCODE -eq 0)

& $roca install libs\rocaui --local | Out-Null
Check "install_local_rocaui" ($LASTEXITCODE -eq 0 -and (Test-Path "roca_libs\rocaui\src\lib.rca"))

# 2. CSS-benzeri UI test uygulamasi (OS bagimsiz bellek ici piksel dogrulamasi)
$app = "$tmp\ui_app.rca"
Set-Content -Path $app -Encoding ASCII -Value @"
import rocaui

mut g_fb: [4096]u32 // 64x64 ARGB8888 framebuffer

fn main() -> i64 {
    mut c: Canvas
    canvas_init(&c, &g_fb[0], 64, 64, 64)
    canvas_clear(&c, 0xFF000000 as u32)

    mut card: UiNode
    let n1 = ui_node_init(&card, 1, "background: #1E222A; border-color: #3B82F6; border-width: 2; border-radius: 6px; padding: 8px; gap: 4px; width: 60px; height: 40px; display: flex; flex-direction: row;")
    card.x = 2
    card.y = 2
    ui_draw_node(&c, &card)

    mut btns: [2]UiNode
    ui_node_init(&btns[0], 2, "background: #34C759; width: 20px; height: 16px;")
    ui_node_init(&btns[1], 3, "background: #FF453A; width: 16px; height: 16px;")
    ui_layout_flex(&card, &btns[0], 2)
    ui_draw_node(&c, &btns[0])
    ui_draw_node(&c, &btns[1])

    // Kontroller
    if n1 != 10 { return 1 }
    if canvas_get_pixel(&c, 0, 0) != (0xFF000000 as u32) { return 2 }
    // Kart icindeki bos alan (#1E222A)
    if canvas_get_pixel(&c, 40, 30) != (0xFF1E222A as u32) { return 3 }
    // Kart kenarligi (#3B82F6)
    if canvas_get_pixel(&c, 30, 2) != (0xFF3B82F6 as u32) { return 4 }
    // 1. buton (x=10..30, y=10..26, #34C759)
    if canvas_get_pixel(&c, 15, 15) != (0xFF34C759 as u32) { return 5 }
    // 2. buton (x=34..50, y=10..26, #FF453A)
    if canvas_get_pixel(&c, 40, 15) != (0xFFFF453A as u32) { return 6 }
    // Hit test
    if not ui_hit_test(&btns[0], 15, 15) { return 7 }
    if ui_hit_test(&btns[0], 40, 15) { return 8 }
    // Alpha blending (siyah uzerine %50 beyaz -> yaklasik #808080)
    canvas_put_pixel(&c, 60, 60, 0xFF000000 as u32)
    canvas_blend_pixel(&c, 60, 60, 0x80FFFFFF as u32)
    let blended = canvas_get_pixel(&c, 60, 60)
    let br = (blended >> 16) & 0xFF as u32
    if br < 120 or br > 135 { return 9 }
    // Etkilesimli press -> release tiklama testi
    if ui_handle_pointer(&btns[0], 15, 15, true) { return 10 }
    if not btns[0].pressed { return 11 }
    if not ui_handle_pointer(&btns[0], 15, 15, false) { return 12 }
    if btns[0].pressed { return 13 }
    return 0
}
"@

& $roca run $app
Check "rocaui_css_flex_render_host" ($LASTEXITCODE -eq 0) "(exit=$LASTEXITCODE)"

& $roca build $app --freestanding --target arctian-x64 -o "$tmp\ui_x64.o" | Out-Null
Check "rocaui_freestanding_x64" ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\ui_x64.o"))

& $roca build $app --freestanding --target arctian-arm64 -o "$tmp\ui_arm64.o" | Out-Null
$armOk = ($LASTEXITCODE -eq 0 -and (Test-Path "$tmp\ui_arm64.o"))
if ($armOk) {
    $bytes = [System.IO.File]::ReadAllBytes((Resolve-Path "$tmp\ui_arm64.o").Path)
    $emach = [BitConverter]::ToUInt16($bytes, 18)
    $armOk = ($emach -eq 183)
}
Check "rocaui_freestanding_arm64" $armOk

# Yerel gecici roca_libs/rocaui temizle (global kurulu kalsin!)
& $roca remove rocaui --local | Out-Null
if (Test-Path "roca_libs") {
    if ((Get-ChildItem "roca_libs").Count -eq 0) {
        Remove-Item -Force "roca_libs"
    }
}

Write-Host ""
Write-Host "RocaUI Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -ne 0) { exit 1 }
exit 0
