#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

/* Dark Theme TrueColor ANSI Palette */
#define ANSI_RST    "\033[0m"
#define ANSI_BOLD   "\033[1m"
#define ANSI_TEXT   "\033[38;2;230;237;243m"
#define ANSI_MUTED  "\033[38;2;139;148;158m"
#define ANSI_ACCENT "\033[38;2;59;130;246m"
#define ANSI_OK     "\033[38;2;34;197;94m"
#define ANSI_ERR    "\033[38;2;239;68;68m"
#define ANSI_CARD   "\033[48;2;30;34;42m"

static int join_path(char *dst, size_t dst_size, const char *base, const char *sub) {
    int n = snprintf(dst, dst_size, "%s/%s", base, sub);
    return (n > 0 && (size_t)n < dst_size);
}

static int file_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0) && S_ISREG(st.st_mode);
}

static int dir_exists(const char *path) {
    struct stat st;
    return (stat(path, &st) == 0) && S_ISDIR(st.st_mode);
}

static int ensure_dir_recursive(const char *path) {
    char tmp[PATH_MAX];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) {
        return 0;
    }
    memcpy(tmp, path, len + 1);

    if (len > 1 && tmp[len - 1] == '/') {
        tmp[len - 1] = '\0';
    }

    for (size_t i = 1; tmp[i] != '\0'; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (!dir_exists(tmp)) {
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                    return 0;
                }
            }
            tmp[i] = '/';
        }
    }

    if (!dir_exists(tmp)) {
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
            return 0;
        }
    }
    return 1;
}

static int copy_file(const char *src, const char *dst, mode_t mode) {
    FILE *in = fopen(src, "rb");
    if (!in) {
        return 0;
    }
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return 0;
    }

    char buf[8192];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in)) {
        ok = 0;
    }

    fclose(out);
    fclose(in);

    if (ok && mode != 0) {
        if (chmod(dst, mode) != 0) {
            ok = 0;
        }
    }
    return ok;
}

static int copy_dir_recursive(const char *src_dir, const char *dst_dir) {
    if (!ensure_dir_recursive(dst_dir)) {
        return 0;
    }

    DIR *dir = opendir(src_dir);
    if (!dir) {
        return 0;
    }

    int ok = 1;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        char src_item[PATH_MAX];
        char dst_item[PATH_MAX];
        if (!join_path(src_item, sizeof(src_item), src_dir, ent->d_name) ||
            !join_path(dst_item, sizeof(dst_item), dst_dir, ent->d_name)) {
            ok = 0;
            break;
        }

        struct stat st;
        if (stat(src_item, &st) != 0) {
            ok = 0;
            break;
        }

        if (S_ISDIR(st.st_mode)) {
            if (!copy_dir_recursive(src_item, dst_item)) {
                ok = 0;
                break;
            }
        } else if (S_ISREG(st.st_mode)) {
            if (!copy_file(src_item, dst_item, st.st_mode & 0777)) {
                ok = 0;
                break;
            }
        }
    }

    closedir(dir);
    return ok;
}

static void get_exe_dir(char *out, size_t out_size) {
    ssize_t len = readlink("/proc/self/exe", out, out_size - 1);
    if (len <= 0) {
        snprintf(out, out_size, ".");
        return;
    }
    out[len] = '\0';
    for (ssize_t i = len; i > 0; i--) {
        if (out[i - 1] == '/') {
            out[i - 1] = '\0';
            return;
        }
    }
    snprintf(out, out_size, ".");
}

static int find_roca_bin(char *out, size_t out_size) {
    char exe_dir[PATH_MAX];
    get_exe_dir(exe_dir, sizeof(exe_dir));

    const char *fmts[6] = {
        "%s/roca_v02_stage3",
        "%s/build/roca_v02_stage3",
        "%s/../build/roca_v02_stage3",
        "%s/roca",
        "%s/build/roca",
        "%s/../build/roca"
    };
    for (int i = 0; i < 6; i++) {
        int n = snprintf(out, out_size, fmts[i], exe_dir);
        if (n > 0 && (size_t)n < out_size && file_exists(out)) {
            return 1;
        }
    }

    const char *cwds[3] = { "./build/roca_v02_stage3", "./roca", "./build/roca" };
    for (int i = 0; i < 3; i++) {
        if (file_exists(cwds[i])) {
            snprintf(out, out_size, "%s", cwds[i]);
            return 1;
        }
    }
    return 0;
}

