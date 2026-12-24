#include "roca.h"
#include "lexer.h"
#include "parser.h"
#include "sema.h"
#include "safety.h"
#include "pkg.h"
#include "ir.h"
#include "opt.h"
#include "mc_x64.h"
#include "mc_arm64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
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

/* =========================================================================
 * Modul / Import Cozumleyici (Dongu Korumali)
 * ========================================================================= */

typedef struct {
    char  **paths;
    size_t  count;
    size_t  cap;
} ImportState;

static void normalize_path(const char *path, char *out, size_t out_sz) {
    char tmp[1024];
    size_t plen = strlen(path);
    if (plen >= sizeof(tmp)) plen = sizeof(tmp) - 1;
    for (size_t i = 0; i < plen; i++) {
        tmp[i] = (path[i] == '\\') ? '/' : path[i];
    }
    tmp[plen] = '\0';

    const char *segs[128];
    int seg_count = 0;
    bool is_abs = (tmp[0] == '/');
    char *p = tmp;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = '\0';

        if (strcmp(start, ".") == 0) {
            continue;
        }
        if (strcmp(start, "..") == 0 && seg_count > 0 && strcmp(segs[seg_count - 1], "..") != 0) {
            seg_count--;
            continue;
        }
        if (seg_count < 128) {
            segs[seg_count++] = start;
        }
    }

    size_t pos = 0;
    if (is_abs && pos + 1 < out_sz) {
        out[pos++] = '/';
    }
    for (int i = 0; i < seg_count; i++) {
        size_t slen = strlen(segs[i]);
        if (i > 0 && pos + 1 < out_sz) {
            out[pos++] = '/';
        }
        if (pos + slen >= out_sz) {
            slen = (out_sz > pos + 1) ? (out_sz - pos - 1) : 0;
        }
        memcpy(out + pos, segs[i], slen);
        pos += slen;
    }
    if (pos == 0 && out_sz >= 2) {
        out[pos++] = '.';
    }
    out[pos] = '\0';
}

static bool import_state_has(const ImportState *st, const char *norm_path) {
    for (size_t i = 0; i < st->count; i++) {
        if (strcmp(st->paths[i], norm_path) == 0) return true;
    }
    return false;
}

static bool import_state_add(ImportState *st, const char *norm_path) {
    if (st->count == st->cap) {
        size_t ncap = st->cap ? st->cap * 2 : 16;
        char **narr = (char **)realloc(st->paths, ncap * sizeof(char *));
        if (!narr) return false;
        st->paths = narr;
        st->cap = ncap;
    }
    size_t len = strlen(norm_path);
    st->paths[st->count] = roca_strdup_n(norm_path, len);
    if (!st->paths[st->count]) return false;
    st->count++;
    return true;
}

