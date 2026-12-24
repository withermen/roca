#include "mc_x64.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Yardimci Bellek ve Buffer Fonksiyonlari
 * ========================================================================= */

static char *mc_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

static size_t mc_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
}

void mc_buf_init(McBuf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void mc_buf_free(McBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static bool mc_buf_reserve(McBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return true;
    size_t ncap = b->cap ? b->cap * 2 : 256;
    while (ncap < b->len + extra) {
        ncap *= 2;
    }
    uint8_t *ndata = (uint8_t *)realloc(b->data, ncap);
    if (!ndata) return false;
    b->data = ndata;
    b->cap = ncap;
    return true;
}

bool mc_buf_push_u8(McBuf *b, uint8_t v) {
    if (!mc_buf_reserve(b, 1)) return false;
    b->data[b->len++] = v;
    return true;
}

bool mc_buf_push_u16(McBuf *b, uint16_t v) {
    if (!mc_buf_reserve(b, 2)) return false;
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFF);
    return true;
}

bool mc_buf_push_u32(McBuf *b, uint32_t v) {
    if (!mc_buf_reserve(b, 4)) return false;
    b->data[b->len++] = (uint8_t)(v & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 16) & 0xFF);
    b->data[b->len++] = (uint8_t)((v >> 24) & 0xFF);
    return true;
}

bool mc_buf_push_u64(McBuf *b, uint64_t v) {
    if (!mc_buf_reserve(b, 8)) return false;
    for (int i = 0; i < 8; i++) {
        b->data[b->len++] = (uint8_t)((v >> (i * 8)) & 0xFF);
    }
    return true;
}

bool mc_buf_push_bytes(McBuf *b, const void *ptr, size_t n) {
    if (n == 0) return true;
    if (!mc_buf_reserve(b, n)) return false;
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    return true;
}

static void mc_buf_patch_i32(McBuf *b, size_t offset, int32_t v) {
    uint32_t u = (uint32_t)v;
    b->data[offset + 0] = (uint8_t)(u & 0xFF);
    b->data[offset + 1] = (uint8_t)((u >> 8) & 0xFF);
    b->data[offset + 2] = (uint8_t)((u >> 16) & 0xFF);
    b->data[offset + 3] = (uint8_t)((u >> 24) & 0xFF);
}

void mc_object_init(McObject *obj) {
    if (!obj) return;
    memset(obj, 0, sizeof(*obj));
}

void mc_object_free(McObject *obj) {
    if (!obj) return;
    mc_buf_free(&obj->text);
    mc_buf_free(&obj->rodata);
    mc_buf_free(&obj->data);
    for (size_t i = 0; i < obj->sym_count; i++) {
        free(obj->syms[i].name);
    }
    free(obj->syms);
    for (size_t i = 0; i < obj->reloc_count; i++) {
        free(obj->relocs[i].symbol);
    }
    free(obj->relocs);
    free(obj->lines);
    free(obj->source_name);
    memset(obj, 0, sizeof(*obj));
}

static void mc_add_line(McObject *obj, uint32_t offset, uint32_t line) {
    if (!obj || line == 0) return;
    if (obj->line_count > 0) {
        McLineEntry *prev = &obj->lines[obj->line_count - 1];
        if (prev->line == line) return;
        if (prev->offset == offset) {
            prev->line = line;
            return;
        }
    }
    if (obj->line_count == obj->line_cap) {
        size_t ncap = obj->line_cap ? obj->line_cap * 2 : 64;
        McLineEntry *nl = (McLineEntry *)realloc(obj->lines, ncap * sizeof(McLineEntry));
        if (!nl) return;
        obj->lines = nl;
        obj->line_cap = ncap;
    }
    obj->lines[obj->line_count].offset = offset;
    obj->lines[obj->line_count].line = line;
    obj->line_count++;
}

static void dwarf_push_uleb128(McBuf *b, uint64_t val) {
    do {
        uint8_t byte = (uint8_t)(val & 0x7F);
        val >>= 7;
        if (val != 0) byte |= 0x80;
        mc_buf_push_u8(b, byte);
    } while (val != 0);
}

static void dwarf_push_sleb128(McBuf *b, int64_t val) {
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)(val & 0x7F);
        val >>= 7;
        bool sign_bit = (byte & 0x40) != 0;
        if ((val == 0 && !sign_bit) || (val == -1 && sign_bit)) {
            more = false;
        } else {
            byte |= 0x80;
        }
        mc_buf_push_u8(b, byte);
    }
}

static bool mc_add_symbol(McObject *obj, const char *name, McSectionKind sec,
                          size_t offset, size_t size, bool is_global, bool is_func) {
    if (obj->sym_count == obj->sym_cap) {
        size_t ncap = obj->sym_cap ? obj->sym_cap * 2 : 32;
        McSymbol *ns = (McSymbol *)realloc(obj->syms, ncap * sizeof(McSymbol));
        if (!ns) return false;
        obj->syms = ns;
        obj->sym_cap = ncap;
    }
    McSymbol *s = &obj->syms[obj->sym_count++];
    s->name = mc_strdup(name);
    if (!s->name) return false;
    s->section = sec;
    s->offset = offset;
    s->size = size;
    s->is_global = is_global;
    s->is_func = is_func;
    return true;
}

static bool mc_add_reloc(McObject *obj, size_t offset, const char *symbol, bool is_call) {
    if (obj->reloc_count == obj->reloc_cap) {
        size_t ncap = obj->reloc_cap ? obj->reloc_cap * 2 : 32;
        McReloc *nr = (McReloc *)realloc(obj->relocs, ncap * sizeof(McReloc));
        if (!nr) return false;
        obj->relocs = nr;
        obj->reloc_cap = ncap;
    }
    McReloc *r = &obj->relocs[obj->reloc_count++];
    r->offset = offset;
    r->symbol = mc_strdup(symbol);
    if (!r->symbol) return false;
    r->is_call = is_call;
    return true;
}

/* =========================================================================
 * x86_64 Instruction Encoder
 * ========================================================================= */

static uint8_t rex_byte(bool w, X64Reg reg, X64Reg idx, X64Reg rm) {
    uint8_t r = 0x40;
    if (w) r |= 0x08;
    if (((int)reg >> 3) & 1) r |= 0x04;
    if (((int)idx >> 3) & 1) r |= 0x02;
    if (((int)rm >> 3) & 1) r |= 0x01;
    return r;
}

static uint8_t modrm_byte(uint8_t mod, uint8_t reg, uint8_t rm) {
    return (uint8_t)(((mod & 3) << 6) | ((reg & 7) << 3) | (rm & 7));
}

static void emit_rex_opt(McBuf *b, bool w, X64Reg reg, X64Reg rm) {
    uint8_t r = rex_byte(w, reg, X64_RAX, rm);
    if (r != 0x40) mc_buf_push_u8(b, r);
}

static void emit_rex_w(McBuf *b, X64Reg reg, X64Reg rm) {
    mc_buf_push_u8(b, rex_byte(true, reg, X64_RAX, rm));
}

static void emit_modrm_disp(McBuf *b, uint8_t reg_field, X64Reg base, int32_t disp) {
    uint8_t b3 = (uint8_t)base & 7;
    if (disp == 0 && b3 != 5) {
        mc_buf_push_u8(b, modrm_byte(0, reg_field, b3));
        if (b3 == 4) mc_buf_push_u8(b, 0x24);
    } else if (disp >= -128 && disp <= 127) {
        mc_buf_push_u8(b, modrm_byte(1, reg_field, b3));
        if (b3 == 4) mc_buf_push_u8(b, 0x24);
        mc_buf_push_u8(b, (uint8_t)(int8_t)disp);
    } else {
        mc_buf_push_u8(b, modrm_byte(2, reg_field, b3));
        if (b3 == 4) mc_buf_push_u8(b, 0x24);
        mc_buf_push_u32(b, (uint32_t)disp);
    }
}

static void emit_push(McBuf *b, X64Reg r) {
    if ((int)r >= 8) mc_buf_push_u8(b, 0x41);
    mc_buf_push_u8(b, (uint8_t)(0x50 + ((int)r & 7)));
}

static void emit_pop(McBuf *b, X64Reg r) {
    if ((int)r >= 8) mc_buf_push_u8(b, 0x41);
    mc_buf_push_u8(b, (uint8_t)(0x58 + ((int)r & 7)));
}

static void emit_ret(McBuf *b) {
    mc_buf_push_u8(b, 0xC3);
}

static void emit_mov_rr64(McBuf *b, X64Reg dst, X64Reg src) {
    emit_rex_w(b, src, dst);
    mc_buf_push_u8(b, 0x89);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)src, (uint8_t)dst));
}

static void emit_mov_rr32(McBuf *b, X64Reg dst, X64Reg src) {
    emit_rex_opt(b, false, src, dst);
    mc_buf_push_u8(b, 0x89);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)src, (uint8_t)dst));
}

static void emit_xor_rr32(McBuf *b, X64Reg dst, X64Reg src) {
    emit_rex_opt(b, false, src, dst);
    mc_buf_push_u8(b, 0x31);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)src, (uint8_t)dst));
}

static void emit_mov_r64_imm64(McBuf *b, X64Reg dst, int64_t val) {
    if (val == 0) {
        emit_xor_rr32(b, dst, dst);
    } else if (val > 0 && val <= (int64_t)UINT32_MAX) {
        if ((int)dst >= 8) mc_buf_push_u8(b, 0x41);
        mc_buf_push_u8(b, (uint8_t)(0xB8 + ((int)dst & 7)));
        mc_buf_push_u32(b, (uint32_t)(uint64_t)val);
    } else if (val >= INT32_MIN && val <= INT32_MAX) {
        emit_rex_w(b, X64_RAX, dst);
        mc_buf_push_u8(b, 0xC7);
        mc_buf_push_u8(b, modrm_byte(3, 0, (uint8_t)dst));
        mc_buf_push_u32(b, (uint32_t)(int32_t)val);
    } else {
        emit_rex_w(b, X64_RAX, dst);
        mc_buf_push_u8(b, (uint8_t)(0xB8 + ((int)dst & 7)));
        mc_buf_push_u64(b, (uint64_t)val);
    }
}

static void emit_sub_rsp_imm32(McBuf *b, int32_t imm) {
    if (imm == 0) return;
    emit_rex_w(b, X64_RAX, X64_RSP);
    if (imm >= -128 && imm <= 127) {
        mc_buf_push_u8(b, 0x83);
        mc_buf_push_u8(b, modrm_byte(3, 5, X64_RSP));
        mc_buf_push_u8(b, (uint8_t)(int8_t)imm);
    } else {
        mc_buf_push_u8(b, 0x81);
        mc_buf_push_u8(b, modrm_byte(3, 5, X64_RSP));
        mc_buf_push_u32(b, (uint32_t)imm);
    }
}

static void emit_alu_rr64(McBuf *b, uint8_t opcode, X64Reg dst, X64Reg src) {
    emit_rex_w(b, src, dst);
    mc_buf_push_u8(b, opcode);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)src, (uint8_t)dst));
}

static void emit_alu_r64_imm32(McBuf *b, uint8_t subop, X64Reg dst, int32_t imm) {
    emit_rex_w(b, X64_RAX, dst);
    if (imm >= -128 && imm <= 127) {
        mc_buf_push_u8(b, 0x83);
        mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
        mc_buf_push_u8(b, (uint8_t)(int8_t)imm);
    } else {
        mc_buf_push_u8(b, 0x81);
        mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
        mc_buf_push_u32(b, (uint32_t)imm);
    }
}

static void emit_inc_r64(McBuf *b, X64Reg dst) {
    emit_rex_w(b, X64_RAX, dst);
    mc_buf_push_u8(b, 0xFF);
    mc_buf_push_u8(b, modrm_byte(3, 0, (uint8_t)dst));
}

static void emit_dec_r64(McBuf *b, X64Reg dst) {
    emit_rex_w(b, X64_RAX, dst);
    mc_buf_push_u8(b, 0xFF);
    mc_buf_push_u8(b, modrm_byte(3, 1, (uint8_t)dst));
}

static void emit_shift_imm8_64(McBuf *b, uint8_t subop, X64Reg dst, uint8_t imm8) {
    emit_rex_w(b, X64_RAX, dst);
    if (imm8 == 1) {
        mc_buf_push_u8(b, 0xD1);
        mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
    } else {
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
        mc_buf_push_u8(b, imm8);
    }
}

static void emit_extend_rr(McBuf *b, X64Reg dst, X64Reg src, IRType t) {
    switch (t) {
        case IR_I8:
            emit_rex_w(b, dst, src);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBE);
            mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
            break;
        case IR_U8:
        case IR_BOOL: {
            uint8_t rex = rex_byte(false, dst, X64_RAX, src);
            if (rex != 0x40 || (int)src >= 4) mc_buf_push_u8(b, rex);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB6);
            mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
            break;
        }
        case IR_I16:
            emit_rex_w(b, dst, src);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBF);
            mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
            break;
        case IR_U16:
            emit_rex_opt(b, false, dst, src);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB7);
            mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
            break;
        case IR_I32:
            emit_rex_w(b, dst, src);
            mc_buf_push_u8(b, 0x63);
            mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
            break;
        case IR_U32:
            emit_mov_rr32(b, dst, src);
            break;
        default:
            if (dst != src) emit_mov_rr64(b, dst, src);
            break;
    }
}

static void emit_imul_rr64(McBuf *b, X64Reg dst, X64Reg src) {
    emit_rex_w(b, dst, src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0xAF);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)dst, (uint8_t)src));
}

static void emit_cqo(McBuf *b) {
    mc_buf_push_u8(b, 0x48);
    mc_buf_push_u8(b, 0x99);
}

static void emit_cdq(McBuf *b) {
    mc_buf_push_u8(b, 0x99);
}

static void emit_div_r64(McBuf *b, X64Reg src, bool is_signed) {
    emit_rex_w(b, X64_RAX, src);
    mc_buf_push_u8(b, 0xF7);
    mc_buf_push_u8(b, modrm_byte(3, is_signed ? 7 : 6, (uint8_t)src));
}

static void emit_div_r32(McBuf *b, X64Reg src, bool is_signed) {
    emit_rex_opt(b, false, X64_RAX, src);
    mc_buf_push_u8(b, 0xF7);
    mc_buf_push_u8(b, modrm_byte(3, is_signed ? 7 : 6, (uint8_t)src));
}

static void emit_shift_cl64(McBuf *b, uint8_t subop, X64Reg dst) {
    emit_rex_w(b, X64_RAX, dst);
    mc_buf_push_u8(b, 0xD3);
    mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
}

static void emit_unary_r64(McBuf *b, uint8_t subop, X64Reg dst) {
    emit_rex_w(b, X64_RAX, dst);
    mc_buf_push_u8(b, 0xF7);
    mc_buf_push_u8(b, modrm_byte(3, subop, (uint8_t)dst));
}

static void emit_lea_rbp_disp(McBuf *b, X64Reg dst, int32_t disp) {
    emit_rex_w(b, dst, X64_RBP);
    mc_buf_push_u8(b, 0x8D);
    emit_modrm_disp(b, (uint8_t)dst, X64_RBP, disp);
}

static void emit_lea_rip(McObject *obj, X64Reg dst, const char *sym) {
    emit_rex_w(&obj->text, dst, X64_RAX);
    mc_buf_push_u8(&obj->text, 0x8D);
    mc_buf_push_u8(&obj->text, modrm_byte(0, (uint8_t)dst, 5));
    size_t rel_off = obj->text.len;
    mc_buf_push_u32(&obj->text, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static bool is_unsigned_type(IRType t) {
    return t == IR_U8 || t == IR_U16 || t == IR_U32 ||
           t == IR_U64 || t == IR_PTR || t == IR_BOOL;
}

static size_t ir_type_size(IRType t) {
    switch (t) {
        case IR_I8: case IR_U8: case IR_BOOL: return 1;
        case IR_I16: case IR_U16:             return 2;
        case IR_I32: case IR_U32: case IR_F32: return 4;
        default:                              return 8;
    }
}

static void emit_load_mem_disp(McBuf *b, X64Reg dst, X64Reg base, int32_t disp, IRType t) {
    size_t sz = ir_type_size(t);
    bool unsig = is_unsigned_type(t);
    if (sz == 1) {
        if (unsig) {
            emit_rex_opt(b, false, dst, base);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB6);
        } else {
            emit_rex_w(b, dst, base);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBE);
        }
        emit_modrm_disp(b, (uint8_t)dst, base, disp);
    } else if (sz == 2) {
        if (unsig) {
            emit_rex_opt(b, false, dst, base);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB7);
        } else {
            emit_rex_w(b, dst, base);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBF);
        }
        emit_modrm_disp(b, (uint8_t)dst, base, disp);
    } else if (sz == 4) {
        if (unsig) {
            emit_rex_opt(b, false, dst, base);
            mc_buf_push_u8(b, 0x8B);
        } else {
            emit_rex_w(b, dst, base);
            mc_buf_push_u8(b, 0x63);
        }
        emit_modrm_disp(b, (uint8_t)dst, base, disp);
    } else {
        emit_rex_w(b, dst, base);
        mc_buf_push_u8(b, 0x8B);
        emit_modrm_disp(b, (uint8_t)dst, base, disp);
    }
}

static void emit_store_mem_disp(McBuf *b, X64Reg base, int32_t disp, X64Reg src, size_t sz) {
    if (sz == 1) {
        uint8_t rex = rex_byte(false, src, X64_RAX, base);
        if (rex != 0x40 || (int)src >= 4) {
            mc_buf_push_u8(b, rex);
        }
        mc_buf_push_u8(b, 0x88);
        emit_modrm_disp(b, (uint8_t)src, base, disp);
    } else if (sz == 2) {
        mc_buf_push_u8(b, 0x66);
        emit_rex_opt(b, false, src, base);
        mc_buf_push_u8(b, 0x89);
        emit_modrm_disp(b, (uint8_t)src, base, disp);
    } else if (sz == 4) {
        emit_rex_opt(b, false, src, base);
        mc_buf_push_u8(b, 0x89);
        emit_modrm_disp(b, (uint8_t)src, base, disp);
    } else {
        emit_rex_w(b, src, base);
        mc_buf_push_u8(b, 0x89);
        emit_modrm_disp(b, (uint8_t)src, base, disp);
    }
}

static void emit_load_rip_global(McObject *obj, X64Reg dst, const char *sym, IRType t) {
    McBuf *b = &obj->text;
    size_t sz = ir_type_size(t);
    bool unsig = is_unsigned_type(t);
    if (sz == 1) {
        if (unsig) {
            emit_rex_opt(b, false, dst, X64_RAX);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB6);
        } else {
            emit_rex_w(b, dst, X64_RAX);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBE);
        }
    } else if (sz == 2) {
        if (unsig) {
            emit_rex_opt(b, false, dst, X64_RAX);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xB7);
        } else {
            emit_rex_w(b, dst, X64_RAX);
            mc_buf_push_u8(b, 0x0F);
            mc_buf_push_u8(b, 0xBF);
        }
    } else if (sz == 4) {
        if (unsig) {
            emit_rex_opt(b, false, dst, X64_RAX);
            mc_buf_push_u8(b, 0x8B);
        } else {
            emit_rex_w(b, dst, X64_RAX);
            mc_buf_push_u8(b, 0x63);
        }
    } else {
        emit_rex_w(b, dst, X64_RAX);
        mc_buf_push_u8(b, 0x8B);
    }
    mc_buf_push_u8(b, modrm_byte(0, (uint8_t)dst, 5));
    size_t rel_off = b->len;
    mc_buf_push_u32(b, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static void emit_store_rip_global(McObject *obj, const char *sym, X64Reg src, size_t sz) {
    McBuf *b = &obj->text;
    if (sz == 1) {
        uint8_t rex = rex_byte(false, src, X64_RAX, X64_RAX);
        if (rex != 0x40 || (int)src >= 4) {
            mc_buf_push_u8(b, rex);
        }
        mc_buf_push_u8(b, 0x88);
    } else if (sz == 2) {
        mc_buf_push_u8(b, 0x66);
        emit_rex_opt(b, false, src, X64_RAX);
        mc_buf_push_u8(b, 0x89);
    } else if (sz == 4) {
        emit_rex_opt(b, false, src, X64_RAX);
        mc_buf_push_u8(b, 0x89);
    } else {
        emit_rex_w(b, src, X64_RAX);
        mc_buf_push_u8(b, 0x89);
    }
    mc_buf_push_u8(b, modrm_byte(0, (uint8_t)src, 5));
    size_t rel_off = b->len;
    mc_buf_push_u32(b, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static uint8_t cmp_cc_code(IROp op, bool unsig) {
    switch (op) {
        case IR_CMP_EQ: return 0x04; /* e */
        case IR_CMP_NE: return 0x05; /* ne */
        case IR_CMP_LT: return unsig ? 0x02 : 0x0C; /* b / l */
        case IR_CMP_LE: return unsig ? 0x06 : 0x0E; /* be / le */
        case IR_CMP_GT: return unsig ? 0x07 : 0x0F; /* a / g */
        case IR_CMP_GE: return unsig ? 0x03 : 0x0D; /* ae / ge */
        default:        return 0x04;
    }
}

static void emit_setcc_al(McBuf *b, uint8_t cc) {
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, (uint8_t)(0x90 | (cc & 0x0F)));
    mc_buf_push_u8(b, 0xC0);
}

static void emit_movzx_eax_al(McBuf *b) {
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0xB6);
    mc_buf_push_u8(b, 0xC0);
}

/* =========================================================================
 * SSE2 (f32 / f64) Instruction Encoder
 * ========================================================================= */

static bool is_float_type(IRType t) {
    return t == IR_F32 || t == IR_F64;
}

static void emit_movq_xmm_gpr(McBuf *b, uint8_t xmm, X64Reg gpr) {
    mc_buf_push_u8(b, 0x66);
    emit_rex_w(b, (X64Reg)xmm, gpr);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x6E);
    mc_buf_push_u8(b, modrm_byte(3, xmm, (uint8_t)gpr));
}

static void emit_movq_gpr_xmm(McBuf *b, X64Reg gpr, uint8_t xmm) {
    mc_buf_push_u8(b, 0x66);
    emit_rex_w(b, (X64Reg)xmm, gpr);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x7E);
    mc_buf_push_u8(b, modrm_byte(3, xmm, (uint8_t)gpr));
}

static void emit_movd_xmm_gpr(McBuf *b, uint8_t xmm, X64Reg gpr) {
    mc_buf_push_u8(b, 0x66);
    emit_rex_opt(b, false, (X64Reg)xmm, gpr);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x6E);
    mc_buf_push_u8(b, modrm_byte(3, xmm, (uint8_t)gpr));
}

static void emit_movd_gpr_xmm(McBuf *b, X64Reg gpr, uint8_t xmm) {
    mc_buf_push_u8(b, 0x66);
    emit_rex_opt(b, false, (X64Reg)xmm, gpr);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x7E);
    mc_buf_push_u8(b, modrm_byte(3, xmm, (uint8_t)gpr));
}

static void emit_load_xmm_disp(McBuf *b, uint8_t xmm, X64Reg base, int32_t disp, bool is_f32) {
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)xmm, base);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x10);
    emit_modrm_disp(b, xmm, base, disp);
}

static void emit_store_xmm_disp(McBuf *b, X64Reg base, int32_t disp, uint8_t xmm, bool is_f32) {
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)xmm, base);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x11);
    emit_modrm_disp(b, xmm, base, disp);
}

static void emit_load_xmm_rip(McObject *obj, uint8_t xmm, const char *sym, bool is_f32) {
    McBuf *b = &obj->text;
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)xmm, X64_RAX);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x10);
    mc_buf_push_u8(b, modrm_byte(0, xmm, 5));
    size_t rel_off = b->len;
    mc_buf_push_u32(b, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static void emit_store_xmm_rip(McObject *obj, const char *sym, uint8_t xmm, bool is_f32) {
    McBuf *b = &obj->text;
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)xmm, X64_RAX);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x11);
    mc_buf_push_u8(b, modrm_byte(0, xmm, 5));
    size_t rel_off = b->len;
    mc_buf_push_u32(b, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static void emit_sse_alu_rr(McBuf *b, uint8_t opcode, uint8_t dst, uint8_t src, bool is_f32) {
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)dst, (X64Reg)src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, opcode);
    mc_buf_push_u8(b, modrm_byte(3, dst, src));
}

static void emit_sse_alu_rm_rip(McObject *obj, uint8_t opcode, uint8_t dst, const char *sym, bool is_f32) {
    McBuf *b = &obj->text;
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)dst, X64_RAX);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, opcode);
    mc_buf_push_u8(b, modrm_byte(0, dst, 5));
    size_t rel_off = b->len;
    mc_buf_push_u32(b, 0);
    mc_add_reloc(obj, rel_off, sym, false);
}

static void emit_mov_xmm_rr(McBuf *b, uint8_t dst, uint8_t src, bool is_f32) {
    if (dst == src) return;
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_opt(b, false, (X64Reg)dst, (X64Reg)src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x10);
    mc_buf_push_u8(b, modrm_byte(3, dst, src));
}

static void emit_movdqu_load_disp(McBuf *b, uint8_t xmm, X64Reg base, int32_t disp) {
    mc_buf_push_u8(b, 0xF3);
    emit_rex_opt(b, false, (X64Reg)xmm, base);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x6F);
    emit_modrm_disp(b, xmm, base, disp);
}

static void emit_movdqu_store_disp(McBuf *b, X64Reg base, int32_t disp, uint8_t xmm) {
    mc_buf_push_u8(b, 0xF3);
    emit_rex_opt(b, false, (X64Reg)xmm, base);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x7F);
    emit_modrm_disp(b, xmm, base, disp);
}

static void emit_pxor_rr(McBuf *b, uint8_t dst, uint8_t src) {
    mc_buf_push_u8(b, 0x66);
    emit_rex_opt(b, false, (X64Reg)dst, (X64Reg)src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0xEF);
    mc_buf_push_u8(b, modrm_byte(3, dst, src));
}

