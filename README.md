# Roca Programlama Dili (`v0.2.0`)

**Roca** (`.rca`), Python okunabilirliğinde, sıfır çöp toplayıcılı (GC-free), **doğrudan makine kodu** üreten (hiçbir `.s` assembly ara dosyası yok), **x86_64 (AMD64)** ve **ARM64 (AArch64)** hedefli, **Arctian OS** çekirdeği dahil düşük seviye sistem programlama için tasarlanmış, **güvenlik-öncelikli** ve **bit-düzeyinde tekrarlanabilir (Stage-3 self-hosted)** bir programlama dilidir.

* **Sıfır C Kodu Felsefesi (`v0.2.0`):** `v0.2.0` sürümündeki tüm güvenlik, tip sistemi, kanıtlama, kriptografi ve sertleştirme özellikleri yalnızca saf Roca derleyicisinde ([`selfhost/src/`](selfhost/src/)) geliştirilmiş ve eski `v0.1` derleyicisiyle Stage-1 → Stage-2 → Stage-3 olarak önyüklenip **bit-düzeyinde özdeş (`Stage-2 == Stage-3`)** çıktılarla doğrulanmıştır.
* **Doğrudan Makine Kodu + İkili Sertleştirme:** Harici assembler olmadan **ELF64 `.o`** (`.note.GNU-stack` NX yığın, Intel CET `endbr64`, ARM64 `bti c`, Linux x64 `%fs:0x28` stack canary, DWARF `.debug_line`), **PE/COFF `.obj`** ve ham **`.bin`** üretir.
* **Sıkı `safe` / `unsafe` Sınırı & Sound Güvenlik Motoru:** Ham `*T`, `int as *T`, `asm`, `extern`, `union` ve `static mut` yalnızca açık `unsafe` içinde; `--forbid-unsafe` ve `roca.pkg` (`allow_unsafe = false`) ile sıfır-unsafe modüller zorlanabilir.
* **Sıfır Sessiz UB + Değer Aralığı Kanıtlayıcı:** Varsayılan taşma kontrollü `+`/`-`/`*` (açık sarma `+%`/`-%`/`*%` ve doyurma `+|`/`-|`/`*|`), dinamik sınır/bölme tuzakları (`ud2` / `brk #0`), `u64[0..7]` / `i64 != 0` / `for i in 0..N` ile sıfır-maliyetli statik kanıt (`--strict-proof`).
* **Sabit-Zamanlı Kriptografi (`secret T`):** Gizli veride dallanma, dizi indeksleme, bölme ve örtük deklassifikasyon derleme hatasıdır; kapsam çıkışında `rep stosb` ile otomatik bellek sıfırlama yapılır.
* **Resmi Spesifikasyon:** Tüm güvenlik ve bellek kuralları için [SPEC.md](SPEC.md) dosyasına bakın.

---

## Hızlı Başlangıç

### 1. Saf Roca `v0.2.0` Derleyicisini (`Stage-1` → `Stage-2` → `Stage-3`) Derleme
```bash
# Stage-0: C11 v0.1 onyukleyiciyi derle
make

# Stage-1: Donmus v0.1 onyukleyici -> saf Roca v0.2 Stage-1
./build/roca build selfhost/src/main.rca --target linux-x64 -O2 -c -o build/roca_v02_s1.o
gcc -no-pie build/roca_v02_s1.o -o build/roca_v02_stage1

# Stage-2: v0.2 Stage-1 kendi kendini derler (sifir linker uyarisi!)
./build/roca_v02_stage1 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s2.o
gcc -no-pie build/roca_v02_s2.o -o build/roca_v02_stage2

# Stage-3: v0.2 Stage-2 tekrar kendi kendini derler ve Stage-2 == Stage-3 bit-ozdesligini kanitlar
./build/roca_v02_stage2 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s3.o
gcc -no-pie build/roca_v02_s3.o -o build/roca_v02_stage3
./build/roca_v02_stage3              # Dahili v0.2 guvenlik + SHA-256 + ELF64 self-test
sha256sum build/roca_v02_s2.o build/roca_v02_s3.o
```