static void import_state_free(ImportState *st) {
    for (size_t i = 0; i < st->count; i++) {
        free(st->paths[i]);
    }
    free(st->paths);
    st->paths = NULL;
    st->count = 0;
    st->cap = 0;
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool resolve_module_path(const char *importer_path, const Decl *imp,
                                char *out, size_t out_sz) {
    char rel[512];
    size_t rpos = 0;
    for (size_t i = 0; i < imp->as.import_decl.part_count; i++) {
        const char *part = imp->as.import_decl.parts[i];
        size_t plen = strlen(part);
        if (i > 0 && rpos + 1 < sizeof(rel)) {
            rel[rpos++] = '/';
        }
        if (rpos + plen >= sizeof(rel) - 5) return false;
        memcpy(rel + rpos, part, plen);
        rpos += plen;
    }
    memcpy(rel + rpos, ".rca", 5);

    /* 1. Once icinde bulunulan dosyanin dizinine gore ara */
    const char *last_sep = NULL;
    for (const char *p = importer_path; *p; p++) {
        if (*p == '/' || *p == '\\') last_sep = p;
    }
    if (last_sep) {
        size_t dir_len = (size_t)(last_sep - importer_path);
        if (dir_len + 1 + strlen(rel) + 1 < 1024) {
            char cand[1024];
            memcpy(cand, importer_path, dir_len);
            cand[dir_len] = '/';
            strcpy(cand + dir_len + 1, rel);
            if (file_exists(cand)) {
                normalize_path(cand, out, out_sz);
                return true;
            }
        }
    }

    /* 2. Calisma dizinine gore ara (orn. std/core/mem.rca) */
    if (file_exists(rel)) {
        normalize_path(rel, out, out_sz);
        return true;
    }

    /* 3. Kurulu bare-metal / kullanici kutuphanelerinde ara (roca_libs/ ve global libs/) */
    char pkg_cand[1024];
    if (pkg_resolve_import((const char *const *)imp->as.import_decl.parts,
                           imp->as.import_decl.part_count,
                           pkg_cand, sizeof(pkg_cand))) {
        normalize_path(pkg_cand, out, out_sz);
        return true;
    }

    return false;
}

static bool append_decl(Program *prog, size_t *cap, Decl *d) {
    if (prog->count == *cap) {
        size_t ncap = (*cap) ? (*cap) * 2 : 32;
        Decl **narr = (Decl **)realloc(prog->decls, ncap * sizeof(Decl *));
        if (!narr) return false;
        prog->decls = narr;
        *cap = ncap;
    }
    prog->decls[prog->count++] = d;
    return true;
}

static bool load_program_with_imports(const char *path, Program *out_prog,
                                      size_t *out_cap, ImportState *state) {
    char norm[1024];
    normalize_path(path, norm, sizeof(norm));
    if (import_state_has(state, norm)) {
        return true; /* Dongu veya tekrarli import korumasi */
    }
    if (!import_state_add(state, norm)) {
        return false;
    }

    size_t len = 0;
    char *src = roca_read_file(path, &len);
    if (!src) {
        fprintf(stderr, "Hata: Dosya okunamadi: %s\n", path);
        return false;
    }

    Lexer lex;
    lexer_init(&lex, src, len);

    Parser parser;
    parser_init(&parser, &lex);
    Program local_prog = parser_parse_program(&parser);
    free(src);

    if (parser.had_error) {
        ast_free_program(&local_prog);
        return false;
    }

    /* Once import edilen modulleri yukle (bagimliliklar once gelsin) */
    for (size_t i = 0; i < local_prog.count; i++) {
        Decl *d = local_prog.decls[i];
        if (d->kind != DECL_IMPORT) continue;

        char imp_path[1024];
        if (!resolve_module_path(path, d, imp_path, sizeof(imp_path))) {
            fprintf(stderr, "Hata [%d:%d]: Modul bulunamadi: ", d->line, d->col);
            for (size_t k = 0; k < d->as.import_decl.part_count; k++) {
                fprintf(stderr, "%s%s", k > 0 ? "." : "", d->as.import_decl.parts[k]);
            }
            fprintf(stderr, "\n");
            ast_free_program(&local_prog);
            return false;
        }

        if (!load_program_with_imports(imp_path, out_prog, out_cap, state)) {
            ast_free_program(&local_prog);
            return false;
        }
    }

    /* Ardindan bu dosyanin kendi bildirimlerini ekle */
    for (size_t i = 0; i < local_prog.count; i++) {
        Decl *d = local_prog.decls[i];
        if (d->kind == DECL_IMPORT) {
            ast_free_decl(d);
            local_prog.decls[i] = NULL;
        } else {
            if (!append_decl(out_prog, out_cap, d)) {
                local_prog.decls[i] = NULL;
                ast_free_decl(d);
                ast_free_program(&local_prog);
                return false;
            }
            local_prog.decls[i] = NULL;
        }
    }
    free(local_prog.decls);
    return true;
}

static bool make_dir_single(const char *path) {
#ifdef _WIN32
    int rc = _mkdir(path);
#else
    int rc = mkdir(path, 0755);
#endif
    if (rc == 0 || errno == EEXIST) {
        return true;
    }
    return false;
}

static bool ensure_dir_recursive(const char *path) {
    char buf[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1);

    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\\') buf[i] = '/';
    }
    while (len > 1 && buf[len - 1] == '/') {
        buf[--len] = '\0';
    }

    size_t start = 0;
    if (len >= 2 && buf[1] == ':') {
        start = 2;
    }
    if (buf[start] == '/') {
        start++;
    }

    for (size_t i = start; i <= len; i++) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] != '\0' && !make_dir_single(buf)) {
                return false;
            }
            buf[i] = saved;
        }
    }
    return true;
}

