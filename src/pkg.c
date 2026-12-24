#include "pkg.h"
#include "roca.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

static bool pkg_file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool pkg_dir_exists(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    return (st.st_mode & S_IFDIR) != 0;
}

static bool pkg_mkdir_single(const char *path) {
    if (pkg_dir_exists(path)) return true;
#ifdef _WIN32
    return _mkdir(path) == 0 || pkg_dir_exists(path);
#else
    return mkdir(path, 0755) == 0 || pkg_dir_exists(path);
#endif
}

static bool pkg_mkdir_p(const char *path) {
    if (!path || !path[0]) return false;
    char buf[1024];
    size_t len = strlen(path);
    if (len >= sizeof(buf)) return false;
    for (size_t i = 0; i < len; i++) {
        buf[i] = (path[i] == '\\') ? '/' : path[i];
    }
    buf[len] = '\0';

    size_t start = 0;
    if (len >= 2 && isalpha((unsigned char)buf[0]) && buf[1] == ':') {
        start = 2;
    }
    if (buf[start] == '/') start++;

    for (size_t i = start; i <= len; i++) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] != '\0' && !pkg_mkdir_single(buf)) {
                return false;
            }
            buf[i] = saved;
        }
    }
    return true;
}

static void pkg_get_global_home(char *out, size_t out_sz) {
#ifdef _WIN32
    const char *la = getenv("LOCALAPPDATA");
    if (la && la[0]) {
        snprintf(out, out_sz, "%s/Roca", la);
        for (char *p = out; *p; p++) {
            if (*p == '\\') *p = '/';
        }
        return;
    }
#else
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, out_sz, "%s/.roca", home);
        return;
    }
#endif
    snprintf(out, out_sz, "./.roca");
}

static void pkg_get_global_libs_dir(char *out, size_t out_sz) {
    char home[512];
    pkg_get_global_home(home, sizeof(home));
    snprintf(out, out_sz, "%s/libs", home);
}

static void trim_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    char *start = s;
    while (*start == ' ' || *start == '\t') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
}

static void strip_quotes(char *s) {
    size_t len = strlen(s);
    if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

bool pkg_read_manifest(const char *pkg_path, RocaPkgManifest *out) {
    if (!pkg_path || !out) return false;
    memset(out, 0, sizeof(*out));
    strcpy(out->version, "0.1.0");
    strcpy(out->kind, "lib");
    strcpy(out->entry, "src/lib.rca");
    out->freestanding = true;

    FILE *f = fopen(pkg_path, "rb");
    if (!f) return false;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim_ws(key);
        trim_ws(val);
        strip_quotes(val);

        if (strcmp(key, "name") == 0) {
            strncpy(out->name, val, sizeof(out->name) - 1);
        } else if (strcmp(key, "version") == 0) {
            strncpy(out->version, val, sizeof(out->version) - 1);
        } else if (strcmp(key, "kind") == 0) {
            strncpy(out->kind, val, sizeof(out->kind) - 1);
        } else if (strcmp(key, "entry") == 0) {
            strncpy(out->entry, val, sizeof(out->entry) - 1);
        } else if (strcmp(key, "freestanding") == 0) {
            out->freestanding = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0);
        }
    }

    fclose(f);
    return out->name[0] != '\0';
}

static bool pkg_copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return false;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    fclose(in);
    fclose(out);
    return ok;
}

static bool pkg_copy_dir_rca(const char *src_dir, const char *dst_dir) {
    if (!pkg_mkdir_p(dst_dir)) return false;
#ifdef _WIN32
    char pattern[1024];
    snprintf(pattern, sizeof(pattern), "%s/*", src_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) {
            continue;
        }
        char sp[1024], dp[1024];
        snprintf(sp, sizeof(sp), "%s/%s", src_dir, fd.cFileName);
        snprintf(dp, sizeof(dp), "%s/%s", dst_dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!pkg_copy_dir_rca(sp, dp)) ok = false;
        } else {
            size_t len = strlen(fd.cFileName);
            if (len > 4 && strcmp(fd.cFileName + len - 4, ".rca") == 0) {
                if (!pkg_copy_file(sp, dp)) ok = false;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
#else
    DIR *dir = opendir(src_dir);
    if (!dir) return true;
    bool ok = true;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char sp[1024], dp[1024];
        snprintf(sp, sizeof(sp), "%s/%s", src_dir, ent->d_name);
        snprintf(dp, sizeof(dp), "%s/%s", dst_dir, ent->d_name);
        if (pkg_dir_exists(sp)) {
            if (!pkg_copy_dir_rca(sp, dp)) ok = false;
        } else {
            size_t len = strlen(ent->d_name);
            if (len > 4 && strcmp(ent->d_name + len - 4, ".rca") == 0) {
                if (!pkg_copy_file(sp, dp)) ok = false;
            }
        }
    }
    closedir(dir);
    return ok;
#endif
}

