# Roca Hedef Yol Haritası (`ROADMAP.md`)

**Ana Hedef:** Roca (`.rca`), hızda el yazısı Assembly / `gcc -O2` seviyesini yakalayıp geçen, bellek/kriptografi/donanım güvenliğinde **dünyanın en güvenli sistem programlama dili** olmayı hedefleyen, **Arctian OS** çekirdeğini tamamen taşıyabilen saf makine kodu derleyicisidir (sıfır C bağımlılığı, sıfır harici assembler).

## Tamamlananlar (`v0.1.0`)
- [x] Doğrudan x86_64 ve ARM64 makine kodu üreticisi (ELF64 `.o`, PE/COFF `.obj`, flat `.bin` — `.s` ara dosyası yok)
- [x] IR optimizasyonları (Inlining, TCO, LICM, Copy/Const Prop, Strength Reduction, DCE) ve register allocator
- [x] Yerleşik atomikler, port I/O, CPU intrinsics ve satır içi `asm`
- [x] Freestanding `std/core/` (`mem`, `str`, `bits`, `cpu`, `spinlock`, `fmt`), `std/mobile/` ve `rocaui`
- [x] Saf Roca Stage-3 self-hosted derleyici (`selfhost/src/*.rca`)

## Tamamlananlar (`v0.2.0` — Güvenlik, Kanıt ve Olgunluk Sıçraması, %100 Saf Roca / 0 C Değişikliği)
- [x] **Deterministik Reproducible Stage-3 Bootstrap:** x86_64 `IR_CAST` (`cvtsi2sd`/`cvttsd2si`, dar tamsayı truncation/sign-ext), işaretsiz `div`/`shr`/karşılaştırmalar ve bit-kesin IEEE-754 `f64` ayrıştırıcısı ile `Stage-2 == Stage-3` bit-düzeyinde özdeş derleme (`sha256sum`)
- [x] **Sıkı `safe` / `unsafe` Sınırı + Politika Motoru:** Ham `*T`, `int as *T`, `asm`, `extern`, `union`, `static mut` ve donanım intrinsics yalnızca `unsafe` içinde; `--forbid-unsafe` ve `roca.pkg` (`allow_unsafe = false`) ile modül bazlı tam yasak
- [x] **Sağlam (Sound) Bellek & Ömür Motoru:** Kötümser dal birleştirme (`MAYBE_FREED`/`MAYBE_UNINIT`/`MAYBE_NULL`), alias-group UAF/double-free, 2 geçişli döngü sabit-nokta analizi, `struct` alan bitmaskesi, dolaylı `&local` kaçış tespiti, kısa-devre `and`/`or` daraltma ve `@linear` kaynak tüketimi zorunluluğu
- [x] **Güvenli Tipler & Değer Aralığı Kanıtlayıcı:** `&T`/`&mut T` (null-olmayan referans), `?T`, veri taşıyan (tagged) `enum` + zorunlu tüketici (exhaustive) `match`, `@must_use`, `u64[0..7]` / `i64 != 0` / `@requires` / `@ensures` ve sıfır-maliyetli statik kanıt (`--strict-proof`)
- [x] **Sıfır Sessiz UB (Çalışma Zamanı Tuzakları):** Dinamik dizi/slice sınır kontrolü, sıfıra bölme kontrolü, varsayılan taşma kontrollü `+`/`-`/`*` (`ud2`/`brk #0`) + açık sarma (`+%`, `-%`, `*%`) ve doyurma (`+|`, `-|`, `*|`) operatörleri
- [x] **Sabit-Zamanlı Kriptografi (`secret T`):** `secret` dallanma (`R0130`), indeksleme (`R0131`), bölme (`R0132`) ve örtük deklassifikasyon (`R0204`) yasakları + kapsam çıkışında otomatik `IR_ZEROIZE` (`rep stosb`)
- [x] **İkili Sertleştirme (Binary Hardening):** x86_64 + ARM64 `.note.GNU-stack` (NX yığın, sıfır linker uyarısı), Intel CET `endbr64` / ARM64 `bti c`, Linux x86_64 `%fs:0x28` stack canary
- [x] **Tedarik Zinciri & Geliştirici Deneyimi:** Saf Roca FIPS 180-4 SHA-256 (`roca hash`), `roca.pkg` politika/bütünlük doğrulayıcı, Rust-seviyesi kaynak-satırlı tanı çıktıları, `std/core/result.rca`, `std/core/safe_lock.rca`, güncellenmiş `roca_lsp.py` ve resmi `SPEC.md`

## Sıradaki Hedefler (`v0.3.0+`)
1. **Dış Denetim & İleri Güvenlik (`v0.3`):**
   - `selfhost/src/*.rca` kod tabanının tamamının `--legacy-unsafe` olmadan sıkı v0.2 `safe`/`unsafe` kurallarına taşınması
   - Bölgeli/Ömürlü (lifetime-parameterized) `&'a T` referanslar ve `borrow` aliasing (tek `&mut` kuralı)
   - Fuzzing + SMT / Z3 köprüsü ile `@requires`/`@ensures` tam formel doğrulama
2. **Üst Düzey Optimizasyon & Generics (`v0.4`):**
   - SSA IR + Graph Coloring / Linear Scan Register Allocator, SIMD (`SSE2`/`AVX2`/`NEON`)
   - Parametrik generics (`Result<T, E>`, `Option<T>`, `SafeMutex<T>`)
3. **Arctian OS Tam Göçü (`v0.5`):**
   - `main_kernel` ve sürücülerin tamamen güvenli Roca `v0.2+` üzerine taşınması ve QEMU üzerinde boot doğrulaması
