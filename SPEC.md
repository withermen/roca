# Roca Dil ve Güvenlik Spesifikasyonu (`SPEC.md` — `v0.2.0`)

Bu belge, **Roca v0.2.0** saf-Roca (`selfhost/src/*.rca`, 0 C kodu) derleyicisinin resmi bellek, tip, güvenlik kanıtlama, sabit-zamanlı kriptografi, ikili sertleştirme (binary hardening) ve tedarik zinciri güvenlik kurallarını tanımlar.

---

## 1. Güvenli / Güvensiz (`Safe` / `Unsafe`) Sınırı

Roca v0.2, varsayılan olarak **Safe Roca** modunda derler. Güvenli kodda aşağıdakilerin tamamı **derleme hatasıdır** ve yalnızca açık `unsafe { ... }` bloğu veya `unsafe fn` içinde kullanılabilir:

| Kural Kodu | Yasaklanan İşlem (Safe Kodda) | Güvenli Alternatif |
| :--- | :--- | :--- |
| `R0110` | Ham işaretçi (`*T`) dereferansı (`*p`), indekslemesi (`p[i]`) ve alan erişimi (`p.x`) | `&T`, `&mut T`, `?T`, `[N]T`, `[]T` |
| `R0111` | Tamsayıdan ham işaretçiye dönüşüm (`addr as *T`) | `unsafe` donanım katmanı |
| `R0112` | Satır içi assembly (`asm { ... }`) | `std/core/cpu.rca` sarmalayıcıları |
| `R0113` | `extern "C"` ve `unsafe fn` fonksiyon çağrıları, ham `free`/`kfree` | Güvenli sarmalayıcı fonksiyonlar |
| `R0114` | Etiketsiz `union` alanı okuma veya yazma | Veri taşıyan (tagged) `enum` + `match` |
| `R0115` | Global veya `static mut` değişkene yazma | `SafeMutexI64` (`std/core/safe_lock.rca`) |
| `R0116` | Ayrıcalıklı CPU / port / MSR / kontrol yazmacı intrinsic çağrıları | Çekirdek `unsafe` sürücü katmanı |
| `R0100` | `--forbid-unsafe` veya `roca.pkg` içinde `allow_unsafe = false` varken `unsafe` / `extern` kullanımı | %100 güvenli saf Roca modülü |

> **Önyükleme Uyumluluğu:** Eski `v0.1` sözdizimiyle yazılmış çekirdek/bootstrap kaynakları için `--legacy-unsafe` bayrağı mevcuttur; tüm yeni kullanıcı projelerinde varsayılan olarak **kapalıdır**.

---

## 2. Tip Sistemi ve Değişmezlik (Immutability)

* **Değişmezlik:** `let` ile tanımlanan yerel değişkenler ve `&T` paylaşımlı referanslar üzerinden yazma derleme zamanında reddedilir (`R0211`, `R0212`). Değiştirilebilirlik `mut` ve `&mut T` ile açıkça belirtilmelidir.
* **Null Olmayan Referanslar (`&T` / `&mut T`):** `null` değeri `&T` veya `&mut T` tipine atanamaz/geçilemez (`R0203`). Null olasılığı olan referanslar açıkça `?T` (nullable/optional pointer) olarak tanımlanmalı ve erişimden önce `if p != null` veya kısa-devre `p != null and ...` ile daraltılmalıdır (`R0104`).
* **Veri Taşıyan (Tagged) `enum` ve Tüketici (Exhaustive) `match`:**
  * Varyantlar yük taşıyabilir (`enum ResultI64 { Ok(i64), Err(i64) }`), bellek düzeni `16 bayt` (`[tag: i64, payload: i64]`, hizalama `8`).
  * `enum` ve `bool` üzerindeki her `match` deyimi tüm varyantları veya `_` joker kolunu kapsamalıdır (`R0201`).
* **Zorunlu Kullanım ve Lineer Kaynaklar (`@must_use`, `@linear`):**
  * `@must_use` işaretli fonksiyonların dönüş değerini ifade deyimi olarak çöpe atmak derleme hatasıdır (`R0202`).
  * `@linear` işaretli `struct` değerleri kapsamdan çıkmadan tüketilmelidir (ör. `safe_mutex_unlock(guard)` veya `return guard`); aksi halde kaynak sızıntısı hatası (`R0105`) verilir.

---

## 3. Sağlam (Sound) Derleme Zamanı Güvenlik ve Kanıt Motoru

