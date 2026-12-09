#include "roca.h"
#include "lexer.h"
#include "parser.h"
#include "sema.h"
#include "ir.h"
#include "opt.h"
#include "codegen.h"
#include "mc_x64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/wait.h>
#endif

char *roca_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);
    if (out_len) *out_len = rd;
    return buf;
}

char *roca_strdup_n(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static void derive_stem(const char *path, char *out, size_t out_sz) {
    size_t len = strlen(path);
    if (len >= 4 && strcmp(path + len - 4, ".rca") == 0) {
        len -= 4;
    }
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, path, len);
    out[len] = '\0';
}

static void print_usage(void) {
    printf("Roca Derleyici v%s\n", ROCA_VERSION);
    printf("Kullanim:\n");
    printf("  roca build <dosya.rca> [secenekler]\n");
    printf("  roca run   <dosya.rca>\n");
    printf("  roca --version | --help\n\n");
    printf("Secenekler:\n");
    printf("  -o <cikti>             Cikti dosya adi\n");
    printf("  -c                     Sadece object (.o) uret\n");
    printf("  --freestanding         Libc olmadan bare-metal/OS modu\n");
    printf("  --target <hedef>       host | arctian-x64 | linux-x64 | win-x64\n");
    printf("  --emit-asm             Uretilen assembly kodunu sakla (.s)\n");
    printf("  --emit-bin             Ham makine kodu dosyasi uret (.bin)\n");
    printf("  --emit-ir              Roca IR ciktisini yazdir\n");
    printf("  -O0 | -O1 | -O2        Optimizasyon seviyesi (varsayilan -O2)\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0) {
        printf("roca %s\n", ROCA_VERSION);
        return 0;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_usage();
        return 0;
    }

    CompilerOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.target = TARGET_HOST;
    opts.opt_level = 2;

    int i = 1;
    if (strcmp(argv[1], "build") == 0) {
        i = 2;
    } else if (strcmp(argv[1], "run") == 0) {
        opts.run_after = true;
        i = 2;
    }

    for (; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            opts.output_path = argv[++i];
        } else if (strcmp(argv[i], "-c") == 0) {
            opts.compile_only = true;
        } else if (strcmp(argv[i], "--freestanding") == 0) {
            opts.freestanding = true;
        } else if (strcmp(argv[i], "--emit-asm") == 0) {
            opts.emit_asm = true;
        } else if (strcmp(argv[i], "--emit-bin") == 0) {
            opts.emit_bin = true;
        } else if (strcmp(argv[i], "--emit-ir") == 0) {
            opts.emit_ir = true;
        } else if (strcmp(argv[i], "-O0") == 0) {
            opts.opt_level = 0;
        } else if (strcmp(argv[i], "-O1") == 0) {
            opts.opt_level = 1;
        } else if (strcmp(argv[i], "-O2") == 0) {
            opts.opt_level = 2;
        } else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
            const char *t = argv[++i];
            if (strcmp(t, "arctian-x64") == 0) {
                opts.target = TARGET_ARCTIAN_X64;
                opts.freestanding = true;
            } else if (strcmp(t, "linux-x64") == 0) {
                opts.target = TARGET_LINUX_X64;
            } else if (strcmp(t, "win-x64") == 0) {
                opts.target = TARGET_WIN_X64;
            } else {
                opts.target = TARGET_HOST;
            }
        } else if (argv[i][0] != '-') {
            opts.input_path = argv[i];
        } else {
            fprintf(stderr, "Bilinmeyen secenek: %s\n", argv[i]);
            return 1;
        }
    }

    if (!opts.input_path) {
        fprintf(stderr, "Hata: .rca kaynak dosyasi belirtilmedi.\n");
        return 1;
    }

    size_t len = 0;
    char *src = roca_read_file(opts.input_path, &len);
    if (!src) {
        fprintf(stderr, "Hata: Dosya okunamadi: %s\n", opts.input_path);
        return 1;
    }

    int exit_code = 1;
    Lexer lex;
    lexer_init(&lex, src, len);

    Parser parser;
    parser_init(&parser, &lex);
    Program prog = parser_parse_program(&parser);
    if (parser.had_error) {
        ast_free_program(&prog);
        free(src);
        return 1;
    }

    SemaContext sema;
    sema_init(&sema);
    if (!sema_analyze(&prog, &sema)) {
        sema_free(&sema);
        ast_free_program(&prog);
        free(src);
        return 1;
    }

    IRModule *ir = ir_build(&prog, &sema);
    if (!ir) {
        fprintf(stderr, "Hata: IR uretimi basarisiz.\n");
        sema_free(&sema);
        ast_free_program(&prog);
        free(src);
        return 1;
    }

    opt_run(ir, opts.opt_level);

    if (opts.emit_ir) {
        ir_dump(ir, stdout);
    }

    char stem[512];
    derive_stem(opts.input_path, stem, sizeof(stem));

    if (opts.emit_asm) {
        char asm_path[544];
        snprintf(asm_path, sizeof(asm_path), "%s.s", stem);
        if (!codegen_x64(ir, &opts, asm_path)) {
            fprintf(stderr, "Hata: Assembly uretimi basarisiz: %s\n", asm_path);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 1;
        }
    }

    McObject mc_obj;
    if (!mc_compile_ir(ir, &opts, &mc_obj)) {
        fprintf(stderr, "Hata: Makine kodu uretimi basarisiz (mc_x64).\n");
        ir_free(ir);
        sema_free(&sema);
        ast_free_program(&prog);
        free(src);
        return 1;
    }

    if (opts.emit_bin) {
        char bin_path[544];
        const char *bpath = opts.output_path ? opts.output_path : bin_path;
        if (!opts.output_path) {
            snprintf(bin_path, sizeof(bin_path), "%s.bin", stem);
        }
        if (!mc_write_flat_bin(&mc_obj, bpath)) {
            fprintf(stderr, "Hata: Flat binary yazilamadi: %s\n", bpath);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 1;
        }
        if (!opts.compile_only && !opts.freestanding && !opts.run_after) {
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 0;
        }
    }

    RocaTarget eff_target = opts.target;
    if (eff_target == TARGET_HOST) {
#ifdef _WIN32
        eff_target = TARGET_WIN_X64;
#else
        eff_target = TARGET_LINUX_X64;
#endif
    }
    bool use_elf = (eff_target == TARGET_ARCTIAN_X64 || eff_target == TARGET_LINUX_X64);

    char default_out[544];
    const char *out_path = opts.output_path;
    bool is_obj = opts.freestanding || opts.compile_only;
    if (!out_path) {
        if (is_obj) {
            snprintf(default_out, sizeof(default_out), "%s.o", stem);
        } else {
#ifdef _WIN32
            snprintf(default_out, sizeof(default_out), "%s.exe", stem);
#else
            snprintf(default_out, sizeof(default_out), "%s", stem);
#endif
        }
        out_path = default_out;
    }

    if (is_obj) {
        bool ok = use_elf ? mc_write_elf64_obj(&mc_obj, out_path)
                          : mc_write_coff_obj(&mc_obj, out_path);
        if (!ok) {
            fprintf(stderr, "Hata: Object dosyasi yazilamadi: %s\n", out_path);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 1;
        }
        exit_code = 0;
    } else {
        char tmp_obj[544];
        snprintf(tmp_obj, sizeof(tmp_obj), "%s.roca_tmp.%s", stem, use_elf ? "o" : "obj");
        bool ok = use_elf ? mc_write_elf64_obj(&mc_obj, tmp_obj)
                          : mc_write_coff_obj(&mc_obj, tmp_obj);
        if (!ok) {
            fprintf(stderr, "Hata: Gecici object dosyasi yazilamadi: %s\n", tmp_obj);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 1;
        }

        char cmd[1280];
        snprintf(cmd, sizeof(cmd), "gcc \"%s\" -o \"%s\"", tmp_obj, out_path);
        int rc = system(cmd);
        remove(tmp_obj);

        if (rc != 0) {
            fprintf(stderr, "Hata: gcc linker basarisiz (kod=%d).\n", rc);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            free(src);
            return 1;
        }

        if (opts.run_after) {
            char run_cmd[600];
#ifdef _WIN32
            snprintf(run_cmd, sizeof(run_cmd), "\"%s\"", out_path);
            exit_code = system(run_cmd);
#else
            snprintf(run_cmd, sizeof(run_cmd), "./\"%s\"", out_path);
            int wstat = system(run_cmd);
            exit_code = WIFEXITED(wstat) ? WEXITSTATUS(wstat) : 1;
#endif
            if (!opts.output_path) {
                remove(out_path);
            }
        } else {
            exit_code = 0;
        }
    }

    mc_object_free(&mc_obj);
    ir_free(ir);
    sema_free(&sema);
    ast_free_program(&prog);
    free(src);
    return exit_code;
}
