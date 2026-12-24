#ifndef ROCA_PKG_H
#define ROCA_PKG_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char name[128];
    char version[64];
    char kind[32];     /* "app" veya "lib" */
    char entry[256];   /* orn. "src/lib.rca" veya "src/main.rca" */
    bool freestanding;
} RocaPkgManifest;

/* roca.pkg dosyasini oku ve parse et */
bool pkg_read_manifest(const char *pkg_path, RocaPkgManifest *out);

/* Kutuphane icerigini global (~/.roca/libs veya %LOCALAPPDATA%\Roca\libs)
 * ya da yerel (./roca_libs) dizine kur */
int pkg_cmd_install(const char *src_dir, bool local_only);

/* Kurulu kutuphaneleri listele */
int pkg_cmd_list(void);

/* Kurulu bir kutuphaneyi kaldir */
int pkg_cmd_remove(const char *lib_name, bool local_only);

/* `import pkg` veya `import pkg.sub.mod` yolunu roca_libs/ ve global libs/
 * icinde cozumle. Bulunursa true doner ve tam yolu `out`'a yazar. */
bool pkg_resolve_import(const char *const *parts, size_t part_count,
                        char *out, size_t out_sz);

#endif /* ROCA_PKG_H */