Güvenlik motoru ([safety.rca](file:///home/antigravity/withermen/roca/selfhost/src/safety.rca)) **kötümser (sound)** kafes (lattice) birleştirmesi kullanır:

* **Durum Kafesi:** `UNINIT`, `MAYBE_UNINIT`, `INIT`, `NULL`, `MAYBE_NULL`, `NONNULL`, `OWNED`, `FREED`, `MAYBE_FREED`.
  * `if`/`elif`/`else` dallarının yalnızca birinde yapılan `free(p)` çıkışta `MAYBE_FREED` olur; sonraki dereferans `R0101` (use-after-free), ikinci `free` ise `R0102` (double-free) hatası verir.
  * `while` ve `for..in` döngüleri **2 geçişli sabit-nokta (fixed-point)** analizi ile incelenir; döngü içinde serbest bırakılan işaretçi ikinci turda `R0102` olarak yakalanır.
* **Alias Takibi:** Aynı bellek kaynağına işaret eden takma adlar (`let q = p; free(p); *q`) aynı `alias_group` altında izlenir ve `R0101` ile reddedilir.
* **Alan Bazlı Başlatma (Struct Field Bitmask):** Başlatılmamış `struct` alanı okuma (`R0103`) stack bilgi sızıntısını önlemek için reddedilir.
* **Dolaylı Sarkan İşaretçi (Dangling Pointer):** `&local` adresinin doğrudan veya aracı bir değişken üzerinden fonksiyondan döndürülmesi, dış kapsama, globale veya `*out` hedefine yazılması engellenir (`R0106`).
* **Değer Aralığı / Refinement Tipleri ve Sıfır-Maliyetli Kanıt:**
  * Sözdizimi: `u64[0..7]`, `i64[1..=10]`, `i64 != 0`, `@requires(cond)`, `@ensures(cond)`.
  * Aralık kanıtlayıcı (`ShInterval`) `for i in 0..N`, `if i >= 0 and i < N`, `if d != 0`, kısa-devre `and`/`or` ve aralık tiplerini izleyerek erişimin güvenli olduğunu statik olarak kanıtlar (`bounds_proven`, `div_proven`, `overflow_proven`).
  * **Statik kanıtlanan erişimlerde çalışma zamanı kontrolü üretilmez (sıfır maliyet).**
  * `--strict-proof` bayrağı ile statik olarak kanıtlanamayan dinamik sınır/bölme erişimleri çalışma zamanı tuzağı yerine **derleme hatasına** (`R0121`, `R0123`) dönüştürülebilir.

---

## 4. Aritmetik Semantiği ve Çalışma Zamanı Tuzakları (Sıfır Sessiz UB)

| İşlem | Varsayılan v0.2 Semantiği | Açık Modlar |
| :--- | :--- | :--- |
| `+`, `-`, `*` | **Taşma kontrollü (checked):** Statik kanıtlanamayan her işaretli/işaretsiz taşmada (dar `u8/u16/u32` üst sınırları dahil) donanım tuzağı (`x86_64: ud2`, `ARM64: brk #0`) | Sarma: `+%`, `-%`, `*%` <br> Doyurma: `+\|`, `-\|`, `*\|` |
| `/`, `%` | Statik kanıtlanamayan bölende çalışma zamanı sıfır kontrolü + tuzak (`ud2` / `brk #0`); negatif işaretli modda (`-3 % 2 == -1`) `-O0` ile `-O2` birebir özdeştir | `i64 != 0` ile sıfır-maliyetli statik kanıt |
| `arr[i]`, `slice[i]` | Statik kanıtlanamayan indekste işaretsiz aralık kontrolü (`(u64)i < len`), ihlalde tuzak (`ud2` / `brk #0`) | `for i in 0..N`, `u64[0..N)` ile sıfır-maliyetli kanıt |
| `<<`, `>>` | Sabit kaydırma miktarı `0..63` dışındaysa derleme hatası (`R0124`); işaretsiz `>>` mantıksal (`shr`), işaretli `>>` aritmetik (`sar`) | — |

---

## 5. Sabit-Zamanlı Kriptografi (`secret T`) ve Otomatik Bellek Sıfırlama

* **Tip Bulaşması (Taint Tracking):** `secret T` değerleriyle yapılan işlemler `secret` sonucunu korur; `secret` bir değerin sıradan (public) tipe örtük atanması veya döndürülmesi derleme hatasıdır (`R0204`).
* **Yan-Kanal Yasakları:**
  * `R0130`: `secret` değer üzerinde `if` / `while` / kısa-devre `and`/`or` dallanması yasaktır.
  * `R0131`: `secret` değer ile dizi/slice indeksleme (cache-timing sızıntısı) yasaktır.
  * `R0132`: `secret` değer ile donanımsal değişken-zamanlı bölme (`/`) veya mod (`%`) yasaktır.
* **Otomatik Sıfırlama (Zeroize):** `secret` yerel değişkenler fonksiyon dönüşünde (`return`) ve kapsam çıkışında optimizasyon tarafından silinemeyen `IR_ZEROIZE` (`x86_64: xor eax,eax; cld; rep stosb`, `ARM64: strb` döngüsü) ile bellekten fiziksel olarak temizlenir.

---

## 6. İkili Sertleştirme (Binary Hardening)

Roca v0.2 doğrudan ürettiği ELF64 nesne dosyalarına harici assembler veya C derleyicisi olmadan şu donanım/ABI korumalarını gömer:
* **NX Yığın (`.note.GNU-stack`):** Hem x86_64 hem ARM64 ELF64 çıktılarında `SHF_EXECINSTR` bayraksız `.note.GNU-stack` bölümü üretilir (sıfır linker uyarısı, çalıştırılamaz stack).
* **Kontrol Akışı Bütünlüğü (CFI):** Her fonksiyon girişinde x86_64 üzerinde Intel CET `endbr64` (`F3 0F 1E FA`), ARM64 üzerinde `bti c` (`0xD503245F`) üretilir.
* **Stack Canary (`%fs:0x28`):** Linux x86_64 hedeflerinde stack dizisi veya büyük yerel tampon (`>= 32 bayt`) içeren fonksiyonlara otomatik olarak TLS `%fs:0x28` canary yükleme ve epilog doğrulaması (`xor %fs:0x28, %r10; je ok; ud2`) eklenir (`--freestanding` / `--no-canary` ile bare-metal çekirdeklerde kapatılabilir).

---

## 7. Tedarik Zinciri Güvenliği (`roca.pkg` ve Saf Roca SHA-256)

* **Saf Roca FIPS 180-4 SHA-256:** [pkg.rca](file:///home/antigravity/withermen/roca/selfhost/src/pkg.rca) içinde sıfır-libc saf Roca SHA-256 (`roca hash <dosya>`) ve sabit-zamanlı özet doğrulama (`sh_pkg_verify_sha256`) bulunur.
* **Manifest Politikaları:** Derleyici, kaynak dosyanın dizininde `roca.pkg` algıladığında şu kuralları otomatik uygular:
  * `allow_unsafe = false` -> `--forbid-unsafe` politikasını zorunlu kılar (`R0100`).
  * `strict_proof = true` -> `--strict-proof` politikasını zorunlu kılar (`R0121`/`R0123`).
  * `sha256 = "<64-hex>"` -> kaynak dosyanın SHA-256 özetini sabit-zamanlı doğrular; uyuşmazlıkta derlemeyi durdurur (`R0301`).

---

## 8. Sıfır C Kodu ve Tekrarlanabilir 3-Aşamalı Önyükleme (Reproducible Bootstrap)

Roca v0.2 derleyicisinin tüm yeni yetenekleri yalnızca saf Roca ([selfhost/src/*.rca](file:///home/antigravity/withermen/roca/selfhost/src/)) içinde geliştirilmiştir; eski C11 bootstrap dosyaları (`src/*.c`, `include/*.h`) değiştirilmemiştir.

```bash
# Stage-1: Donmus saf Roca v0.1 -> v0.2 Stage-1
./build/roca_v01_bootstrap build selfhost/src/main.rca --target linux-x64 -O2 -o build/roca_v02_s1.o
gcc -no-pie build/roca_v02_s1.o -o build/roca_v02_stage1

# Stage-2: v0.2 Stage-1 -> v0.2 Stage-2 (sifir linker uyarisi)
./build/roca_v02_stage1 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s2.o
gcc -no-pie build/roca_v02_s2.o -o build/roca_v02_stage2

# Stage-3: v0.2 Stage-2 -> v0.2 Stage-3 (Stage-2 == Stage-3 bit-duzeyinde ozdes!)
./build/roca_v02_stage2 build selfhost/src/main.rca --legacy-unsafe --target linux-x64 -O2 -o build/roca_v02_s3.o
gcc -no-pie build/roca_v02_s3.o -o build/roca_v02_stage3
sha256sum build/roca_v02_s2.o build/roca_v02_s3.o
```
