# Roca Programlama Dili (`v0.1.0`)

**Roca** (`.rca`), Python okunabilirliğinde, sıfır çöp toplayıcılı (GC-free), doğrudan **x86_64 makine kodu** üreten ve **Arctian OS** çekirdeği dahil düşük seviye sistem programlama için tasarlanmış derlenen bir programlama dilidir.

* **Sıfır Bağımlılık:** Derleyici saf **C11** ile yazılmıştır; LLVM veya harici assembler (`.s` / `as`) kullanmadan doğrudan **ELF64 `.o`**, **Windows PE/COFF `.obj`** ve düz **`.bin`** makine kodu üretir.
* **Sistem ve Çekirdek Odaklı:** `@packed`, `@align(N)`, `@section("...")`, `@export`, `*volatile T`, `asm { ... }`, fonksiyon işaretçileri, `union` ve yerleşik donanım/atomik intrinsics içerir.
* **Libc'siz Çalışma (`--freestanding`):** Çekirdek geliştirme için `std/core` (`mem`, `str`, `bits`, `cpu`, `spinlock`) modülleriyle birlikte gelir.

---

## Hızlı Başlangıç (30 Saniye)

### 1. Derleyiciyi Kurma / Derleme
Windows (PowerShell + MinGW GCC):
```powershell
.\build.ps1
```
Linux / MinGW:
```bash
make
```
Grafiksel kurulum aracıyla (`PATH` ekleme dahil) kurmak için [installer/README.md](installer/README.md) dosyasına bakın.

### 2. İlk Proje
```powershell
.\build\roca.exe new merhaba_roca
.\build\roca.exe run merhaba_roca\src\main.rca
```

---

