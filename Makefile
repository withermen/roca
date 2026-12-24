CC ?= gcc
CFLAGS = -std=c11 -Wall -Wextra -O2 -Iinclude
LDFLAGS =

SRCS = src/main.c src/lexer.c src/ast.c src/parser.c src/sema.c src/safety.c src/pkg.c src/ir.c src/opt.c src/mc_x64.c src/mc_arm64.c
OBJS = $(SRCS:src/%.c=build/%.o)
TARGET = build/roca

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

build/%.o: src/%.c
	@mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf build/*.o build/roca build/roca.exe

.PHONY: all clean
