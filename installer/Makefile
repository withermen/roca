CC ?= gcc
CFLAGS = -std=c11 -Wall -Wextra -O2

all: linux

linux: linux_installer.c
	mkdir -p ../build
	$(CC) $(CFLAGS) linux_installer.c -o ../build/roca-setup-linux

win: win_installer.c
	mkdir -p ../build
	$(CC) $(CFLAGS) -mwindows win_installer.c -lgdi32 -luser32 -ladvapi32 -lshell32 -o ../build/roca-setup-win64.exe

clean:
	rm -f ../build/roca-setup-linux ../build/roca-setup-win64.exe

.PHONY: all linux win clean