static void emit_ucomis(McBuf *b, uint8_t xmm1, uint8_t xmm2, bool is_f32) {
    if (!is_f32) mc_buf_push_u8(b, 0x66);
    emit_rex_opt(b, false, (X64Reg)xmm1, (X64Reg)xmm2);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x2E);
    mc_buf_push_u8(b, modrm_byte(3, xmm1, xmm2));
}

static void emit_cvtsi2s(McBuf *b, uint8_t xmm, X64Reg gpr, bool is_f32) {
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_w(b, (X64Reg)xmm, gpr);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x2A);
    mc_buf_push_u8(b, modrm_byte(3, xmm, (uint8_t)gpr));
}

static void emit_cvtts2si(McBuf *b, X64Reg gpr, uint8_t xmm, bool is_f32) {
    mc_buf_push_u8(b, is_f32 ? 0xF3 : 0xF2);
    emit_rex_w(b, gpr, (X64Reg)xmm);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x2C);
    mc_buf_push_u8(b, modrm_byte(3, (uint8_t)gpr, xmm));
}

static void emit_cvtsd2ss(McBuf *b, uint8_t dst, uint8_t src) {
    mc_buf_push_u8(b, 0xF2);
    emit_rex_opt(b, false, (X64Reg)dst, (X64Reg)src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x5A);
    mc_buf_push_u8(b, modrm_byte(3, dst, src));
}

static void emit_cvtss2sd(McBuf *b, uint8_t dst, uint8_t src) {
    mc_buf_push_u8(b, 0xF3);
    emit_rex_opt(b, false, (X64Reg)dst, (X64Reg)src);
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, 0x5A);
    mc_buf_push_u8(b, modrm_byte(3, dst, src));
}

/* =========================================================================
 * Inline ASM Kernel Opcode Encoder
 * ========================================================================= */

static bool mc_emit_asm_mnemonic(McBuf *b, const char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) len--;
    if (len == 0) return true;

    char cmd[64];
    if (len >= sizeof(cmd)) {
        fprintf(stderr, "Hata: inline asm komutu cok uzun: %s\n", s);
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        cmd[i] = (char)tolower((unsigned char)s[i]);
    }
    cmd[len] = '\0';

    if (strcmp(cmd, "nop") == 0) {
        mc_buf_push_u8(b, 0x90);
    } else if (strcmp(cmd, "cli") == 0) {
        mc_buf_push_u8(b, 0xFA);
    } else if (strcmp(cmd, "sti") == 0) {
        mc_buf_push_u8(b, 0xFB);
    } else if (strcmp(cmd, "hlt") == 0) {
        mc_buf_push_u8(b, 0xF4);
    } else if (strcmp(cmd, "pause") == 0) {
        mc_buf_push_u8(b, 0xF3);
        mc_buf_push_u8(b, 0x90);
    } else if (strcmp(cmd, "cld") == 0) {
        mc_buf_push_u8(b, 0xFC);
    } else if (strcmp(cmd, "std") == 0) {
        mc_buf_push_u8(b, 0xFD);
    } else if (strcmp(cmd, "lfence") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xE8);
    } else if (strcmp(cmd, "mfence") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xF0);
    } else if (strcmp(cmd, "sfence") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xF8);
    } else if (strcmp(cmd, "cpuid") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xA2);
    } else if (strcmp(cmd, "rdtsc") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x31);
    } else if (strcmp(cmd, "syscall") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x05);
    } else if (strcmp(cmd, "sysretq") == 0) {
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x07);
    } else if (strcmp(cmd, "iretq") == 0) {
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0xCF);
    } else if (strcmp(cmd, "wbinvd") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x09);
    } else if (strncmp(cmd, "invlpg", 6) == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0x38); /* invlpg [rax] */
    } else if (strcmp(cmd, "ud2") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x0B);
    } else if (strcmp(cmd, "int3") == 0) {
        mc_buf_push_u8(b, 0xCC);
    } else if (strcmp(cmd, "ret") == 0) {
        mc_buf_push_u8(b, 0xC3);
    } else if (strcmp(cmd, "leave") == 0) {
        mc_buf_push_u8(b, 0xC9);
    } else {
        fprintf(stderr, "Hata: mc_x64 desteklenmeyen inline asm komutu: '%s'\n", cmd);
        return false;
    }
    return true;
}

static bool mc_emit_inline_asm(McBuf *b, const char *asm_text) {
    if (!asm_text || asm_text[0] == '\0') return true;
    const char *p = asm_text;
    while (*p) {
        const char *sep = p;
        while (*sep && *sep != ';' && *sep != '\n') sep++;
        size_t n = (size_t)(sep - p);
        char *line = (char *)malloc(n + 1);
        if (!line) return false;
        memcpy(line, p, n);
        line[n] = '\0';
        bool ok = mc_emit_asm_mnemonic(b, line);
        free(line);
        if (!ok) return false;
        p = (*sep) ? sep + 1 : sep;
    }
    return true;
}

/* =========================================================================
 * String Literal Havuzu ve Frame Layout
 * ========================================================================= */

typedef struct {
    const char *data;
    size_t      len;
    size_t      rodata_off;
    char        sym_name[32];
} McStrEntry;

typedef struct {
    McStrEntry *items;
    size_t      count;
    size_t      cap;
} McStrPool;

static int mc_pool_add_str(McStrPool *pool, McObject *obj, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    if (pool->count == pool->cap) {
        size_t ncap = pool->cap ? pool->cap * 2 : 16;
        McStrEntry *narr = (McStrEntry *)realloc(pool->items, ncap * sizeof(McStrEntry));
        if (!narr) return -1;
        pool->items = narr;
        pool->cap = ncap;
    }
    int idx = (int)pool->count++;
    McStrEntry *e = &pool->items[idx];
    e->data = data;
    e->len = len;
    e->rodata_off = obj->rodata.len;
    snprintf(e->sym_name, sizeof(e->sym_name), ".Lstr_%d", idx);
    mc_buf_push_bytes(&obj->rodata, data, len);
    mc_buf_push_u8(&obj->rodata, 0);
    mc_add_symbol(obj, e->sym_name, MC_SEC_RODATA, e->rodata_off, len + 1, false, false);
    return idx;
}

static int mc_pool_find_str(const McStrPool *pool, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    return -1;
}

static void mc_collect_strings(const IRModule *mod, McStrPool *pool, McObject *obj) {
    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *f = &mod->funcs[fi];
        if (f->is_extern) continue;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead) continue;
            if (in->src1.kind == OP_IMM_STR) {
                mc_pool_add_str(pool, obj, in->src1.as.imm_str.data, in->src1.as.imm_str.len);
            }
            if (in->src2.kind == OP_IMM_STR) {
                mc_pool_add_str(pool, obj, in->src2.as.imm_str.data, in->src2.as.imm_str.len);
            }
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_IMM_STR) {
                    mc_pool_add_str(pool, obj, in->args[k].as.imm_str.data, in->args[k].as.imm_str.len);
                }
            }
        }
    }
}

typedef struct {
    uint64_t bits;
    bool     is_f32;
    size_t   rodata_off;
    char     sym_name[32];
} McFloatEntry;

typedef struct {
    McFloatEntry *items;
    size_t        count;
    size_t        cap;
} McFloatPool;

static int mc_pool_add_float(McFloatPool *pool, McObject *obj, double val, bool is_f32) {
    uint64_t bits = 0;
    if (is_f32) {
        float fv = (float)val;
        uint32_t u32 = 0;
        memcpy(&u32, &fv, 4);
        bits = (uint64_t)u32;
    } else {
        memcpy(&bits, &val, 8);
    }
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].is_f32 == is_f32 && pool->items[i].bits == bits) {
            return (int)i;
        }
    }
    if (pool->count == pool->cap) {
        size_t ncap = pool->cap ? pool->cap * 2 : 16;
        McFloatEntry *narr = (McFloatEntry *)realloc(pool->items, ncap * sizeof(McFloatEntry));
        if (!narr) return -1;
        pool->items = narr;
        pool->cap = ncap;
    }
    int idx = (int)pool->count++;
    McFloatEntry *e = &pool->items[idx];
    e->bits = bits;
    e->is_f32 = is_f32;
    size_t align = is_f32 ? 4 : 8;
    while (obj->rodata.len % align != 0) mc_buf_push_u8(&obj->rodata, 0);
    e->rodata_off = obj->rodata.len;
    snprintf(e->sym_name, sizeof(e->sym_name), ".Lflt_%d", idx);
    if (is_f32) {
        mc_buf_push_u32(&obj->rodata, (uint32_t)bits);
    } else {
        mc_buf_push_u64(&obj->rodata, bits);
    }
    mc_add_symbol(obj, e->sym_name, MC_SEC_RODATA, e->rodata_off, align, false, false);
    return idx;
}

typedef struct {
    size_t *local_rbp_off;
    size_t *temp_rbp_off;
    int    *local_reg; /* -1 veya X64Reg */
    int    *temp_reg;  /* -1 veya X64Reg */
    int    *local_xmm; /* -1 veya 0..15 */
    int    *temp_xmm;  /* -1 veya 0..15 */
    X64Reg  used_callee[7];
    size_t  used_callee_count;
    uint8_t used_xmm_callee[6];
    size_t  used_xmm_callee_count;
    size_t  frame_size;
    size_t  save_area;
    size_t  xmm_save_area;
    bool    omit_frame_pointer;
    bool    rsp_only;
    size_t  rsp_sub;
} McFrameLayout;

typedef struct {
    int  id;
    bool is_local;
    int  score;
} RegCand;

static int cmp_reg_cand_desc(const void *a, const void *b) {
    const RegCand *ca = (const RegCand *)a;
    const RegCand *cb = (const RegCand *)b;
    if (cb->score != ca->score) return (cb->score > ca->score) ? 1 : -1;
    if (ca->is_local != cb->is_local) return ca->is_local ? -1 : 1;
    return ca->id - cb->id;
}

typedef struct {
    int       *temp_def_count;
    int       *temp_use_count;
    bool      *temp_eliminated;
    int       *coalesce_partner;
    int       *fuse_partner;
    bool      *skip_instr;
    IROperand *eff_dst;
    IROperand *eff_src1;
    int       *label_first_instr;
    bool      *is_loop_header;
} McFuncAnalysis;

static bool mc_op_equal(const IROperand *a, const IROperand *b) {
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case OP_TEMP:  return a->as.temp_id == b->as.temp_id;
        case OP_LOCAL: return a->as.local_id == b->as.local_id;
        case OP_GLOBAL:
            return a->as.global_name && b->as.global_name &&
                   strcmp(a->as.global_name, b->as.global_name) == 0;
        case OP_IMM_INT: return a->as.imm_int == b->as.imm_int;
        default: return false;
    }
}

static bool mc_is_coalesceable_producer(IROp op) {
    return op == IR_MOV || op == IR_ADD || op == IR_SUB ||
           op == IR_AND || op == IR_OR || op == IR_XOR ||
           op == IR_MUL || op == IR_SHL || op == IR_SHR ||
           op == IR_NEG || op == IR_BITNOT || op == IR_LOAD ||
           op == IR_CAST;
}

static bool mc_is_chainable_alu(IROp op) {
    return op == IR_ADD || op == IR_SUB ||
           op == IR_AND || op == IR_OR || op == IR_XOR ||
           op == IR_MUL || op == IR_SHL || op == IR_SHR ||
           op == IR_NEG || op == IR_BITNOT;
}

static void mc_analyze_func(const IRFunc *f, McFuncAnalysis *fa) {
    memset(fa, 0, sizeof(*fa));
    size_t n_temps = f->next_temp_id > 0 ? (size_t)f->next_temp_id : 0;
    size_t n_ins = f->instr_count;
    size_t n_lbls = f->next_label_id > 0 ? (size_t)f->next_label_id : 1;

    if (n_temps > 0) {
        fa->temp_def_count = (int *)calloc(n_temps, sizeof(int));
        fa->temp_use_count = (int *)calloc(n_temps, sizeof(int));
        fa->temp_eliminated = (bool *)calloc(n_temps, sizeof(bool));
    }
    fa->label_first_instr = (int *)malloc(n_lbls * sizeof(int));
    fa->is_loop_header = (bool *)calloc(n_lbls, sizeof(bool));
    for (size_t li = 0; li < n_lbls; li++) fa->label_first_instr[li] = -1;

    if (n_ins > 0) {
        fa->coalesce_partner = (int *)malloc(n_ins * sizeof(int));
        fa->fuse_partner = (int *)malloc(n_ins * sizeof(int));
        fa->skip_instr = (bool *)calloc(n_ins, sizeof(bool));
        fa->eff_dst = (IROperand *)malloc(n_ins * sizeof(IROperand));
        fa->eff_src1 = (IROperand *)malloc(n_ins * sizeof(IROperand));
        for (size_t i = 0; i < n_ins; i++) {
            fa->coalesce_partner[i] = -1;
            fa->fuse_partner[i] = -1;
            fa->eff_dst[i] = f->instrs[i].dst;
            fa->eff_src1[i] = f->instrs[i].src1;
        }
    }

    for (size_t i = 0; i < n_ins; i++) {
        const IRInstr *in = &f->instrs[i];
        if (in->dead) continue;
        if (in->op == IR_LABEL && in->dst.kind == OP_LABEL &&
            in->dst.as.label_id >= 0 && (size_t)in->dst.as.label_id < n_lbls) {
            size_t k = i + 1;
            while (k < n_ins && (f->instrs[k].dead || f->instrs[k].op == IR_LABEL)) k++;
            if (k < n_ins) fa->label_first_instr[in->dst.as.label_id] = (int)k;
        } else if (in->op == IR_JMP && in->dst.kind == OP_LABEL &&
                   in->dst.as.label_id >= 0 && (size_t)in->dst.as.label_id < n_lbls) {
            int lid = in->dst.as.label_id;
            if (fa->label_first_instr[lid] >= 0 && (size_t)fa->label_first_instr[lid] <= i) {
                fa->is_loop_header[lid] = true;
            }
        }
        if (in->dst.kind == OP_TEMP && in->dst.as.temp_id >= 0 &&
            (size_t)in->dst.as.temp_id < n_temps) {
            fa->temp_def_count[in->dst.as.temp_id]++;
        }
        const IROperand *uses[2] = { &in->src1, &in->src2 };
        for (int u = 0; u < 2; u++) {
            if (uses[u]->kind == OP_TEMP && uses[u]->as.temp_id >= 0 &&
                (size_t)uses[u]->as.temp_id < n_temps) {
                fa->temp_use_count[uses[u]->as.temp_id]++;
            }
        }
        for (size_t k = 0; k < in->arg_count; k++) {
            if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id >= 0 &&
                (size_t)in->args[k].as.temp_id < n_temps) {
                fa->temp_use_count[in->args[k].as.temp_id]++;
            }
        }
    }

    for (size_t rev = n_ins; rev > 0; rev--) {
        size_t i = rev - 1;
        const IRInstr *in = &f->instrs[i];
        if (in->dead || fa->skip_instr[i]) continue;

        size_t j = i + 1;
        while (j < n_ins && f->instrs[j].dead) j++;
        if (j >= n_ins) continue;
        const IRInstr *nx = &f->instrs[j];

        /* Branch Fusion: IR_CMP_* (dst = temp) + IR_JZ/IR_JNZ (src1 = temp) */
        if (in->op >= IR_CMP_EQ && in->op <= IR_CMP_GE && in->dst.kind == OP_TEMP) {
            bool is_flt_cmp = is_float_type(in->src1.type) || is_float_type(in->src2.type);
            if (!(is_flt_cmp && (in->op == IR_CMP_EQ || in->op == IR_CMP_NE))) {
                int tid = in->dst.as.temp_id;
                if (tid >= 0 && (size_t)tid < n_temps &&
                    fa->temp_def_count[tid] == 1 && fa->temp_use_count[tid] == 1 &&
                    (nx->op == IR_JZ || nx->op == IR_JNZ) &&
                    nx->src1.kind == OP_TEMP && nx->src1.as.temp_id == tid) {
                    fa->fuse_partner[i] = (int)j;
                    fa->skip_instr[j] = true;
                    fa->temp_eliminated[tid] = true;
                    continue;
                }
            }
        }

        /* Temp-Local Coalescing (forward + chain): temp = op ...; dst = mov/alu temp */
        if (mc_is_coalesceable_producer(in->op) && in->dst.kind == OP_TEMP) {
            int tid = in->dst.as.temp_id;
            if (tid >= 0 && (size_t)tid < n_temps &&
                fa->temp_def_count[tid] == 1 && fa->temp_use_count[tid] == 1 &&
                !fa->skip_instr[j]) {
                if (nx->op == IR_MOV && nx->src1.kind == OP_TEMP && nx->src1.as.temp_id == tid) {
                    IROperand target = fa->eff_dst[j];
                    bool dst_ok = false;
                    if (target.kind == OP_LOCAL && target.as.local_id >= 0 &&
                        (size_t)target.as.local_id < f->local_count &&
                        f->local_sizes[target.as.local_id] <= 8) {
                        IRType lt = f->local_types[target.as.local_id];
                        if ((in->op != IR_LOAD || ir_type_size(in->type) == ir_type_size(lt) ||
                             ir_type_size(lt) == 8) &&
                            (in->op != IR_CAST || (ir_type_size(in->type) == ir_type_size(lt) &&
                             is_float_type(in->type) == is_float_type(lt)))) {
                            dst_ok = true;
                        }
                    } else if (target.kind == OP_TEMP && target.as.temp_id != tid) {
                        if ((in->op != IR_LOAD || ir_type_size(in->type) == ir_type_size(target.type) ||
                             ir_type_size(target.type) == 8) &&
                            (in->op != IR_CAST || (ir_type_size(in->type) == ir_type_size(target.type) &&
                             is_float_type(in->type) == is_float_type(target.type)))) {
                            dst_ok = true;
                        }
                    }
                    if (dst_ok) {
                        fa->coalesce_partner[i] = (int)j;
                        fa->skip_instr[j] = true;
                        fa->temp_eliminated[tid] = true;
                        fa->eff_dst[i] = target;
                    }
                } else if (mc_is_chainable_alu(nx->op) &&
                           nx->src1.kind == OP_TEMP && nx->src1.as.temp_id == tid) {
                    IROperand target = fa->eff_dst[j];
                    bool dst_ok = false;
                    if (!mc_op_equal(&nx->src2, &target)) {
                        if (target.kind == OP_LOCAL && target.as.local_id >= 0 &&
                            (size_t)target.as.local_id < f->local_count &&
                            f->local_sizes[target.as.local_id] <= 8) {
                            IRType lt = f->local_types[target.as.local_id];
                            if ((ir_type_size(in->type) == 8 || in->type == lt || ir_type_size(lt) == 8) &&
                                (in->op != IR_LOAD || ir_type_size(in->type) == ir_type_size(lt) || ir_type_size(lt) == 8)) {
                                dst_ok = true;
                            }
                        } else if (target.kind == OP_TEMP && target.as.temp_id != tid) {
                            if ((ir_type_size(in->type) == 8 || in->type == target.type || ir_type_size(target.type) == 8) &&
                                (in->op != IR_LOAD || ir_type_size(in->type) == ir_type_size(target.type) || ir_type_size(target.type) == 8)) {
                                dst_ok = true;
                            }
                        }
                    }
                    if (dst_ok) {
                        fa->temp_eliminated[tid] = true;
                        fa->eff_dst[i] = target;
                        fa->eff_src1[j] = target;
                    }
                }
            }
        }
    }
}

static void mc_free_func_analysis(McFuncAnalysis *fa) {
    free(fa->temp_def_count);
    free(fa->temp_use_count);
    free(fa->temp_eliminated);
    free(fa->coalesce_partner);
    free(fa->fuse_partner);
    free(fa->skip_instr);
    free(fa->eff_dst);
    free(fa->eff_src1);
    free(fa->label_first_instr);
    free(fa->is_loop_header);
    memset(fa, 0, sizeof(*fa));
}

static const IRFunc *mc_find_internal_func(const IRModule *mod, const char *name) {
    if (!mod || !name) return NULL;
    for (size_t i = 0; i < mod->func_count; i++) {
        const IRFunc *fn = &mod->funcs[i];
        if (!fn->is_extern && fn->name && strcmp(fn->name, name) == 0) {
            return fn;
        }
    }
    return NULL;
}

static bool mc_is_intrinsic_call(const IRInstr *in) {
    if (!in || in->op != IR_CALL || !in->call_name) return false;
    const char *nm = in->call_name;
    if (strcmp(nm, "atomic_load_u32") == 0 && in->arg_count >= 1) return true;
    if (strcmp(nm, "atomic_store_u32") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_add_u32") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_sub_u32") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_cas_u32") == 0 && in->arg_count >= 3) return true;
    if (strcmp(nm, "atomic_load_u64") == 0 && in->arg_count >= 1) return true;
    if (strcmp(nm, "atomic_store_u64") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_add_u64") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_sub_u64") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "atomic_cas_u64") == 0 && in->arg_count >= 3) return true;
    if ((strcmp(nm, "inb") == 0 || strcmp(nm, "inw") == 0 || strcmp(nm, "inl") == 0) && in->arg_count >= 1) return true;
    if ((strcmp(nm, "outb") == 0 || strcmp(nm, "outw") == 0 || strcmp(nm, "outl") == 0) && in->arg_count >= 2) return true;
    if (strcmp(nm, "rdtsc") == 0) return true;
    if (strcmp(nm, "read_cr0") == 0 || strcmp(nm, "read_cr2") == 0 ||
        strcmp(nm, "read_cr3") == 0 || strcmp(nm, "read_cr4") == 0) return true;
    if ((strcmp(nm, "write_cr0") == 0 || strcmp(nm, "write_cr3") == 0 ||
         strcmp(nm, "write_cr4") == 0) && in->arg_count >= 1) return true;
    if (strcmp(nm, "invlpg") == 0 && in->arg_count >= 1) return true;
    if ((strcmp(nm, "lgdt") == 0 || strcmp(nm, "lidt") == 0 || strcmp(nm, "ltr") == 0) && in->arg_count >= 1) return true;
    if (strcmp(nm, "irq_save") == 0) return true;
    if (strcmp(nm, "irq_restore") == 0 && in->arg_count >= 1) return true;
    if (strcmp(nm, "rdmsr") == 0 && in->arg_count >= 1) return true;
    if (strcmp(nm, "wrmsr") == 0 && in->arg_count >= 2) return true;
    if (strcmp(nm, "swapgs") == 0) return true;
    if ((strcmp(nm, "sgdt") == 0 || strcmp(nm, "sidt") == 0 ||
         strcmp(nm, "fxsave") == 0 || strcmp(nm, "fxrstor") == 0 ||
         strcmp(nm, "wrfsbase") == 0) && in->arg_count >= 1) return true;
    if (strcmp(nm, "rdfsbase") == 0) return true;
    if ((strcmp(nm, "cpuid_eax") == 0 || strcmp(nm, "cpuid_ebx") == 0 ||
         strcmp(nm, "cpuid_ecx") == 0 || strcmp(nm, "cpuid_edx") == 0) &&
        in->arg_count >= 2) return true;
    if (strcmp(nm, "xgetbv") == 0 && in->arg_count >= 1) return true;
    if (strcmp(nm, "xsetbv") == 0 && in->arg_count >= 2) return true;
    return false;
}

static int mc_op_var_id(const IROperand *op, size_t n_locals, size_t n_temps) {
    if (op->kind == OP_LOCAL && op->as.local_id >= 0 && (size_t)op->as.local_id < n_locals) {
        return op->as.local_id;
    }
    if (op->kind == OP_TEMP && op->as.temp_id >= 0 && (size_t)op->as.temp_id < n_temps) {
        return (int)(n_locals + (size_t)op->as.temp_id);
    }
    return -1;
}