static int find_std_dir(char *out, size_t out_size) {
    char exe_dir[PATH_MAX];
    get_exe_dir(exe_dir, sizeof(exe_dir));

    const char *fmts[2] = { "%s/std", "%s/../std" };
    for (int i = 0; i < 2; i++) {
        int n = snprintf(out, out_size, fmts[i], exe_dir);
        if (n > 0 && (size_t)n < out_size && dir_exists(out)) {
            return 1;
        }
    }

    if (dir_exists("./std")) {
        snprintf(out, out_size, "%s", "./std");
        return 1;
    }
    return 0;
}

static int file_contains_str(const char *path, const char *needle) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return 0;
    }
    char line[4096];
    int found = 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strstr(line, needle) != NULL) {
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

/* Returns: 1 = updated, 0 = already present, -1 = error */
static int add_path_to_rc(const char *rc_path, const char *bin_dir) {
    if (file_contains_str(rc_path, bin_dir)) {
        return 0;
    }

    FILE *f = fopen(rc_path, "a");
    if (!f) {
        return -1;
    }
    fprintf(f, "\n# Roca Compiler\nexport PATH=\"%s:$PATH\"\n", bin_dir);
    fclose(f);
    return 1;
}

static void print_banner(const char *install_dir) {
    printf("\n");
    printf(ANSI_CARD ANSI_ACCENT ANSI_BOLD "  +----------------------------------------------------------+  " ANSI_RST "\n");
    printf(ANSI_CARD ANSI_TEXT   ANSI_BOLD "  |  Roca Compiler Setup v0.2.2 (Linux C11 TUI)              |  " ANSI_RST "\n");
    printf(ANSI_CARD ANSI_MUTED            "  |  x86_64 & ARM64 Systems Programming Compiler             |  " ANSI_RST "\n");
    printf(ANSI_CARD ANSI_ACCENT ANSI_BOLD "  +----------------------------------------------------------+  " ANSI_RST "\n\n");
    printf("  " ANSI_MUTED "Install Directory : " ANSI_RST ANSI_TEXT "%s" ANSI_RST "\n", install_dir);
    printf("  " ANSI_MUTED "PATH Entry        : " ANSI_RST ANSI_TEXT "%s/bin" ANSI_RST "\n\n", install_dir);
}

static void print_usage(const char *prog) {
    printf("Usage: %s [options]\n", prog);
    printf("  --prefix <dir>   Installation directory (default: ~/.local/roca)\n");
    printf("  -y, --yes        Install without interactive confirmation\n");
    printf("  -h, --help       Show this help message\n");
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    if (!home || home[0] == '\0') {
        fprintf(stderr, ANSI_ERR "[ERROR] HOME environment variable is not set." ANSI_RST "\n");
        return 1;
    }

    char install_dir[PATH_MAX];
    if (!join_path(install_dir, sizeof(install_dir), home, ".local/roca")) {
        fprintf(stderr, ANSI_ERR "[ERROR] Default installation path is too long." ANSI_RST "\n");
        return 1;
    }

    int auto_yes = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--prefix") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --prefix requires a directory path.\n");
                return 1;
            }
            snprintf(install_dir, sizeof(install_dir), "%s", argv[++i]);
        } else if (strcmp(argv[i], "-y") == 0 || strcmp(argv[i], "--yes") == 0) {
            auto_yes = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    print_banner(install_dir);

    if (!auto_yes) {
        printf("  " ANSI_ACCENT "Continue installation? [Y/n]: " ANSI_RST);
        fflush(stdout);
        char reply[32];
        if (!fgets(reply, sizeof(reply), stdin)) {
            return 1;
        }
        if (reply[0] != '\n' && reply[0] != 'Y' && reply[0] != 'y') {
            printf("\n  " ANSI_MUTED "Installation cancelled." ANSI_RST "\n\n");
            return 0;
        }
    }

    char src_bin[PATH_MAX];
    if (!find_roca_bin(src_bin, sizeof(src_bin))) {
        fprintf(stderr, "\n  " ANSI_ERR "[ERROR] Compiler binary not found (build/roca_v02_stage3 or ./roca)." ANSI_RST "\n\n");
        return 1;
    }

    char bin_dir[PATH_MAX];
    char std_dir[PATH_MAX];
    char std_core_dir[PATH_MAX];
    char dst_bin[PATH_MAX];
    if (!join_path(bin_dir, sizeof(bin_dir), install_dir, "bin") ||
        !join_path(std_dir, sizeof(std_dir), install_dir, "std") ||
        !join_path(std_core_dir, sizeof(std_core_dir), std_dir, "core") ||
        !join_path(dst_bin, sizeof(dst_bin), bin_dir, "roca")) {
        fprintf(stderr, "\n  " ANSI_ERR "[ERROR] Installation path is too long." ANSI_RST "\n\n");
        return 1;
    }

    printf("  " ANSI_ACCENT "[1/4]" ANSI_RST " " ANSI_TEXT "Creating directories..." ANSI_RST "\n");
    if (!ensure_dir_recursive(bin_dir) || !ensure_dir_recursive(std_core_dir)) {
        fprintf(stderr, "  " ANSI_ERR "[ERROR] Failed to create target directories." ANSI_RST "\n");
        return 1;
    }

    printf("  " ANSI_ACCENT "[2/4]" ANSI_RST " " ANSI_TEXT "Copying roca compiler binary..." ANSI_RST "\n");
    if (!copy_file(src_bin, dst_bin, 0755)) {
        fprintf(stderr, "  " ANSI_ERR "[ERROR] Failed to copy roca binary." ANSI_RST "\n");
        return 1;
    }

    printf("  " ANSI_ACCENT "[3/4]" ANSI_RST " " ANSI_TEXT "Copying standard library (std/)..." ANSI_RST "\n");
    char src_std[PATH_MAX];
    if (find_std_dir(src_std, sizeof(src_std))) {
        if (!copy_dir_recursive(src_std, std_dir)) {
            fprintf(stderr, "  " ANSI_ERR "[ERROR] Failed to copy std/ files." ANSI_RST "\n");
            return 1;
        }
    }

    printf("  " ANSI_ACCENT "[4/4]" ANSI_RST " " ANSI_TEXT "Updating shell PATH configuration..." ANSI_RST "\n");
    char bashrc[PATH_MAX];
    char zshrc[PATH_MAX];
    if (join_path(bashrc, sizeof(bashrc), home, ".bashrc")) {
        int rc = add_path_to_rc(bashrc, bin_dir);
        if (rc == 1) {
            printf("        " ANSI_OK "+ updated ~/.bashrc" ANSI_RST "\n");
        } else if (rc == 0) {
            printf("        " ANSI_MUTED "= ~/.bashrc already configured" ANSI_RST "\n");
        }
    }
    if (join_path(zshrc, sizeof(zshrc), home, ".zshrc")) {
        int rc = add_path_to_rc(zshrc, bin_dir);
        if (rc == 1) {
            printf("        " ANSI_OK "+ updated ~/.zshrc" ANSI_RST "\n");
        } else if (rc == 0) {
            printf("        " ANSI_MUTED "= ~/.zshrc already configured" ANSI_RST "\n");
        }
    }

    printf("\n  " ANSI_OK ANSI_BOLD "Installation complete!" ANSI_RST "\n");
    printf("  " ANSI_MUTED "Open a new terminal or run 'source ~/.bashrc'." ANSI_RST "\n\n");
    return 0;
}
