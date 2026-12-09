# Roca Hedef Yol Haritası (`ROADMAP.md`)

**Ana Hedef:** Roca (`.rca`), hızda el yazısı Assembly / `gcc -O2` seviyesini yakalayıp geçen, özellik ve kontrolde C ve Rust ile yarışan, kullanımda ise HTML kadar sade ve sezgisel olan, **Arctian OS** çekirdeğini tamamen taşıyabilen saf makine kodu derleyicisidir.

## Tamamlananlar (v0.1.0 -> v0.1.x)
- [x] Saf C11 sıfır-bağımlılık derleyici (`lexer`, `ast`, `parser`, `sema`, `ir`, `opt`)
- [x] Doğrudan x86_64 makine kodu üreticisi (`mc_x64`: ELF64 `.o`, PE/COFF `.obj`, flat `.bin` — `.s` assembly ara adımı yok)
- [x] IR Fonksiyon Inlining, Copy Propagation, Constant Folding/Propagation, Strength Reduction, DCE
- [x] Sıcak değişken Register Allocator (`rbx, r12..r15`)
- [x] Yerleşik atomik ve donanım intrinsics (`atomic_*`, `inb/outb`, `rdtsc`, `read_cr3`, `write_cr3`, `invlpg`)
- [x] Rust-tarzı `match` deyimi ve `std/core/spinlock.rca`
- [x] Freestanding `std/core/` (`mem`, `str`, `bits`, `cpu`, `spinlock`) ve `arctian_gdt.rca`
- [x] Karanlık temalı Windows & Linux kurulum araçları (`installer/`)

## Sıradaki Uzun Vadeli Hedefler (`/goal`)
1. **Assembly Üstü Performans (v0.2):**
   - SSA IR + Graph Coloring / Linear Scan Register Allocator (caller-saved + callee-saved tam kullanımı)
   - Loop-Invariant Code Motion (LICM), Loop Unrolling ve SIMD (`SSE2`/`AVX2`) otomatik vektörleştirme
   - `f32`/`f64` donanımsal SSE2 kod üretimi
2. **C & Rust Özellik Eşitliği (v0.3):**
   - `union`, veri taşıyan `enum`, `[]T` slice sınır/dilimleme ve `defer` + `Result`/`Option` ergonomisi
   - Inline `asm` için `in`/`out`/`clobber` register bağlama
   - Modül görünürlüğü (`pub` / özel), çok dosyalı paralel derleme ve generics
3. **HTML Kadar Kolay Geliştirici Deneyimi (v0.4):**
   - Tek komutla proje oluşturma (`roca new`), otomatik hata düzeltme önerileri (renkli Türkçe/İngilizce diagnostik), LSP (IDE otomatik tamamlama)
4. **Arctian OS Tam Göçü (v0.5):**
   - `main_kernel` (`idt.c`, `pic.c`, `paging.c`, `syscall.c`, `ring3.c`, `vmm_space.c`) ve `kernel_plus` sürücülerinin tamamen `.rca`'ya taşınması ve QEMU üzerinde boot doğrulaması