static void mc_compute_call_liveness(const IRFunc *f, const McFuncAnalysis *fa,
                                     bool *local_live_across_call,
                                     bool *temp_live_across_call) {
    size_t n_locals = f->local_count;
    size_t n_temps = f->next_temp_id > 0 ? (size_t)f->next_temp_id : 0;
    size_t n_vars = n_locals + n_temps;
    size_t n_ins = f->instr_count;
    if (n_vars == 0 || n_ins == 0) return;

    if (n_vars > 4096) {
        for (size_t i = 0; i < n_locals; i++) local_live_across_call[i] = true;
        for (size_t i = 0; i < n_temps; i++) temp_live_across_call[i] = true;
        return;
    }

    size_t words = (n_vars + 63) / 64;
    int max_lbl = f->next_label_id > 0 ? f->next_label_id : 1;
    uint64_t *live_in = (uint64_t *)calloc(n_ins * words, sizeof(uint64_t));
    uint64_t *tmp_out = (uint64_t *)malloc(words * sizeof(uint64_t));
    uint64_t *tmp_in  = (uint64_t *)malloc(words * sizeof(uint64_t));
    int *lbl_instr    = (int *)malloc((size_t)max_lbl * sizeof(int));
    if (!live_in || !tmp_out || !tmp_in || !lbl_instr) {
        free(live_in);
        free(tmp_out);
        free(tmp_in);
        free(lbl_instr);
        for (size_t i = 0; i < n_locals; i++) local_live_across_call[i] = true;
        for (size_t i = 0; i < n_temps; i++) temp_live_across_call[i] = true;
        return;
    }

    for (int li = 0; li < max_lbl; li++) lbl_instr[li] = -1;
    for (size_t i = 0; i < n_ins; i++) {
        const IRInstr *in = &f->instrs[i];
        if (!in->dead && in->op == IR_LABEL && in->dst.kind == OP_LABEL &&
            in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
            lbl_instr[in->dst.as.label_id] = (int)i;
        }
    }

    bool changed = true;
    int max_iters = 64;
    while (changed && max_iters-- > 0) {
        changed = false;
        for (size_t rev = n_ins; rev > 0; rev--) {
            size_t i = rev - 1;
            const IRInstr *in = &f->instrs[i];
            if (in->dead || (fa && fa->skip_instr && fa->skip_instr[i])) {
                if (i + 1 < n_ins) {
                    memcpy(tmp_in, &live_in[(i + 1) * words], words * sizeof(uint64_t));
                } else {
                    memset(tmp_in, 0, words * sizeof(uint64_t));
                }
            } else {
                if (in->op == IR_RET) {
                    memset(tmp_out, 0, words * sizeof(uint64_t));
                } else if (in->op == IR_JMP) {
                    memset(tmp_out, 0, words * sizeof(uint64_t));
                    if (in->dst.kind == OP_LABEL && in->dst.as.label_id >= 0 &&
                        in->dst.as.label_id < max_lbl && lbl_instr[in->dst.as.label_id] >= 0) {
                        size_t tgt = (size_t)lbl_instr[in->dst.as.label_id];
                        memcpy(tmp_out, &live_in[tgt * words], words * sizeof(uint64_t));
                    }
                } else if (in->op == IR_JZ || in->op == IR_JNZ) {
                    if (i + 1 < n_ins) {
                        memcpy(tmp_out, &live_in[(i + 1) * words], words * sizeof(uint64_t));
                    } else {
                        memset(tmp_out, 0, words * sizeof(uint64_t));
                    }
                    if (in->dst.kind == OP_LABEL && in->dst.as.label_id >= 0 &&
                        in->dst.as.label_id < max_lbl && lbl_instr[in->dst.as.label_id] >= 0) {
                        size_t tgt = (size_t)lbl_instr[in->dst.as.label_id];
                        for (size_t w = 0; w < words; w++) {
                            tmp_out[w] |= live_in[tgt * words + w];
                        }
                    }
                } else {
                    if (i + 1 < n_ins) {
                        memcpy(tmp_out, &live_in[(i + 1) * words], words * sizeof(uint64_t));
                    } else {
                        memset(tmp_out, 0, words * sizeof(uint64_t));
                    }
                }

                memcpy(tmp_in, tmp_out, words * sizeof(uint64_t));
                const IROperand *edst = (fa && fa->eff_dst) ? &fa->eff_dst[i] : &in->dst;
                if (in->op != IR_STORE && in->op != IR_JMP && in->op != IR_JZ &&
                    in->op != IR_JNZ && in->op != IR_LABEL && in->op != IR_RET &&
                    in->op != IR_NOP && in->op != IR_ASM) {
                    int vid = mc_op_var_id(edst, n_locals, n_temps);
                    if (vid >= 0) {
                        tmp_in[(size_t)vid >> 6] &= ~(1ULL << ((size_t)vid & 63));
                    }
                }

                const IROperand *esrc1 = (fa && fa->eff_src1) ? &fa->eff_src1[i] : &in->src1;
                int u1 = mc_op_var_id(esrc1, n_locals, n_temps);
                if (u1 >= 0) tmp_in[(size_t)u1 >> 6] |= (1ULL << ((size_t)u1 & 63));
                int u2 = mc_op_var_id(&in->src2, n_locals, n_temps);
                if (u2 >= 0) tmp_in[(size_t)u2 >> 6] |= (1ULL << ((size_t)u2 & 63));
                if (in->op == IR_STORE) {
                    int ud = mc_op_var_id(&in->dst, n_locals, n_temps);
                    if (ud >= 0) tmp_in[(size_t)ud >> 6] |= (1ULL << ((size_t)ud & 63));
                }
                for (size_t ak = 0; ak < in->arg_count; ak++) {
                    int ua = mc_op_var_id(&in->args[ak], n_locals, n_temps);
                    if (ua >= 0) tmp_in[(size_t)ua >> 6] |= (1ULL << ((size_t)ua & 63));
                }
            }
            if (memcmp(&live_in[i * words], tmp_in, words * sizeof(uint64_t)) != 0) {
                memcpy(&live_in[i * words], tmp_in, words * sizeof(uint64_t));
                changed = true;
            }
        }
    }

    if (changed) {
        for (size_t i = 0; i < n_locals; i++) local_live_across_call[i] = true;
        for (size_t i = 0; i < n_temps; i++) temp_live_across_call[i] = true;
    } else {
        for (size_t i = 0; i < n_ins; i++) {
            const IRInstr *in = &f->instrs[i];
            if (in->dead || (fa && fa->skip_instr && fa->skip_instr[i])) continue;
            if ((in->op == IR_CALL && !mc_is_intrinsic_call(in)) ||
    in->op == IR_CALL_INDIRECT) {
                if (i + 1 >= n_ins) continue;
                const uint64_t *lout = &live_in[(i + 1) * words];
                const IROperand *edst = (fa && fa->eff_dst) ? &fa->eff_dst[i] : &in->dst;
                int def_vid = mc_op_var_id(edst, n_locals, n_temps);
                for (size_t w = 0; w < words; w++) {
                    uint64_t bits = lout[w];
                    if (def_vid >= 0 && ((size_t)def_vid >> 6) == w) {
                        bits &= ~(1ULL << ((size_t)def_vid & 63));
                    }
                    while (bits) {
                        unsigned long bit = 0;
                        uint64_t lsb = bits & (~bits + 1ULL);
                        uint64_t tmp = lsb;
                        while (tmp > 1ULL) { tmp >>= 1; bit++; }
                        size_t vid = (w << 6) + (size_t)bit;
                        if (vid < n_locals) {
                            local_live_across_call[vid] = true;
                        } else if (vid - n_locals < n_temps) {
                            temp_live_across_call[vid - n_locals] = true;
                        }
                        bits &= ~lsb;
                    }
                }
            }
        }
    }

    free(live_in);
    free(tmp_out);
    free(tmp_in);
    free(lbl_instr);
}

static void mc_alloc_regs_for_func(const IRFunc *f, McFrameLayout *fl, const McFuncAnalysis *fa, bool is_win64) {
    static const X64Reg leaf_pool[9] = {
        X64_R10, X64_R11, X64_RBX, X64_R12, X64_R13, X64_R14, X64_R15, X64_RSI, X64_RDI
    };
    static const X64Reg callee_pool[7] = {
        X64_RBX, X64_R12, X64_R13, X64_R14, X64_R15, X64_RSI, X64_RDI
    };
    fl->used_callee_count = 0;
    fl->used_xmm_callee_count = 0;

    bool is_leaf = true;
    bool has_asm = false;
    size_t max_int_call_args = 0;
    for (size_t ii = 0; ii < f->instr_count; ii++) {
        const IRInstr *in = &f->instrs[ii];
        if (in->dead) continue;
        if (in->op == IR_ASM) has_asm = true;
        if ((in->op == IR_CALL && !mc_is_intrinsic_call(in)) ||
    in->op == IR_CALL_INDIRECT) {
            is_leaf = false;
            if (is_win64) {
                if (in->arg_count > max_int_call_args) max_int_call_args = in->arg_count;
            } else {
                size_t ic = 0;
                for (size_t ak = 0; ak < in->arg_count; ak++) {
                    if (!is_float_type(in->args[ak].type) && in->args[ak].kind != OP_IMM_FLOAT) ic++;
                }
                if (ic > max_int_call_args) max_int_call_args = ic;
            }
        }
    }
    const X64Reg *gpr_pool = is_leaf ? leaf_pool : callee_pool;
    size_t pool_limit = is_leaf ? (is_win64 ? 9 : 7) : (is_win64 ? 7 : 5);

    size_t n_locals = f->local_count;
    size_t n_temps = f->next_temp_id > 0 ? (size_t)f->next_temp_id : 0;

    for (size_t i = 0; i < n_locals; i++) {
        fl->local_reg[i] = -1;
        fl->local_xmm[i] = -1;
    }
    for (size_t i = 0; i < n_temps; i++) {
        fl->temp_reg[i] = -1;
        fl->temp_xmm[i] = -1;
    }

    if (n_locals == 0 && n_temps == 0) return;

    bool *local_excluded = n_locals ? (bool *)calloc(n_locals, sizeof(bool)) : NULL;
    bool *local_is_float = n_locals ? (bool *)calloc(n_locals, sizeof(bool)) : NULL;
    int *local_score = n_locals ? (int *)calloc(n_locals, sizeof(int)) : NULL;
    int *temp_score = n_temps ? (int *)calloc(n_temps, sizeof(int)) : NULL;
    bool *temp_is_float = n_temps ? (bool *)calloc(n_temps, sizeof(bool)) : NULL;
    bool *temp_is_int = n_temps ? (bool *)calloc(n_temps, sizeof(bool)) : NULL;
    int *loop_depth = f->instr_count ? (int *)calloc(f->instr_count, sizeof(int)) : NULL;

    for (size_t li = 0; li < n_locals; li++) {
        if (f->local_sizes[li] > 8) {
            local_excluded[li] = true;
        } else if (is_float_type(f->local_types[li])) {
            local_is_float[li] = true;
        }
    }

    /* Dongu tespiti: geri dallanmalar (IR_LABEL..IR_JMP/JZ/JNZ) */
    int max_lbl = f->next_label_id > 0 ? f->next_label_id : 1;
    int *lbl_idx = (int *)malloc((size_t)max_lbl * sizeof(int));
    for (int i = 0; i < max_lbl; i++) lbl_idx[i] = -1;

    for (size_t ii = 0; ii < f->instr_count; ii++) {
        const IRInstr *in = &f->instrs[ii];
        if (in->dead) continue;
        if (in->op == IR_LABEL && in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
            lbl_idx[in->dst.as.label_id] = (int)ii;
        } else if ((in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) &&
                   in->dst.kind == OP_LABEL &&
                   in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
            int target_ii = lbl_idx[in->dst.as.label_id];
            if (target_ii >= 0 && (size_t)target_ii <= ii) {
                for (size_t k = (size_t)target_ii; k <= ii; k++) {
                    loop_depth[k]++;
                }
            }
        }
    }
    free(lbl_idx);

    /* Adresi alinan local'leri haric tut ve kullanim puanlarini hesapla */
    for (size_t ii = 0; ii < f->instr_count; ii++) {
        const IRInstr *in = &f->instrs[ii];
        if (in->dead) continue;
        if (in->op == IR_ADDR_OF && in->src1.kind == OP_LOCAL) {
            int id = in->src1.as.local_id;
            if (id >= 0 && (size_t)id < n_locals) {
                local_excluded[id] = true;
            }
        }
        if (in->op == IR_MOV && in->dst.kind == OP_LOCAL && in->src1.kind == OP_LOCAL &&
            in->dst.as.local_id >= 0 && (size_t)in->dst.as.local_id < n_locals &&
            f->local_sizes[in->dst.as.local_id] > 8) {
            int sid = in->src1.as.local_id;
            if (sid >= 0 && (size_t)sid < n_locals) {
                local_excluded[sid] = true;
            }
        }

        int ld = loop_depth ? loop_depth[ii] : 0;
        if (ld > 7) ld = 7;
        int w = 1 << (ld * 3);
        const IROperand *ops[3] = { &in->dst, &in->src1, &in->src2 };
        for (int oi = 0; oi < 3; oi++) {
            const IROperand *op = ops[oi];
            if (op->kind == OP_LOCAL && op->as.local_id >= 0 && (size_t)op->as.local_id < n_locals) {
                local_score[op->as.local_id] += w;
            } else if (op->kind == OP_TEMP && op->as.temp_id >= 0 && (size_t)op->as.temp_id < n_temps) {
                int tid = op->as.temp_id;
                temp_score[tid] += w;
                bool is_flt = false;
                if (in->op >= IR_CMP_EQ && in->op <= IR_CMP_GE) {
                    is_flt = (oi > 0) && is_float_type(op->type);
                } else if (in->op == IR_LOAD) {
                    is_flt = (oi == 0) && is_float_type(in->type);
                } else if (in->op == IR_STORE) {
                    is_flt = (oi == 1) && (is_float_type(in->type) || is_float_type(op->type));
                } else if (in->op == IR_CAST) {
                    is_flt = (oi == 0) ? is_float_type(in->type) : is_float_type(op->type);
                } else {
                    is_flt = is_float_type(op->type) || (oi == 0 && is_float_type(in->type));
                }
                if (is_flt) temp_is_float[tid] = true;
                else temp_is_int[tid] = true;
            }
        }
        for (size_t ak = 0; ak < in->arg_count; ak++) {
            const IROperand *op = &in->args[ak];
            if (op->kind == OP_LOCAL && op->as.local_id >= 0 && (size_t)op->as.local_id < n_locals) {
                local_score[op->as.local_id] += w;
            } else if (op->kind == OP_TEMP && op->as.temp_id >= 0 && (size_t)op->as.temp_id < n_temps) {
                int tid = op->as.temp_id;
                temp_score[tid] += w;
                if (is_float_type(op->type)) temp_is_float[tid] = true;
                else temp_is_int[tid] = true;
            }
        }
    }

    size_t max_cands = n_locals + n_temps;
    RegCand *cands = (RegCand *)malloc(max_cands * sizeof(RegCand));
    RegCand *xcands = (RegCand *)malloc(max_cands * sizeof(RegCand));
    size_t cand_count = 0;
    size_t xcand_count = 0;
    if (cands && xcands) {
        for (size_t i = 0; i < n_locals; i++) {
            if (!local_excluded[i] && local_score[i] > 0) {
                if (local_is_float[i]) {
                    xcands[xcand_count].id = (int)i;
                    xcands[xcand_count].is_local = true;
                    xcands[xcand_count].score = local_score[i];
                    xcand_count++;
                } else {
                    cands[cand_count].id = (int)i;
                    cands[cand_count].is_local = true;
                    cands[cand_count].score = local_score[i];
                    cand_count++;
                }
            }
        }
        for (size_t i = 0; i < n_temps; i++) {
            if (temp_score[i] > 0 && !(fa->temp_eliminated && fa->temp_eliminated[i])) {
                if (temp_is_float[i] && !temp_is_int[i]) {
                    xcands[xcand_count].id = (int)i;
                    xcands[xcand_count].is_local = false;
                    xcands[xcand_count].score = temp_score[i];
                    xcand_count++;
                } else if (!temp_is_float[i] && temp_is_int[i]) {
                    cands[cand_count].id = (int)i;
                    cands[cand_count].is_local = false;
                    cands[cand_count].score = temp_score[i];
                    cand_count++;
                }
            }
        }
        if (is_leaf) {
            if (cand_count > 1) {
                qsort(cands, cand_count, sizeof(RegCand), cmp_reg_cand_desc);
            }
            size_t assign_n = cand_count < pool_limit ? cand_count : pool_limit;
            for (size_t i = 0; i < assign_n; i++) {
                X64Reg r = gpr_pool[i];
                if (r != X64_R10 && r != X64_R11) {
                    fl->used_callee[fl->used_callee_count++] = r;
                }
                if (cands[i].is_local) {
                    fl->local_reg[cands[i].id] = (int)r;
                } else {
                    fl->temp_reg[cands[i].id] = (int)r;
                }
            }
        } else {
            bool *local_live = n_locals ? (bool *)calloc(n_locals, sizeof(bool)) : NULL;
            bool *temp_live = n_temps ? (bool *)calloc(n_temps, sizeof(bool)) : NULL;
            mc_compute_call_liveness(f, fa, local_live, temp_live);

            RegCand *live_cands = (RegCand *)malloc((cand_count > 0 ? cand_count : 1) * sizeof(RegCand));
            RegCand *nonlive_cands = (RegCand *)malloc((cand_count > 0 ? cand_count : 1) * sizeof(RegCand));
            size_t live_n = 0, nonlive_n = 0;
            for (size_t i = 0; i < cand_count; i++) {
                bool is_live = cands[i].is_local
                    ? (local_live && local_live[cands[i].id])
                    : (temp_live && temp_live[cands[i].id]);
                if (is_live) live_cands[live_n++] = cands[i];
                else nonlive_cands[nonlive_n++] = cands[i];
            }
            if (live_n > 1) qsort(live_cands, live_n, sizeof(RegCand), cmp_reg_cand_desc);
            if (nonlive_n > 1) qsort(nonlive_cands, nonlive_n, sizeof(RegCand), cmp_reg_cand_desc);

            X64Reg vol_pool[4];
            size_t vol_limit = 0;
            if (!has_asm) {
                vol_pool[vol_limit++] = X64_R10;
                vol_pool[vol_limit++] = X64_R11;
                if (is_win64) {
                    if (max_int_call_args < 3 && f->param_count < 3) vol_pool[vol_limit++] = X64_R8;
                    if (max_int_call_args < 4 && f->param_count < 4) vol_pool[vol_limit++] = X64_R9;
                } else {
                    size_t int_p = 0;
                    for (size_t pi = 0; pi < f->param_count && pi < n_locals; pi++) {
                        if (!is_float_type(f->local_types[pi])) int_p++;
                    }
                    if (max_int_call_args < 5 && int_p < 5) vol_pool[vol_limit++] = X64_R8;
                    if (max_int_call_args < 6 && int_p < 6) vol_pool[vol_limit++] = X64_R9;
                }
            }

            /* Tek temel blok icindeki tek-tanimli temp'ler volatile register'lari paylasabilir */
            int *t_def_idx = n_temps ? (int *)malloc(n_temps * sizeof(int)) : NULL;
            int *t_use_idx = n_temps ? (int *)malloc(n_temps * sizeof(int)) : NULL;
            bool *t_local_bb = n_temps ? (bool *)calloc(n_temps, sizeof(bool)) : NULL;
            if (t_def_idx && t_use_idx && t_local_bb) {
                for (size_t ti = 0; ti < n_temps; ti++) { t_def_idx[ti] = -1; t_use_idx[ti] = -1; }
                for (size_t ii = 0; ii < f->instr_count; ii++) {
                    const IRInstr *in = &f->instrs[ii];
                    if (in->dead || (fa && fa->skip_instr && fa->skip_instr[ii])) continue;
                    const IROperand *edst = (fa && fa->eff_dst) ? &fa->eff_dst[ii] : &in->dst;
                    if (in->op != IR_STORE && edst->kind == OP_TEMP && edst->as.temp_id >= 0 &&
                        (size_t)edst->as.temp_id < n_temps) {
                        int tid = edst->as.temp_id;
                        if (t_def_idx[tid] == -1) t_def_idx[tid] = (int)ii;
                        else t_def_idx[tid] = -2;
                    }
                    const IROperand *esrc1 = (fa && fa->eff_src1) ? &fa->eff_src1[ii] : &in->src1;
                    const IROperand *uops[3] = { esrc1, &in->src2, (in->op == IR_STORE) ? &in->dst : NULL };
                    for (int ui = 0; ui < 3; ui++) {
                        if (uops[ui] && uops[ui]->kind == OP_TEMP && uops[ui]->as.temp_id >= 0 &&
                            (size_t)uops[ui]->as.temp_id < n_temps) {
                            int tid = uops[ui]->as.temp_id;
                            if (t_use_idx[tid] == -1) t_use_idx[tid] = (int)ii;
                            else t_use_idx[tid] = -2;
                        }
                    }
                    for (size_t ak = 0; ak < in->arg_count; ak++) {
                        if (in->args[ak].kind == OP_TEMP && in->args[ak].as.temp_id >= 0 &&
                            (size_t)in->args[ak].as.temp_id < n_temps) {
                            int tid = in->args[ak].as.temp_id;
                            if (t_use_idx[tid] == -1) t_use_idx[tid] = (int)ii;
                            else t_use_idx[tid] = -2;
                        }
                    }
                }
                for (size_t ti = 0; ti < n_temps; ti++) {
                    if (t_def_idx[ti] >= 0 && t_use_idx[ti] > t_def_idx[ti]) {
                        bool same_bb = true;
                        for (int k = t_def_idx[ti] + 1; k <= t_use_idx[ti]; k++) {
                            const IRInstr *kin = &f->instrs[k];
                            if (kin->dead) continue;
                            if (kin->op == IR_LABEL || kin->op == IR_JMP ||
                                kin->op == IR_JZ || kin->op == IR_JNZ || kin->op == IR_RET) {
                                same_bb = false;
                                break;
                            }
                        }
                        t_local_bb[ti] = same_bb;
                    }
                }
            }

            bool vol_exclusive[4] = {false, false, false, false};
            int vol_iv_start[4][64];
            int vol_iv_end[4][64];
            size_t vol_iv_cnt[4] = {0, 0, 0, 0};
            bool *nonlive_assigned = (bool *)calloc(nonlive_n > 0 ? nonlive_n : 1, sizeof(bool));

            for (size_t i = 0; i < nonlive_n; i++) {
                bool is_bb_temp = !nonlive_cands[i].is_local && t_local_bb &&
                                  t_local_bb[nonlive_cands[i].id];
                /* Guvenlik: call iceren fonksiyonlarda yalnizca tek temel blok ici
                 * tek-tanimli ve cagri asmayan temp'ler volatile register alabilir. */
                if (!is_bb_temp) continue;
                int s_idx = t_def_idx[nonlive_cands[i].id];
                int e_idx = t_use_idx[nonlive_cands[i].id];
                bool crosses_call = false;
                for (int k = s_idx + 1; k < e_idx; k++) {
                    const IRInstr *kin = &f->instrs[k];
                    if (kin->dead) continue;
                    if ((kin->op == IR_CALL && !mc_is_intrinsic_call(kin)) ||
                        kin->op == IR_CALL_INDIRECT) {
                        crosses_call = true;
                        break;
                    }
                }
                if (crosses_call) continue;
                for (size_t vi = 0; vi < vol_limit; vi++) {
                    if (vol_exclusive[vi]) continue;
                    if (vol_iv_cnt[vi] >= 64) continue;
                    bool conflict = false;
                    for (size_t iv = 0; iv < vol_iv_cnt[vi]; iv++) {
                        if (s_idx < vol_iv_end[vi][iv] && vol_iv_start[vi][iv] < e_idx) {
                            conflict = true;
                            break;
                        }
                    }
                    if (conflict) continue;
                    vol_iv_start[vi][vol_iv_cnt[vi]] = s_idx;
                    vol_iv_end[vi][vol_iv_cnt[vi]] = e_idx;
                    vol_iv_cnt[vi]++;
                    X64Reg r = vol_pool[vi];
                    if (nonlive_cands[i].is_local) fl->local_reg[nonlive_cands[i].id] = (int)r;
                    else fl->temp_reg[nonlive_cands[i].id] = (int)r;
                    nonlive_assigned[i] = true;
                    break;
                }
            }

            size_t callee_used = live_n < pool_limit ? live_n : pool_limit;
            for (size_t i = 0; i < callee_used; i++) {
                X64Reg r = callee_pool[i];
                fl->used_callee[fl->used_callee_count++] = r;
                if (live_cands[i].is_local) fl->local_reg[live_cands[i].id] = (int)r;
                else fl->temp_reg[live_cands[i].id] = (int)r;
            }

            for (size_t i = 0; i < nonlive_n && callee_used < pool_limit; i++) {
                if (nonlive_assigned && nonlive_assigned[i]) continue;
                X64Reg r = callee_pool[callee_used++];
                fl->used_callee[fl->used_callee_count++] = r;
                if (nonlive_cands[i].is_local) fl->local_reg[nonlive_cands[i].id] = (int)r;
                else fl->temp_reg[nonlive_cands[i].id] = (int)r;
            }

            free(nonlive_assigned);
            free(t_def_idx);
            free(t_use_idx);
            free(t_local_bb);

            free(live_cands);
            free(nonlive_cands);
            free(local_live);
            free(temp_live);
        }

        /* XMM register allocation */
        static const uint8_t win64_leaf_xmm_lo[8] = { 2, 3, 4, 5, 6, 7, 8, 9 };
        static const uint8_t win64_leaf_xmm[6]    = { 4, 5, 6, 7, 8, 9 };
        static const uint8_t win64_call_xmm[4]    = { 6, 7, 8, 9 };
        static const uint8_t sysv_leaf_xmm[8]     = { 4, 5, 6, 7, 8, 9, 10, 11 };
        static const uint8_t sysv_leaf_hi[4]      = { 8, 9, 10, 11 };
        const uint8_t *xmm_pool = NULL;
        size_t xmm_limit = 0;
        if (is_win64) {
            if (is_leaf) {
                size_t sse_p = 0;
                for (size_t pi = 0; pi < f->param_count && pi < n_locals && pi < 4; pi++) {
                    if (is_float_type(f->local_types[pi])) sse_p++;
                }
                if (sse_p <= 2) {
                    xmm_pool = win64_leaf_xmm_lo;
                    xmm_limit = 8;
                } else {
                    xmm_pool = win64_leaf_xmm;
                    xmm_limit = 6;
                }
            } else {
                xmm_pool = win64_call_xmm;
                xmm_limit = 4;
            }
        } else if (is_leaf) {
            size_t sse_p = 0;
            for (size_t pi = 0; pi < f->param_count && pi < n_locals; pi++) {
                if (is_float_type(f->local_types[pi])) sse_p++;
            }
            if (sse_p <= 4) {
                xmm_pool = sysv_leaf_xmm;
                xmm_limit = 8;
            } else {
                xmm_pool = sysv_leaf_hi;
                xmm_limit = 4;
            }
        }
        if (xcand_count > 1) {
            qsort(xcands, xcand_count, sizeof(RegCand), cmp_reg_cand_desc);
        }
        if (xmm_pool && xmm_limit > 0 && xcand_count > 0) {
            int *xt_def = n_temps ? (int *)malloc(n_temps * sizeof(int)) : NULL;
            int *xt_use = n_temps ? (int *)malloc(n_temps * sizeof(int)) : NULL;
            bool *xt_bb = n_temps ? (bool *)calloc(n_temps, sizeof(bool)) : NULL;
            if (xt_def && xt_use && xt_bb) {
                for (size_t ti = 0; ti < n_temps; ti++) { xt_def[ti] = -1; xt_use[ti] = -1; }
                for (size_t ii = 0; ii < f->instr_count; ii++) {
                    const IRInstr *in = &f->instrs[ii];
                    if (in->dead || (fa && fa->skip_instr && fa->skip_instr[ii])) continue;
                    const IROperand *edst = (fa && fa->eff_dst) ? &fa->eff_dst[ii] : &in->dst;
                    if (in->op != IR_STORE && edst->kind == OP_TEMP && edst->as.temp_id >= 0 &&
                        (size_t)edst->as.temp_id < n_temps) {
                        int tid = edst->as.temp_id;
                        if (xt_def[tid] == -1) xt_def[tid] = (int)ii;
                        else xt_def[tid] = -2;
                    }
                    const IROperand *esrc1 = (fa && fa->eff_src1) ? &fa->eff_src1[ii] : &in->src1;
                    const IROperand *uops[3] = { esrc1, &in->src2, (in->op == IR_STORE) ? &in->dst : NULL };
                    for (int ui = 0; ui < 3; ui++) {
                        if (uops[ui] && uops[ui]->kind == OP_TEMP && uops[ui]->as.temp_id >= 0 &&
                            (size_t)uops[ui]->as.temp_id < n_temps) {
                            int tid = uops[ui]->as.temp_id;
                            if (xt_use[tid] == -1) xt_use[tid] = (int)ii;
                            else xt_use[tid] = -2;
                        }
                    }
                }
                for (size_t ti = 0; ti < n_temps; ti++) {
                    if (xt_def[ti] >= 0 && xt_use[ti] > xt_def[ti]) {
                        bool same_bb = true;
                        for (int k = xt_def[ti] + 1; k <= xt_use[ti]; k++) {
                            const IRInstr *kin = &f->instrs[k];
                            if (kin->dead) continue;
                            if (kin->op == IR_LABEL || kin->op == IR_JMP ||
                                kin->op == IR_JZ || kin->op == IR_JNZ || kin->op == IR_RET) {
                                same_bb = false;
                                break;
                            }
                        }
                        xt_bb[ti] = same_bb;
                    }
                }
            }
            bool xmm_used[8] = {false};
            bool xmm_exclusive[8] = {false};
            int xmm_iv_start[8][64];
            int xmm_iv_end[8][64];
            size_t xmm_iv_cnt[8] = {0};
            for (size_t i = 0; i < xcand_count; i++) {
                bool is_bb_temp = !xcands[i].is_local && xt_bb && xt_bb[xcands[i].id];
                int s_idx = is_bb_temp ? xt_def[xcands[i].id] : 0;
                int e_idx = is_bb_temp ? xt_use[xcands[i].id] : 0;
                for (size_t xi = 0; xi < xmm_limit; xi++) {
                    if (xmm_exclusive[xi]) continue;
                    if (!is_bb_temp) {
                        if (xmm_iv_cnt[xi] > 0) continue;
                        xmm_exclusive[xi] = true;
                    } else {
                        if (xmm_iv_cnt[xi] >= 64) continue;
                        bool conflict = false;
                        for (size_t iv = 0; iv < xmm_iv_cnt[xi]; iv++) {
                            if (s_idx < xmm_iv_end[xi][iv] && xmm_iv_start[xi][iv] < e_idx) {
                                conflict = true;
                                break;
                            }
                        }
                        if (conflict) continue;
                        xmm_iv_start[xi][xmm_iv_cnt[xi]] = s_idx;
                        xmm_iv_end[xi][xmm_iv_cnt[xi]] = e_idx;
                        xmm_iv_cnt[xi]++;
                    }
                    uint8_t xr = xmm_pool[xi];
                    if (!xmm_used[xi]) {
                        xmm_used[xi] = true;
                        if (is_win64 && xr >= 6) {
                            fl->used_xmm_callee[fl->used_xmm_callee_count++] = xr;
                        }
                    }
                    if (xcands[i].is_local) fl->local_xmm[xcands[i].id] = (int)xr;
                    else fl->temp_xmm[xcands[i].id] = (int)xr;
                    break;
                }
            }
            free(xt_def);
            free(xt_use);
            free(xt_bb);
        }
    }
    free(cands);
    free(xcands);
    free(local_excluded);
    free(local_is_float);
    free(local_score);
    free(temp_score);
    free(temp_is_float);
    free(temp_is_int);
    free(loop_depth);
}