static bool pkg_remove_dir_recursive(const char *path) {
    if (!pkg_dir_exists(path)) return false;
#ifdef _WIN32
    char pattern[1024];
    snprintf(pattern, sizeof(pattern), "%s/*", path);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) {
                continue;
            }
            char child[1024];
            snprintf(child, sizeof(child), "%s/%s", path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                pkg_remove_dir_recursive(child);
            } else {
                DeleteFileA(child);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    return _rmdir(path) == 0;
#else
    DIR *dir = opendir(path);
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char child[1024];
            snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
            if (pkg_dir_exists(child)) {
                pkg_remove_dir_recursive(child);
            } else {
                unlink(child);
            }
        }
        closedir(dir);
    }
    return rmdir(path) == 0;
#endif
}

int pkg_cmd_install(const char *src_dir, bool local_only) {
    if (!src_dir || !src_dir[0]) {
        fprintf(stderr, "Hata: Kutuphane klasoru belirtilmedi.\n");
        return 1;
    }

    char pkg_file[1024];
    snprintf(pkg_file, sizeof(pkg_file), "%s/roca.pkg", src_dir);
    RocaPkgManifest mf;
    if (!pkg_read_manifest(pkg_file, &mf)) {
        fprintf(stderr, "Hata: Gecerli bir roca.pkg bulunamadi: %s\n", pkg_file);
        return 1;
    }

    char libs_root[1024];
    if (local_only) {
        snprintf(libs_root, sizeof(libs_root), "./roca_libs");
    } else {
        pkg_get_global_libs_dir(libs_root, sizeof(libs_root));
    }

    char dst_dir[2048];
    snprintf(dst_dir, sizeof(dst_dir), "%s/%s", libs_root, mf.name);
    if (!pkg_mkdir_p(dst_dir)) {
        fprintf(stderr, "Hata: Hedef klasor olusturulamadi: %s\n", dst_dir);
        return 1;
    }

    char dst_pkg[2064];
    snprintf(dst_pkg, sizeof(dst_pkg), "%s/roca.pkg", dst_dir);
    if (!pkg_copy_file(pkg_file, dst_pkg)) {
        fprintf(stderr, "Hata: Manifest kopyalanamadi: %s\n", dst_pkg);
        return 1;
    }

    char src_sub[1040], dst_sub[2064];
    snprintf(src_sub, sizeof(src_sub), "%s/src", src_dir);
    snprintf(dst_sub, sizeof(dst_sub), "%s/src", dst_dir);
    if (pkg_dir_exists(src_sub)) {
        if (!pkg_copy_dir_rca(src_sub, dst_sub)) {
            fprintf(stderr, "Hata: src/ icindeki .rca dosyalari kopyalanamadi.\n");
            return 1;
        }
    } else {
        if (!pkg_copy_dir_rca(src_dir, dst_dir)) {
            fprintf(stderr, "Hata: .rca dosyalari kopyalanamadi.\n");
            return 1;
        }
    }

    printf("Kutuphane kuruldu: %s v%s%s\n",
           mf.name, mf.version, mf.freestanding ? " [freestanding]" : "");
    printf("  Konum: %s\n", dst_dir);
    printf("  Kullanim: import %s\n", mf.name);
    return 0;
}

static void list_libs_in_dir(const char *root, const char *label) {
    if (!pkg_dir_exists(root)) return;
    printf("[%s] (%s):\n", label, root);
    int found = 0;
#ifdef _WIN32
    char pattern[1024];
    snprintf(pattern, sizeof(pattern), "%s/*", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            char mp[1024];
            snprintf(mp, sizeof(mp), "%s/%s/roca.pkg", root, fd.cFileName);
            RocaPkgManifest mf;
            if (pkg_read_manifest(mp, &mf)) {
                printf("  - %s v%s (%s)%s\n",
                       mf.name, mf.version, mf.kind,
                       mf.freestanding ? " [freestanding]" : "");
                found++;
            } else {
                printf("  - %s\n", fd.cFileName);
                found++;
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *dir = opendir(root);
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char dp[1024];
            snprintf(dp, sizeof(dp), "%s/%s", root, ent->d_name);
            if (!pkg_dir_exists(dp)) continue;
            char mp[1024];
            snprintf(mp, sizeof(mp), "%s/roca.pkg", dp);
            RocaPkgManifest mf;
            if (pkg_read_manifest(mp, &mf)) {
                printf("  - %s v%s (%s)%s\n",
                       mf.name, mf.version, mf.kind,
                       mf.freestanding ? " [freestanding]" : "");
                found++;
            } else {
                printf("  - %s\n", ent->d_name);
                found++;
            }
        }
        closedir(dir);
    }
#endif
    if (found == 0) {
        printf("  (bos)\n");
    }
}

