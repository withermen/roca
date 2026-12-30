CC ?= gcc
MINGW_CC ?= x86_64-w64-mingw32-gcc
CFLAGS = -std=c11 -Wall -Wextra -O2

all: linux

linux: linux_installer.c
	mkdir -p ../build
	$(CC) $(CFLAGS) linux_installer.c -o ../build/roca-setup-linux

deb:
	bash build_linux_pkgs.sh

win:
	bash build_win_installer.sh

win-thin: win_installer.c
	mkdir -p ../build
	$(MINGW_CC) $(CFLAGS) -mwindows win_installer.c -lgdi32 -luser32 -ladvapi32 -lshell32 -o ../build/roca-setup-win64.exe

clean:
	rm -f ../build/roca-setup-linux ../build/roca-setup-win64.exe ../build/roca-*-win64-setup.exe ../build/roca_*_amd64.deb ../build/win_payload.h

.PHONY: all linux deb win win-thin clean