static int mc_get_op_reg(const IROperand *op, const IRFunc *f, const McFrameLayout *fl) {
    if (op->kind == OP_LOCAL && op->as.local_id >= 0 && (size_t)op->as.local_id < f->local_count) {
        return fl->local_reg[op->as.local_id];
    }
    if (op->kind == OP_TEMP && op->as.temp_id >= 0 && f->next_temp_id > 0 && op->as.temp_id < f->next_temp_id) {
        return fl->temp_reg[op->as.temp_id];
    }
    return -1;
}

static int mc_get_op_xmm(const IROperand *op, const IRFunc *f, const McFrameLayout *fl) {
    if (op->kind == OP_LOCAL && op->as.local_id >= 0 && (size_t)op->as.local_id < f->local_count) {
        return fl->local_xmm[op->as.local_id];
    }
    if (op->kind == OP_TEMP && op->as.temp_id >= 0 && f->next_temp_id > 0 && op->as.temp_id < f->next_temp_id) {
        return fl->temp_xmm[op->as.temp_id];
    }
    return -1;
}

typedef struct {
    size_t patch_off;
    int    label_id;
} McLabelPatch;

typedef struct {
    McLabelPatch *items;
    size_t        count;
    size_t        cap;
} McPatchList;

static void patch_list_add(McPatchList *pl, size_t off, int label_id) {
    if (pl->count == pl->cap) {
        size_t ncap = pl->cap ? pl->cap * 2 : 32;
        McLabelPatch *np = (McLabelPatch *)realloc(pl->items, ncap * sizeof(McLabelPatch));
        if (!np) return;
        pl->items = np;
        pl->cap = ncap;
    }
    pl->items[pl->count].patch_off = off;
    pl->items[pl->count].label_id = label_id;
    pl->count++;
}

static void emit_jcc_rel32(McBuf *b, uint8_t cc, McPatchList *patches, int label_id) {
    mc_buf_push_u8(b, 0x0F);
    mc_buf_push_u8(b, (uint8_t)(0x80 | (cc & 0x0F)));
    size_t poff = b->len;
    mc_buf_push_u32(b, 0);
    patch_list_add(patches, poff, label_id);
}

static void mc_emit_load_op(McObject *obj, const IROperand *op, X64Reg reg,
                            const IRFunc *f, const McFrameLayout *fl,
                            const McStrPool *pool) {
    McBuf *b = &obj->text;
    switch (op->kind) {
        case OP_IMM_INT:
            emit_mov_r64_imm64(b, reg, op->as.imm_int);
            break;
        case OP_TEMP: {
            int r = mc_get_op_reg(op, f, fl);
            if (r >= 0) {
                if ((X64Reg)r != reg) emit_mov_rr64(b, reg, (X64Reg)r);
            } else {
                int32_t off = -(int32_t)fl->temp_rbp_off[op->as.temp_id];
                emit_load_mem_disp(b, reg, X64_RBP, off, IR_I64);
            }
            break;
        }
        case OP_LOCAL: {
            int r = mc_get_op_reg(op, f, fl);
            if (r >= 0) {
                if ((X64Reg)r != reg) emit_mov_rr64(b, reg, (X64Reg)r);
            } else {
                int id = op->as.local_id;
                int32_t off = -(int32_t)fl->local_rbp_off[id];
                IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : op->type;
                emit_load_mem_disp(b, reg, X64_RBP, off, lt);
            }
            break;
        }
        case OP_GLOBAL:
            emit_load_rip_global(obj, reg, op->as.global_name, op->type);
            break;
        case OP_IMM_STR: {
            int sid = mc_pool_find_str(pool, op->as.imm_str.data, op->as.imm_str.len);
            if (sid >= 0) {
                emit_lea_rip(obj, reg, pool->items[sid].sym_name);
            } else {
                emit_xor_rr32(b, reg, reg);
            }
            break;
        }
        default:
            emit_xor_rr32(b, reg, reg);
            break;
    }
}

static void mc_emit_load_xmm(McObject *obj, const IROperand *op, uint8_t xmm,
                             const IRFunc *f, const McFrameLayout *fl,
                             McFloatPool *fpool, IRType as_type) {
    McBuf *b = &obj->text;
    bool is_f32 = (as_type == IR_F32);
    switch (op->kind) {
        case OP_IMM_FLOAT: {
            int fid = mc_pool_add_float(fpool, obj, op->as.imm_float, is_f32);
            if (fid >= 0) {
                emit_load_xmm_rip(obj, xmm, fpool->items[fid].sym_name, is_f32);
            } else {
                emit_pxor_rr(b, xmm, xmm);
            }
            break;
        }
        case OP_TEMP: {
            int xr = mc_get_op_xmm(op, f, fl);
            if (xr >= 0) {
                emit_mov_xmm_rr(b, xmm, (uint8_t)xr, is_f32);
                break;
            }
            int r = mc_get_op_reg(op, f, fl);
            if (r >= 0) {
                if (is_f32) emit_movd_xmm_gpr(b, xmm, (X64Reg)r);
                else emit_movq_xmm_gpr(b, xmm, (X64Reg)r);
            } else {
                int32_t off = -(int32_t)fl->temp_rbp_off[op->as.temp_id];
                emit_load_xmm_disp(b, xmm, X64_RBP, off, is_f32);
            }
            break;
        }
        case OP_LOCAL: {
            int id = op->as.local_id;
            IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : as_type;
            int xr = mc_get_op_xmm(op, f, fl);
            if (xr >= 0) {
                emit_mov_xmm_rr(b, xmm, (uint8_t)xr, lt == IR_F32);
                break;
            }
            int r = mc_get_op_reg(op, f, fl);
            if (r >= 0) {
                if (is_f32) emit_movd_xmm_gpr(b, xmm, (X64Reg)r);
                else emit_movq_xmm_gpr(b, xmm, (X64Reg)r);
            } else {
                int32_t off = -(int32_t)fl->local_rbp_off[id];
                emit_load_xmm_disp(b, xmm, X64_RBP, off, lt == IR_F32);
            }
            break;
        }
        case OP_GLOBAL:
            emit_load_xmm_rip(obj, xmm, op->as.global_name, is_f32);
            break;
        default:
            emit_pxor_rr(b, xmm, xmm);
            break;
    }
}

static void mc_emit_store_xmm(McObject *obj, const IROperand *dst, uint8_t xmm,
                              const IRFunc *f, const McFrameLayout *fl, IRType as_type) {
    McBuf *b = &obj->text;
    bool is_f32 = (as_type == IR_F32);
    if (dst->kind == OP_TEMP) {
        int xr = mc_get_op_xmm(dst, f, fl);
        if (xr >= 0) {
            emit_mov_xmm_rr(b, (uint8_t)xr, xmm, is_f32);
            return;
        }
        int r = mc_get_op_reg(dst, f, fl);
        if (r >= 0) {
            if (is_f32) emit_movd_gpr_xmm(b, (X64Reg)r, xmm);
            else emit_movq_gpr_xmm(b, (X64Reg)r, xmm);
        } else {
            int32_t off = -(int32_t)fl->temp_rbp_off[dst->as.temp_id];
            emit_store_xmm_disp(b, X64_RBP, off, xmm, is_f32);
        }
    } else if (dst->kind == OP_LOCAL) {
        int id = dst->as.local_id;
        IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : as_type;
        int xr = mc_get_op_xmm(dst, f, fl);
        if (xr >= 0) {
            emit_mov_xmm_rr(b, (uint8_t)xr, xmm, lt == IR_F32);
            return;
        }
        int r = mc_get_op_reg(dst, f, fl);
        if (r >= 0) {
            if (is_f32) emit_movd_gpr_xmm(b, (X64Reg)r, xmm);
            else emit_movq_gpr_xmm(b, (X64Reg)r, xmm);
        } else {
            int32_t off = -(int32_t)fl->local_rbp_off[id];
            emit_store_xmm_disp(b, X64_RBP, off, xmm, lt == IR_F32);
        }
    } else if (dst->kind == OP_GLOBAL) {
        emit_store_xmm_rip(obj, dst->as.global_name, xmm, is_f32);
    }
}

static uint8_t mc_emit_cmp_instr(McObject *obj, const IRInstr *in,
                                 const IRFunc *f, const McFrameLayout *fl,
                                 const McStrPool *pool, McFloatPool *fpool) {
    McBuf *b = &obj->text;
    if (is_float_type(in->src1.type) || is_float_type(in->src2.type)) {
        IRType ft = (in->src1.type == IR_F64 || in->src2.type == IR_F64) ? IR_F64 : IR_F32;
        bool is_f32 = (ft == IR_F32);
        int s1_xmm = mc_get_op_xmm(&in->src1, f, fl);
        int s2_xmm = mc_get_op_xmm(&in->src2, f, fl);
        if (in->op == IR_CMP_LT || in->op == IR_CMP_LE) {
            uint8_t r1 = (s1_xmm >= 0) ? (uint8_t)s1_xmm : 1;
            uint8_t r2 = (s2_xmm >= 0) ? (uint8_t)s2_xmm : 0;
            if (s1_xmm < 0) mc_emit_load_xmm(obj, &in->src1, 1, f, fl, fpool, ft);
            if (s2_xmm < 0) mc_emit_load_xmm(obj, &in->src2, 0, f, fl, fpool, ft);
            emit_ucomis(b, r2, r1, is_f32);
            return (in->op == IR_CMP_LT) ? 0x07 : 0x03; /* seta / setae */
        } else {
            uint8_t r1 = (s1_xmm >= 0) ? (uint8_t)s1_xmm : 0;
            uint8_t r2 = (s2_xmm >= 0) ? (uint8_t)s2_xmm : 1;
            if (s1_xmm < 0) mc_emit_load_xmm(obj, &in->src1, 0, f, fl, fpool, ft);
            if (s2_xmm < 0) mc_emit_load_xmm(obj, &in->src2, 1, f, fl, fpool, ft);
            emit_ucomis(b, r1, r2, is_f32);
            if (in->op == IR_CMP_GT) return 0x07; /* seta */
            if (in->op == IR_CMP_GE) return 0x03; /* setae */
            if (in->op == IR_CMP_EQ) return 0x04; /* sete */
            return 0x05; /* setne */
        }
    }
    bool unsig = is_unsigned_type(in->src1.type) || is_unsigned_type(in->src2.type);
    if (in->src2.kind == OP_IMM_INT &&
        in->src2.as.imm_int >= INT32_MIN &&
        in->src2.as.imm_int <= INT32_MAX) {
        int s1reg = mc_get_op_reg(&in->src1, f, fl);
        if (s1reg >= 0) {
            emit_alu_r64_imm32(b, 7, (X64Reg)s1reg, (int32_t)in->src2.as.imm_int);
        } else {
            mc_emit_load_op(obj, &in->src1, X64_RAX, f, fl, pool);
            emit_alu_r64_imm32(b, 7, X64_RAX, (int32_t)in->src2.as.imm_int);
        }
    } else {
        int s1reg = mc_get_op_reg(&in->src1, f, fl);
        int s2reg = mc_get_op_reg(&in->src2, f, fl);
        X64Reg lhs = (s1reg >= 0) ? (X64Reg)s1reg : X64_RAX;
        X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
        if (s1reg < 0) mc_emit_load_op(obj, &in->src1, X64_RAX, f, fl, pool);
        if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, fl, pool);
        emit_alu_rr64(b, 0x39, lhs, rhs);
    }
    return cmp_cc_code(in->op, unsig);
}

static void mc_maybe_extend_local_reg(McBuf *b, const IROperand *dst, X64Reg dreg, const IRFunc *f) {
    if (dst->kind == OP_LOCAL && dst->as.local_id >= 0 &&
        (size_t)dst->as.local_id < f->local_count) {
        IRType lt = f->local_types[dst->as.local_id];
        if (ir_type_size(lt) < 8) {
            emit_extend_rr(b, dreg, dreg, lt);
        }
    }
}

static void mc_emit_store_op(McObject *obj, const IROperand *dst, X64Reg reg,
                             const IRFunc *f, const McFrameLayout *fl) {
    McBuf *b = &obj->text;
    if (dst->kind == OP_TEMP) {
        int r = mc_get_op_reg(dst, f, fl);
        if (r >= 0) {
            if ((X64Reg)r != reg) emit_mov_rr64(b, (X64Reg)r, reg);
        } else {
            int32_t off = -(int32_t)fl->temp_rbp_off[dst->as.temp_id];
            emit_store_mem_disp(b, X64_RBP, off, reg, 8);
        }
    } else if (dst->kind == OP_LOCAL) {
        int r = mc_get_op_reg(dst, f, fl);
        if (r >= 0) {
            int id = dst->as.local_id;
            IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : dst->type;
            emit_extend_rr(b, (X64Reg)r, reg, lt);
        } else {
            int id = dst->as.local_id;
            int32_t off = -(int32_t)fl->local_rbp_off[id];
            size_t sz = (id >= 0 && (size_t)id < f->local_count && f->local_sizes[id] > 0)
                        ? f->local_sizes[id]
                        : ir_type_size(dst->type);
            emit_store_mem_disp(b, X64_RBP, off, reg, sz);
        }
    } else if (dst->kind == OP_GLOBAL) {
        emit_store_rip_global(obj, dst->as.global_name, reg, ir_type_size(dst->type));
    }
}

static void mc_emit_call_stack_args(McObject *obj, const IRInstr *in,
                                    const IRFunc *f, const McFrameLayout *fl,
                                    const McStrPool *pool, McFloatPool *fpool,
                                    bool is_win64) {
    McBuf *b = &obj->text;
    if (is_win64) {
        for (size_t k = 4; k < in->arg_count; k++) {
            int32_t stack_off = (int32_t)(32 + (k - 4) * 8);
            if (is_float_type(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT) {
                IRType ft = is_float_type(in->args[k].type) ? in->args[k].type : IR_F64;
                mc_emit_load_xmm(obj, &in->args[k], 0, f, fl, fpool, ft);
                emit_store_xmm_disp(b, X64_RSP, stack_off, 0, ft == IR_F32);
            } else {
                mc_emit_load_op(obj, &in->args[k], X64_RAX, f, fl, pool);
                emit_store_mem_disp(b, X64_RSP, stack_off, X64_RAX, 8);
            }
        }
    } else {
        size_t int_idx = 0, sse_idx = 0, stack_idx = 0;
        for (size_t k = 0; k < in->arg_count; k++) {
            bool is_flt = is_float_type(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT;
            if (is_flt) {
                if (sse_idx < 8) {
                    sse_idx++;
                } else {
                    IRType ft = is_float_type(in->args[k].type) ? in->args[k].type : IR_F64;
                    mc_emit_load_xmm(obj, &in->args[k], 0, f, fl, fpool, ft);
                    emit_store_xmm_disp(b, X64_RSP, (int32_t)(stack_idx * 8), 0, ft == IR_F32);
                    stack_idx++;
                }
            } else {
                if (int_idx < 6) {
                    int_idx++;
                } else {
                    mc_emit_load_op(obj, &in->args[k], X64_RAX, f, fl, pool);
                    emit_store_mem_disp(b, X64_RSP, (int32_t)(stack_idx * 8), X64_RAX, 8);
                    stack_idx++;
                }
            }
        }
    }
}

static size_t mc_emit_call_reg_args(McObject *obj, const IRInstr *in,
                                    const IRFunc *f, const McFrameLayout *fl,
                                    const McStrPool *pool, McFloatPool *fpool,
                                    bool is_win64) {
    static const X64Reg w64_regs[4] = { X64_RCX, X64_RDX, X64_R8, X64_R9 };
    static const X64Reg sv_regs[6] = { X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9 };
    McBuf *b = &obj->text;
    if (is_win64) {
        size_t reg_args = in->arg_count < 4 ? in->arg_count : 4;
        for (size_t k = 0; k < reg_args; k++) {
            if (is_float_type(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT) {
                IRType ft = is_float_type(in->args[k].type) ? in->args[k].type : IR_F64;
                mc_emit_load_xmm(obj, &in->args[k], (uint8_t)k, f, fl, fpool, ft);
                emit_movq_gpr_xmm(b, w64_regs[k], (uint8_t)k);
            } else {
                mc_emit_load_op(obj, &in->args[k], w64_regs[k], f, fl, pool);
            }
        }
        return 0;
    }
    size_t int_idx = 0, sse_idx = 0;
    for (size_t k = 0; k < in->arg_count; k++) {
        bool is_flt = is_float_type(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT;
        if (is_flt) {
            if (sse_idx < 8) {
                IRType ft = is_float_type(in->args[k].type) ? in->args[k].type : IR_F64;
                mc_emit_load_xmm(obj, &in->args[k], (uint8_t)sse_idx, f, fl, fpool, ft);
                sse_idx++;
            }
        } else {
            if (int_idx < 6) {
                mc_emit_load_op(obj, &in->args[k], sv_regs[int_idx], f, fl, pool);
                int_idx++;
            }
        }
    }
    return sse_idx <= 8 ? sse_idx : 8;
}

static bool mc_emit_intrinsic_call(McObject *obj, const IRInstr *in,
                                   const IRFunc *f, const McFrameLayout *fl,
                                   const McStrPool *pool) {
    if (!in->call_name) return false;
    McBuf *b = &obj->text;
    const char *nm = in->call_name;

    if (strcmp(nm, "atomic_load_u32") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        /* mov eax, dword ptr [rcx] */
        mc_buf_push_u8(b, 0x8B);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_store_u32") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* mov dword ptr [rcx], eax */
        mc_buf_push_u8(b, 0x89);
        mc_buf_push_u8(b, 0x01);
        /* mfence */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xF0);
        return true;
    }
    if (strcmp(nm, "atomic_add_u32") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* lock xadd dword ptr [rcx], eax */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_sub_u32") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* neg eax */
        mc_buf_push_u8(b, 0xF7);
        mc_buf_push_u8(b, 0xD8);
        /* lock xadd dword ptr [rcx], eax */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_cas_u32") == 0 && in->arg_count >= 3) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[2], X64_RDX, f, fl, pool);
        /* lock cmpxchg dword ptr [rcx], edx */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xB1);
        mc_buf_push_u8(b, 0x11);
        emit_setcc_al(b, 0x04); /* sete al */
        emit_movzx_eax_al(b);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_load_u64") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        /* mov rax, qword ptr [rcx] */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x8B);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_store_u64") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* mov qword ptr [rcx], rax */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x89);
        mc_buf_push_u8(b, 0x01);
        /* mfence */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xF0);
        return true;
    }
    if (strcmp(nm, "atomic_add_u64") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* lock xadd qword ptr [rcx], rax */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_sub_u64") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        /* neg rax */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0xF7);
        mc_buf_push_u8(b, 0xD8);
        /* lock xadd qword ptr [rcx], rax */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0x01);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "atomic_cas_u64") == 0 && in->arg_count >= 3) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[2], X64_RDX, f, fl, pool);
        /* lock cmpxchg qword ptr [rcx], rdx */
        mc_buf_push_u8(b, 0xF0);
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xB1);
        mc_buf_push_u8(b, 0x11);
        emit_setcc_al(b, 0x04); /* sete al */
        emit_movzx_eax_al(b);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if ((strcmp(nm, "inb") == 0 || strcmp(nm, "inw") == 0 || strcmp(nm, "inl") == 0) &&
        in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RDX, f, fl, pool);
        emit_xor_rr32(b, X64_RAX, X64_RAX);
        if (nm[2] == 'b') {
            mc_buf_push_u8(b, 0xEC); /* in al, dx */
        } else if (nm[2] == 'w') {
            mc_buf_push_u8(b, 0x66);
            mc_buf_push_u8(b, 0xED); /* in ax, dx */
        } else {
            mc_buf_push_u8(b, 0xED); /* in eax, dx */
        }
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if ((strcmp(nm, "outb") == 0 || strcmp(nm, "outw") == 0 || strcmp(nm, "outl") == 0) &&
        in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RDX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        if (nm[3] == 'b') {
            mc_buf_push_u8(b, 0xEE); /* out dx, al */
        } else if (nm[3] == 'w') {
            mc_buf_push_u8(b, 0x66);
            mc_buf_push_u8(b, 0xEF); /* out dx, ax */
        } else {
            mc_buf_push_u8(b, 0xEF); /* out dx, eax */
        }
        return true;
    }
    if (strcmp(nm, "rdtsc") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x31); /* rdtsc */
        /* shl rdx, 32 */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0xE2);
        mc_buf_push_u8(b, 0x20);
        emit_alu_rr64(b, 0x09, X64_RAX, X64_RDX); /* or rax, rdx */
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "read_cr3") == 0) {
        /* mov rax, cr3 */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x20);
        mc_buf_push_u8(b, 0xD8);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "write_cr3") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* mov cr3, rax */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x22);
        mc_buf_push_u8(b, 0xD8);
        return true;
    }
    if (strcmp(nm, "invlpg") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* invlpg [rax] */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0x38);
        return true;
    }
    if (strcmp(nm, "lgdt") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* lgdt [rax] */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0x10);
        return true;
    }
    if (strcmp(nm, "lidt") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* lidt [rax] */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0x18);
        return true;
    }
    if (strcmp(nm, "ltr") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* ltr ax */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x00);
        mc_buf_push_u8(b, 0xD8);
        return true;
    }
    if (strcmp(nm, "irq_save") == 0) {
        /* pushfq; pop rax; cli */
        mc_buf_push_u8(b, 0x9C);
        mc_buf_push_u8(b, 0x58);
        mc_buf_push_u8(b, 0xFA);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "irq_restore") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* test rax, 0x200 */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0xA9);
        mc_buf_push_u32(b, 0x00000200u);
        /* jz +1 */
        mc_buf_push_u8(b, 0x74);
        mc_buf_push_u8(b, 0x01);
        /* sti */
        mc_buf_push_u8(b, 0xFB);
        return true;
    }
    if (strcmp(nm, "rdmsr") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        /* rdmsr */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x32);
        /* shl rdx, 32 */
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0xC1);
        mc_buf_push_u8(b, 0xE2);
        mc_buf_push_u8(b, 0x20);
        emit_alu_rr64(b, 0x09, X64_RAX, X64_RDX); /* or rax, rdx */
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "wrmsr") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        emit_mov_rr64(b, X64_RDX, X64_RAX);
        emit_shift_imm8_64(b, 5, X64_RDX, 32); /* shr rdx, 32 */
        emit_mov_rr32(b, X64_RAX, X64_RAX);
        /* wrmsr */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x30);
        return true;
    }
    if (strcmp(nm, "read_cr0") == 0 || strcmp(nm, "read_cr2") == 0 || strcmp(nm, "read_cr4") == 0) {
        uint8_t modrm = (nm[7] == '0') ? 0xC0 : (nm[7] == '2' ? 0xD0 : 0xE0);
        /* mov rax, crN */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x20);
        mc_buf_push_u8(b, modrm);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if ((strcmp(nm, "write_cr0") == 0 || strcmp(nm, "write_cr4") == 0) && in->arg_count >= 1) {
        uint8_t modrm = (nm[8] == '0') ? 0xC0 : 0xE0;
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        /* mov crN, rax */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x22);
        mc_buf_push_u8(b, modrm);
        return true;
    }
    if (strcmp(nm, "swapgs") == 0) {
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0xF8);
        return true;
    }
    if ((strcmp(nm, "sgdt") == 0 || strcmp(nm, "sidt") == 0) && in->arg_count >= 1) {
        uint8_t modrm = (nm[1] == 'g') ? 0x00 : 0x08; /* /0 sgdt [rax], /1 sidt [rax] */
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, modrm);
        return true;
    }
    if ((strcmp(nm, "fxsave") == 0 || strcmp(nm, "fxrstor") == 0) && in->arg_count >= 1) {
        uint8_t modrm = (nm[2] == 's') ? 0x00 : 0x08; /* /0 fxsave [rax], /1 fxrstor [rax] */
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, modrm);
        return true;
    }
    if (strcmp(nm, "rdfsbase") == 0) {
        mc_buf_push_u8(b, 0xF3);
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xC0); /* rdfsbase rax */
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "wrfsbase") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        mc_buf_push_u8(b, 0xF3);
        mc_buf_push_u8(b, 0x48);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xAE);
        mc_buf_push_u8(b, 0xD0); /* wrfsbase rax */
        return true;
    }
    if ((strcmp(nm, "cpuid_eax") == 0 || strcmp(nm, "cpuid_ebx") == 0 ||
         strcmp(nm, "cpuid_ecx") == 0 || strcmp(nm, "cpuid_edx") == 0) &&
        in->arg_count >= 2) {
        /* rbx callee-saved oldugu icin cpuid oncesi/sonrasi push/pop rbx */
        mc_emit_load_op(obj, &in->args[0], X64_RAX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RCX, f, fl, pool);
        mc_buf_push_u8(b, 0x53); /* push rbx */
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0xA2); /* cpuid */
        if (nm[7] == 'b') {
            emit_mov_rr32(b, X64_RAX, X64_RBX);
        } else if (nm[7] == 'c') {
            emit_mov_rr32(b, X64_RAX, X64_RCX);
        } else if (nm[7] == 'd') {
            emit_mov_rr32(b, X64_RAX, X64_RDX);
        } else {
            emit_mov_rr32(b, X64_RAX, X64_RAX);
        }
        mc_buf_push_u8(b, 0x5B); /* pop rbx */
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "xgetbv") == 0 && in->arg_count >= 1) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0xD0); /* xgetbv */
        /* shl rdx, 32; or rax, rdx */
        emit_shift_imm8_64(b, 4, X64_RDX, 32);
        emit_alu_rr64(b, 0x09, X64_RAX, X64_RDX);
        if (in->dst.kind != OP_NONE) {
            mc_emit_store_op(obj, &in->dst, X64_RAX, f, fl);
        }
        return true;
    }
    if (strcmp(nm, "xsetbv") == 0 && in->arg_count >= 2) {
        mc_emit_load_op(obj, &in->args[0], X64_RCX, f, fl, pool);
        mc_emit_load_op(obj, &in->args[1], X64_RAX, f, fl, pool);
        emit_mov_rr64(b, X64_RDX, X64_RAX);
        emit_shift_imm8_64(b, 5, X64_RDX, 32);
        emit_mov_rr32(b, X64_RAX, X64_RAX);
        mc_buf_push_u8(b, 0x0F);
        mc_buf_push_u8(b, 0x01);
        mc_buf_push_u8(b, 0xD1); /* xsetbv */
        return true;
    }
    return false;
}

