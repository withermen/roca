$ErrorActionPreference = "Stop"

New-Item -ItemType Directory -Force -Path "build\qemu_arm64" | Out-Null

# 1. Roca ARM64 cekirdegini freestanding arctian-arm64 ELF64 .o olarak derle
& .\build\roca.exe build "tests\qemu_arm64\kernel.rca" --freestanding --target arctian-arm64 -o "build\qemu_arm64\kernel_arm64.o"
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] Roca ARM64 cekirdek derlemesi basarisiz" -ForegroundColor Red
    exit 1
}

# 2. entry.S derle + linker script ile bagla
wsl bash -c "set -e; cd /mnt/c/projects/roca; aarch64-linux-gnu-gcc -ffreestanding -c tests/qemu_arm64/entry.S -o build/qemu_arm64/entry.o; aarch64-linux-gnu-ld -T tests/qemu_arm64/linker.ld -nostdlib build/qemu_arm64/entry.o build/qemu_arm64/kernel_arm64.o -o build/qemu_arm64/kernel_arm64.elf"
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] ARM64 baglama basarisiz" -ForegroundColor Red
    exit 1
}

# 3. QEMU aarch64 virt icinde gercek boot testi
$out = wsl bash -c "timeout 4 qemu-system-aarch64 -M virt -cpu cortex-a57 -nographic -kernel /mnt/c/projects/roca/build/qemu_arm64/kernel_arm64.elf 2>&1 || true"
$outStr = ($out | Out-String)
Write-Host $outStr

if ($outStr -match "ROCA_ARM64_OK:42") {
    Write-Host "[PASS] QEMU AArch64 bare-metal boot testi BASARILI! (ROCA_ARM64_OK:42)" -ForegroundColor Green
    exit 0
} else {
    Write-Host "[FAIL] QEMU AArch64 cikisinda ROCA_ARM64_OK:42 bulunamadi!" -ForegroundColor Red
    exit 1
}
