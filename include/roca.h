#ifndef ROCA_H
#define ROCA_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define ROCA_VERSION "0.1.0"

typedef enum {
    TARGET_HOST = 0,       /* Mevcut isletim sistemi (Windows PE / Linux ELF) */
    TARGET_ARCTIAN_X64,    /* Freestanding System V AMD64 ELF64 (-mno-red-zone) */
    TARGET_ARCTIAN_ARM64,  /* Freestanding AArch64 ELF64 (AAPCS64) */
    TARGET_LINUX_X64,
    TARGET_WIN_X64
} RocaTarget;

typedef struct {
    const char *input_path;
    const char *output_path;
    RocaTarget  target;
    bool        freestanding;
    bool        emit_bin;
    bool        emit_ir;
    bool        compile_only; /* -c: sadece .o uret */
    bool        run_after;
    bool        no_safety;    /* --no-safety: derleme zamani guvenlik analizini kapat */
    bool        strict_pub;   /* --strict-pub: non-pub sembol kullanimini kontrol et */
    int         opt_level;    /* 0, 1, 2 */
} CompilerOptions;

char *roca_read_file(const char *path, size_t *out_len);
char *roca_strdup_n(const char *s, size_t n);

#endif /* ROCA_H */