### 2. Güvenli Roca `v0.2` Kodu Kontrol Etme ve Derleme
```bash
# %100 guvenli (sifir-unsafe) kontrol + statik kanit telemetrisi
./build/roca_v02_stage3 check std/core/result.rca --forbid-unsafe

# Guvenli ELF64 nesne dosyasi uretimi ve baglama (sifir NX uyarisi)
./build/roca_v02_stage3 build program.rca --target linux-x64 -O2 -o program.o
gcc -no-pie program.o -o program

# Saf Roca SHA-256 ozeti (roca.pkg butunluk kilidi icin)
./build/roca_v02_stage3 hash program.rca
```

---

## İçindekiler
1. [CLI Kullanımı ve Güvenlik Politikaları](#cli-kullanımı-ve-güvenlik-politikaları)
2. [Dil Referansı](#dil-referansı)
   - [Değişkenler, `static`, Sabitler ve Tip Takma Adları](#değişkenler-static-sabitler-ve-tip-takma-adları)
   - [Veri Tipleri](#veri-tipleri)
   - [Kontrol Akışı, İfade İçi `if` ve `match`](#kontrol-akışı-ifade-içi-if-ve-match)
   - [`defer` ile Kaynak Temizliği](#defer-ile-kaynak-temizliği)
   - [Fonksiyonlar, `extern "C"` ve Fonksiyon İşaretçileri](#fonksiyonlar-extern-c-ve-fonksiyon-işaretçileri)
   - [`struct`, `union`, `enum` ve Dekoratörler](#struct-union-enum-ve-dekoratörler)
   - [Satır İçi Assembly (`asm`) ve Donanım Intrinsics](#satır-içi-assembly-asm-ve-donanım-intrinsics)
   - [Modül Sistemi (`import`)](#modül-sistemi-import)
3. [Derleme Zamanı Güvenlik Analizi](#derleme-zamanı-güvenlik-analizi)
4. [Standart Kütüphaneler ve `rocaui`](#standart-kütüphaneler-ve-rocaui)
5. [Derleyici Mimarisi (C11 Bootstrap ve Self-Host)](#derleyici-mimarisi-c11-bootstrap-ve-self-host)
6. [Editör ve LSP Desteği](#editör-ve-lsp-desteği)
7. [Testler, Güvenlik Denetimi, QEMU ve Benchmarklar](#testler-güvenlik-denetimi-qemu-ve-benchmarklar)

---

## CLI Kullanımı ve Güvenlik Politikaları

```text
roca build <dosya.rca> [seçenek]   Sertleştirilmiş makine kodu (.o / .obj / .bin) üretir
roca check <dosya.rca> [seçenek]   Kod üretmeden tip/güvenlik/kanıt analizi yapar
roca hash  <dosya>                 Saf Roca FIPS 180-4 SHA-256 özeti yazdırır
roca help | --help | -h            Yardım bilgisini gösterir
roca --version                     Sürüm bilgisini gösterir (roca-selfhost 0.2.0)
```

| Seçenek | Açıklama |
| :--- | :--- |
| `-o <çıktı>` | Çıktı dosya adını belirler |
| `--target <hedef>` | `host`, `linux-x64`, `arctian-x64`, `arctian-arm64`, `linux-arm64`, `win-x64` |
| `--forbid-unsafe` | Tüm `unsafe` bloklarını, `unsafe fn` ve `extern` bildirimlerini yasaklar (`R0100`) |
| `--strict-proof` | Statik kanıtlanamayan dinamik sınır/bölme erişimlerini derleme hatası yapar (`R0121`/`R0123`) |
| `--freestanding` / `--no-canary` | Bare-metal çekirdekler için TLS `%fs:0x28` stack canary kodunu devre dışı bırakır |
| `--legacy-unsafe` | Eski `v0.1` bootstrap kaynaklarıyla geriye dönük uyumluluk modu |
| `--emit-bin` | Doğrudan ham makine kodu (`.bin`) üretir |
| `--no-safety` | Derleme/çalışma zamanı güvenlik kontrollerini kapatır (yalnızca kıyaslama amaçlı) |
| `-O0` / `-O1` / `-O2` | Optimizasyon seviyesi (varsayılan `-O2`) |

**Örnekler:**
```bash
# Arctian OS x86_64 bare-metal çekirdek nesne dosyası
./build/roca_v02_stage3 build examples/arctian_kernel/gdt.rca --freestanding --legacy-unsafe --target arctian-x64 -o build/gdt.o

# Arctian OS ARM64 (AArch64) çekirdek nesne dosyası (.note.GNU-stack + bti c)
./build/roca_v02_stage3 build tests/qemu_arm64/kernel.rca --freestanding --legacy-unsafe --target arctian-arm64 -o build/kernel_arm64.o
```

---

## Dil Referansı

### Değişkenler, `static`, Sabitler ve Tip Takma Adları
* Noktalı virgül (`;`) isteğe bağlıdır; satır sonları deyimleri ayırır.
* `let` varsayılan olarak **değiştirilemezdir**; değiştirilebilir değişkenler için `mut`, fonksiyon içi kalıcı yerel durum için `static mut` kullanılır.

```roca
const PAGE_SIZE: u64 = 4096
type PhysAddr = u64

fn sayac_artir() -> u64 {
    static mut sayac: u64 = 0
    sayac += 1
    return sayac
}
```

### Veri Tipleri

| Kategori | Tipler |
| :--- | :--- |
| **İşaretli Tamsayılar** | `i8`, `i16`, `i32`, `i64` |
| **İşaretsiz Tamsayılar** | `u8`, `u16`, `u32`, `u64`, `usize` |
| **Ondalıklı (SSE2)** | `f32`, `f64` |
| **Mantıksal / Boş** | `bool` (`true` / `false`), `void` |
| **İşaretçi / Dizi / Slice** | `*T`, `*volatile T`, `[N]T`, `[]T` |
| **Fonksiyon İşaretçisi** | `fn(T1, T2) -> Ret` |
| **Kullanıcı Tipleri** | `struct`, `union`, `enum` |

Büyük `struct` değer kopyalamaları (`let y = x`, `z = y`) doğrudan kelime-bazlı `GEP + LOAD + STORE` ile üretilir (`memcpy` bağımlılığı yoktur).

### Kontrol Akışı, İfade İçi `if` ve `match`
```roca
if x > 10 and y != 0 {
    x -= 1
} elif x == 10 or not hazir {
    x += 2
} else {
    x = 0
}

let en_buyuk = if a > b { a } else { b }

for i in 0..10 {
    toplam += i
}
for i in 1..=5 {
    carpim *= i
}

match irq_no {
    0 => tick_handler()
    1 => kbd_handler()
    _ => default_handler()
}
```

> **Not:** `and` / `or` ifadelerini tek satırda yazın (kısa devre değerlendirme `p != null and p.alan` şeklinde güvenlidir).

### `defer` ile Kaynak Temizliği
Kapsamdan çıkılırken (`return`, `break`, `continue` ve normal çıkış) **LIFO** sırasıyla çalışır:
```roca
fn kritik_bolge(lock: *SpinLock) -> i64 {
    spin_lock(lock)
    defer spin_unlock(lock)
    return 1
}
```

### Fonksiyonlar, `extern "C"` ve Fonksiyon İşaretçileri
```roca
extern "C" fn puts(s: *u8) -> i32

type BdevReadFn = fn(*void, u64, u32, *void) -> i32

struct BdevOps {
    read: BdevReadFn
    ctx: *void
}
```

### `struct`, `union`, `enum` ve Dekoratörler
* `@packed`: 1 bayt hizalama (GDT/IDT/donanım yapıları).
* `@align(N)`: `N` bayt sınırına hizalama (ör. `@align(4096)`).
* `@export`: Sembolü global olarak dışa aktarır.
* `@inline`: Çağrı noktasına gömmeyi önerir.
* `@section("...")`: Özel ELF/COFF bölümüne yerleştirir.
* `@likely` / `@unlikely`: Dallanma olasılık ipucu.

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
```

### Satır İçi Assembly (`asm`) ve Donanım Intrinsics
* **x86_64 `asm`:** `cli`, `sti`, `hlt`, `nop`, `pause`, `swapgs`, `lfence`, `mfence`, `sfence`, `syscall`, `iretq`, `ud2` ve operand bağlama (`%0..%3` → `rax, rcx, rdx, r8`).
* **ARM64 `asm`:** `nop`, `yield`, `wfe`, `wfi`, `sev`, `sevl`, `isb`, `clrex`, `dmb`, `dsb`, `tlbi`, `eret`, `svc #0`, `brk #0`.
* **Atomikler:** `atomic_load/store/add/sub/cas_u32` ve `atomic_load/store/add/sub/cas_u64`.
* **Port I/O ve CPU:** `inb/w/l`, `outb/w/l`, `rdtsc`, `rdmsr`, `wrmsr`, `read/write_cr0/2/3/4`, `invlpg`, `lgdt`, `lidt`, `ltr`, `sgdt`, `sidt`, `swapgs`, `fxsave`, `fxrstor`, `rdfsbase`, `wrfsbase`, `irq_save`, `irq_restore`, `cpuid_eax/b/c/d`, `xgetbv`, `xsetbv`.

### Modül Sistemi (`import`)
```roca
import std.core.mem
import std.core.cpu
```
Döngüsel ve tekrarlı içe aktarmalara karşı korumalıdır.

---

## Derleme Zamanı Güvenlik Analizi

Çalışma zamanı maliyeti **sıfırdır**. Varsayılan olarak aktiftir (`--no-safety` ile kapatılabilir):
* **Use-after-free (UAF)** ve **double-free** tespiti (fonksiyonlar arası `FnSummary` dahil)
* **Dangling pointer** (`&local` döndürme / global veya out-param'a atama)
* **Başlatılmamış skaler değişken** kullanımı
* **Null pointer dereference** (null-guard takibiyle)
* **Sabit sıfıra bölme / mod alma**
* **Sabit boyutlu dizi sınır aşımı (OOB)**
* **Bellek sızıntısı** uyarıları

---

## Standart Kütüphaneler ve `rocaui`

* **`std/core/`** (`libc` bağımsız, bare-metal):
  * `mem.rca`: `mem_copy`, `mem_move`, `mem_set`, `mem_zero`, `mem_cmp`
  * `str.rca`: `str_len`, `str_cmp`, `str_ncmp`, `str_chr`, `u64_to_hex`, `i64_to_dec`
  * `bits.rca`: `align_up/down`, `is_pow2`, `min/max/clamp_u64`, `bswap16/32/64`, `rotl64/rotr64`, `bits_extract/insert/test/set/clear`
  * `cpu.rca`: `irq_disable/enable`, `cpu_halt/pause`, `cpu_mfence/lfence/sfence`, `mmio_read/write8..64`
  * `spinlock.rca`: `SpinLock`, `spin_init`, `spin_lock`, `spin_unlock`, `spin_trylock`
  * `fmt.rca`: `FmtBuf` (formatlı bare-metal metin oluşturucu)
* **`std/mobile/`**: `touch.rca`, `ui.rca`, `wlf.rca`
* **`libs/rocaui/`**: OS-bağımsız, CSS benzeri sözdizimine sahip bare-metal arayüz kütüphanesi (yuvarlatılmış dikdörtgen çizici, 5x7 + Türkçe bitmap font, ARGB8888 alpha blending, hover/press/click/focus/klavye olayları).
* **`examples/arctian_kernel/`**: `gdt.rca`, `idt.rca`, `pic.rca`, `paging.rca`, `blockdev.rca`, `isr.rca`.

---

## Derleyici Mimarisi (C11 Bootstrap ve Self-Host)

```text
[.rca Kaynak] -> Lexer -> Parser (AST) -> Sema -> Safety -> Roca IR -> Optimizer (-O1/-O2)
                                                                           ├── mc_x64   -> ELF64 .o (+DWARF .debug_line) / PE/COFF .obj / .bin
                                                                           └── mc_arm64 -> ELF64 .o (EM_AARCH64=183) / .bin
```

| Katman | C11 Bootstrap (`src/`) | Saf Roca Self-Host (`selfhost/src/`) |
| :--- | :--- | :--- |
| Bellek & Arena | libc `malloc`/`free` | `mem.rca` (`ShArena`, `ShBuf`, string/FNV-1a) |
| Token & Lexer | `lexer.c` | `token.rca`, `lexer.rca` |
| AST & Parser | `ast.c`, `parser.c` | `ast.rca`, `parser.rca` |
| Sema & Safety | `sema.c`, `safety.c` | `sema.rca`, `safety.rca` |
| IR & Opt | `ir.c`, `opt.c` | `ir.rca` (`match`, `for..in`, short-circuit `and`/`or`, struct copy), `opt.rca` (inlining, TCO, LICM, fold, copy prop, DCE) |
| x86_64 Backend | `mc_x64.c` | `mc_x64.rca` (GPR regalloc `rbx,r12..r15`, SSE2 `f64`, stack args, `.rodata/.data/.bss`, DWARF `.debug_line`, ELF64 & PE/COFF) |
| ARM64 Backend | `mc_arm64.c` | `mc_arm64.rca` (`.rodata/.data/.bss`, ELF64 `EM_AARCH64=183`, sistem komutları) |
| Paket & CLI | `pkg.c`, `main.c` | `pkg.rca`, `main.rca` (özyinelemeli çok-dosyalı `import`, 512 MB dinamik arena) |

> **Stage-3 Self-Hosting:** `roca.exe` → `roca_stage1.exe` → `roca_stage2.exe` (`438,574 B`) → `roca_stage3.exe` (`438,542 B`, `SELFTEST=0`).
> İlk C11 bootstrap yedeği `bootstrap/` klasöründe ve `v0.1.0-bootstrap` git etiketinde korunmaktadır.

---

## Editör ve LSP Desteği

* **VS Code eklentisi:** [`editors/vscode/`](editors/vscode/) (`package.json`, `language-configuration.json`, `syntaxes/roca.tmLanguage.json`).
* **LSP sunucusu:** [`editors/lsp/roca_lsp.py`](editors/lsp/roca_lsp.py) (stdio JSON-RPC, `roca check` tabanlı canlı tanı).

---

## Testler, Güvenlik Denetimi, QEMU ve Benchmarklar

```powershell
# Derleme ve regresyon testleri
.\build.ps1
.\tests\test_e2e.ps1
.\tests\test_safety.ps1
.\tests\test_pkg.ps1
.\tests\test_rocaui.ps1
.\tests\test_stdlib.ps1
.\tests\test_match_spinlock.ps1
.\tests\test_float_ergo.ps1
.\tests\test_kernel_features.ps1
.\tests\test_static_interproc.ps1
.\tests\test_extras.ps1

# 1020 maddelik güvenlik, fuzz ve derleyici stres testi (1020/1020 geçti, 0 crash)
python .\tests\security_audit_1000.py

# Bare-metal QEMU boot doğrulamaları
.\tests\test_qemu_boot.ps1         # x86_64: ROCA_KERNEL_OK:42
.\tests\test_qemu_arm64_boot.ps1   # AArch64: ROCA_ARM64_OK:42

# Hız karşılaştırması (Roca -O2 vs GCC -O2 vs WSL NASM)
.\tests\bench_suite.ps1
```

**Son Benchmark Sonuçları (`tests/bench_suite.ps1`):**

| Benchmark | Roca `-O2` | GCC `-O2` | WSL NASM |
| :--- | ---: | ---: | ---: |
| Tight Loop | 196.0 ms | 201.3 ms | 180.2 ms |
| Fib 38 | 169.8 ms | 102.0 ms | 250.4 ms |
| Primes | 23.9 ms | 25.2 ms | 37.8 ms |
| Float `f64` | 357.0 ms | 111.6 ms | 386.8 ms |

---

## Lisans ve Notlar
* Bu proje **Apache License 2.0** ile lisanslanmıştır. Ayrıntılar için [LICENSE](LICENSE) dosyasına bakın (`Copyright 2026 Bekir Kerem Örki`).
* Roca dili aktif geliştirme aşamasındadır (`v0.2.2`).
* GitHub'da `.rca` dosyalarının **Roca** olarak görünmesi için deponun `.gitattributes` dosyasında Linguist kuralları kullanılabilir (GitHub resmi dil listesine eklendikçe otomatik algılanır).