## İçindekiler
1. [CLI Kullanımı](#cli-kullanımı)
2. [Dil Referansı](#dil-referansı)
   - [Değişkenler, Sabitler ve Tip Takma Adları](#değişkenler-sabitler-ve-tip-takma-adları)
   - [Veri Tipleri](#veri-tipleri)
   - [Kontrol Akışı ve İfade İçi `if`](#kontrol-akışı-ve-ifade-içi-if)
   - [`match` Deyimi](#match-deyimi)
   - [`defer` ile Kaynak Temizliği](#defer-ile-kaynak-temizliği)
   - [Fonksiyonlar, `extern "C"` ve Fonksiyon İşaretçileri](#fonksiyonlar-extern-c-ve-fonksiyon-işaretçileri)
   - [`struct`, `union`, `enum` ve Dekoratörler](#struct-union-enum-ve-dekoratörler)
   - [Satır İçi Assembly (`asm`) ve Donanım Intrinsics](#satır-içi-assembly-asm-ve-donanım-intrinsics)
   - [Modül Sistemi (`import`)](#modül-sistemi-import)
3. [Standart Çekirdek Kütüphanesi (`std/core`)](#standart-çekirdek-kütüphanesi-stdcore)
4. [Derleyici Mimarisi ve Optimizasyonlar](#derleyici-mimarisi-ve-optimizasyonlar)
5. [Testler ve Benchmarklar](#testler-ve-benchmarklar)

---

## CLI Kullanımı

```text
roca new   <proje_adi>             Yeni Roca proje iskeleti olusturur
roca check <dosya.rca>             Kod uretmeden hizli sozdizimi/tip kontrolu yapar
roca build <dosya.rca> [secenek]   Makine kodu (.exe / .o / .obj / .bin) uretir
roca run   <dosya.rca>             Derler ve calistirir
```

| Seçenek | Açıklama |
| :--- | :--- |
| `-o <cikti>` | Çıktı dosya adını belirler |
| `-c` | Sadece nesne dosyası (`.o` / `.obj`) üretir |
| `--freestanding` | `libc` olmadan bare-metal / çekirdek modunda derler |
| `--target <hedef>` | `host`, `arctian-x64`, `linux-x64`, `win-x64` |
| `--emit-bin` | Doğrudan ham x86_64 makine kodu (`.bin`) üretir |
| `--emit-ir` | Optimizasyon sonrası Roca IR çıktısını yazdırır |
| `-O0` / `-O1` / `-O2` | Optimizasyon seviyesi (varsayılan `-O2`) |

**Örnek (Arctian OS Çekirdek Nesne Dosyası):**
```powershell
.\build\roca.exe build examples\arctian_kernel\gdt.rca --freestanding --target arctian-x64 -o build\gdt.o
```

---

## Dil Referansı

### Değişkenler, Sabitler ve Tip Takma Adları
* Noktalı virgül (`;`) zorunlu değildir; satır sonları deyimleri ayırır.
* `let` ile tanımlanan değişkenler varsayılan olarak **değiştirilemezdir** (immutable). Değiştirilebilirlik için `mut` kullanılır.

```roca
const PAGE_SIZE: u64 = 4096
type PhysAddr = u64

fn ornek() -> u64 {
    let sabit_deger = 42
    mut sayac: u64 = 0
    sayac += 1
    return sayac + sabit_deger
}
```

### Veri Tipleri

| Kategori | Tipler |
| :--- | :--- |
| **İşaretli Tamsayılar** | `i8`, `i16`, `i32`, `i64` |
| **İşaretsiz Tamsayılar** | `u8`, `u16`, `u32`, `u64`, `usize` |
| **Ondalıklı (SSE2)** | `f32`, `f64` |
| **Mantıksal / Boş** | `bool` (`true` / `false`), `void` |
| **İşaretçi & Dizi** | `*T`, `*volatile T`, `[N]T`, `[]T` |
| **Fonksiyon İşaretçisi** | `fn(T1, T2) -> Ret` |
| **Kullanıcı Tipleri** | `struct`, `union`, `enum` |

Tip dönüşümü `as` ile yapılır:
```roca
let ptr = 0xB8000 as *volatile u16
let x = 10 as f64
```

### Kontrol Akışı ve İfade İçi `if`
Koşul ifadelerinde parantez zorunlu değildir; mantıksal operatörler Python tarzında `and`, `or`, `not` şeklindedir.

```roca
if x > 10 and y != 0 {
    x -= 1
} elif x == 10 or not hazir {
    x += 2
} else {
    x = 0
}

// İfade içi if / elif / else (C'deki ? : yerine)
let max_val = if a > b { a } else { b }

// Aralık döngüsü (.. hariç, ..= dahil)
for i in 0..10 {
    toplam += i
}

while kosul {
    if dur { break }
    continue
}
```

### `match` Deyimi
```roca
match irq_no {
    0 => tick_handler()
    1 => kbd_handler()
    _ => default_handler()
}
```

### `defer` ile Kaynak Temizliği
`defer`, bulunduğu kapsamdan çıkılırken (normal çıkış, `return`, `break`, `continue`) **ters sırada (LIFO)** sıfır çalışma zamanı maliyetiyle yürütülür:
```roca
fn kritik_bolge(lock: *SpinLock) -> i64 {
    spin_lock(lock)
    defer spin_unlock(lock)
    return 1
}
```

### Fonksiyonlar, `extern "C"` ve Fonksiyon İşaretçileri
```roca
extern "C" fn harici_c_fonksiyonu(x: i64) -> i64

type BdevReadFn = fn(*void, u64, u32, *void) -> i32

struct BdevOps {
    read: BdevReadFn
    ctx: *void
}

fn oku(dev: *BdevOps, lba: u64, buf: *void) -> i32 {
    let cb = dev.read
    if cb == null { return -1 }
    return cb(dev.ctx, lba, 1, buf)
}
```

### `struct`, `union`, `enum` ve Dekoratörler
* `@packed`: Struct hizalamasını 1 bayta indirir (donanım/GDT/IDT yapıları için).
* `@align(N)`: Değişken veya yapıyı `N` bayt sınırına hizalar (örn. sayfa tabloları için `@align(4096)`).
* `@export`: Sembolü dışa aktarır (System V / COFF global sembol).
* `@inline`: Fonksiyonun çağrı noktasına gömülmesini ister.
* `@section("...")`: Global değişken veya fonksiyonu özel ELF/COFF bölümüne yerleştirir.

```roca
@packed
struct GdtEntry {
    limit_low: u16
    base_low: u16
    base_mid: u8
    access: u8
    granularity: u8
    base_high: u8
}

union RegValue {
    raw: u64
    low32: u32
}

enum BdevKind {
    BDEV_KIND_ATA = 0,
    BDEV_KIND_AHCI = 1,
    BDEV_KIND_NVME = 2
}
```

### Satır İçi Assembly (`asm`) ve Donanım Intrinsics
Tek satırlı veya blok halinde satır içi assembly desteklenir:
```roca
asm { "cli" "hlt" }
```

Çekirdek geliştirme için **doğrudan makine koduna** derlenen yerleşik intrinsics'ler:
* **Atomikler:** `atomic_load_u32`, `atomic_store_u32`, `atomic_add_u32`, `atomic_sub_u32`, `atomic_cas_u32`, `atomic_load_u64`, `atomic_store_u64`, `atomic_add_u64`, `atomic_sub_u64`, `atomic_cas_u64`
* **Port I/O:** `inb`, `inw`, `inl`, `outb`, `outw`, `outl`
* **CPU & Kontrol Yazmaçları:** `lgdt`, `lidt`, `ltr`, `irq_save`, `irq_restore`, `rdtsc`, `rdmsr`, `wrmsr`, `read_cr0`, `read_cr2`, `read_cr3`, `read_cr4`, `write_cr0`, `write_cr3`, `write_cr4`, `invlpg`

### Modül Sistemi (`import`)
Noktalı modül yolları dosya sistemindeki `.rca` dosyalarına çözümlenir (döngüsel ve tekrarlı içe aktarmalara karşı korumalıdır):
```roca
import std.core.mem
import std.core.cpu
```

---

## Standart Çekirdek Kütüphanesi (`std/core`)

`libc` veya terminal G/Ç bağımlılığı olmadan freestanding ortamda çalışan temel modüller:
* `std/core/mem.rca`: `mem_copy`, `mem_move`, `mem_set`, `mem_zero`, `mem_cmp`
* `std/core/str.rca`: `str_len`, `str_cmp`, `str_ncmp`, `str_chr`, `u64_to_hex`, `i64_to_dec`
* `std/core/bits.rca`: `align_up`, `align_down`, `is_pow2`, `min_u64`, `max_u64`, `clamp_u64`, `bswap16`, `bswap32`, `bswap64`, `rotl64`, `rotr64`
* `std/core/cpu.rca`: `irq_disable`, `irq_enable`, `cpu_halt`, `cpu_pause`, `cpu_mfence`, `cpu_lfence`, `cpu_sfence`, `mmio_read8/16/32/64`, `mmio_write8/16/32/64`
* `std/core/spinlock.rca`: `SpinLock`, `spin_init`, `spin_lock`, `spin_unlock`, `spin_trylock`

**Arctian OS Örnek Çekirdek Portları (`examples/arctian_kernel/`):**
* `gdt.rca`, `idt.rca`, `pic.rca`, `paging.rca`, `blockdev.rca`, `isr.rca`

---

## Derleyici Mimarisi ve Optimizasyonlar

```text
[.rca Kaynak] -> Lexer -> Parser (AST) -> Sema -> Roca IR -> Optimizer (-O1/-O2) -> mc_x64 (Makine Kodu)
                                                                                         ├── ELF64 .o (Arctian/Linux)
                                                                                         ├── PE/COFF .obj (Windows)
                                                                                         └── Ham .bin (--emit-bin)
```

* **IR Optimizasyonları (`src/opt.c`):** Fonksiyon inlining, özyinelemeli kendini inline etme, kuyruk/birikimli özyineleme dönüştürme, LICM (döngü sabiti taşıma), 2x döngü açma, `% 2` bit indirgeme, kopya/sabit yayılımı ve ölü kod temizleme (DCE).
* **Doğrudan Makine Kodu Üretimi (`src/mc_x64.c`):** Döngü ağırlıklı sıcak değişken Register Allocator (`rbx, r12..r15`, yaprak fonksiyonlarda `r10, r11, r8, r9, rsi, rdi`), XMM aralık paylaşımı (`xmm2..xmm11`), `CMP + Jcc` dallanma füzyonu, shrink-wrapping ve `u32` hızlı bölme/mod yolu.

---

## Testler ve Benchmarklar

```powershell
.\build.ps1
.\tests\test_e2e.ps1
.\tests\test_stdlib.ps1
.\tests\test_match_spinlock.ps1
.\tests\test_float_ergo.ps1
.\tests\test_kernel_features.ps1
.\tests\bench_suite.ps1
```
