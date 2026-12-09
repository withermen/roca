# Roca Kurulum Araclari (`installer/`)

Roca derleyicisi icin karanlik temali (dark theme) ve otomatik `PATH` yapilandirmasi yapan Windows ve Linux kurulum araclarini icerir.

## 1. Windows Kurulum Araci (`win_installer.c`)

Saf C11 ve Win32 API ile yazilmistir (`#121418` arka plan, `#1E222A` kart, `#E6EDF3` metin, `#3B82F6` vurgu ve `dwmapi.dll` uzerinden koyu baslik cubugu).

### Derleme
Proje kok dizininde:
```powershell
gcc -std=c11 -Wall -Wextra -O2 -mwindows installer/win_installer.c -lgdi32 -luser32 -ladvapi32 -lshell32 -o build/roca-setup-win64.exe
```

### Kullanim
- Grafik arayuz icin `build\roca-setup-win64.exe` dosyasini calistirip **Kur** butonuna tiklayin.
- Sessiz kurulum icin: `build\roca-setup-win64.exe --silent`
- Varsayilan olarak `%LOCALAPPDATA%\Roca` altina `bin\roca.exe` ve `std\` dosyalarini kopyalar.
- `HKCU\Environment` altindaki `Path` degerine `%LOCALAPPDATA%\Roca\bin` yolunu (tekrarsiz) ekler ve `WM_SETTINGCHANGE` yayinlar.

---

## 2. Linux Kurulum Araclari (`install_linux.sh` ve `linux_installer.c`)

### Kabuk Betigi (`install_linux.sh`)
Karanlik ANSI terminal arayuzu ve masaustu ortami varsa koyu temali (`GTK_THEME=Adwaita:dark`) `zenity` / `yad` diyalogu destekler.

```bash
chmod +x installer/install_linux.sh
./installer/install_linux.sh
```

Secenekler:
- `--prefix <dizin>`: Ozel kurulum dizini (varsayilan: `~/.local/roca`).
- `--cli`: Zorunlu terminal arayuzu.
- `-y`, `--yes`: Onay sormadan kurulum.

### Tasinabilir C11 Kurulum Kaynagi (`linux_installer.c`)
Harici kutuphane bagimliligi olmadan saf C11 + POSIX ile derlenebilir:

```bash
make -C installer
# veya dogrudan:
gcc -std=c11 -Wall -Wextra -O2 installer/linux_installer.c -o build/roca-setup-linux
./build/roca-setup-linux
```

Her iki Linux araci da `~/.local/roca/bin/roca` ve `~/.local/roca/std/` kurulumunu yapar, ardindan `~/.bashrc` ve `~/.zshrc` dosyalarina tekrarsiz sekilde `PATH` ekler.
