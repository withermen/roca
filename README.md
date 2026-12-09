# Roca Programlama Dili

**Roca** (`.rca`), Python okunabilirliğinde, Rust hızında, sıfır çöp toplayıcılı (GC-free) ve işletim sistemi çekirdeği (**Arctian OS**) geliştirmeye uygun derlenen bir sistem programlama dilidir.

## Özellikler
- Saf C11 ile yazılmış taşınabilir derleyici (sıfır harici bağımlılık)
- Sabit boyutlu tipler (`i8..i64`, `u8..u64`, `f32`, `f64`, `usize`, `*T`, `[]T`)
- `@packed`, `@align(N)`, `@inline`, `@volatile`, `@section(...)` desteği
- Yerleşik atomikler ve satır içi `asm { ... }`
- `--freestanding` ile libc olmadan doğrudan çekirdek (`.o`) derleme
- `std/core`: OS için `libc` gerektirmeyen bellek, bit, string ve CPU primitifleri

## Derleme
Windows (PowerShell):
```powershell
.\build.ps1
```

Linux / MinGW:
```bash
make
```
