$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path "build\bench" | Out-Null

$rcaCode = @"
fn main() -> i64 {
    mut acc: i64 = 0
    mut i: i64 = 0
    while i < 200000000 {
        acc = (acc + (i ^ 0x5A5A5A5A)) & 0x7FFFFFFF
        i += 1
    }
    return acc & 0xFF
}
"@

$cCode = @"
#include <stdint.h>
int main(void) {
    int64_t acc = 0;
    for (int64_t i = 0; i < 200000000; i++) {
        acc = (acc + (i ^ 0x5A5A5A5A)) & 0x7FFFFFFF;
    }
    return (int)(acc & 0xFF);
}
"@

Set-Content -Path "build\bench\loop.rca" -Value $rcaCode
Set-Content -Path "build\bench\loop.c" -Value $cCode

& .\build\roca.exe build "build\bench\loop.rca" -O2 -o "build\bench\loop_roca.exe" | Out-Null
& gcc -O2 "build\bench\loop.c" -o "build\bench\loop_c.exe"

$tRoca = Measure-Command { & ".\build\bench\loop_roca.exe" }
$rcRoca = $LASTEXITCODE
$tC = Measure-Command { & ".\build\bench\loop_c.exe" }
$rcC = $LASTEXITCODE

Write-Host ("Roca v0.1.0 (-O2) : {0:N1} ms (exit={1})" -f $tRoca.TotalMilliseconds, $rcRoca)
Write-Host ("GCC (-O2)         : {0:N1} ms (exit={1})" -f $tC.TotalMilliseconds, $rcC)