static void mc_emit_float_binop(McObject *obj, uint8_t sse_op, bool commutative,
                                const IROperand *dst, const IROperand *src1,
                                const IROperand *src2, const IRFunc *f,
                                const McFrameLayout *fl, McFloatPool *fpool,
                                IRType type) {
    McBuf *b = &obj->text;
    bool is_f32 = (type == IR_F32);
    int d_xmm = mc_get_op_xmm(dst, f, fl);
    int s1_xmm = mc_get_op_xmm(src1, f, fl);
    int s2_xmm = mc_get_op_xmm(src2, f, fl);

    if (d_xmm >= 0) {
        if (s1_xmm == d_xmm) {
            if (s2_xmm >= 0) {
                emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, (uint8_t)s2_xmm, is_f32);
            } else if (src2->kind == OP_IMM_FLOAT) {
                int fid = mc_pool_add_float(fpool, obj, src2->as.imm_float, is_f32);
                if (fid >= 0) {
                    emit_sse_alu_rm_rip(obj, sse_op, (uint8_t)d_xmm, fpool->items[fid].sym_name, is_f32);
                } else {
                    mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
                    emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, 1, is_f32);
                }
            } else {
                mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
                emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, 1, is_f32);
            }
        } else if (s2_xmm == d_xmm && commutative) {
            uint8_t lhs = (s1_xmm >= 0) ? (uint8_t)s1_xmm : 1;
            if (s1_xmm < 0) mc_emit_load_xmm(obj, src1, 1, f, fl, fpool, type);
            emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, lhs, is_f32);
        } else if (s2_xmm != d_xmm) {
            mc_emit_load_xmm(obj, src1, (uint8_t)d_xmm, f, fl, fpool, type);
            if (s2_xmm >= 0) {
                emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, (uint8_t)s2_xmm, is_f32);
            } else if (src2->kind == OP_IMM_FLOAT) {
                int fid = mc_pool_add_float(fpool, obj, src2->as.imm_float, is_f32);
                if (fid >= 0) {
                    emit_sse_alu_rm_rip(obj, sse_op, (uint8_t)d_xmm, fpool->items[fid].sym_name, is_f32);
                } else {
                    mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
                    emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, 1, is_f32);
                }
            } else {
                mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
                emit_sse_alu_rr(b, sse_op, (uint8_t)d_xmm, 1, is_f32);
            }
        } else {
            mc_emit_load_xmm(obj, src1, 0, f, fl, fpool, type);
            emit_sse_alu_rr(b, sse_op, 0, (uint8_t)d_xmm, is_f32);
            emit_mov_xmm_rr(b, (uint8_t)d_xmm, 0, is_f32);
        }
    } else {
        mc_emit_load_xmm(obj, src1, 0, f, fl, fpool, type);
        if (s2_xmm >= 0) {
            emit_sse_alu_rr(b, sse_op, 0, (uint8_t)s2_xmm, is_f32);
        } else if (src2->kind == OP_IMM_FLOAT) {
            int fid = mc_pool_add_float(fpool, obj, src2->as.imm_float, is_f32);
            if (fid >= 0) {
                emit_sse_alu_rm_rip(obj, sse_op, 0, fpool->items[fid].sym_name, is_f32);
            } else {
                mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
                emit_sse_alu_rr(b, sse_op, 0, 1, is_f32);
            }
        } else {
            mc_emit_load_xmm(obj, src2, 1, f, fl, fpool, type);
            emit_sse_alu_rr(b, sse_op, 0, 1, is_f32);
        }
        mc_emit_store_xmm(obj, dst, 0, f, fl, type);
    }
}

static void mc_emit_epilogue(McBuf *b, const McFrameLayout *fl) {
    if (fl->omit_frame_pointer) {
        emit_ret(b);
        return;
    }
    if (fl->rsp_only) {
        if (fl->rsp_sub > 0) {
            emit_alu_r64_imm32(b, 0, X64_RSP, (int32_t)fl->rsp_sub);
        }
        for (size_t i = fl->used_callee_count; i > 0; i--) {
            emit_pop(b, fl->used_callee[i - 1]);
        }
        emit_ret(b);
        return;
    }
    for (size_t xi = fl->used_xmm_callee_count; xi > 0; xi--) {
        int32_t xoff = -(int32_t)(fl->save_area + xi * 16);
        emit_movdqu_load_disp(b, fl->used_xmm_callee[xi - 1], X64_RBP, xoff);
    }
    if (fl->used_callee_count > 0) {
        emit_lea_rbp_disp(b, X64_RSP, -(int32_t)fl->save_area);
        for (size_t i = fl->used_callee_count; i > 0; i--) {
            emit_pop(b, fl->used_callee[i - 1]);
        }
    } else {
        emit_mov_rr64(b, X64_RSP, X64_RBP);
    }
    emit_pop(b, X64_RBP);
    emit_ret(b);
}

/* =========================================================================
 * IR -> Makine Kodu Derleyici
 * ========================================================================= */

static IROperand mc_remap_op(IROperand op, size_t local_base, int temp_base, int label_base) {
    if (op.kind == OP_LOCAL && op.as.local_id >= 0) {
        op.as.local_id += (int)local_base;
    } else if (op.kind == OP_TEMP && op.as.temp_id >= 0) {
        op.as.temp_id += temp_base;
    } else if (op.kind == OP_LABEL && op.as.label_id >= 0) {
        op.as.label_id += label_base;
    }
    return op;
}

static void mc_free_ir_func_clone(IRFunc *f) {
    if (!f) return;
    free(f->name);
    free(f->local_sizes);
    free(f->local_offsets);
    free(f->local_types);
    for (size_t i = 0; i < f->instr_count; i++) {
        free(f->instrs[i].call_name);
        free(f->instrs[i].args);
        free(f->instrs[i].asm_text);
    }
    free(f->instrs);
    memset(f, 0, sizeof(*f));
}

static bool mc_clone_ir_func(const IRFunc *src, IRFunc *dst) {
    memset(dst, 0, sizeof(*dst));
    dst->name = src->name ? mc_strdup(src->name) : NULL;
    dst->return_type = src->return_type;
    dst->param_count = src->param_count;
    dst->local_count = src->local_count;
    dst->local_cap = src->local_count;
    dst->next_temp_id = src->next_temp_id;
    dst->next_label_id = src->next_label_id;
    dst->is_extern = src->is_extern;
    dst->is_inline = src->is_inline;
    dst->is_export = src->is_export;

    if (src->local_count > 0) {
        dst->local_sizes = (size_t *)malloc(src->local_count * sizeof(size_t));
        dst->local_offsets = (size_t *)malloc(src->local_count * sizeof(size_t));
        dst->local_types = (IRType *)malloc(src->local_count * sizeof(IRType));
        if (!dst->local_sizes || !dst->local_offsets || !dst->local_types) {
            mc_free_ir_func_clone(dst);
            return false;
        }
        memcpy(dst->local_sizes, src->local_sizes, src->local_count * sizeof(size_t));
        memcpy(dst->local_offsets, src->local_offsets, src->local_count * sizeof(size_t));
        memcpy(dst->local_types, src->local_types, src->local_count * sizeof(IRType));
    }

    dst->instr_count = src->instr_count;
    dst->instr_cap = src->instr_count;
    if (src->instr_count > 0) {
        dst->instrs = (IRInstr *)calloc(src->instr_count, sizeof(IRInstr));
        if (!dst->instrs) {
            mc_free_ir_func_clone(dst);
            return false;
        }
        for (size_t i = 0; i < src->instr_count; i++) {
            dst->instrs[i] = src->instrs[i];
            dst->instrs[i].call_name = src->instrs[i].call_name ? mc_strdup(src->instrs[i].call_name) : NULL;
            dst->instrs[i].asm_text = src->instrs[i].asm_text ? mc_strdup(src->instrs[i].asm_text) : NULL;
            if (src->instrs[i].arg_count > 0 && src->instrs[i].args) {
                dst->instrs[i].args = (IROperand *)malloc(src->instrs[i].arg_count * sizeof(IROperand));
                if (!dst->instrs[i].args) {
                    mc_free_ir_func_clone(dst);
                    return false;
                }
                memcpy(dst->instrs[i].args, src->instrs[i].args, src->instrs[i].arg_count * sizeof(IROperand));
            } else {
                dst->instrs[i].args = NULL;
            }
        }
    }
    return true;
}

static bool mc_inline_one_self_call(IRFunc *cur, const IRFunc *orig) {
    size_t call_idx = (size_t)-1;
    for (size_t i = 0; i < cur->instr_count; i++) {
        const IRInstr *in = &cur->instrs[i];
        if (!in->dead && in->op == IR_CALL && in->call_name && orig->name &&
            strcmp(in->call_name, orig->name) == 0 && in->arg_count == orig->param_count) {
            call_idx = i;
            break;
        }
    }
    if (call_idx == (size_t)-1) return false;

    size_t local_base = cur->local_count;
    int temp_base = cur->next_temp_id > 0 ? cur->next_temp_id : 0;
    int label_base = cur->next_label_id > 0 ? cur->next_label_id : 0;
    int done_lbl = label_base + (orig->next_label_id > 0 ? orig->next_label_id : 0);

    size_t new_local_count = local_base + orig->local_count;
    if (new_local_count > 0) {
        size_t *nls = (size_t *)realloc(cur->local_sizes, new_local_count * sizeof(size_t));
        size_t *nlo = (size_t *)realloc(cur->local_offsets, new_local_count * sizeof(size_t));
        IRType *nlt = (IRType *)realloc(cur->local_types, new_local_count * sizeof(IRType));
        if (!nls || !nlo || !nlt) {
            if (nls) cur->local_sizes = nls;
            if (nlo) cur->local_offsets = nlo;
            if (nlt) cur->local_types = nlt;
            return false;
        }
        cur->local_sizes = nls;
        cur->local_offsets = nlo;
        cur->local_types = nlt;
        if (orig->local_count > 0) {
            memcpy(cur->local_sizes + local_base, orig->local_sizes, orig->local_count * sizeof(size_t));
            memcpy(cur->local_offsets + local_base, orig->local_offsets, orig->local_count * sizeof(size_t));
            memcpy(cur->local_types + local_base, orig->local_types, orig->local_count * sizeof(IRType));
        }
        cur->local_count = new_local_count;
        cur->local_cap = new_local_count;
    }
    cur->next_temp_id = temp_base + (orig->next_temp_id > 0 ? orig->next_temp_id : 0);
    cur->next_label_id = done_lbl + 1;

    size_t max_new = cur->instr_count + orig->param_count + orig->instr_count * 2 + 2;
    IRInstr *new_ins = (IRInstr *)calloc(max_new, sizeof(IRInstr));
    if (!new_ins) return false;
    size_t ni = 0;

    for (size_t i = 0; i < call_idx; i++) {
        new_ins[ni++] = cur->instrs[i];
    }

    IRInstr *call_in = &cur->instrs[call_idx];
    for (size_t pi = 0; pi < orig->param_count; pi++) {
        IRInstr mv;
        memset(&mv, 0, sizeof(mv));
        mv.op = IR_MOV;
        mv.type = orig->local_types[pi];
        mv.dst.kind = OP_LOCAL;
        mv.dst.type = orig->local_types[pi];
        mv.dst.as.local_id = (int)(local_base + pi);
        mv.src1 = call_in->args[pi];
        new_ins[ni++] = mv;
    }

    for (size_t k = 0; k < orig->instr_count; k++) {
        const IRInstr *oin = &orig->instrs[k];
        if (oin->dead) continue;
        if (oin->op == IR_RET) {
            if (call_in->dst.kind != OP_NONE && oin->src1.kind != OP_NONE) {
                IRInstr mv;
                memset(&mv, 0, sizeof(mv));
                mv.op = IR_MOV;
                mv.type = call_in->type;
                mv.dst = call_in->dst;
                mv.src1 = mc_remap_op(oin->src1, local_base, temp_base, label_base);
                new_ins[ni++] = mv;
            }
            IRInstr jmp;
            memset(&jmp, 0, sizeof(jmp));
            jmp.op = IR_JMP;
            jmp.dst.kind = OP_LABEL;
            jmp.dst.as.label_id = done_lbl;
            new_ins[ni++] = jmp;
        } else {
            IRInstr ci = *oin;
            ci.dst = mc_remap_op(oin->dst, local_base, temp_base, label_base);
            ci.src1 = mc_remap_op(oin->src1, local_base, temp_base, label_base);
            ci.src2 = mc_remap_op(oin->src2, local_base, temp_base, label_base);
            ci.call_name = oin->call_name ? mc_strdup(oin->call_name) : NULL;
            ci.asm_text = oin->asm_text ? mc_strdup(oin->asm_text) : NULL;
            if (oin->arg_count > 0 && oin->args) {
                ci.args = (IROperand *)malloc(oin->arg_count * sizeof(IROperand));
                for (size_t ak = 0; ak < oin->arg_count; ak++) {
                    ci.args[ak] = mc_remap_op(oin->args[ak], local_base, temp_base, label_base);
                }
            } else {
                ci.args = NULL;
            }
            new_ins[ni++] = ci;
        }
    }

    IRInstr dlbl;
    memset(&dlbl, 0, sizeof(dlbl));
    dlbl.op = IR_LABEL;
    dlbl.dst.kind = OP_LABEL;
    dlbl.dst.as.label_id = done_lbl;
    new_ins[ni++] = dlbl;

    free(call_in->call_name);
    free(call_in->args);
    free(call_in->asm_text);

    for (size_t i = call_idx + 1; i < cur->instr_count; i++) {
        new_ins[ni++] = cur->instrs[i];
    }

    free(cur->instrs);
    cur->instrs = new_ins;
    cur->instr_count = ni;
    cur->instr_cap = max_new;
    return true;
}

static bool mc_try_self_inline(const IRFunc *orig, IRFunc *out, int depth) {
    if (!orig || !orig->name || orig->instr_count == 0 || orig->instr_count > 24) return false;
    if (orig->local_count > 16 || orig->param_count > 4) return false;
    size_t live_cnt = 0;
    size_t self_calls = 0;
    for (size_t i = 0; i < orig->instr_count; i++) {
        const IRInstr *in = &orig->instrs[i];
        if (in->dead) continue;
        live_cnt++;
        if (in->op == IR_ASM || in->op == IR_ADDR_OF) return false;
        if (in->op == IR_CALL) {
            if (!in->call_name || strcmp(in->call_name, orig->name) != 0 ||
                in->arg_count != orig->param_count) {
                return false;
            }
            self_calls++;
        }
    }
    if (live_cnt > 20 || self_calls != 1) return false;
    if (!mc_clone_ir_func(orig, out)) return false;
    for (int d = 0; d < depth; d++) {
        if (!mc_inline_one_self_call(out, orig)) {
            mc_free_ir_func_clone(out);
            return false;
        }
    }
    return true;
}

