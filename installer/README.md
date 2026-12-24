# Roca Kurulum Araçları

## Windows (Karanlık Tema GUI `.exe`)
```powershell
gcc -std=c11 -Wall -Wextra -O2 -mwindows installer/win_installer.c -lgdi32 -luser32 -ladvapi32 -lshell32 -o build/roca-setup-win64.exe
.\build\roca-setup-win64.exe
```
Varsayılan olarak `%LOCALAPPDATA%\Roca` dizinine `bin\roca.exe` ve `std\` dosyalarını kurar, kullanıcı `PATH` değişkenine otomatik ekler.

## Debian / Ubuntu (`.deb`)
```bash
bash installer/build_linux_pkgs.sh
sudo dpkg -i build/roca_0.1.0_amd64.deb
```
`roca` derleyicisini `/usr/bin/roca` altına ve standart kütüphaneyi `/usr/share/roca/std/` altına kurar.

## Arch Linux (`PKGBUILD`)
```bash
cd installer/arch
makepkg -si
```

## Evrensel Linux Kurulum Betiği (Karanlık ANSI / GTK Dialog)
```bash
bash installer/install_linux.sh
```
