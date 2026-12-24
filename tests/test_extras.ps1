$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmp = "build\extras_test"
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

# 1. std.core.fmt testi (va_list / sprintf yerine sifir-bagimlilikli formatlayici)
$fmtApp = "$tmp\fmt_app.rca"
Set-Content -Path $fmtApp -Encoding ASCII -Value @"
import std.core.fmt
import std.core.str

fn main() -> i64 {
    mut buf: [64]u8
    mut fb: FmtBuf
    fmt_init(&fb, &buf[0], 64)
    fmt_puts(&fb, "VAL=")
    fmt_u64(&fb, 42)
    fmt_puts(&fb, " HEX=")
    fmt_hex(&fb, 0xAB)
    if str_cmp(&buf[0], "VAL=42 HEX=0xAB") != 0 { return 1 }
    if fmt_len(&fb) != 15 { return 2 }
    return 0
}
"@
& $roca run $fmtApp
Check "std_core_fmt_builder" ($LASTEXITCODE -eq 0) "(exit=$LASTEXITCODE)"

# 2. std.core.bits bitfield yardimcilari
$bitsApp = "$tmp\bits_app.rca"
Set-Content -Path $bitsApp -Encoding ASCII -Value @"
import std.core.bits

fn main() -> i64 {
    mut reg: u64 = 0
    reg = bits_insert(reg, 0x5, 4, 4)
    if bits_extract(reg, 4, 4) != 0x5 { return 1 }
    reg = bits_set(reg, 12)
    if not bits_test(reg, 12) { return 2 }
    reg = bits_clear(reg, 12)
    if bits_test(reg, 12) { return 3 }
    return 0
}
"@
& $roca run $bitsApp
Check "std_core_bits_bitfields" ($LASTEXITCODE -eq 0) "(exit=$LASTEXITCODE)"

# 3. rocaui Turkce font & klavye giris/odak testi
& $roca install libs\rocaui | Out-Null
$keyApp = "$tmp\key_app.rca"
Set-Content -Path $keyApp -Encoding ASCII -Value @"
import rocaui

mut g_fb: [4096]u32

fn main() -> i64 {
    mut input: UiNode
    ui_node_init(&input, 10, "width: 120px; height: 28px;")
    mut txt: [16]u8
    mut tlen: i32 = 0
    // Odakli degilken tus kabul etmemeli
    if ui_handle_key_buf(&input, &txt[0], &tlen, 16, 65) { return 1 }
    ui_set_focus(&input, true)
    if not ui_handle_key_buf(&input, &txt[0], &tlen, 16, 82) { return 2 } // 'R'
    if not ui_handle_key_buf(&input, &txt[0], &tlen, 16, 65) { return 3 } // 'A'
    if not ui_handle_key_buf(&input, &txt[0], &tlen, 16, 8)  { return 4 } // Backspace
    if tlen != 1 or txt[0] != 82 { return 5 }

    // Turkce karakter cizimi ('Ö' = 214)
    mut c: Canvas
    canvas_init(&c, &g_fb[0], 64, 64, 64)
    canvas_clear(&c, 0xFF000000 as u32)
    canvas_draw_char(&c, 4, 4, 214 as u8, 0xFFFFFFFF as u32, 1)
    if canvas_get_pixel(&c, 5, 4) != (0xFFFFFFFF as u32) { return 6 }
    return 0
}
"@
& $roca run $keyApp
Check "rocaui_turkish_and_keyboard" ($LASTEXITCODE -eq 0) "(exit=$LASTEXITCODE)"

# 4. Roca LSP canli diagnostik testi (Python stdio JSON-RPC)
$lspTest = python -c @"
import json, subprocess, sys
def enc(obj):
    b = json.dumps(obj).encode('utf-8')
    return f'Content-Length: {len(b)}\r\n\r\n'.encode('ascii') + b
msgs = (
    enc({'jsonrpc':'2.0','id':1,'method':'initialize','params':{}}) +
    enc({'jsonrpc':'2.0','method':'textDocument/didOpen','params':{'textDocument':{'uri':'file:///tmp/test.rca','text':'fn main() -> i64 {\nlet x: i64 = 10\nreturn x / 0\n}\n'}}}) +
    enc({'jsonrpc':'2.0','id':2,'method':'shutdown'}) +
    enc({'jsonrpc':'2.0','method':'exit'})
)
p = subprocess.run([sys.executable, 'editors/lsp/roca_lsp.py'], input=msgs, capture_output=True, timeout=10)
out = p.stdout.decode('utf-8', errors='replace')
ok = ('roca-lsp' in out) and ('publishDiagnostics' in out) and ('Sifira bolme' in out)
print('LSP_OK' if ok else f'LSP_FAIL: {out}')
sys.exit(0 if ok else 1)
"@
Check "roca_lsp_live_diagnostics" ($LASTEXITCODE -eq 0) "$lspTest"

Write-Host ""
Write-Host "Ekstra Ozellik Test Ozeti: $passed gecti, $failed kaldi."
if ($failed -ne 0) { exit 1 }
exit 0
