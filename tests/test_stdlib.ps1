$ErrorActionPreference = "Stop"

$roca = "build\roca.exe"
$tmpDir = "build\stdlib_tmp"
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$passed = 0
$failed = 0

function Run-StdlibTest {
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

# 1. std.core.mem testi
Run-StdlibTest -Name "test_std_mem" -ExpectedExit 0 -Code @"
import std.core.mem

fn main() -> i64 {
    let mut a: [16]u8
    let mut b: [16]u8
    mem_zero(&a[0], 16)
    mem_zero(&b[0], 16)

    mem_set(&a[0], 0x41 as u8, 8)
    if a[0] != (0x41 as u8) or a[7] != (0x41 as u8) or a[8] != (0 as u8) {
        return 1
    }

    mem_copy(&b[0], &a[0], 8)
    if mem_cmp(&a[0], &b[0], 16) != 0 {
        return 2
    }

    mem_zero(&a[0], 4)
    if a[0] != (0 as u8) or a[3] != (0 as u8) or a[4] != (0x41 as u8) {
        return 3
    }
    if mem_cmp(&a[0], &b[0], 8) >= 0 {
        return 4
    }

    // Ortusen mem_move (ileri ve geri)
    let mut buf: [8]u8
    buf[0] = 1 as u8
    buf[1] = 2 as u8
    buf[2] = 3 as u8
    buf[3] = 4 as u8
    buf[4] = 5 as u8
    buf[5] = 0 as u8
    buf[6] = 0 as u8
    buf[7] = 0 as u8
    mem_move(&buf[2], &buf[0], 5)
    if buf[2] != (1 as u8) or buf[3] != (2 as u8) or buf[6] != (5 as u8) {
        return 5
    }
    mem_move(&buf[0], &buf[2], 5)
    if buf[0] != (1 as u8) or buf[4] != (5 as u8) {
        return 6
    }

    return 0
}
"@

# 2. std.core.str testi
Run-StdlibTest -Name "test_std_str" -ExpectedExit 0 -Code @"
import std.core.str

fn main() -> i64 {
    let s1: *u8 = "arctian"
    let s2: *u8 = "arctian"
    let s3: *u8 = "arctibn"

    if str_len(s1) != 7 {
        return 1
    }
    if str_cmp(s1, s2) != 0 {
        return 2
    }
    if str_cmp(s1, s3) >= 0 {
        return 3
    }
    if str_ncmp(s1, s3, 5) != 0 {
        return 4
    }
    if str_ncmp(s1, s3, 6) >= 0 {
        return 5
    }

    let p = str_chr(s1, 't' as u8)
    if p == null or p[0] != ('t' as u8) {
        return 6
    }
    if str_chr(s1, 'z' as u8) != null {
        return 7
    }

    let mut hexbuf: [32]u8
    let hlen = u64_to_hex(0xdeadbeef, &hexbuf[0])
    if hlen != 8 or str_cmp(&hexbuf[0], "deadbeef") != 0 {
        return 8
    }
    if u64_to_hex(0, &hexbuf[0]) != 1 or str_cmp(&hexbuf[0], "0") != 0 {
        return 9
    }

    let mut decbuf: [32]u8
    let dlen1 = i64_to_dec(12345, &decbuf[0])
    if dlen1 != 5 or str_cmp(&decbuf[0], "12345") != 0 {
        return 10
    }
    let dlen2 = i64_to_dec(-987, &decbuf[0])
    if dlen2 != 4 or str_cmp(&decbuf[0], "-987") != 0 {
        return 11
    }
    if i64_to_dec(0, &decbuf[0]) != 1 or str_cmp(&decbuf[0], "0") != 0 {
        return 12
    }

    return 0
}
"@

# 3. std.core.bits testi
Run-StdlibTest -Name "test_std_bits" -ExpectedExit 0 -Code @"
import std.core.bits

fn main() -> i64 {
    if align_up(13, 8) != 16 or align_up(16, 8) != 16 {
        return 1
    }
    if align_down(15, 8) != 8 or align_down(16, 8) != 16 {
        return 2
    }
    if not is_pow2(1) or not is_pow2(64) or is_pow2(0) or is_pow2(12) {
        return 3
    }
    if min_u64(10, 20) != 10 or max_u64(10, 20) != 20 {
        return 4
    }
    if clamp_u64(5, 10, 20) != 10 or clamp_u64(25, 10, 20) != 20 or clamp_u64(15, 10, 20) != 15 {
        return 5
    }
    if bswap16(0x1234 as u16) != (0x3412 as u16) {
        return 6
    }
    if bswap32(0x12345678 as u32) != (0x78563412 as u32) {
        return 7
    }
    if bswap64(0x0123456789ABCDEF) != 0xEFCDAB8967452301 {
        return 8
    }
    if rotl64(0x8000000000000001, 1) != 0x0000000000000003 {
        return 9
    }
    if rotr64(0x0000000000000003, 1) != 0x8000000000000001 {
        return 10
    }
    return 0
}
"@

# 4. Coklu / tekrarli import korumasi testi
Run-StdlibTest -Name "test_multi_import" -ExpectedExit 42 -Code @"
import std.core.mem
import std.core.mem
import std.core.bits

fn main() -> i64 {
    let mut x: [4]u8
    mem_zero(&x[0], 4)
    mem_set(&x[0], 21 as u8, 2)
    let a = align_up(x[0] as u64, 2)
    return (a + (x[1] as u64) - 1) as i64
}
"@

# Temizlik
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $tmpDir

Write-Host ""
Write-Host "Sonuc: $passed gecti, $failed kaldi."
if ($failed -gt 0) { exit 1 }
exit 0
