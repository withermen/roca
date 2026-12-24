$ErrorActionPreference = "Stop"

New-Item -ItemType Directory -Force -Path "build\qemu" | Out-Null

# 1. Roca cekirdegini freestanding arctian-x64 ELF64 .o olarak derle
& .\build\roca.exe build "tests\qemu\kernel.rca" --freestanding --target arctian-x64 -o "build\qemu\kernel_roca.o"
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] Roca cekirdek derlemesi basarisiz" -ForegroundColor Red
    exit 1
}

# 2. entry.S derle + Roca .o ile bagla + Multiboot ELF32 sarmalayicisi (objcopy)
wsl bash -c "set -e; cd /mnt/c/projects/roca; gcc -m64 -ffreestanding -c tests/qemu/entry.S -o build/qemu/entry.o; ld -T tests/qemu/linker.ld -nostdlib build/qemu/entry.o build/qemu/kernel_roca.o -o build/qemu/kernel64.elf; objcopy -O elf32-i386 build/qemu/kernel64.elf build/qemu/kernel32.elf"
if ($LASTEXITCODE -ne 0) {
    Write-Host "[FAIL] Baglama / objcopy basarisiz" -ForegroundColor Red
    exit 1
}

# 3. QEMU icinde gercek boot testi
$out = wsl bash -c "timeout 5 qemu-system-x86_64 -kernel /mnt/c/projects/roca/build/qemu/kernel32.elf -display none -serial stdio -no-reboot -device isa-debug-exit,iobase=0xf4,iosize=0x04 2>&1 || true"
$outStr = ($out | Out-String)
Write-Host $outStr

if ($outStr -match "ROCA_KERNEL_OK:42") {
    Write-Host "[PASS] QEMU bare-metal boot testi BASARILI! (ROCA_KERNEL_OK:42)" -ForegroundColor Green
    exit 0
} else {
    Write-Host "[FAIL] QEMU cikisinda ROCA_KERNEL_OK:42 bulunamadi!" -ForegroundColor Red
    exit 1
}