bool mc_compile_ir(const IRModule *mod, const CompilerOptions *opts, McObject *obj) {
    if (!mod || !opts || !obj) return false;
    mc_object_init(obj);

    RocaTarget target = opts->target;
    if (target == TARGET_HOST) {
#ifdef _WIN32
        target = TARGET_WIN_X64;
#else
        target = TARGET_LINUX_X64;
#endif
    }
    bool is_win64 = (target == TARGET_WIN_X64);

    McStrPool pool;
    memset(&pool, 0, sizeof(pool));
    mc_collect_strings(mod, &pool, obj);

    McFloatPool fpool;
    memset(&fpool, 0, sizeof(fpool));

    /* Globalleri yerlestir */
    for (size_t i = 0; i < mod->global_count; i++) {
        const IRGlobal *g = &mod->globals[i];
        size_t al = g->align > 0 ? g->align : 8;
        size_t sz = g->size > 0 ? g->size : 8;

        if (g->is_const) {
            while (obj->rodata.len % al != 0) mc_buf_push_u8(&obj->rodata, 0);
            size_t off = obj->rodata.len;
            if (g->has_init && g->init_int != 0) {
                if (sz == 1) mc_buf_push_u8(&obj->rodata, (uint8_t)g->init_int);
                else if (sz == 2) mc_buf_push_u16(&obj->rodata, (uint16_t)g->init_int);
                else if (sz == 4) mc_buf_push_u32(&obj->rodata, (uint32_t)g->init_int);
                else {
                    mc_buf_push_u64(&obj->rodata, (uint64_t)g->init_int);
                    for (size_t z = 8; z < sz; z++) mc_buf_push_u8(&obj->rodata, 0);
                }
            } else {
                for (size_t z = 0; z < sz; z++) mc_buf_push_u8(&obj->rodata, 0);
            }
            mc_add_symbol(obj, g->name, MC_SEC_RODATA, off, sz, true, false);
        } else if (g->has_init && g->init_int != 0) {
            while (obj->data.len % al != 0) mc_buf_push_u8(&obj->data, 0);
            size_t off = obj->data.len;
            if (sz == 1) mc_buf_push_u8(&obj->data, (uint8_t)g->init_int);
            else if (sz == 2) mc_buf_push_u16(&obj->data, (uint16_t)g->init_int);
            else if (sz == 4) mc_buf_push_u32(&obj->data, (uint32_t)g->init_int);
            else {
                mc_buf_push_u64(&obj->data, (uint64_t)g->init_int);
                for (size_t z = 8; z < sz; z++) mc_buf_push_u8(&obj->data, 0);
            }
            mc_add_symbol(obj, g->name, MC_SEC_DATA, off, sz, true, false);
        } else {
            obj->bss_size = mc_align_up(obj->bss_size, al);
            size_t off = obj->bss_size;
            obj->bss_size += sz;
            mc_add_symbol(obj, g->name, MC_SEC_BSS, off, sz, true, false);
        }
    }

    static const X64Reg win64_regs[4] = {X64_RCX, X64_RDX, X64_R8, X64_R9};
    static const X64Reg sysv_regs[6]  = {X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9};

    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *orig_f = &mod->funcs[fi];
        if (orig_f->is_extern) continue;

        IRFunc inlined_f;
        bool has_inlined = false;
        if (opts->opt_level >= 2) {
            has_inlined = mc_try_self_inline(orig_f, &inlined_f, 6);
        }
        const IRFunc *f = has_inlined ? &inlined_f : orig_f;

        /* Fonksiyonu 16-byte hizala (NOP dolgu) */
        while (obj->text.len % 16 != 0) {
            mc_buf_push_u8(&obj->text, 0x90);
        }
        size_t func_start = obj->text.len;

        McFrameLayout fl;
        memset(&fl, 0, sizeof(fl));
        fl.local_rbp_off = f->local_count ? (size_t *)calloc(f->local_count, sizeof(size_t)) : NULL;
        fl.temp_rbp_off = f->next_temp_id > 0 ? (size_t *)calloc((size_t)f->next_temp_id, sizeof(size_t)) : NULL;
        fl.local_reg = f->local_count ? (int *)malloc(f->local_count * sizeof(int)) : NULL;
        fl.temp_reg = f->next_temp_id > 0 ? (int *)malloc((size_t)f->next_temp_id * sizeof(int)) : NULL;
        fl.local_xmm = f->local_count ? (int *)malloc(f->local_count * sizeof(int)) : NULL;
        fl.temp_xmm = f->next_temp_id > 0 ? (int *)malloc((size_t)f->next_temp_id * sizeof(int)) : NULL;

        McFuncAnalysis fa;
        mc_analyze_func(f, &fa);
        mc_alloc_regs_for_func(f, &fl, &fa, is_win64);
        fl.save_area = fl.used_callee_count * 8;
        fl.xmm_save_area = fl.used_xmm_callee_count * 16;

        size_t locals_size = 0;
        for (size_t li = 0; li < f->local_count; li++) {
            if (fl.local_reg[li] >= 0 || fl.local_xmm[li] >= 0) continue;
            size_t sz = f->local_sizes[li] > 0 ? f->local_sizes[li] : 8;
            size_t al = (sz >= 8) ? 8 : (sz >= 4 ? 4 : (sz >= 2 ? 2 : 1));
            locals_size = mc_align_up(locals_size, al);
            locals_size += sz;
            fl.local_rbp_off[li] = fl.save_area + fl.xmm_save_area + locals_size;
        }
        locals_size = mc_align_up(locals_size, 8);

        size_t temps_size = 0;
        for (int ti = 0; ti < f->next_temp_id; ti++) {
            bool used = !(fa.temp_eliminated && fa.temp_eliminated[ti]) &&
                        fl.temp_reg[ti] < 0 && fl.temp_xmm[ti] < 0 &&
                        ((fa.temp_def_count && fa.temp_def_count[ti] > 0) ||
                         (fa.temp_use_count && fa.temp_use_count[ti] > 0));
            if (used) {
                temps_size += 8;
                fl.temp_rbp_off[ti] = fl.save_area + fl.xmm_save_area + locals_size + temps_size;
            }
        }

        bool has_calls = false;
        bool needs_win64_shadow = false;
        size_t max_call_args = 0;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (!in->dead && ((in->op == IR_CALL && !mc_is_intrinsic_call(in)) ||
                              in->op == IR_CALL_INDIRECT)) {
                has_calls = true;
                if (in->arg_count > max_call_args) {
                    max_call_args = in->arg_count;
                }
                if (is_win64 && !needs_win64_shadow) {
                    if (in->op == IR_CALL_INDIRECT) {
                        needs_win64_shadow = true;
                    } else {
                        const IRFunc *callee = mc_find_internal_func(mod, in->call_name);
                        if (!callee || in->arg_count > 4 || callee->param_count > 4) {
                            needs_win64_shadow = true;
                        }
                    }
                }
            }
        }
        size_t out_arg_space = 0;
        if (has_calls) {
            if (is_win64) {
                if (needs_win64_shadow) {
                    out_arg_space = 32 + (max_call_args > 4 ? (max_call_args - 4) * 8 : 0);
                }
            } else {
                out_arg_space = (max_call_args > 6 ? (max_call_args - 6) * 8 : 0);
            }
        }
        bool has_stack_params = false;
        if (is_win64) {
            has_stack_params = (f->param_count > 4);
        } else {
            size_t int_p = 0, sse_p = 0;
            for (size_t pi = 0; pi < f->param_count && pi < f->local_count; pi++) {
                if (is_float_type(f->local_types[pi])) {
                    if (sse_p >= 8) { has_stack_params = true; break; }
                    sse_p++;
                } else {
                    if (int_p >= 6) { has_stack_params = true; break; }
                    int_p++;
                }
            }
        }
        fl.frame_size = mc_align_up(fl.save_area + fl.xmm_save_area + locals_size + temps_size + out_arg_space, 16);
        fl.omit_frame_pointer = (fl.used_callee_count == 0 &&
                                 fl.used_xmm_callee_count == 0 &&
                                 fl.frame_size == 0 &&
                                 !has_calls &&
                                 !has_stack_params);
        fl.rsp_only = false;
        fl.rsp_sub = 0;
        if (!fl.omit_frame_pointer && locals_size == 0 && temps_size == 0 &&
            fl.used_xmm_callee_count == 0 && !has_stack_params) {
            fl.rsp_only = true;
            size_t pushed = 8 + fl.save_area;
            size_t total = mc_align_up(pushed + out_arg_space, 16);
            fl.rsp_sub = total - pushed;
        }

        int max_lbl = f->next_label_id > 0 ? f->next_label_id : 1;
        int32_t *label_offsets = (int32_t *)malloc((size_t)max_lbl * sizeof(int32_t));
        for (int li = 0; li < max_lbl; li++) label_offsets[li] = -1;
        int32_t *cmp_body_off = f->instr_count ? (int32_t *)malloc(f->instr_count * sizeof(int32_t)) : NULL;
        for (size_t ci = 0; ci < f->instr_count; ci++) cmp_body_off[ci] = -1;
        McPatchList patches = {NULL, 0, 0};

        McBuf *b = &obj->text;

        /* Shrink-Wrapping: erken donus (base case) hizli yolu */
        size_t instr_start = 0;
        bool sw_self_fast = false;
        bool sw_self_has_prefix = false;
        uint8_t sw_cc = 0;
        int32_t sw_cmp_imm = 0;
        IRType sw_cmp_pt = IR_I64;
        int sw_ret_kind = 0;
        int64_t sw_ret_imm = 0;
        if (!fl.omit_frame_pointer && !is_float_type(f->return_type) && f->param_count > 0) {
            int param_in_reg[16];
            for (size_t pi = 0; pi < 16; pi++) param_in_reg[pi] = -1;
            if (is_win64) {
                for (size_t pi = 0; pi < f->param_count && pi < f->local_count && pi < 4; pi++) {
                    if (!is_float_type(f->local_types[pi])) {
                        param_in_reg[pi] = (int)win64_regs[pi];
                    }
                }
            } else {
                size_t int_p = 0;
                for (size_t pi = 0; pi < f->param_count && pi < f->local_count && pi < 16; pi++) {
                    if (!is_float_type(f->local_types[pi])) {
                        if (int_p < 6) param_in_reg[pi] = (int)sysv_regs[int_p];
                        int_p++;
                    }
                }
            }
            size_t scan = 0;
            uint64_t zero_init_mask = 0;
            bool has_prefix = false;
            while (scan < f->instr_count) {
                while (scan < f->instr_count && f->instrs[scan].dead) scan++;
                if (scan >= f->instr_count) break;
                const IRInstr *p_in = &f->instrs[scan];
                if (p_in->op == IR_MOV && p_in->dst.kind == OP_LOCAL &&
                    p_in->dst.as.local_id >= (int)f->param_count &&
                    p_in->dst.as.local_id < 64 &&
                    !is_float_type(f->local_types[p_in->dst.as.local_id]) &&
                    p_in->src1.kind == OP_IMM_INT && p_in->src1.as.imm_int == 0) {
                    zero_init_mask |= (1ULL << (uint64_t)p_in->dst.as.local_id);
                    has_prefix = true;
                    scan++;
                    continue;
                }
                if (p_in->op == IR_LABEL) {
                    has_prefix = true;
                    scan++;
                    continue;
                }
                break;
            }

            while (scan < f->instr_count) {
                while (scan < f->instr_count && f->instrs[scan].dead) scan++;
                if (scan >= f->instr_count) break;
                const IRInstr *c_in = &f->instrs[scan];
                if (c_in->op < IR_CMP_EQ || c_in->op > IR_CMP_GE ||
                    is_float_type(c_in->src1.type) || is_float_type(c_in->src2.type) ||
                    !fa.fuse_partner || fa.fuse_partner[scan] < 0) {
                    break;
                }
                size_t j_idx = (size_t)fa.fuse_partner[scan];
                const IRInstr *j_in = &f->instrs[j_idx];
                if (j_in->op != IR_JZ || j_in->dst.kind != OP_LABEL) break;
                int skip_lbl = j_in->dst.as.label_id;
                if (skip_lbl < 0 || skip_lbl >= max_lbl) break;
                if (c_in->src1.kind != OP_LOCAL || c_in->src1.as.local_id < 0 ||
                    (size_t)c_in->src1.as.local_id >= f->param_count ||
                    (size_t)c_in->src1.as.local_id >= 16 ||
                    param_in_reg[c_in->src1.as.local_id] < 0) {
                    break;
                }
                if (c_in->src2.kind != OP_IMM_INT ||
                    c_in->src2.as.imm_int < INT32_MIN ||
                    c_in->src2.as.imm_int > INT32_MAX) {
                    break;
                }
                size_t k_idx = j_idx + 1;
                while (k_idx < f->instr_count && f->instrs[k_idx].dead) k_idx++;
                if (k_idx >= f->instr_count) break;

                int ret_kind = 0; /* 0=none, 1=imm, 2=param_local */
                int64_t ret_imm = 0;
                int ret_param_id = -1;
                size_t r_idx = k_idx;

                if (f->instrs[k_idx].op == IR_ADD && f->instrs[k_idx].dst.kind == OP_TEMP) {
                    const IRInstr *a_in = &f->instrs[k_idx];
                    size_t k2 = k_idx + 1;
                    while (k2 < f->instr_count && f->instrs[k2].dead) k2++;
                    if (k2 >= f->instr_count || f->instrs[k2].op != IR_RET) break;
                    const IRInstr *r_in = &f->instrs[k2];
                    if (r_in->src1.kind != OP_TEMP || r_in->src1.as.temp_id != a_in->dst.as.temp_id) break;
                    bool s1_zero = (a_in->src1.kind == OP_LOCAL && a_in->src1.as.local_id >= 0 &&
                                    a_in->src1.as.local_id < 64 &&
                                    ((zero_init_mask >> (uint64_t)a_in->src1.as.local_id) & 1ULL));
                    bool s2_zero = (a_in->src2.kind == OP_LOCAL && a_in->src2.as.local_id >= 0 &&
                                    a_in->src2.as.local_id < 64 &&
                                    ((zero_init_mask >> (uint64_t)a_in->src2.as.local_id) & 1ULL));
                    if (s1_zero && a_in->src2.kind == OP_LOCAL && a_in->src2.as.local_id >= 0 &&
                        (size_t)a_in->src2.as.local_id < f->param_count &&
                        (size_t)a_in->src2.as.local_id < 16 &&
                        param_in_reg[a_in->src2.as.local_id] >= 0) {
                        ret_kind = 2;
                        ret_param_id = a_in->src2.as.local_id;
                    } else if (s2_zero && a_in->src1.kind == OP_LOCAL && a_in->src1.as.local_id >= 0 &&
                               (size_t)a_in->src1.as.local_id < f->param_count &&
                               (size_t)a_in->src1.as.local_id < 16 &&
                               param_in_reg[a_in->src1.as.local_id] >= 0) {
                        ret_kind = 2;
                        ret_param_id = a_in->src1.as.local_id;
                    } else if (s1_zero && a_in->src2.kind == OP_IMM_INT) {
                        ret_kind = 1;
                        ret_imm = a_in->src2.as.imm_int;
                    } else if (s2_zero && a_in->src1.kind == OP_IMM_INT) {
                        ret_kind = 1;
                        ret_imm = a_in->src1.as.imm_int;
                    } else {
                        break;
                    }
                    r_idx = k2;
                } else if (f->instrs[k_idx].op == IR_RET) {
                    const IRInstr *r_in = &f->instrs[k_idx];
                    if (r_in->src1.kind == OP_NONE) {
                        ret_kind = 0;
                    } else if (r_in->src1.kind == OP_IMM_INT) {
                        ret_kind = 1;
                        ret_imm = r_in->src1.as.imm_int;
                    } else if (r_in->src1.kind == OP_LOCAL && r_in->src1.as.local_id >= 0 &&
                               (size_t)r_in->src1.as.local_id < f->param_count &&
                               (size_t)r_in->src1.as.local_id < 16 &&
                               param_in_reg[r_in->src1.as.local_id] >= 0) {
                        ret_kind = 2;
                        ret_param_id = r_in->src1.as.local_id;
                    } else if (r_in->src1.kind == OP_LOCAL && r_in->src1.as.local_id >= 0 &&
                               r_in->src1.as.local_id < 64 &&
                               ((zero_init_mask >> (uint64_t)r_in->src1.as.local_id) & 1ULL)) {
                        ret_kind = 1;
                        ret_imm = 0;
                    } else {
                        break;
                    }
                } else {
                    break;
                }

                size_t m_idx = r_idx + 1;
                while (m_idx < f->instr_count && f->instrs[m_idx].dead) m_idx++;
                if (m_idx >= f->instr_count || f->instrs[m_idx].op != IR_LABEL ||
                    f->instrs[m_idx].dst.kind != OP_LABEL ||
                    f->instrs[m_idx].dst.as.label_id != skip_lbl) {
                    break;
                }

                int pid = c_in->src1.as.local_id;
                X64Reg pr = (X64Reg)param_in_reg[pid];
                IRType pt = f->local_types[pid];
                if (ir_type_size(pt) < 8) {
                    emit_extend_rr(b, X64_RAX, pr, pt);
                    emit_alu_r64_imm32(b, 7, X64_RAX, (int32_t)c_in->src2.as.imm_int);
                } else {
                    emit_alu_r64_imm32(b, 7, pr, (int32_t)c_in->src2.as.imm_int);
                }
                bool unsig = is_unsigned_type(c_in->src1.type) || is_unsigned_type(c_in->src2.type);
                uint8_t cc = cmp_cc_code(c_in->op, unsig);
                mc_buf_push_u8(b, (uint8_t)(0x70 | (cc ^ 1)));
                size_t disp_off = b->len;
                mc_buf_push_u8(b, 0);
                if (ret_kind == 1) {
                    emit_mov_r64_imm64(b, X64_RAX, ret_imm);
                } else if (ret_kind == 2) {
                    emit_extend_rr(b, X64_RAX, (X64Reg)param_in_reg[ret_param_id], f->local_types[ret_param_id]);
                }
                emit_ret(b);
                b->data[disp_off] = (uint8_t)(b->len - (disp_off + 1));
                if (!has_prefix) {
                    instr_start = m_idx;
                }
                if (f->param_count == 1 && pid == 0 &&
                    (ret_kind == 1 || (ret_kind == 2 && ret_param_id == 0))) {
                    sw_self_fast = true;
                    sw_self_has_prefix = has_prefix;
                    sw_cc = cc;
                    sw_cmp_imm = (int32_t)c_in->src2.as.imm_int;
                    sw_cmp_pt = pt;
                    sw_ret_kind = ret_kind;
                    sw_ret_imm = ret_imm;
                }
                break;
            }
        }

        /* Prologue */
        size_t slow_entry_off = b->len;
        if (!fl.omit_frame_pointer) {
            if (fl.rsp_only) {
                for (size_t ci = 0; ci < fl.used_callee_count; ci++) {
                    emit_push(b, fl.used_callee[ci]);
                }
                if (fl.rsp_sub > 0) {
                    emit_sub_rsp_imm32(b, (int32_t)fl.rsp_sub);
                }
            } else {
                emit_push(b, X64_RBP);
                emit_mov_rr64(b, X64_RBP, X64_RSP);
                for (size_t ci = 0; ci < fl.used_callee_count; ci++) {
                    emit_push(b, fl.used_callee[ci]);
                }
                if (fl.frame_size > fl.save_area) {
                    emit_sub_rsp_imm32(b, (int32_t)(fl.frame_size - fl.save_area));
                }
                for (size_t xi = 0; xi < fl.used_xmm_callee_count; xi++) {
                    int32_t xoff = -(int32_t)(fl.save_area + (xi + 1) * 16);
                    emit_movdqu_store_disp(b, X64_RBP, xoff, fl.used_xmm_callee[xi]);
                }
            }
        }

        /* Parametreleri register veya stack yuvalarina kaydet */
        if (is_win64) {
            for (size_t pi = 0; pi < f->param_count && pi < f->local_count; pi++) {
                IRType pt = f->local_types[pi];
                size_t sz = f->local_sizes[pi] > 0 ? f->local_sizes[pi] : 8;
                int preg = fl.local_reg[pi];
                int pxmm = fl.local_xmm[pi];
                if (pi < 4) {
                    if (is_float_type(pt)) {
                        bool is_f32 = (pt == IR_F32);
                        if (pxmm >= 0) {
                            emit_mov_xmm_rr(b, (uint8_t)pxmm, (uint8_t)pi, is_f32);
                        } else if (preg >= 0) {
                            if (is_f32) emit_movd_gpr_xmm(b, (X64Reg)preg, (uint8_t)pi);
                            else emit_movq_gpr_xmm(b, (X64Reg)preg, (uint8_t)pi);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_xmm_disp(b, X64_RBP, off, (uint8_t)pi, is_f32);
                        }
                    } else {
                        if (preg >= 0) {
                            emit_extend_rr(b, (X64Reg)preg, win64_regs[pi], pt);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_mem_disp(b, X64_RBP, off, win64_regs[pi], sz);
                        }
                    }
                } else {
                    int32_t caller_off = (int32_t)(48 + (pi - 4) * 8);
                    if (is_float_type(pt) && pxmm >= 0) {
                        emit_load_xmm_disp(b, (uint8_t)pxmm, X64_RBP, caller_off, pt == IR_F32);
                    } else {
                        emit_load_mem_disp(b, X64_RAX, X64_RBP, caller_off, IR_I64);
                        if (preg >= 0) {
                            if (is_float_type(pt)) emit_mov_rr64(b, (X64Reg)preg, X64_RAX);
                            else emit_extend_rr(b, (X64Reg)preg, X64_RAX, pt);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_mem_disp(b, X64_RBP, off, X64_RAX, sz);
                        }
                    }
                }
            }
        } else {
            size_t int_idx = 0;
            size_t sse_idx = 0;
            size_t stack_idx = 0;
            for (size_t pi = 0; pi < f->param_count && pi < f->local_count; pi++) {
                IRType pt = f->local_types[pi];
                size_t sz = f->local_sizes[pi] > 0 ? f->local_sizes[pi] : 8;
                int preg = fl.local_reg[pi];
                int pxmm = fl.local_xmm[pi];
                if (is_float_type(pt)) {
                    bool is_f32 = (pt == IR_F32);
                    if (sse_idx < 8) {
                        if (pxmm >= 0) {
                            emit_mov_xmm_rr(b, (uint8_t)pxmm, (uint8_t)sse_idx, is_f32);
                        } else if (preg >= 0) {
                            if (is_f32) emit_movd_gpr_xmm(b, (X64Reg)preg, (uint8_t)sse_idx);
                            else emit_movq_gpr_xmm(b, (X64Reg)preg, (uint8_t)sse_idx);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_xmm_disp(b, X64_RBP, off, (uint8_t)sse_idx, is_f32);
                        }
                        sse_idx++;
                    } else {
                        int32_t caller_off = (int32_t)(16 + stack_idx * 8);
                        stack_idx++;
                        if (pxmm >= 0) {
                            emit_load_xmm_disp(b, (uint8_t)pxmm, X64_RBP, caller_off, is_f32);
                        } else {
                            emit_load_mem_disp(b, X64_RAX, X64_RBP, caller_off, IR_I64);
                            if (preg >= 0) {
                                emit_mov_rr64(b, (X64Reg)preg, X64_RAX);
                            } else {
                                int32_t off = -(int32_t)fl.local_rbp_off[pi];
                                emit_store_mem_disp(b, X64_RBP, off, X64_RAX, sz);
                            }
                        }
                    }
                } else {
                    if (int_idx < 6) {
                        if (preg >= 0) {
                            emit_extend_rr(b, (X64Reg)preg, sysv_regs[int_idx], pt);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_mem_disp(b, X64_RBP, off, sysv_regs[int_idx], sz);
                        }
                        int_idx++;
                    } else {
                        int32_t caller_off = (int32_t)(16 + stack_idx * 8);
                        stack_idx++;
                        emit_load_mem_disp(b, X64_RAX, X64_RBP, caller_off, IR_I64);
                        if (preg >= 0) {
                            emit_extend_rr(b, (X64Reg)preg, X64_RAX, pt);
                        } else {
                            int32_t off = -(int32_t)fl.local_rbp_off[pi];
                            emit_store_mem_disp(b, X64_RBP, off, X64_RAX, sz);
                        }
                    }
                }
            }
        }

        bool last_was_ret = false;
        bool ok = true;
        for (size_t ii = instr_start; ii < f->instr_count && ok; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead || (fa.skip_instr && fa.skip_instr[ii])) continue;
            if (in->line > 0 && in->op != IR_NOP && in->op != IR_LABEL) {
                mc_add_line(obj, (uint32_t)b->len, (uint32_t)in->line);
            }
            last_was_ret = (in->op == IR_RET);

            IROperand eff_dst = fa.eff_dst ? fa.eff_dst[ii] : in->dst;
            IROperand eff_src1 = fa.eff_src1 ? fa.eff_src1[ii] : in->src1;

            switch (in->op) {
                case IR_NOP:
                    break;

                case IR_LABEL:
                    if (in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
                        if (fa.is_loop_header && fa.is_loop_header[in->dst.as.label_id]) {
                            while (b->len % 16 != 0) mc_buf_push_u8(b, 0x90);
                        }
                        label_offsets[in->dst.as.label_id] = (int32_t)b->len;
                    }
                    break;

                case IR_JMP: {
                    int lid = in->dst.as.label_id;
                    int cidx = (lid >= 0 && lid < max_lbl && fa.label_first_instr)
                               ? fa.label_first_instr[lid] : -1;
                    if (cidx >= 0 && cmp_body_off && cmp_body_off[cidx] >= 0 &&
                        fa.fuse_partner && fa.fuse_partner[cidx] >= 0) {
                        const IRInstr *cin = &f->instrs[cidx];
                        const IRInstr *jnz = &f->instrs[fa.fuse_partner[cidx]];
                        uint8_t cc = mc_emit_cmp_instr(obj, cin, f, &fl, &pool, &fpool);
                        uint8_t cont_cc = (jnz->op == IR_JZ) ? cc : (uint8_t)(cc ^ 1);
                        int32_t target_off = cmp_body_off[cidx];
                        int32_t rel8 = target_off - (int32_t)(b->len + 2);
                        if (rel8 >= -128 && rel8 <= 127) {
                            mc_buf_push_u8(b, (uint8_t)(0x70 | (cont_cc & 0x0F)));
                            mc_buf_push_u8(b, (uint8_t)(int8_t)rel8);
                        } else {
                            mc_buf_push_u8(b, 0x0F);
                            mc_buf_push_u8(b, (uint8_t)(0x80 | (cont_cc & 0x0F)));
                            int32_t rel32 = target_off - (int32_t)(b->len + 4);
                            mc_buf_push_u32(b, (uint32_t)rel32);
                        }
                        size_t nx = ii + 1;
                        while (nx < f->instr_count && f->instrs[nx].dead) nx++;
                        if (!(nx < f->instr_count && f->instrs[nx].op == IR_LABEL &&
                              f->instrs[nx].dst.as.label_id == jnz->dst.as.label_id)) {
                            mc_buf_push_u8(b, 0xE9);
                            size_t poff = b->len;
                            mc_buf_push_u32(b, 0);
                            patch_list_add(&patches, poff, jnz->dst.as.label_id);
                        }
                    } else {
                        mc_buf_push_u8(b, 0xE9);
                        size_t poff = b->len;
                        mc_buf_push_u32(b, 0);
                        patch_list_add(&patches, poff, lid);
                    }
                    break;
                }

                case IR_JZ: {
                    int s1reg = mc_get_op_reg(&in->src1, f, &fl);
                    if (s1reg >= 0) {
                        emit_alu_rr64(b, 0x85, (X64Reg)s1reg, (X64Reg)s1reg);
                    } else {
                        mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                        emit_alu_rr64(b, 0x85, X64_RAX, X64_RAX);
                    }
                    emit_jcc_rel32(b, 0x04, &patches, in->dst.as.label_id);
                    break;
                }

                case IR_JNZ: {
                    int s1reg = mc_get_op_reg(&in->src1, f, &fl);
                    if (s1reg >= 0) {
                        emit_alu_rr64(b, 0x85, (X64Reg)s1reg, (X64Reg)s1reg);
                    } else {
                        mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                        emit_alu_rr64(b, 0x85, X64_RAX, X64_RAX);
                    }
                    emit_jcc_rel32(b, 0x05, &patches, in->dst.as.label_id);
                    break;
                }

                case IR_MOV:
                    if (is_float_type(in->type) || is_float_type(in->src1.type) ||
                        in->src1.kind == OP_IMM_FLOAT) {
                        IRType ft = is_float_type(in->type) ? in->type : in->src1.type;
                        if (eff_dst.kind == OP_LOCAL && eff_dst.as.local_id >= 0 &&
                            (size_t)eff_dst.as.local_id < f->local_count &&
                            is_float_type(f->local_types[eff_dst.as.local_id])) {
                            ft = f->local_types[eff_dst.as.local_id];
                        }
                        int d_xmm = mc_get_op_xmm(&eff_dst, f, &fl);
                        if (d_xmm >= 0) {
                            mc_emit_load_xmm(obj, &in->src1, (uint8_t)d_xmm, f, &fl, &fpool, ft);
                        } else {
                            int s_xmm = mc_get_op_xmm(&in->src1, f, &fl);
                            if (s_xmm >= 0) {
                                mc_emit_store_xmm(obj, &eff_dst, (uint8_t)s_xmm, f, &fl, ft);
                            } else {
                                mc_emit_load_xmm(obj, &in->src1, 0, f, &fl, &fpool, ft);
                                mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, ft);
                            }
                        }
                    } else if (eff_dst.kind == OP_LOCAL && in->src1.kind == OP_LOCAL &&
                        eff_dst.as.local_id >= 0 && (size_t)eff_dst.as.local_id < f->local_count &&
                        f->local_sizes[eff_dst.as.local_id] > 8) {
                        size_t sz = f->local_sizes[eff_dst.as.local_id];
                        size_t dst_off = fl.local_rbp_off[eff_dst.as.local_id];
                        size_t src_off = fl.local_rbp_off[in->src1.as.local_id];
                        size_t copied = 0;
                        while (copied + 8 <= sz) {
                            emit_load_mem_disp(b, X64_RAX, X64_RBP, -(int32_t)(src_off - copied), IR_I64);
                            emit_store_mem_disp(b, X64_RBP, -(int32_t)(dst_off - copied), X64_RAX, 8);
                            copied += 8;
                        }
                        while (copied < sz) {
                            emit_load_mem_disp(b, X64_RAX, X64_RBP, -(int32_t)(src_off - copied), IR_U8);
                            emit_store_mem_disp(b, X64_RBP, -(int32_t)(dst_off - copied), X64_RAX, 1);
                            copied += 1;
                        }
                    } else {
                        int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                        int sreg = mc_get_op_reg(&in->src1, f, &fl);
                        if (dreg >= 0) {
                            if (sreg >= 0) {
                                if (dreg != sreg) {
                                    emit_mov_rr64(b, (X64Reg)dreg, (X64Reg)sreg);
                                }
                            } else {
                                mc_emit_load_op(obj, &in->src1, (X64Reg)dreg, f, &fl, &pool);
                            }
                            mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                        } else if (sreg >= 0) {
                            mc_emit_store_op(obj, &eff_dst, (X64Reg)sreg, f, &fl);
                        } else {
                            mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                            mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                        }
                    }
                    break;

                case IR_ADD:
                case IR_SUB:
                case IR_AND:
                case IR_OR:
                case IR_XOR: {
                    if (is_float_type(in->type) && (in->op == IR_ADD || in->op == IR_SUB)) {
                        uint8_t sse_op = (in->op == IR_ADD) ? 0x58 : 0x5C;
                        mc_emit_float_binop(obj, sse_op, in->op == IR_ADD,
                                            &eff_dst, &eff_src1, &in->src2,
                                            f, &fl, &fpool, in->type);
                        break;
                    }
                    uint8_t alu_op = 0x01;
                    uint8_t imm_sub = 0;
                    if (in->op == IR_SUB) { alu_op = 0x29; imm_sub = 5; }
                    else if (in->op == IR_AND) { alu_op = 0x21; imm_sub = 4; }
                    else if (in->op == IR_OR) { alu_op = 0x09; imm_sub = 1; }
                    else if (in->op == IR_XOR) { alu_op = 0x31; imm_sub = 6; }

                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);

                    if (in->src2.kind == OP_IMM_INT &&
                        in->src2.as.imm_int >= INT32_MIN &&
                        in->src2.as.imm_int <= INT32_MAX) {
                        int32_t imm = (int32_t)in->src2.as.imm_int;
                        if (dreg >= 0) {
                            mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                            if (in->op == IR_ADD && imm == 1) {
                                emit_inc_r64(b, (X64Reg)dreg);
                            } else if (in->op == IR_SUB && imm == 1) {
                                emit_dec_r64(b, (X64Reg)dreg);
                            } else {
                                emit_alu_r64_imm32(b, imm_sub, (X64Reg)dreg, imm);
                            }
                            mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                        } else {
                            mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                            if (in->op == IR_ADD && imm == 1) {
                                emit_inc_r64(b, X64_RAX);
                            } else if (in->op == IR_SUB && imm == 1) {
                                emit_dec_r64(b, X64_RAX);
                            } else {
                                emit_alu_r64_imm32(b, imm_sub, X64_RAX, imm);
                            }
                            mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                        }
                    } else {
                        int s1reg = mc_get_op_reg(&eff_src1, f, &fl);
                        int s2reg = mc_get_op_reg(&in->src2, f, &fl);
                        bool commutative = (in->op != IR_SUB);
                        if (dreg >= 0) {
                            if (s1reg == dreg) {
                                X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                                if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                                emit_alu_rr64(b, alu_op, (X64Reg)dreg, rhs);
                            } else if (s2reg == dreg && commutative) {
                                X64Reg lhs = (s1reg >= 0) ? (X64Reg)s1reg : X64_RCX;
                                if (s1reg < 0) mc_emit_load_op(obj, &eff_src1, X64_RCX, f, &fl, &pool);
                                emit_alu_rr64(b, alu_op, (X64Reg)dreg, lhs);
                            } else if (s2reg != dreg) {
                                mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                                X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                                if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                                emit_alu_rr64(b, alu_op, (X64Reg)dreg, rhs);
                            } else {
                                mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                                emit_alu_rr64(b, alu_op, X64_RAX, (X64Reg)dreg);
                                emit_mov_rr64(b, (X64Reg)dreg, X64_RAX);
                            }
                            mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                        } else {
                            X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                            mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                            if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                            emit_alu_rr64(b, alu_op, X64_RAX, rhs);
                            mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                        }
                    }
                    break;
                }

                case IR_MUL: {
                    if (is_float_type(in->type)) {
                        mc_emit_float_binop(obj, 0x59, true,
                                            &eff_dst, &eff_src1, &in->src2,
                                            f, &fl, &fpool, in->type);
                        break;
                    }
                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                    int s1reg = mc_get_op_reg(&eff_src1, f, &fl);
                    int s2reg = mc_get_op_reg(&in->src2, f, &fl);
                    if (dreg >= 0) {
                        if (s1reg == dreg) {
                            X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                            if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                            emit_imul_rr64(b, (X64Reg)dreg, rhs);
                        } else if (s2reg == dreg) {
                            X64Reg lhs = (s1reg >= 0) ? (X64Reg)s1reg : X64_RCX;
                            if (s1reg < 0) mc_emit_load_op(obj, &eff_src1, X64_RCX, f, &fl, &pool);
                            emit_imul_rr64(b, (X64Reg)dreg, lhs);
                        } else {
                            mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                            X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                            if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                            emit_imul_rr64(b, (X64Reg)dreg, rhs);
                        }
                        mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                    } else {
                        X64Reg rhs = (s2reg >= 0) ? (X64Reg)s2reg : X64_RCX;
                        mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                        if (s2reg < 0) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                        emit_imul_rr64(b, X64_RAX, rhs);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_DIV:
                case IR_MOD: {
                    if (is_float_type(in->type) && in->op == IR_DIV) {
                        mc_emit_float_binop(obj, 0x5E, false,
                                            &eff_dst, &in->src1, &in->src2,
                                            f, &fl, &fpool, in->type);
                        break;
                    }
                    int s2reg = mc_get_op_reg(&in->src2, f, &fl);
                    X64Reg rhs = (s2reg >= 0 && s2reg != X64_RAX && s2reg != X64_RDX)
                                 ? (X64Reg)s2reg : X64_RCX;
                    mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                    if (rhs == X64_RCX) mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                    bool is_32bit = (ir_type_size(in->type) <= 4);
                    bool is_unsig = is_unsigned_type(in->type);
                    if (is_32bit) {
                        if (is_unsig) {
                            emit_xor_rr32(b, X64_RDX, X64_RDX);
                            emit_div_r32(b, rhs, false);
                        } else {
                            emit_cdq(b);
                            emit_div_r32(b, rhs, true);
                        }
                        if (in->op == IR_MOD) {
                            emit_mov_rr32(b, X64_RAX, X64_RDX);
                        }
                        if (!is_unsig && eff_dst.kind != OP_LOCAL) {
                            emit_extend_rr(b, X64_RAX, X64_RAX, in->type);
                        }
                    } else {
                        /* 32-bit unsigned fast-path: (rax | rhs) >> 32 == 0 ise 12-cycle div ecx */
                        emit_mov_rr64(b, X64_RDX, X64_RAX);
                        emit_alu_rr64(b, 0x09, X64_RDX, rhs);
                        emit_shift_imm8_64(b, 5, X64_RDX, 32);
                        mc_buf_push_u8(b, 0x75); /* jnz rel8 -> slow64 */
                        size_t jnz_disp = b->len;
                        mc_buf_push_u8(b, 0);
                        emit_xor_rr32(b, X64_RDX, X64_RDX);
                        emit_div_r32(b, rhs, false);
                        mc_buf_push_u8(b, 0xEB); /* jmp rel8 -> done */
                        size_t jmp_disp = b->len;
                        mc_buf_push_u8(b, 0);
                        b->data[jnz_disp] = (uint8_t)(b->len - (jnz_disp + 1));
                        if (is_unsig) {
                            emit_xor_rr32(b, X64_RDX, X64_RDX);
                            emit_div_r64(b, rhs, false);
                        } else {
                            emit_cqo(b);
                            emit_div_r64(b, rhs, true);
                        }
                        b->data[jmp_disp] = (uint8_t)(b->len - (jmp_disp + 1));
                        if (in->op == IR_MOD) {
                            emit_mov_rr64(b, X64_RAX, X64_RDX);
                        }
                    }
                    mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    break;
                }

                case IR_SHL:
                case IR_SHR: {
                    uint8_t sh_sub = (in->op == IR_SHL) ? 4 : (is_unsigned_type(in->type) ? 5 : 7);
                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                    if (in->src2.kind == OP_IMM_INT &&
                        in->src2.as.imm_int >= 0 && in->src2.as.imm_int < 64) {
                        uint8_t sh = (uint8_t)in->src2.as.imm_int;
                        if (dreg >= 0) {
                            mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                            if (sh > 0) emit_shift_imm8_64(b, sh_sub, (X64Reg)dreg, sh);
                            mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                        } else {
                            mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                            if (sh > 0) emit_shift_imm8_64(b, sh_sub, X64_RAX, sh);
                            mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                        }
                    } else {
                        mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                        mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                        emit_shift_cl64(b, sh_sub, X64_RAX);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_NEG: {
                    if (is_float_type(in->type)) {
                        bool is_f32 = (in->type == IR_F32);
                        int d_xmm = mc_get_op_xmm(&eff_dst, f, &fl);
                        uint8_t target = (d_xmm >= 0) ? (uint8_t)d_xmm : 0;
                        mc_emit_load_xmm(obj, &eff_src1, target, f, &fl, &fpool, in->type);
                        if (is_f32) {
                            emit_mov_r64_imm64(b, X64_RAX, (int64_t)0x80000000ULL);
                            emit_movd_xmm_gpr(b, 1, X64_RAX);
                        } else {
                            emit_mov_r64_imm64(b, X64_RAX, (int64_t)0x8000000000000000ULL);
                            emit_movq_xmm_gpr(b, 1, X64_RAX);
                        }
                        emit_pxor_rr(b, target, 1);
                        if (d_xmm < 0) mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, in->type);
                        break;
                    }
                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                    if (dreg >= 0) {
                        mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                        emit_unary_r64(b, 3, (X64Reg)dreg);
                        mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                    } else {
                        mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                        emit_unary_r64(b, 3, X64_RAX);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_BITNOT: {
                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                    if (dreg >= 0) {
                        mc_emit_load_op(obj, &eff_src1, (X64Reg)dreg, f, &fl, &pool);
                        emit_unary_r64(b, 2, (X64Reg)dreg);
                        mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                    } else {
                        mc_emit_load_op(obj, &eff_src1, X64_RAX, f, &fl, &pool);
                        emit_unary_r64(b, 2, X64_RAX);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_NOT:
                    mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                    emit_alu_rr64(b, 0x85, X64_RAX, X64_RAX);
                    emit_setcc_al(b, 0x04);
                    emit_movzx_eax_al(b);
                    mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    break;

                case IR_CMP_EQ:
                case IR_CMP_NE:
                case IR_CMP_LT:
                case IR_CMP_LE:
                case IR_CMP_GT:
                case IR_CMP_GE: {
                    bool is_flt_cmp = is_float_type(in->src1.type) || is_float_type(in->src2.type);
                    uint8_t cc = mc_emit_cmp_instr(obj, in, f, &fl, &pool, &fpool);
                    if (fa.fuse_partner && fa.fuse_partner[ii] >= 0) {
                        const IRInstr *jnz = &f->instrs[fa.fuse_partner[ii]];
                        uint8_t jcc = (jnz->op == IR_JZ) ? (uint8_t)(cc ^ 1) : cc;
                        emit_jcc_rel32(b, jcc, &patches, jnz->dst.as.label_id);
                        while (b->len % 16 != 0) mc_buf_push_u8(b, 0x90);
                        if (cmp_body_off) cmp_body_off[ii] = (int32_t)b->len;
                    } else if (is_flt_cmp && in->op == IR_CMP_EQ) {
                        emit_setcc_al(b, 0x04); /* sete al */
                        /* setnp cl */
                        mc_buf_push_u8(b, 0x0F);
                        mc_buf_push_u8(b, 0x9B);
                        mc_buf_push_u8(b, 0xC1);
                        /* and al, cl */
                        mc_buf_push_u8(b, 0x20);
                        mc_buf_push_u8(b, 0xC8);
                        emit_movzx_eax_al(b);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    } else if (is_flt_cmp && in->op == IR_CMP_NE) {
                        emit_setcc_al(b, 0x05); /* setne al */
                        /* setp cl */
                        mc_buf_push_u8(b, 0x0F);
                        mc_buf_push_u8(b, 0x9A);
                        mc_buf_push_u8(b, 0xC1);
                        /* or al, cl */
                        mc_buf_push_u8(b, 0x08);
                        mc_buf_push_u8(b, 0xC8);
                        emit_movzx_eax_al(b);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    } else {
                        emit_setcc_al(b, cc);
                        emit_movzx_eax_al(b);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_LOAD: {
                    int dreg = mc_get_op_reg(&eff_dst, f, &fl);
                    int s1reg = mc_get_op_reg(&in->src1, f, &fl);
                    X64Reg base = (s1reg >= 0) ? (X64Reg)s1reg : X64_RCX;
                    if (s1reg < 0) mc_emit_load_op(obj, &in->src1, X64_RCX, f, &fl, &pool);
                    if (is_float_type(in->type)) {
                        int d_xmm = mc_get_op_xmm(&eff_dst, f, &fl);
                        if (d_xmm >= 0) {
                            emit_load_xmm_disp(b, (uint8_t)d_xmm, base, 0, in->type == IR_F32);
                        } else {
                            emit_load_xmm_disp(b, 0, base, 0, in->type == IR_F32);
                            mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, in->type);
                        }
                    } else if (dreg >= 0) {
                        emit_load_mem_disp(b, (X64Reg)dreg, base, 0, in->type);
                        mc_maybe_extend_local_reg(b, &eff_dst, (X64Reg)dreg, f);
                    } else {
                        emit_load_mem_disp(b, X64_RAX, base, 0, in->type);
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_STORE: {
                    int dreg = mc_get_op_reg(&in->dst, f, &fl);
                    X64Reg base = (dreg >= 0) ? (X64Reg)dreg : X64_RCX;
                    if (dreg < 0) mc_emit_load_op(obj, &in->dst, X64_RCX, f, &fl, &pool);
                    if (is_float_type(in->type)) {
                        int s1_xmm = mc_get_op_xmm(&in->src1, f, &fl);
                        if (s1_xmm >= 0) {
                            emit_store_xmm_disp(b, base, 0, (uint8_t)s1_xmm, in->type == IR_F32);
                        } else {
                            mc_emit_load_xmm(obj, &in->src1, 0, f, &fl, &fpool, in->type);
                            emit_store_xmm_disp(b, base, 0, 0, in->type == IR_F32);
                        }
                    } else {
                        int s1reg = mc_get_op_reg(&in->src1, f, &fl);
                        X64Reg val = (s1reg >= 0) ? (X64Reg)s1reg : X64_RAX;
                        if (s1reg < 0) mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                        emit_store_mem_disp(b, base, 0, val, ir_type_size(in->type));
                    }
                    break;
                }

                case IR_ADDR_OF:
                    if (in->src1.kind == OP_LOCAL) {
                        int32_t off = -(int32_t)fl.local_rbp_off[in->src1.as.local_id];
                        emit_lea_rbp_disp(b, X64_RAX, off);
                    } else if (in->src1.kind == OP_GLOBAL) {
                        emit_lea_rip(obj, X64_RAX, in->src1.as.global_name);
                    } else {
                        emit_xor_rr32(b, X64_RAX, X64_RAX);
                    }
                    mc_emit_store_op(obj, &in->dst, X64_RAX, f, &fl);
                    break;

                case IR_GEP:
                    mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                    mc_emit_load_op(obj, &in->src2, X64_RCX, f, &fl, &pool);
                    emit_alu_rr64(b, 0x01, X64_RAX, X64_RCX);
                    mc_emit_store_op(obj, &in->dst, X64_RAX, f, &fl);
                    break;

                case IR_CAST: {
                    IRType st = in->src1.type;
                    IRType dt = in->type;
                    bool src_flt = is_float_type(st) || in->src1.kind == OP_IMM_FLOAT;
                    bool dst_flt = is_float_type(dt);
                    if (src_flt && dst_flt) {
                        int d_xmm = mc_get_op_xmm(&eff_dst, f, &fl);
                        uint8_t target = (d_xmm >= 0) ? (uint8_t)d_xmm : 0;
                        mc_emit_load_xmm(obj, &in->src1, target, f, &fl, &fpool, st);
                        if (st == IR_F64 && dt == IR_F32) {
                            emit_cvtsd2ss(b, target, target);
                        } else if (st == IR_F32 && dt == IR_F64) {
                            emit_cvtss2sd(b, target, target);
                        }
                        if (d_xmm < 0) mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, dt);
                    } else if (!src_flt && dst_flt) {
                        int d_xmm = mc_get_op_xmm(&eff_dst, f, &fl);
                        uint8_t target = (d_xmm >= 0) ? (uint8_t)d_xmm : 0;
                        int sreg = mc_get_op_reg(&in->src1, f, &fl);
                        if (sreg >= 0 && ir_type_size(st) == 8) {
                            emit_cvtsi2s(b, target, (X64Reg)sreg, dt == IR_F32);
                        } else {
                            mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                            if (ir_type_size(st) < 8) {
                                emit_extend_rr(b, X64_RAX, X64_RAX, st);
                            }
                            emit_cvtsi2s(b, target, X64_RAX, dt == IR_F32);
                        }
                        if (d_xmm < 0) mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, dt);
                    } else if (src_flt && !dst_flt) {
                        int s_xmm = mc_get_op_xmm(&in->src1, f, &fl);
                        uint8_t src_r = (s_xmm >= 0) ? (uint8_t)s_xmm : 0;
                        if (s_xmm < 0) mc_emit_load_xmm(obj, &in->src1, 0, f, &fl, &fpool, st);
                        emit_cvtts2si(b, X64_RAX, src_r, st == IR_F32);
                        if (ir_type_size(dt) < 8) {
                            emit_extend_rr(b, X64_RAX, X64_RAX, dt);
                        }
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    } else {
                        mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                        switch (dt) {
                            case IR_I8:
                                mc_buf_push_u8(b, 0x48);
                                mc_buf_push_u8(b, 0x0F);
                                mc_buf_push_u8(b, 0xBE);
                                mc_buf_push_u8(b, 0xC0);
                                break;
                            case IR_U8:
                            case IR_BOOL:
                                emit_movzx_eax_al(b);
                                break;
                            case IR_I16:
                                mc_buf_push_u8(b, 0x48);
                                mc_buf_push_u8(b, 0x0F);
                                mc_buf_push_u8(b, 0xBF);
                                mc_buf_push_u8(b, 0xC0);
                                break;
                            case IR_U16:
                                mc_buf_push_u8(b, 0x0F);
                                mc_buf_push_u8(b, 0xB7);
                                mc_buf_push_u8(b, 0xC0);
                                break;
                            case IR_I32:
                                mc_buf_push_u8(b, 0x48);
                                mc_buf_push_u8(b, 0x63);
                                mc_buf_push_u8(b, 0xC0);
                                break;
                            case IR_U32:
                                emit_mov_rr32(b, X64_RAX, X64_RAX);
                                break;
                            default:
                                break;
                        }
                        mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                    }
                    break;
                }

                case IR_CALL: {
                    if (mc_emit_intrinsic_call(obj, in, f, &fl, &pool)) {
                        break;
                    }
                    mc_emit_call_stack_args(obj, in, f, &fl, &pool, &fpool, is_win64);
                    size_t sse_idx = mc_emit_call_reg_args(obj, in, f, &fl, &pool, &fpool, is_win64);
                    if (!is_win64) {
                        emit_mov_r64_imm64(b, X64_RAX, (int64_t)sse_idx);
                    }
                    bool self_direct_call = false;
                    if (sw_self_fast && in->arg_count == 1 && in->call_name && f->name &&
                        strcmp(in->call_name, f->name) == 0) {
                        X64Reg arg0_r = is_win64 ? win64_regs[0] : sysv_regs[0];
                        if (ir_type_size(sw_cmp_pt) < 8) {
                            emit_extend_rr(b, X64_RAX, arg0_r, sw_cmp_pt);
                            emit_alu_r64_imm32(b, 7, X64_RAX, sw_cmp_imm);
                        } else {
                            emit_alu_r64_imm32(b, 7, arg0_r, sw_cmp_imm);
                        }
                        mc_buf_push_u8(b, (uint8_t)(0x70 | (sw_cc ^ 1)));
                        size_t jcc_off = b->len;
                        mc_buf_push_u8(b, 0);
                        if (sw_ret_kind == 1) {
                            emit_mov_r64_imm64(b, X64_RAX, sw_ret_imm);
                        } else {
                            emit_extend_rr(b, X64_RAX, arg0_r, sw_cmp_pt);
                        }
                        mc_buf_push_u8(b, 0xEB); /* jmp rel8 +5 (over 5-byte call) */
                        mc_buf_push_u8(b, 5);
                        b->data[jcc_off] = (uint8_t)(b->len - (jcc_off + 1));
                        if (sw_self_has_prefix) {
                            self_direct_call = true;
                        }
                    }
                    mc_buf_push_u8(b, 0xE8); /* call rel32 */
                    if (self_direct_call) {
                        int32_t rel = (int32_t)slow_entry_off - (int32_t)(b->len + 4);
                        mc_buf_push_u32(b, (uint32_t)rel);
                    } else {
                        size_t rel_off = b->len;
                        mc_buf_push_u32(b, 0);
                        mc_add_reloc(obj, rel_off, in->call_name, true);
                    }
                    if (in->dst.kind != OP_NONE) {
                        if (is_float_type(in->dst.type) || is_float_type(in->type)) {
                            IRType rt = is_float_type(in->dst.type) ? in->dst.type : in->type;
                            mc_emit_store_xmm(obj, &in->dst, 0, f, &fl, rt);
                        } else {
                            mc_emit_store_op(obj, &in->dst, X64_RAX, f, &fl);
                        }
                    }
                    break;
                }

                case IR_CALL_INDIRECT: {
                    mc_emit_call_stack_args(obj, in, f, &fl, &pool, &fpool, is_win64);
                    mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                    mc_buf_push_u8(b, 0x50); /* push rax */
                    size_t sse_idx = mc_emit_call_reg_args(obj, in, f, &fl, &pool, &fpool, is_win64);
                    mc_buf_push_u8(b, 0x41);
                    mc_buf_push_u8(b, 0x5B); /* pop r11 */
                    if (!is_win64) {
                        emit_mov_r64_imm64(b, X64_RAX, (int64_t)sse_idx);
                    }
                    mc_buf_push_u8(b, 0x41);
                    mc_buf_push_u8(b, 0xFF);
                    mc_buf_push_u8(b, 0xD3); /* call r11 */
                    if (eff_dst.kind != OP_NONE) {
                        if (is_float_type(eff_dst.type) || is_float_type(in->type)) {
                            IRType rt = is_float_type(eff_dst.type) ? eff_dst.type : in->type;
                            mc_emit_store_xmm(obj, &eff_dst, 0, f, &fl, rt);
                        } else {
                            mc_emit_store_op(obj, &eff_dst, X64_RAX, f, &fl);
                        }
                    }
                    break;
                }

                case IR_RET:
                    if (in->src1.kind != OP_NONE) {
                        if (is_float_type(f->return_type)) {
                            mc_emit_load_xmm(obj, &in->src1, 0, f, &fl, &fpool, f->return_type);
                        } else {
                            mc_emit_load_op(obj, &in->src1, X64_RAX, f, &fl, &pool);
                        }
                    }
                    mc_emit_epilogue(b, &fl);
                    break;

                case IR_ASM: {
                    /* Inline asm operand baglama: args[0..3] -> rax, rcx, rdx, r8
                     * ve %0..%3 yer tutuculari */
                    static const X64Reg asm_regs[4] = { X64_RAX, X64_RCX, X64_RDX, X64_R8 };
                    static const char *asm_reg_names[4] = { "rax", "rcx", "rdx", "r8" };
                    size_t ac = in->arg_count < 4 ? in->arg_count : 4;
                    for (size_t k = 0; k < ac; k++) {
                        mc_emit_load_op(obj, &in->args[k], asm_regs[k], f, &fl, &pool);
                    }
                    if (ac > 0 && in->asm_text && strchr(in->asm_text, '%')) {
                        size_t slen = strlen(in->asm_text);
                        char *exp = (char *)malloc(slen * 4 + 16);
                        if (!exp) { ok = false; break; }
                        size_t op = 0;
                        for (size_t i = 0; i < slen; i++) {
                            if (in->asm_text[i] == '%' && i + 1 < slen &&
                                in->asm_text[i + 1] >= '0' && in->asm_text[i + 1] <= '3') {
                                int idx = in->asm_text[++i] - '0';
                                const char *rn = asm_reg_names[idx];
                                size_t rl = strlen(rn);
                                memcpy(exp + op, rn, rl);
                                op += rl;
                            } else {
                                exp[op++] = in->asm_text[i];
                            }
                        }
                        exp[op] = '\0';
                        if (!mc_emit_inline_asm(b, exp)) {
                            ok = false;
                        }
                        free(exp);
                    } else if (!mc_emit_inline_asm(b, in->asm_text)) {
                        ok = false;
                    }
                    break;
                }
            }
        }

        if (ok && !last_was_ret) {
            mc_emit_epilogue(b, &fl);
        }

        /* Label'lari bagla */
        for (size_t pi = 0; pi < patches.count; pi++) {
            int lid = patches.items[pi].label_id;
            size_t poff = patches.items[pi].patch_off;
            if (lid >= 0 && lid < max_lbl && label_offsets[lid] >= 0) {
                int32_t rel = label_offsets[lid] - (int32_t)(poff + 4);
                mc_buf_patch_i32(b, poff, rel);
            } else {
                fprintf(stderr, "Hata: cozulemeyen label L%zu_%d\n", fi, lid);
                ok = false;
            }
        }

        size_t func_size = obj->text.len - func_start;
        mc_add_symbol(obj, f->name, MC_SEC_TEXT, func_start, func_size, true, true);

        free(patches.items);
        free(label_offsets);
        free(cmp_body_off);
        free(fl.local_rbp_off);
        free(fl.temp_rbp_off);
        free(fl.local_reg);
        free(fl.temp_reg);
        free(fl.local_xmm);
        free(fl.temp_xmm);
        mc_free_func_analysis(&fa);
        if (has_inlined) {
            mc_free_ir_func_clone(&inlined_f);
        }

        if (!ok) {
            free(pool.items);
            free(fpool.items);
            mc_object_free(obj);
            return false;
        }
    }

    free(pool.items);
    free(fpool.items);
    return true;
}

/* =========================================================================
 * Sembol Arama Yardimcisi
 * ========================================================================= */

static int find_obj_symbol(const McObject *obj, const char *name) {
    for (size_t i = 0; i < obj->sym_count; i++) {
        if (strcmp(obj->syms[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* =========================================================================
 * Flat Binary (.bin) Yazici
 * ========================================================================= */

bool mc_write_flat_bin(const McObject *obj, const char *path) {
    if (!obj || !path) return false;

    McBuf flat;
    mc_buf_init(&flat);
    mc_buf_push_bytes(&flat, obj->text.data, obj->text.len);

    while (flat.len % 16 != 0) mc_buf_push_u8(&flat, 0);
    size_t rodata_base = flat.len;
    mc_buf_push_bytes(&flat, obj->rodata.data, obj->rodata.len);

    while (flat.len % 16 != 0) mc_buf_push_u8(&flat, 0);
    size_t data_base = flat.len;
    mc_buf_push_bytes(&flat, obj->data.data, obj->data.len);

    while (flat.len % 16 != 0) mc_buf_push_u8(&flat, 0);
    size_t bss_base = flat.len;

    for (size_t i = 0; i < obj->reloc_count; i++) {
        const McReloc *r = &obj->relocs[i];
        int si = find_obj_symbol(obj, r->symbol);
        if (si < 0) {
            fprintf(stderr, "Hata: flat binary icinde tanimsiz sembol: %s\n", r->symbol);
            mc_buf_free(&flat);
            return false;
        }
        const McSymbol *s = &obj->syms[si];
        size_t target_off = s->offset;
        if (s->section == MC_SEC_RODATA) target_off += rodata_base;
        else if (s->section == MC_SEC_DATA) target_off += data_base;
        else if (s->section == MC_SEC_BSS) target_off += bss_base;

        int32_t rel = (int32_t)target_off - (int32_t)(r->offset + 4);
        mc_buf_patch_i32(&flat, r->offset, rel);
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        mc_buf_free(&flat);
        return false;
    }
    bool ok = (flat.len == 0 || fwrite(flat.data, 1, flat.len, f) == flat.len);
    fclose(f);
    mc_buf_free(&flat);
    return ok;
}

/* =========================================================================
 * ELF64 ET_REL (.o) Yazici
 * ========================================================================= */

static uint32_t strtab_add(McBuf *strtab, const char *s) {
    uint32_t off = (uint32_t)strtab->len;
    mc_buf_push_bytes(strtab, s, strlen(s) + 1);
    return off;
}

typedef struct {
    char  *name;
    bool   is_func;
} ExternSymList;

static int collect_externs(const McObject *obj, ExternSymList **out_list, size_t *out_count) {
    ExternSymList *list = NULL;
    size_t count = 0, cap = 0;
    for (size_t i = 0; i < obj->reloc_count; i++) {
        const char *sym = obj->relocs[i].symbol;
        if (find_obj_symbol(obj, sym) >= 0) continue;
        bool found = false;
        for (size_t j = 0; j < count; j++) {
            if (strcmp(list[j].name, sym) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (count == cap) {
                size_t ncap = cap ? cap * 2 : 16;
                ExternSymList *nl = (ExternSymList *)realloc(list, ncap * sizeof(ExternSymList));
                if (!nl) {
                    free(list);
                    return -1;
                }
                list = nl;
                cap = ncap;
            }
            list[count].name = mc_strdup(sym);
            list[count].is_func = obj->relocs[i].is_call;
            count++;
        }
    }
    *out_list = list;
    *out_count = count;
    return 0;
}

static void elf_push_shdr(McBuf *b, uint32_t name, uint32_t type, uint64_t flags,
                          uint64_t addr, uint64_t offset, uint64_t size,
                          uint32_t link, uint32_t info, uint64_t addralign, uint64_t entsize) {
    mc_buf_push_u32(b, name);
    mc_buf_push_u32(b, type);
    mc_buf_push_u64(b, flags);
    mc_buf_push_u64(b, addr);
    mc_buf_push_u64(b, offset);
    mc_buf_push_u64(b, size);
    mc_buf_push_u32(b, link);
    mc_buf_push_u32(b, info);
    mc_buf_push_u64(b, addralign);
    mc_buf_push_u64(b, entsize);
}

static void elf_push_sym(McBuf *b, uint32_t name, uint8_t info, uint8_t other,
                         uint16_t shndx, uint64_t value, uint64_t size) {
    mc_buf_push_u32(b, name);
    mc_buf_push_u8(b, info);
    mc_buf_push_u8(b, other);
    mc_buf_push_u16(b, shndx);
    mc_buf_push_u64(b, value);
    mc_buf_push_u64(b, size);
}

bool mc_write_elf64_obj(const McObject *obj, const char *path) {
    if (!obj || !path) return false;

    ExternSymList *externs = NULL;
    size_t extern_count = 0;
    if (collect_externs(obj, &externs, &extern_count) < 0) return false;

    McBuf shstrtab, strtab, symtab, rela_text, debug_line, rela_debug_line;
    mc_buf_init(&shstrtab);
    mc_buf_init(&strtab);
    mc_buf_init(&symtab);
    mc_buf_init(&rela_text);
    mc_buf_init(&debug_line);
    mc_buf_init(&rela_debug_line);

    mc_buf_push_u8(&shstrtab, 0);
    mc_buf_push_u8(&strtab, 0);

    uint32_t sh_text = strtab_add(&shstrtab, ".text");
    uint32_t sh_rodata = strtab_add(&shstrtab, ".rodata");
    uint32_t sh_data = strtab_add(&shstrtab, ".data");
    uint32_t sh_bss = strtab_add(&shstrtab, ".bss");
    uint32_t sh_rela_text = strtab_add(&shstrtab, ".rela.text");
    uint32_t sh_symtab = strtab_add(&shstrtab, ".symtab");
    uint32_t sh_strtab = strtab_add(&shstrtab, ".strtab");
    uint32_t sh_shstrtab = strtab_add(&shstrtab, ".shstrtab");
    bool has_debug = (obj->line_count > 0 && obj->text.len > 0);
    uint32_t sh_debug_line = has_debug ? strtab_add(&shstrtab, ".debug_line") : 0;
    uint32_t sh_rela_debug_line = has_debug ? strtab_add(&shstrtab, ".rela.debug_line") : 0;

    /* Section indices:
     * 0: NULL
     * 1: .text
     * 2: .rodata
     * 3: .data
     * 4: .bss
     * 5: .rela.text
     * 6: .symtab
     * 7: .strtab
     * 8: .shstrtab
     * (opsiyonel) 9: .debug_line, 10: .rela.debug_line
     */

    /* Sembol tablosu: once NULL (0), .text section sembolu (1), sonra LOCAL semboller, sonra GLOBAL semboller */
    elf_push_sym(&symtab, 0, 0, 0, 0, 0, 0);
    uint32_t text_sec_sym = 1;
    elf_push_sym(&symtab, 0, 3 /*STB_LOCAL|STT_SECTION*/, 0, 1 /*.text*/, 0, 0);
    uint32_t elf_sym_idx = 2;

    uint32_t *local_sym_map = obj->sym_count ? (uint32_t *)calloc(obj->sym_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < obj->sym_count; i++) {
        const McSymbol *s = &obj->syms[i];
        if (s->is_global) continue;
        uint32_t nm = strtab_add(&strtab, s->name);
        uint16_t shndx = (uint16_t)s->section;
        uint8_t st_type = s->is_func ? 2 : 1; /* STT_FUNC=2, STT_OBJECT=1 */
        elf_push_sym(&symtab, nm, (uint8_t)((0 << 4) | st_type), 0, shndx, s->offset, s->size);
        local_sym_map[i] = elf_sym_idx++;
    }

    uint32_t first_global = elf_sym_idx;

    for (size_t i = 0; i < obj->sym_count; i++) {
        const McSymbol *s = &obj->syms[i];
        if (!s->is_global) continue;
        uint32_t nm = strtab_add(&strtab, s->name);
        uint16_t shndx = (uint16_t)s->section;
        uint8_t st_type = s->is_func ? 2 : 1;
        elf_push_sym(&symtab, nm, (uint8_t)((1 << 4) | st_type), 0, shndx, s->offset, s->size);
        local_sym_map[i] = elf_sym_idx++;
    }

    uint32_t *ext_sym_map = extern_count ? (uint32_t *)calloc(extern_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < extern_count; i++) {
        uint32_t nm = strtab_add(&strtab, externs[i].name);
        elf_push_sym(&symtab, nm, (uint8_t)((1 << 4) | 0), 0, 0, 0, 0);
        ext_sym_map[i] = elf_sym_idx++;
    }

    /* .rela.text */
    for (size_t i = 0; i < obj->reloc_count; i++) {
        const McReloc *r = &obj->relocs[i];
        uint32_t sidx = 0;
        int li = find_obj_symbol(obj, r->symbol);
        if (li >= 0) {
            sidx = local_sym_map[li];
        } else {
            for (size_t j = 0; j < extern_count; j++) {
                if (strcmp(externs[j].name, r->symbol) == 0) {
                    sidx = ext_sym_map[j];
                    break;
                }
            }
        }
        uint32_t rtype = r->is_call ? 4u : 2u; /* R_X86_64_PLT32=4, R_X86_64_PC32=2 */
        uint64_t r_info = ((uint64_t)sidx << 32) | (uint64_t)rtype;
        mc_buf_push_u64(&rela_text, r->offset);
        mc_buf_push_u64(&rela_text, r_info);
        mc_buf_push_u64(&rela_text, (uint64_t)(int64_t)-4);
    }

    /* DWARF v2 .debug_line bolumu */
    uint64_t set_addr_reloc_off = 0;
    if (has_debug) {
        const char *fname = (obj->source_name && obj->source_name[0]) ? obj->source_name : "input.rca";
        McBuf hdr;
        mc_buf_init(&hdr);
        mc_buf_push_u8(&hdr, 1);  /* minimum_instruction_length */
        mc_buf_push_u8(&hdr, 1);  /* default_is_stmt */
        mc_buf_push_u8(&hdr, (uint8_t)(int8_t)-5); /* line_base */
        mc_buf_push_u8(&hdr, 14); /* line_range */
        mc_buf_push_u8(&hdr, 13); /* opcode_base */
        static const uint8_t std_lens[12] = { 0,1,1,1,1,0,0,0,1,0,0,1 };
        mc_buf_push_bytes(&hdr, std_lens, 12);
        mc_buf_push_u8(&hdr, 0);  /* include_directories (bos) */
        mc_buf_push_bytes(&hdr, fname, strlen(fname) + 1);
        mc_buf_push_u8(&hdr, 0);  /* dir idx */
        mc_buf_push_u8(&hdr, 0);  /* mtime */
        mc_buf_push_u8(&hdr, 0);  /* size */
        mc_buf_push_u8(&hdr, 0);  /* end of file_names */

        McBuf prog;
        mc_buf_init(&prog);
        /* DW_LNE_set_address (64-bit) */
        mc_buf_push_u8(&prog, 0);
        mc_buf_push_u8(&prog, 9);
        mc_buf_push_u8(&prog, 2);
        set_addr_reloc_off = 10 + hdr.len + prog.len;
        mc_buf_push_u64(&prog, 0);

        uint32_t cur_pc = 0;
        int64_t cur_line = 1;
        for (size_t li = 0; li < obj->line_count; li++) {
            uint32_t npc = obj->lines[li].offset;
            int64_t nline = (int64_t)obj->lines[li].line;
            if (npc > cur_pc) {
                mc_buf_push_u8(&prog, 2); /* DW_LNS_advance_pc */
                dwarf_push_uleb128(&prog, (uint64_t)(npc - cur_pc));
                cur_pc = npc;
            }
            if (nline != cur_line) {
                mc_buf_push_u8(&prog, 3); /* DW_LNS_advance_line */
                dwarf_push_sleb128(&prog, nline - cur_line);
                cur_line = nline;
            }
            mc_buf_push_u8(&prog, 1); /* DW_LNS_copy */
        }
        if (obj->text.len > cur_pc) {
            mc_buf_push_u8(&prog, 2); /* DW_LNS_advance_pc */
            dwarf_push_uleb128(&prog, (uint64_t)(obj->text.len - cur_pc));
        }
        /* DW_LNE_end_sequence */
        mc_buf_push_u8(&prog, 0);
        mc_buf_push_u8(&prog, 1);
        mc_buf_push_u8(&prog, 1);

        uint32_t unit_len = (uint32_t)(2 + 4 + hdr.len + prog.len);
        mc_buf_push_u32(&debug_line, unit_len);
        mc_buf_push_u16(&debug_line, 2); /* DWARF v2 */
        mc_buf_push_u32(&debug_line, (uint32_t)hdr.len);
        mc_buf_push_bytes(&debug_line, hdr.data, hdr.len);
        mc_buf_push_bytes(&debug_line, prog.data, prog.len);
        mc_buf_free(&hdr);
        mc_buf_free(&prog);

        /* .rela.debug_line: R_X86_64_64 (1) -> .text section symbol */
        mc_buf_push_u64(&rela_debug_line, set_addr_reloc_off);
        mc_buf_push_u64(&rela_debug_line, ((uint64_t)text_sec_sym << 32) | 1u);
        mc_buf_push_u64(&rela_debug_line, 0);
    }

    /* Dosya yerlesimini hesapla (ELF header = 64 byte) */
    uint64_t off_text = 64;
    uint64_t off_rodata = mc_align_up(off_text + obj->text.len, 8);
    uint64_t off_data = mc_align_up(off_rodata + obj->rodata.len, 8);
    uint64_t off_bss = mc_align_up(off_data + obj->data.len, 8);
    uint64_t off_rela = off_bss; /* .bss SHT_NOBITS */
    uint64_t off_symtab = mc_align_up(off_rela + rela_text.len, 8);
    uint64_t off_strtab = off_symtab + symtab.len;
    uint64_t off_shstrtab = off_strtab + strtab.len;
    uint64_t off_debug_line = off_shstrtab + shstrtab.len;
    uint64_t off_rela_debug_line = mc_align_up(off_debug_line + debug_line.len, 8);
    uint64_t off_shdrs = mc_align_up(off_rela_debug_line + rela_debug_line.len, 8);

    McBuf file_buf;
    mc_buf_init(&file_buf);

    /* ELF64 Header */
    uint8_t ident[16] = {
        0x7F, 'E', 'L', 'F',
        2, /* ELFCLASS64 */
        1, /* ELFDATA2LSB */
        1, /* EV_CURRENT */
        0, /* ELFOSABI_NONE */
        0, 0, 0, 0, 0, 0, 0, 0
    };
    mc_buf_push_bytes(&file_buf, ident, 16);
    mc_buf_push_u16(&file_buf, 1);  /* ET_REL */
    mc_buf_push_u16(&file_buf, 62); /* EM_X86_64 */
    mc_buf_push_u32(&file_buf, 1);  /* EV_CURRENT */
    mc_buf_push_u64(&file_buf, 0);  /* e_entry */
    mc_buf_push_u64(&file_buf, 0);  /* e_phoff */
    mc_buf_push_u64(&file_buf, off_shdrs); /* e_shoff */
    mc_buf_push_u32(&file_buf, 0);  /* e_flags */
    mc_buf_push_u16(&file_buf, 64); /* e_ehsize */
    mc_buf_push_u16(&file_buf, 0);  /* e_phentsize */
    mc_buf_push_u16(&file_buf, 0);  /* e_phnum */
    mc_buf_push_u16(&file_buf, 64); /* e_shentsize */
    mc_buf_push_u16(&file_buf, has_debug ? 11 : 9);  /* e_shnum */
    mc_buf_push_u16(&file_buf, 8);  /* e_shstrndx */

    /* Section Data */
    mc_buf_push_bytes(&file_buf, obj->text.data, obj->text.len);
    while (file_buf.len < off_rodata) mc_buf_push_u8(&file_buf, 0);
    mc_buf_push_bytes(&file_buf, obj->rodata.data, obj->rodata.len);
    while (file_buf.len < off_data) mc_buf_push_u8(&file_buf, 0);
    mc_buf_push_bytes(&file_buf, obj->data.data, obj->data.len);
    while (file_buf.len < off_rela) mc_buf_push_u8(&file_buf, 0);
    mc_buf_push_bytes(&file_buf, rela_text.data, rela_text.len);
    while (file_buf.len < off_symtab) mc_buf_push_u8(&file_buf, 0);
    mc_buf_push_bytes(&file_buf, symtab.data, symtab.len);
    mc_buf_push_bytes(&file_buf, strtab.data, strtab.len);
    mc_buf_push_bytes(&file_buf, shstrtab.data, shstrtab.len);
    if (has_debug) {
        mc_buf_push_bytes(&file_buf, debug_line.data, debug_line.len);
        while (file_buf.len < off_rela_debug_line) mc_buf_push_u8(&file_buf, 0);
        mc_buf_push_bytes(&file_buf, rela_debug_line.data, rela_debug_line.len);
    }
    while (file_buf.len < off_shdrs) mc_buf_push_u8(&file_buf, 0);

    /* Section Headers */
    /* 0: SHT_NULL */
    elf_push_shdr(&file_buf, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    /* 1: .text */
    elf_push_shdr(&file_buf, sh_text, 1 /*SHT_PROGBITS*/, 6 /*ALLOC|EXEC*/, 0, off_text, obj->text.len, 0, 0, 16, 0);
    /* 2: .rodata */
    elf_push_shdr(&file_buf, sh_rodata, 1 /*SHT_PROGBITS*/, 2 /*ALLOC*/, 0, off_rodata, obj->rodata.len, 0, 0, 8, 0);
    /* 3: .data */
    elf_push_shdr(&file_buf, sh_data, 1 /*SHT_PROGBITS*/, 3 /*ALLOC|WRITE*/, 0, off_data, obj->data.len, 0, 0, 8, 0);
    /* 4: .bss */
    elf_push_shdr(&file_buf, sh_bss, 8 /*SHT_NOBITS*/, 3 /*ALLOC|WRITE*/, 0, off_bss, obj->bss_size, 0, 0, 8, 0);
    /* 5: .rela.text */
    elf_push_shdr(&file_buf, sh_rela_text, 4 /*SHT_RELA*/, 0x40 /*INFO_LINK*/, 0, off_rela, rela_text.len, 6 /*.symtab*/, 1 /*.text*/, 8, 24);
    /* 6: .symtab */
    elf_push_shdr(&file_buf, sh_symtab, 2 /*SHT_SYMTAB*/, 0, 0, off_symtab, symtab.len, 7 /*.strtab*/, first_global, 8, 24);
    /* 7: .strtab */
    elf_push_shdr(&file_buf, sh_strtab, 3 /*SHT_STRTAB*/, 0, 0, off_strtab, strtab.len, 0, 0, 1, 0);
    /* 8: .shstrtab */
    elf_push_shdr(&file_buf, sh_shstrtab, 3 /*SHT_STRTAB*/, 0, 0, off_shstrtab, shstrtab.len, 0, 0, 1, 0);
    if (has_debug) {
        /* 9: .debug_line */
        elf_push_shdr(&file_buf, sh_debug_line, 1 /*SHT_PROGBITS*/, 0, 0, off_debug_line, debug_line.len, 0, 0, 1, 0);
        /* 10: .rela.debug_line */
        elf_push_shdr(&file_buf, sh_rela_debug_line, 4 /*SHT_RELA*/, 0x40 /*INFO_LINK*/, 0, off_rela_debug_line, rela_debug_line.len, 6 /*.symtab*/, 9 /*.debug_line*/, 8, 24);
    }

    mc_buf_free(&debug_line);
    mc_buf_free(&rela_debug_line);

    FILE *f = fopen(path, "wb");
    bool ok = false;
    if (f) {
        ok = (fwrite(file_buf.data, 1, file_buf.len, f) == file_buf.len);
        fclose(f);
    }

    mc_buf_free(&file_buf);
    mc_buf_free(&shstrtab);
    mc_buf_free(&strtab);
    mc_buf_free(&symtab);
    mc_buf_free(&rela_text);
    free(local_sym_map);
    free(ext_sym_map);
    for (size_t i = 0; i < extern_count; i++) free(externs[i].name);
    free(externs);
    return ok;
}

/* =========================================================================
 * Windows PE/COFF x86_64 (.obj) Yazici
 * ========================================================================= */

static void coff_push_sym(McBuf *symtab, McBuf *strtab, const char *name,
                          uint32_t value, int16_t sec_num, uint16_t type, uint8_t sclass) {
    size_t len = strlen(name);
    if (len <= 8) {
        uint8_t short_name[8];
        memset(short_name, 0, 8);
        memcpy(short_name, name, len);
        mc_buf_push_bytes(symtab, short_name, 8);
    } else {
        uint32_t str_off = (uint32_t)strtab->len;
        mc_buf_push_bytes(strtab, name, len + 1);
        mc_buf_push_u32(symtab, 0);
        mc_buf_push_u32(symtab, str_off);
    }
    mc_buf_push_u32(symtab, value);
    mc_buf_push_u16(symtab, (uint16_t)sec_num);
    mc_buf_push_u16(symtab, type);
    mc_buf_push_u8(symtab, sclass);
    mc_buf_push_u8(symtab, 0); /* NumberOfAuxSymbols */
}

static void coff_push_shdr(McBuf *b, const char *name8, uint32_t raw_size,
                           uint32_t raw_ptr, uint32_t reloc_ptr, uint16_t nreloc,
                           uint32_t chars) {
    uint8_t nm[8];
    memset(nm, 0, 8);
    size_t n = strlen(name8);
    if (n > 8) n = 8;
    memcpy(nm, name8, n);
    mc_buf_push_bytes(b, nm, 8);
    mc_buf_push_u32(b, 0); /* VirtualSize */
    mc_buf_push_u32(b, 0); /* VirtualAddress */
    mc_buf_push_u32(b, raw_size);
    mc_buf_push_u32(b, raw_ptr);
    mc_buf_push_u32(b, reloc_ptr);
    mc_buf_push_u32(b, 0); /* PointerToLinenumbers */
    mc_buf_push_u16(b, nreloc);
    mc_buf_push_u16(b, 0); /* NumberOfLinenumbers */
    mc_buf_push_u32(b, chars);
}

bool mc_write_coff_obj(const McObject *obj, const char *path) {
    if (!obj || !path) return false;

    ExternSymList *externs = NULL;
    size_t extern_count = 0;
    if (collect_externs(obj, &externs, &extern_count) < 0) return false;

    McBuf symtab, strtab, relocs;
    mc_buf_init(&symtab);
    mc_buf_init(&strtab);
    mc_buf_init(&relocs);

    /* COFF string table ilk 4 bayti toplam boyuttur (sonradan patch edilir) */
    mc_buf_push_u32(&strtab, 4);

    /* Sections (1-based):
     * 1: .text
     * 2: .rdata
     * 3: .data
     * 4: .bss
     */
    uint32_t coff_sym_idx = 0;
    uint32_t *sym_map = obj->sym_count ? (uint32_t *)calloc(obj->sym_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < obj->sym_count; i++) {
        const McSymbol *s = &obj->syms[i];
        uint16_t type = s->is_func ? 0x0020 : 0x0000;
        uint8_t sclass = s->is_global ? 2 /*EXTERNAL*/ : 3 /*STATIC*/;
        coff_push_sym(&symtab, &strtab, s->name, (uint32_t)s->offset, (int16_t)s->section, type, sclass);
        sym_map[i] = coff_sym_idx++;
    }

    uint32_t *ext_map = extern_count ? (uint32_t *)calloc(extern_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < extern_count; i++) {
        coff_push_sym(&symtab, &strtab, externs[i].name, 0, 0, externs[i].is_func ? 0x0020 : 0x0000, 2);
        ext_map[i] = coff_sym_idx++;
    }

    /* String table boyutunu guncelle */
    mc_buf_patch_i32(&strtab, 0, (int32_t)strtab.len);

    /* .text relocations (IMAGE_RELOCATION: 10 byte each) */
    for (size_t i = 0; i < obj->reloc_count; i++) {
        const McReloc *r = &obj->relocs[i];
        uint32_t sidx = 0;
        int li = find_obj_symbol(obj, r->symbol);
        if (li >= 0) {
            sidx = sym_map[li];
        } else {
            for (size_t j = 0; j < extern_count; j++) {
                if (strcmp(externs[j].name, r->symbol) == 0) {
                    sidx = ext_map[j];
                    break;
                }
            }
        }
        mc_buf_push_u32(&relocs, (uint32_t)r->offset);
        mc_buf_push_u32(&relocs, sidx);
        mc_buf_push_u16(&relocs, 0x0004); /* IMAGE_REL_AMD64_REL32 */
    }

    uint16_t num_secs = 4;
    uint32_t hdr_size = 20 + num_secs * 40;
    uint32_t ptr_text = obj->text.len > 0 ? hdr_size : 0;
    uint32_t cur_off = hdr_size + (uint32_t)obj->text.len;
    cur_off = (uint32_t)mc_align_up(cur_off, 4);

    uint32_t ptr_relocs = relocs.len > 0 ? cur_off : 0;
    cur_off += (uint32_t)relocs.len;
    cur_off = (uint32_t)mc_align_up(cur_off, 8);

    uint32_t ptr_rdata = obj->rodata.len > 0 ? cur_off : 0;
    cur_off += (uint32_t)obj->rodata.len;
    cur_off = (uint32_t)mc_align_up(cur_off, 8);

    uint32_t ptr_data = obj->data.len > 0 ? cur_off : 0;
    cur_off += (uint32_t)obj->data.len;
    cur_off = (uint32_t)mc_align_up(cur_off, 4);

    uint32_t ptr_symtab = cur_off;

    McBuf file_buf;
    mc_buf_init(&file_buf);

    /* IMAGE_FILE_HEADER (20 bytes) */
    mc_buf_push_u16(&file_buf, 0x8664); /* AMD64 */
    mc_buf_push_u16(&file_buf, num_secs);
    mc_buf_push_u32(&file_buf, 0); /* TimeDateStamp */
    mc_buf_push_u32(&file_buf, ptr_symtab);
    mc_buf_push_u32(&file_buf, coff_sym_idx);
    mc_buf_push_u16(&file_buf, 0); /* SizeOfOptionalHeader */
    mc_buf_push_u16(&file_buf, 0); /* Characteristics */

    /* Section Headers */
    coff_push_shdr(&file_buf, ".text", (uint32_t)obj->text.len, ptr_text, ptr_relocs,
                   (uint16_t)obj->reloc_count, 0x60500020u);
    coff_push_shdr(&file_buf, ".rdata", (uint32_t)obj->rodata.len, ptr_rdata, 0, 0, 0x40400040u);
    coff_push_shdr(&file_buf, ".data", (uint32_t)obj->data.len, ptr_data, 0, 0, 0xC0400040u);
    coff_push_shdr(&file_buf, ".bss", (uint32_t)obj->bss_size, 0, 0, 0, 0xC0400080u);

    /* Raw Data */
    if (obj->text.len > 0) mc_buf_push_bytes(&file_buf, obj->text.data, obj->text.len);
    if (relocs.len > 0) {
        while (file_buf.len < ptr_relocs) mc_buf_push_u8(&file_buf, 0);
        mc_buf_push_bytes(&file_buf, relocs.data, relocs.len);
    }
    if (obj->rodata.len > 0) {
        while (file_buf.len < ptr_rdata) mc_buf_push_u8(&file_buf, 0);
        mc_buf_push_bytes(&file_buf, obj->rodata.data, obj->rodata.len);
    }
    if (obj->data.len > 0) {
        while (file_buf.len < ptr_data) mc_buf_push_u8(&file_buf, 0);
        mc_buf_push_bytes(&file_buf, obj->data.data, obj->data.len);
    }
    while (file_buf.len < ptr_symtab) mc_buf_push_u8(&file_buf, 0);
    mc_buf_push_bytes(&file_buf, symtab.data, symtab.len);
    mc_buf_push_bytes(&file_buf, strtab.data, strtab.len);

    FILE *f = fopen(path, "wb");
    bool ok = false;
    if (f) {
        ok = (fwrite(file_buf.data, 1, file_buf.len, f) == file_buf.len);
        fclose(f);
    }

    mc_buf_free(&file_buf);
    mc_buf_free(&symtab);
    mc_buf_free(&strtab);
    mc_buf_free(&relocs);
    free(sym_map);
    free(ext_map);
    for (size_t i = 0; i < extern_count; i++) free(externs[i].name);
    free(externs);
    return ok;
}
