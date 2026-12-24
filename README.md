# Roca Programlama Dili (`v0.1.0`)

**Roca** (`.rca`), Python okunabilirliğinde, sıfır çöp toplayıcılı (GC-free), **doğrudan makine kodu** üreten (hiçbir `.s` assembly ara dosyası yok), **x86_64 (AMD64)** ve **ARM64 (AArch64)** hedefli, **Arctian OS** çekirdeği dahil düşük seviye sistem programlama için tasarlanmış derlenen ve **kendi kendini derleyebilen (Stage-3 self-hosted)** bir programlama dilidir.

* **Doğrudan Makine Kodu (Zero-Assembly):** LLVM veya harici assembler (`as` / `nasm`) kullanmadan doğrudan **ELF64 `.o`** (`.text`, `.rodata`, `.data`, `.bss`, `.symtab`, `.strtab`, `.rela.text`, **DWARF v2 `.debug_line`**), **Windows PE/COFF `.obj`** ve ham **`.bin`** üretir.
* **Çift Mimari:** Tek derleyiciyle **AMD64** (`host`, `arctian-x64`, `linux-x64`, `win-x64`) ve **AArch64** (`arctian-arm64`, AAPCS64) hedefleri.
* **Stage-3 Self-Hosted:** Derleyicinin tamamı saf Roca ile [`selfhost/src/`](selfhost/src/) altında yeniden yazılmıştır ve **Stage-1 → Stage-2 → Stage-3** bootstrap zincirini geçmiştir.
* **Derleme Zamanı Bellek Güvenliği:** Sıfır runtime maliyetiyle UAF, double-free, dangling `&local`, null deref, başlatılmamış değişken, sabit sıfıra bölme/mod ve dizi sınır aşımı (OOB) denetimleri.
* **Bare-Metal & `libc`'siz (`--freestanding`):** Çekirdekler için `std/core`, `std/mobile` ve OS-bağımsız CSS benzeri `rocaui` kütüphaneleri ile gelir.

---

## Hızlı Başlangıç

### 1. Derleyiciyi Derleme
**Windows (PowerShell + MinGW GCC):**
```powershell
.\build.ps1
```
**Linux:**
```bash
make
```
**Grafiksel / Sistem Kurulum Araçları:** Windows (`roca-setup-win64.exe`), Debian (`.deb`) ve Arch Linux (`PKGBUILD`) paketleri için [installer/README.md](installer/README.md) dosyasına bakın.

### 2. İlk Proje
```powershell
.\build\roca.exe new merhaba_roca
.\build\roca.exe run merhaba_roca\src\main.rca
```

### 3. Self-Hosted Roca Derleyicisini (`Stage-1` → `Stage-2` → `Stage-3`) Derleme
```powershell
# Stage-1: C11 bootstrap -> saf Roca derleyicisi
.\build\roca.exe build selfhost\src\main.rca -O2 -o build\roca_stage1.exe

# Stage-2: roca_stage1.exe kendi kendini derler
.\build\roca_stage1.exe build selfhost\src\main.rca --target win-x64 -O2 -o build\roca_stage2.obj
gcc build\roca_stage2.obj -o build\roca_stage2.exe

# Stage-3: roca_stage2.exe tekrar kendi kendini derler ve self-test'i gecer
.\build\roca_stage2.exe build selfhost\src\main.rca --target win-x64 -O2 -o build\roca_stage3.obj
gcc build\roca_stage3.obj -o build\roca_stage3.exe
.\build\roca_stage3.exe
```

---

## İçindekiler
1. [CLI Kullanımı ve Paket Yöneticisi](#cli-kullanımı-ve-paket-yöneticisi)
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

## CLI Kullanımı ve Paket Yöneticisi

```text
roca new [--lib] <ad>              Yeni uygulama veya kütüphane projesi oluşturur
roca install [--local] <yol>       Bare-metal Roca kütüphanesini kurar
roca libs | list                   Kurulu kütüphaneleri listeler
roca remove [--local] <ad>         Kurulu kütüphaneyi kaldırır
roca fmt <dosya.rca>               Kaynak dosyasını biçimlendirir
roca check <dosya.rca>             Kod üretmeden sözdizimi/tip/güvenlik kontrolü yapar
roca build <dosya.rca> [seçenek]   Makine kodu (.exe / .o / .obj / .bin) üretir
roca run <dosya.rca>               Derler ve çalıştırır
roca help | --help | -h            Yardım bilgisini gösterir
roca --version                     Sürüm bilgisini gösterir
```

| Seçenek | Açıklama |
| :--- | :--- |
| `-o <çıktı>` | Çıktı dosya adını belirler |
| `-c` | Yalnızca nesne dosyası (`.o` / `.obj`) üretir |
| `--freestanding` | `libc` olmadan bare-metal / çekirdek modunda derler |
| `--target <hedef>` | `host`, `arctian-x64`, `arctian-arm64`, `linux-x64`, `win-x64` |
| `--emit-bin` | Doğrudan ham makine kodu (`.bin`) üretir |
| `--emit-ir` | Optimizasyon sonrası Roca IR çıktısını yazdırır |
| `--no-safety` | Derleme zamanı güvenlik analizini devre dışı bırakır |
| `--strict-pub` | `pub` olmayan sembollerin modül dışı kullanımını denetler |
| `-O0` / `-O1` / `-O2` | Optimizasyon seviyesi (varsayılan `-O2`) |

**Örnekler:**
```powershell
# Arctian OS x86_64 çekirdek nesne dosyası
.\build\roca.exe build examples\arctian_kernel\gdt.rca --freestanding --target arctian-x64 -o build\gdt.o

# Arctian OS ARM64 (AArch64) çekirdek nesne dosyası
.\build\roca.exe build tests\qemu_arm64\kernel.rca --freestanding --target arctian-arm64 -o build\kernel_arm64.o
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
* Roca dili geliştirme aşamasındadır (`v0.1.0`).
* GitHub'da `.rca` dosyalarının **Roca** olarak görünmesi için deponun `.gitattributes` dosyasında Linguist kuralları kullanılabilir (GitHub resmi dil listesine eklendikçe otomatik algılanır).