static const char *project_basename(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if ((*p == '/' || *p == '\\') && p[1] != '\0') {
            base = p + 1;
        }
    }
    return base;
}

static int cmd_new(const char *proj_name, bool is_lib) {
    if (!proj_name || proj_name[0] == '\0') {
        fprintf(stderr, "Hata: Proje adi belirtilmedi.\n");
        return 1;
    }

    char src_dir[1024];
    char entry_path[1024];
    char pkg_path[1024];
    const char *entry_rel = is_lib ? "src/lib.rca" : "src/main.rca";

    if (snprintf(src_dir, sizeof(src_dir), "%s/src", proj_name) >= (int)sizeof(src_dir) ||
        snprintf(entry_path, sizeof(entry_path), "%s/%s", proj_name, entry_rel) >= (int)sizeof(entry_path) ||
        snprintf(pkg_path, sizeof(pkg_path), "%s/roca.pkg", proj_name) >= (int)sizeof(pkg_path)) {
        fprintf(stderr, "Hata: Proje yolu cok uzun.\n");
        return 1;
    }

    if (!ensure_dir_recursive(src_dir)) {
        fprintf(stderr, "Hata: Dizin olusturulamadi: %s\n", src_dir);
        return 1;
    }

    FILE *fp_pkg = fopen(pkg_path, "wb");
    if (!fp_pkg) {
        fprintf(stderr, "Hata: Dosya olusturulamadi: %s\n", pkg_path);
        return 1;
    }
    fprintf(fp_pkg,
            "name = \"%s\"\n"
            "version = \"0.1.0\"\n"
            "kind = \"%s\"\n"
            "freestanding = %s\n"
            "entry = \"%s\"\n",
            project_basename(proj_name),
            is_lib ? "lib" : "app",
            is_lib ? "true" : "false",
            entry_rel);
    fclose(fp_pkg);

    FILE *fp_entry = fopen(entry_path, "wb");
    if (!fp_entry) {
        fprintf(stderr, "Hata: Dosya olusturulamadi: %s\n", entry_path);
        return 1;
    }
    if (is_lib) {
        fprintf(fp_entry,
                "// Roca Bare-Metal Kutuphanesi (%s)\n"
                "@export\n"
                "pub fn lib_version() -> u32 {\n"
                "    return 1\n"
                "}\n",
                project_basename(proj_name));
    } else {
        fprintf(fp_entry,
                "// Roca Projesi\n"
                "fn main() -> i64 {\n"
                "    return 0\n"
                "}\n");
    }
    fclose(fp_entry);

    printf("%s olusturuldu: %s\n", is_lib ? "Kutuphane" : "Proje", proj_name);
    printf("  - %s\n", pkg_path);
    printf("  - %s\n", entry_path);
    if (is_lib) {
        printf("Kurmak icin:\n");
        printf("  roca install %s\n", proj_name);
    } else {
        printf("Calistirmak icin:\n");
        printf("  roca run %s/src/main.rca\n", proj_name);
    }
    return 0;
}

