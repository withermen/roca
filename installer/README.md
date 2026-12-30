# Roca Installers & Packaging (`v0.2.2`)

## Windows (Standalone Dark-Theme GUI `.exe`)

Download `roca-0.2.2-win64-setup.exe` from the [GitHub Releases](https://github.com/withermen/roca/releases) page and run it. It installs `bin\roca.exe` (the pure-Roca `v0.2.2` Stage-3 compiler) and `std\` into `%LOCALAPPDATA%\Roca` and automatically adds `bin\` to your user `PATH`.

> **Note about Windows SmartScreen ("Windows protected your PC"):**
> Because Roca is an independent open-source project and does not currently purchase a commercial EV/OV code-signing certificate, Windows Defender SmartScreen will display a *"Windows protected your PC"* warning when you first run the installer. This is expected for unsigned open-source `.exe` installers.
>
> To verify the file and continue:
> 1. Compare the SHA-256 hash (`certutil -hashfile roca-0.2.2-win64-setup.exe SHA256`) against the checksum published in the GitHub Release notes.
> 2. Click **More info** → **Run anyway** (or build the installer yourself from source below).

**Build the standalone Windows installer from Linux (with MinGW-w64):**
```bash
bash installer/build_win_installer.sh
# Output: build/roca-0.2.2-win64-setup.exe
```

**Or build directly on Windows (MinGW-w64 GCC, adjacent `roca.exe`):**
```powershell
gcc -std=c11 -Wall -Wextra -O2 -mwindows installer/win_installer.c -lgdi32 -luser32 -ladvapi32 -lshell32 -o build/roca-setup-win64.exe
.\build\roca-setup-win64.exe
```

---

## Debian / Ubuntu (`.deb`)

Download `roca_0.2.2_amd64.deb` from GitHub Releases and install it:
```bash
sudo dpkg -i roca_0.2.2_amd64.deb
roca --version
```
Installs the pure-Roca `v0.2.2` compiler to `/usr/bin/roca`, the standard library to `/usr/share/roca/std/`, and the Apache-2.0 license to `/usr/share/doc/roca/copyright`.

**Build `.deb` from source:**
```bash
bash installer/build_linux_pkgs.sh
```

---

## Arch Linux (`PKGBUILD`)
```bash
cd installer/arch
makepkg -si
```

---

## Universal Linux Installer Script (Dark ANSI / GTK Dialog)
```bash
bash installer/install_linux.sh
```