int pkg_cmd_list(void) {
    char global_libs[1024];
    pkg_get_global_libs_dir(global_libs, sizeof(global_libs));
    list_libs_in_dir("./roca_libs", "Yerel Kutuphaneler");
    list_libs_in_dir(global_libs, "Global Kutuphaneler");
    return 0;
}

int pkg_cmd_remove(const char *lib_name, bool local_only) {
    if (!lib_name || !lib_name[0]) {
        fprintf(stderr, "Hata: Kutuphane adi belirtilmedi.\n");
        return 1;
    }
    char target[2048];
    if (local_only) {
        snprintf(target, sizeof(target), "./roca_libs/%s", lib_name);
    } else {
        char global_libs[1024];
        pkg_get_global_libs_dir(global_libs, sizeof(global_libs));
        snprintf(target, sizeof(target), "%s/%s", global_libs, lib_name);
    }
    if (!pkg_remove_dir_recursive(target)) {
        fprintf(stderr, "Hata: Kutuphane bulunamadi veya kaldirilamadi: %s\n", target);
        return 1;
    }
    printf("Kutuphane kaldirildi: %s\n", lib_name);
    return 0;
}

static bool try_resolve_in_libs_root(const char *root,
                                     const char *const *parts, size_t part_count,
                                     char *out, size_t out_sz) {
    if (part_count == 0) return false;
    const char *pkg = parts[0];
    char cand[1024];

    if (part_count == 1) {
        /* import myui -> <root>/myui/src/lib.rca, <root>/myui/src/myui.rca, <root>/myui/lib.rca */
        snprintf(cand, sizeof(cand), "%s/%s/src/lib.rca", root, pkg);
        if (pkg_file_exists(cand)) {
            strncpy(out, cand, out_sz - 1);
            out[out_sz - 1] = '\0';
            return true;
        }
        snprintf(cand, sizeof(cand), "%s/%s/src/%s.rca", root, pkg, pkg);
        if (pkg_file_exists(cand)) {
            strncpy(out, cand, out_sz - 1);
            out[out_sz - 1] = '\0';
            return true;
        }
        snprintf(cand, sizeof(cand), "%s/%s/lib.rca", root, pkg);
        if (pkg_file_exists(cand)) {
            strncpy(out, cand, out_sz - 1);
            out[out_sz - 1] = '\0';
            return true;
        }
        return false;
    }

    char sub[512];
    size_t spos = 0;
    for (size_t i = 1; i < part_count; i++) {
        size_t plen = strlen(parts[i]);
        if (i > 1 && spos + 1 < sizeof(sub)) sub[spos++] = '/';
        if (spos + plen >= sizeof(sub) - 5) return false;
        memcpy(sub + spos, parts[i], plen);
        spos += plen;
    }
    memcpy(sub + spos, ".rca", 5);

    snprintf(cand, sizeof(cand), "%s/%s/src/%s", root, pkg, sub);
    if (pkg_file_exists(cand)) {
        strncpy(out, cand, out_sz - 1);
        out[out_sz - 1] = '\0';
        return true;
    }
    snprintf(cand, sizeof(cand), "%s/%s/%s", root, pkg, sub);
    if (pkg_file_exists(cand)) {
        strncpy(out, cand, out_sz - 1);
        out[out_sz - 1] = '\0';
        return true;
    }
    return false;
}

bool pkg_resolve_import(const char *const *parts, size_t part_count,
                        char *out, size_t out_sz) {
    if (!parts || part_count == 0) return false;

    /* 1. Yerel proje kutuphaneleri (./roca_libs/<pkg>/...) */
    if (try_resolve_in_libs_root("./roca_libs", parts, part_count, out, out_sz)) {
        return true;
    }

    /* 2. Global kurulu kutuphaneler (%LOCALAPPDATA%/Roca/libs veya ~/.roca/libs) */
    char global_libs[1024];
    pkg_get_global_libs_dir(global_libs, sizeof(global_libs));
    if (try_resolve_in_libs_root(global_libs, parts, part_count, out, out_sz)) {
        return true;
    }

    /* 3. Global std dizini (%LOCALAPPDATA%/Roca/std/... veya ~/.roca/std/...) */
    if (part_count >= 2 && strcmp(parts[0], "std") == 0) {
        char home[512];
        pkg_get_global_home(home, sizeof(home));
        char cand[1024];
        size_t pos = (size_t)snprintf(cand, sizeof(cand), "%s", home);
        for (size_t i = 0; i < part_count && pos + 2 < sizeof(cand); i++) {
            pos += (size_t)snprintf(cand + pos, sizeof(cand) - pos, "/%s", parts[i]);
        }
        if (pos + 5 < sizeof(cand)) {
            strcat(cand, ".rca");
            if (pkg_file_exists(cand)) {
                strncpy(out, cand, out_sz - 1);
                out[out_sz - 1] = '\0';
                return true;
            }
        }
    }

    return false;
}