static void print_usage(void) {
    printf("Roca Derleyici v%s\n", ROCA_VERSION);
    printf("Kullanim:\n");
    printf("  roca new     <proje_adi> [--lib]   Yeni uygulama veya bare-metal kutuphane\n");
    printf("  roca install <klasor> [--local]    Kutuphaneyi global veya ./roca_libs icine kur\n");
    printf("  roca libs                          Kurulu kutuphaneleri listele\n");
    printf("  roca remove  <ad> [--local]        Kurulu kutuphaneyi kaldir\n");
    printf("  roca fmt     <dosya.rca>           Kaynak kodu duzenli bicimlendirir\n");
    printf("  roca check   <dosya.rca>           Kod uretmeden tip/guvenlik kontrolu\n");
    printf("  roca build   <dosya.rca> [secenek] Makine kodu (.exe / .o / .obj / .bin) uret\n");
    printf("  roca run     <dosya.rca>           Derler ve calistirir\n");
    printf("  roca --version | --help\n\n");
    printf("Secenekler:\n");
    printf("  -o <cikti>             Cikti dosya adi\n");
    printf("  -c                     Sadece object (.o) uret\n");
    printf("  --freestanding         Libc olmadan bare-metal/OS modu\n");
    printf("  --target <hedef>       host | arctian-x64 | arctian-arm64 | linux-x64 | win-x64\n");
    printf("  --emit-bin             Ham makine kodu dosyasi uret (.bin)\n");
    printf("  --emit-ir              Roca IR ciktisini yazdir\n");
    printf("  --no-safety            Derleme zamani guvenlik analizini kapat\n");
    printf("  --strict-pub           Disa acik olmayan (non-pub) bildirim kontrolu\n");
    printf("  -O0 | -O1 | -O2        Optimizasyon seviyesi (varsayilan -O2)\n");
}

