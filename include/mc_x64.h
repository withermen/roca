#ifndef ROCA_MC_X64_H
#define ROCA_MC_X64_H

#include "ir.h"
#include "roca.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    X64_RAX = 0,
    X64_RCX = 1,
    X64_RDX = 2,
    X64_RBX = 3,
    X64_RSP = 4,
    X64_RBP = 5,
    X64_RSI = 6,
    X64_RDI = 7,
    X64_R8  = 8,
    X64_R9  = 9,
    X64_R10 = 10,
    X64_R11 = 11,
    X64_R12 = 12,
    X64_R13 = 13,
    X64_R14 = 14,
    X64_R15 = 15
} X64Reg;

typedef enum {
    MC_SEC_TEXT = 1,
    MC_SEC_RODATA = 2,
    MC_SEC_DATA = 3,
    MC_SEC_BSS = 4
} McSectionKind;

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} McBuf;

typedef struct {
    size_t offset;
    char  *symbol;
    bool   is_call;
} McReloc;

typedef struct {
    char         *name;
    McSectionKind section;
    size_t        offset;
    size_t        size;
    bool          is_global;
    bool          is_func;
} McSymbol;

typedef struct {
    uint32_t offset;
    uint32_t line;
} McLineEntry;

typedef struct {
    McBuf        text;
    McBuf        rodata;
    McBuf        data;
    size_t       bss_size;
    McSymbol    *syms;
    size_t       sym_count;
    size_t       sym_cap;
    McReloc     *relocs;
    size_t       reloc_count;
    size_t       reloc_cap;
    McLineEntry *lines;
    size_t       line_count;
    size_t       line_cap;
    char        *source_name;
} McObject;

void mc_buf_init(McBuf *b);
void mc_buf_free(McBuf *b);
bool mc_buf_push_u8(McBuf *b, uint8_t v);
bool mc_buf_push_u16(McBuf *b, uint16_t v);
bool mc_buf_push_u32(McBuf *b, uint32_t v);
bool mc_buf_push_u64(McBuf *b, uint64_t v);
bool mc_buf_push_bytes(McBuf *b, const void *ptr, size_t n);

void mc_object_init(McObject *obj);
void mc_object_free(McObject *obj);

bool mc_compile_ir(const IRModule *mod, const CompilerOptions *opts, McObject *obj);
bool mc_write_elf64_obj(const McObject *obj, const char *path);
bool mc_write_coff_obj(const McObject *obj, const char *path);
bool mc_write_flat_bin(const McObject *obj, const char *path);

#endif /* ROCA_MC_X64_H */