static int cmd_fmt(const char *path) {
    size_t len = 0;
    char *src = roca_read_file(path, &len);
    if (!src) {
        fprintf(stderr, "Hata: Dosya okunamadi: %s\n", path);
        return 1;
    }

    size_t out_cap = len * 2 + 128;
    char *out = (char *)malloc(out_cap);
    if (!out) {
        free(src);
        return 1;
    }

    size_t opos = 0;
    int indent = 0;
    bool in_str = false;
    bool in_blk_cmt = false;
    size_t i = 0;

    while (i < len) {
        size_t lstart = i;
        while (i < len && src[i] != '\n') i++;
        size_t lend = i;
        if (i < len && src[i] == '\n') i++;

        /* Satir sonu CR / bosluk temizle */
        while (lend > lstart && (src[lend - 1] == '\r' || src[lend - 1] == ' ' || src[lend - 1] == '\t')) {
            lend--;
        }
        /* Satir basi bosluk temizle */
        while (lstart < lend && (src[lstart] == ' ' || src[lstart] == '\t')) {
            lstart++;
        }

        if (lstart == lend) {
            if (opos + 1 >= out_cap) {
                out_cap *= 2;
                out = (char *)realloc(out, out_cap);
            }
            out[opos++] = '\n';
            continue;
        }

        int line_indent = indent;
        if (!in_str && !in_blk_cmt && src[lstart] == '}' && line_indent > 0) {
            line_indent--;
        }

        size_t needed = (size_t)line_indent * 4 + (lend - lstart) + 2;
        if (opos + needed >= out_cap) {
            out_cap = (out_cap + needed) * 2;
            out = (char *)realloc(out, out_cap);
        }
        for (int s = 0; s < line_indent * 4; s++) out[opos++] = ' ';
        memcpy(out + opos, src + lstart, lend - lstart);
        opos += (lend - lstart);
        out[opos++] = '\n';

        bool in_line_cmt = false;
        for (size_t k = lstart; k < lend; k++) {
            char ch = src[k];
            char nx = (k + 1 < lend) ? src[k + 1] : '\0';
            if (in_blk_cmt) {
                if (ch == '*' && nx == '/') { in_blk_cmt = false; k++; }
                continue;
            }
            if (in_line_cmt) break;
            if (in_str) {
                if (ch == '\\' && nx != '\0') { k++; continue; }
                if (ch == '"') in_str = false;
                continue;
            }
            if (ch == '/' && nx == '/') { in_line_cmt = true; continue; }
            if (ch == '/' && nx == '*') { in_blk_cmt = true; k++; continue; }
            if (ch == '"') { in_str = true; continue; }
            if (ch == '{') indent++;
            else if (ch == '}' && indent > 0) indent--;
        }
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(out);
        free(src);
        fprintf(stderr, "Hata: Dosya yazilamadi: %s\n", path);
        return 1;
    }
    fwrite(out, 1, opos, f);
    fclose(f);
    free(out);
    free(src);
    printf("Bicimlendirildi: %s\n", path);
    return 0;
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
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 ||
        strcmp(argv[1], "help") == 0) {
        print_usage();
        return 0;
    }

    if (strcmp(argv[1], "new") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Hata: Proje adi belirtilmedi.\nKullanim: roca new <proje_adi> [--lib]\n");
            return 1;
        }
        bool is_lib = (argc >= 4 && strcmp(argv[3], "--lib") == 0);
        return cmd_new(argv[2], is_lib);
    }
    if (strcmp(argv[1], "install") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Hata: Kutuphane klasoru belirtilmedi.\nKullanim: roca install <klasor> [--local]\n");
            return 1;
        }
        bool local_only = false;
        for (int a = 3; a < argc; a++) {
            if (strcmp(argv[a], "--local") == 0) local_only = true;
        }
        return pkg_cmd_install(argv[2], local_only);
    }
    if (strcmp(argv[1], "libs") == 0 || strcmp(argv[1], "list") == 0) {
        return pkg_cmd_list();
    }
    if (strcmp(argv[1], "fmt") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Hata: Dosya belirtilmedi.\nKullanim: roca fmt <dosya.rca>\n");
            return 1;
        }
        return cmd_fmt(argv[2]);
    }
    if (strcmp(argv[1], "remove") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Hata: Kutuphane adi belirtilmedi.\nKullanim: roca remove <ad> [--local]\n");
            return 1;
        }
        bool local_only = false;
        for (int a = 3; a < argc; a++) {
            if (strcmp(argv[a], "--local") == 0) local_only = true;
        }
        return pkg_cmd_remove(argv[2], local_only);
    }

    CompilerOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.target = TARGET_HOST;
    opts.opt_level = 2;
    bool check_only = false;

    int i = 1;
    if (strcmp(argv[1], "build") == 0) {
        i = 2;
    } else if (strcmp(argv[1], "run") == 0) {
        opts.run_after = true;
        i = 2;
    } else if (strcmp(argv[1], "check") == 0) {
        check_only = true;
        i = 2;
    }

    for (; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            opts.output_path = argv[++i];
        } else if (strcmp(argv[i], "-c") == 0) {
            opts.compile_only = true;
        } else if (strcmp(argv[i], "--freestanding") == 0) {
            opts.freestanding = true;
        } else if (strcmp(argv[i], "--emit-bin") == 0) {
            opts.emit_bin = true;
        } else if (strcmp(argv[i], "--emit-ir") == 0) {
            opts.emit_ir = true;
        } else if (strcmp(argv[i], "--no-safety") == 0) {
            opts.no_safety = true;
        } else if (strcmp(argv[i], "--strict-pub") == 0) {
            opts.strict_pub = true;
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
            } else if (strcmp(t, "arctian-arm64") == 0) {
                opts.target = TARGET_ARCTIAN_ARM64;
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

    int exit_code = 1;
    Program prog;
    memset(&prog, 0, sizeof(prog));
    size_t prog_cap = 0;
    ImportState imp_state;
    memset(&imp_state, 0, sizeof(imp_state));

    if (!load_program_with_imports(opts.input_path, &prog, &prog_cap, &imp_state)) {
        import_state_free(&imp_state);
        ast_free_program(&prog);
        return 1;
    }
    import_state_free(&imp_state);

    SemaContext sema;
    sema_init(&sema);
    if (!sema_analyze(&prog, &sema)) {
        sema_free(&sema);
        ast_free_program(&prog);
        return 1;
    }

    if (!opts.no_safety) {
        SafetyReport srep;
        if (!safety_analyze(&prog, &sema, &srep)) {
            sema_free(&sema);
            ast_free_program(&prog);
            return 1;
        }
    }

    if (opts.strict_pub) {
        size_t non_pub_count = 0;
        for (size_t di = 0; di < prog.count; di++) {
            Decl *d = prog.decls[di];
            if (!d || d->kind != DECL_FN || d->is_pub) continue;
            if (d->as.fn.name && strcmp(d->as.fn.name, "main") == 0) continue;
            if (d->as.fn.is_extern) continue;
            non_pub_count++;
            fprintf(stderr, "Pub Uyarisi [%d:%d]: '%s' fonksiyonu 'pub' ile isaretlenmemis.\n",
                    d->line, d->col, d->as.fn.name ? d->as.fn.name : "?");
        }
        if (non_pub_count > 0 && check_only) {
            sema_free(&sema);
            ast_free_program(&prog);
            return 1;
        }
    }

    if (check_only) {
        printf("Kontrol basarili: %s\n", opts.input_path);
        sema_free(&sema);
        ast_free_program(&prog);
        return 0;
    }

    IRModule *ir = ir_build(&prog, &sema);
    if (!ir) {
        fprintf(stderr, "Hata: IR uretimi basarisiz.\n");
        sema_free(&sema);
        ast_free_program(&prog);
        return 1;
    }

    opt_run(ir, opts.opt_level);

    if (opts.emit_ir) {
        ir_dump(ir, stdout);
    }

    char stem[512];
    derive_stem(opts.input_path, stem, sizeof(stem));

    bool is_arm64 = (opts.target == TARGET_ARCTIAN_ARM64);
    McObject mc_obj;
    if (is_arm64) {
        if (!mc_arm64_compile_ir(ir, &opts, &mc_obj)) {
            fprintf(stderr, "Hata: Makine kodu uretimi basarisiz (mc_arm64).\n");
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            return 1;
        }
    } else {
        if (!mc_compile_ir(ir, &opts, &mc_obj)) {
            fprintf(stderr, "Hata: Makine kodu uretimi basarisiz (mc_x64).\n");
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            return 1;
        }
        mc_obj.source_name = roca_strdup_n(opts.input_path, strlen(opts.input_path));
    }

    if (opts.emit_bin) {
        char bin_path[544];
        const char *bpath = opts.output_path ? opts.output_path : bin_path;
        if (!opts.output_path) {
            snprintf(bin_path, sizeof(bin_path), "%s.bin", stem);
        }
        bool bin_ok = is_arm64 ? mc_arm64_emit_bin(&mc_obj, bpath)
                               : mc_write_flat_bin(&mc_obj, bpath);
        if (!bin_ok) {
            fprintf(stderr, "Hata: Flat binary yazilamadi: %s\n", bpath);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
            return 1;
        }
        if (!opts.compile_only && !opts.freestanding && !opts.run_after) {
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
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
    bool use_elf = (eff_target == TARGET_ARCTIAN_X64 ||
                    eff_target == TARGET_ARCTIAN_ARM64 ||
                    eff_target == TARGET_LINUX_X64);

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
        bool ok = is_arm64 ? mc_arm64_emit_obj(&mc_obj, out_path)
                           : (use_elf ? mc_write_elf64_obj(&mc_obj, out_path)
                                      : mc_write_coff_obj(&mc_obj, out_path));
        if (!ok) {
            fprintf(stderr, "Hata: Object dosyasi yazilamadi: %s\n", out_path);
            mc_object_free(&mc_obj);
            ir_free(ir);
            sema_free(&sema);
            ast_free_program(&prog);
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
            return 1;
        }

        if (opts.run_after) {
            char run_cmd[600];
#ifdef _WIN32
            snprintf(run_cmd, sizeof(run_cmd), "\"%s\"", out_path);
            for (char *p = run_cmd; *p; p++) {
                if (*p == '/') *p = '\\';
            }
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
    return exit_code;
}
