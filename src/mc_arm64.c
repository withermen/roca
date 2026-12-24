#include "mc_arm64.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Yardimci Fonksiyonlar ve Buffer Islemleri
 * ========================================================================= */

static char *a64_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

static size_t a64_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
}

static void a64_patch_u32(McBuf *b, size_t offset, uint32_t insn) {
    b->data[offset + 0] = (uint8_t)(insn & 0xFF);
    b->data[offset + 1] = (uint8_t)((insn >> 8) & 0xFF);
    b->data[offset + 2] = (uint8_t)((insn >> 16) & 0xFF);
    b->data[offset + 3] = (uint8_t)((insn >> 24) & 0xFF);
}

static uint32_t a64_read_u32(const McBuf *b, size_t offset) {
    return (uint32_t)b->data[offset + 0] |
           ((uint32_t)b->data[offset + 1] << 8) |
           ((uint32_t)b->data[offset + 2] << 16) |
           ((uint32_t)b->data[offset + 3] << 24);
}

static bool a64_add_symbol(McObject *obj, const char *name, McSectionKind sec,
                           size_t offset, size_t size, bool is_global, bool is_func) {
    if (obj->sym_count == obj->sym_cap) {
        size_t ncap = obj->sym_cap ? obj->sym_cap * 2 : 32;
        McSymbol *ns = (McSymbol *)realloc(obj->syms, ncap * sizeof(McSymbol));
        if (!ns) return false;
        obj->syms = ns;
        obj->sym_cap = ncap;
    }
    McSymbol *s = &obj->syms[obj->sym_count++];
    s->name = a64_strdup(name);
    if (!s->name) return false;
    s->section = sec;
    s->offset = offset;
    s->size = size;
    s->is_global = is_global;
    s->is_func = is_func;
    return true;
}

static bool a64_add_reloc(McObject *obj, size_t offset, const char *symbol, bool is_call) {
    if (obj->reloc_count == obj->reloc_cap) {
        size_t ncap = obj->reloc_cap ? obj->reloc_cap * 2 : 32;
        McReloc *nr = (McReloc *)realloc(obj->relocs, ncap * sizeof(McReloc));
        if (!nr) return false;
        obj->relocs = nr;
        obj->reloc_cap = ncap;
    }
    McReloc *r = &obj->relocs[obj->reloc_count++];
    r->offset = offset;
    r->symbol = a64_strdup(symbol);
    if (!r->symbol) return false;
    r->is_call = is_call;
    return true;
}

static int a64_find_symbol(const McObject *obj, const char *name) {
    for (size_t i = 0; i < obj->sym_count; i++) {
        if (strcmp(obj->syms[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool a64_is_unsigned(IRType t) {
    return t == IR_U8 || t == IR_U16 || t == IR_U32 ||
           t == IR_U64 || t == IR_PTR || t == IR_BOOL;
}

static bool a64_is_float(IRType t) {
    return t == IR_F32 || t == IR_F64;
}

static size_t a64_type_size(IRType t) {
    switch (t) {
        case IR_I8: case IR_U8: case IR_BOOL: return 1;
        case IR_I16: case IR_U16:             return 2;
        case IR_I32: case IR_U32: case IR_F32: return 4;
        default:                              return 8;
    }
}

/* =========================================================================
 * AArch64 Komut Kodlayici (Instruction Encoder)
 * ========================================================================= */

#define A64_INSN_NOP  0xD503201Fu
#define A64_INSN_RET  0xD65F03C0u

typedef enum {
    A64_CC_EQ = 0x0,
    A64_CC_NE = 0x1,
    A64_CC_CS = 0x2,
    A64_CC_CC = 0x3,
    A64_CC_MI = 0x4,
    A64_CC_HI = 0x8,
    A64_CC_LS = 0x9,
    A64_CC_GE = 0xA,
    A64_CC_LT = 0xB,
    A64_CC_GT = 0xC,
    A64_CC_LE = 0xD
} A64Cond;

static void emit_insn(McBuf *b, uint32_t insn) {
    mc_buf_push_u32(b, insn);
}

static void emit_nop(McBuf *b) {
    emit_insn(b, A64_INSN_NOP);
}

static void emit_ret(McBuf *b) {
    emit_insn(b, A64_INSN_RET);
}

static void emit_stp_pre64(McBuf *b, A64Reg rt1, A64Reg rt2, A64Reg rn, int32_t imm_bytes) {
    int32_t imm7 = (imm_bytes / 8) & 0x7F;
    emit_insn(b, 0xA9800000u | ((uint32_t)imm7 << 15) |
                 ((uint32_t)rt2 << 10) | ((uint32_t)rn << 5) | (uint32_t)rt1);
}

static void emit_ldp_post64(McBuf *b, A64Reg rt1, A64Reg rt2, A64Reg rn, int32_t imm_bytes) {
    int32_t imm7 = (imm_bytes / 8) & 0x7F;
    emit_insn(b, 0xA8C00000u | ((uint32_t)imm7 << 15) |
                 ((uint32_t)rt2 << 10) | ((uint32_t)rn << 5) | (uint32_t)rt1);
}

static void emit_mov_rr64(McBuf *b, A64Reg rd, A64Reg rm) {
    if (rd == rm) return;
    emit_insn(b, 0xAA0003E0u | ((uint32_t)rm << 16) | (uint32_t)rd);
}

static void emit_mov_rr32(McBuf *b, A64Reg rd, A64Reg rm) {
    emit_insn(b, 0x2A0003E0u | ((uint32_t)rm << 16) | (uint32_t)rd);
}

static void emit_mov_sp64(McBuf *b, A64Reg rd, A64Reg rn) {
    emit_insn(b, 0x91000000u | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_movz(McBuf *b, A64Reg rd, uint16_t imm16, uint8_t hw) {
    emit_insn(b, 0xD2800000u | ((uint32_t)(hw & 3) << 21) |
                 ((uint32_t)imm16 << 5) | (uint32_t)rd);
}

static void emit_movk(McBuf *b, A64Reg rd, uint16_t imm16, uint8_t hw) {
    emit_insn(b, 0xF2800000u | ((uint32_t)(hw & 3) << 21) |
                 ((uint32_t)imm16 << 5) | (uint32_t)rd);
}

static void emit_movn(McBuf *b, A64Reg rd, uint16_t imm16, uint8_t hw) {
    emit_insn(b, 0x92800000u | ((uint32_t)(hw & 3) << 21) |
                 ((uint32_t)imm16 << 5) | (uint32_t)rd);
}

static void emit_mov_imm64(McBuf *b, A64Reg rd, uint64_t val) {
    if ((val >> 16) == 0) {
        emit_movz(b, rd, (uint16_t)val, 0);
        return;
    }
    if (((~val) >> 16) == 0) {
        emit_movn(b, rd, (uint16_t)(~val), 0);
        return;
    }
    bool first = true;
    for (uint8_t hw = 0; hw < 4; hw++) {
        uint16_t chunk = (uint16_t)((val >> (hw * 16)) & 0xFFFFu);
        if (chunk != 0) {
            if (first) {
                emit_movz(b, rd, chunk, hw);
                first = false;
            } else {
                emit_movk(b, rd, chunk, hw);
            }
        }
    }
    if (first) {
        emit_movz(b, rd, 0, 0);
    }
}

static void emit_sub_imm12(McBuf *b, A64Reg rd, A64Reg rn, uint16_t imm12) {
    emit_insn(b, 0xD1000000u | ((uint32_t)(imm12 & 0xFFFu) << 10) |
                 ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_sub_sp_imm(McBuf *b, size_t bytes) {
    if (bytes == 0) return;
    if (bytes <= 4095) {
        emit_sub_imm12(b, A64_SP, A64_SP, (uint16_t)bytes);
    } else {
        emit_mov_imm64(b, A64_X9, (uint64_t)bytes);
        /* SUB SP, SP, X9, UXTX */
        emit_insn(b, 0xCB2963FFu);
    }
}

static void emit_add_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x8B000000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_sub_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0xCB000000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_mul_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9B007C00u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_sdiv_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9AC00C00u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_udiv_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9AC00800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_sdiv_rr32(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x1AC00C00u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_udiv_rr32(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x1AC00800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_msub_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm, A64Reg ra) {
    emit_insn(b, 0x9B008000u | ((uint32_t)rm << 16) | ((uint32_t)ra << 10) |
                 ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_msub_rr32(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm, A64Reg ra) {
    emit_insn(b, 0x1B008000u | ((uint32_t)rm << 16) | ((uint32_t)ra << 10) |
                 ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_and_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x8A000000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_orr_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0xAA000000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_eor_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0xCA000000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_neg_rr64(McBuf *b, A64Reg rd, A64Reg rm) {
    emit_insn(b, 0xCB0003E0u | ((uint32_t)rm << 16) | (uint32_t)rd);
}

static void emit_mvn_rr64(McBuf *b, A64Reg rd, A64Reg rm) {
    emit_insn(b, 0xAA2003E0u | ((uint32_t)rm << 16) | (uint32_t)rd);
}

static void emit_lsl_imm64(McBuf *b, A64Reg rd, A64Reg rn, uint8_t sh) {
    sh &= 63;
    if (sh == 0) {
        emit_mov_rr64(b, rd, rn);
        return;
    }
    uint32_t immr = (64u - sh) & 63u;
    uint32_t imms = 63u - sh;
    emit_insn(b, 0xD3400000u | (immr << 16) | (imms << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_lsr_imm64(McBuf *b, A64Reg rd, A64Reg rn, uint8_t sh) {
    sh &= 63;
    if (sh == 0) {
        emit_mov_rr64(b, rd, rn);
        return;
    }
    emit_insn(b, 0xD340FC00u | ((uint32_t)sh << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_asr_imm64(McBuf *b, A64Reg rd, A64Reg rn, uint8_t sh) {
    sh &= 63;
    if (sh == 0) {
        emit_mov_rr64(b, rd, rn);
        return;
    }
    emit_insn(b, 0x9340FC00u | ((uint32_t)sh << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_lslv_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9AC02000u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_lsrv_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9AC02400u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_asrv_rr64(McBuf *b, A64Reg rd, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0x9AC02800u | ((uint32_t)rm << 16) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

static void emit_cmp_rr64(McBuf *b, A64Reg rn, A64Reg rm) {
    emit_insn(b, 0xEB00001Fu | ((uint32_t)rm << 16) | ((uint32_t)rn << 5));
}

static void emit_cmp_imm12(McBuf *b, A64Reg rn, uint16_t imm12) {
    emit_insn(b, 0xF100001Fu | ((uint32_t)(imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5));
}

static void emit_cset(McBuf *b, A64Reg rd, A64Cond cc) {
    uint32_t inv = ((uint32_t)cc ^ 1u) & 0xFu;
    emit_insn(b, 0x9A9F07E0u | (inv << 12) | (uint32_t)rd);
}

static void emit_extend_x(McBuf *b, A64Reg rd, A64Reg rn, IRType t) {
    switch (t) {
        case IR_I8:
            emit_insn(b, 0x93401C00u | ((uint32_t)rn << 5) | (uint32_t)rd);
            break;
        case IR_U8:
        case IR_BOOL:
            emit_insn(b, 0x53001C00u | ((uint32_t)rn << 5) | (uint32_t)rd);
            break;
        case IR_I16:
            emit_insn(b, 0x93403C00u | ((uint32_t)rn << 5) | (uint32_t)rd);
            break;
        case IR_U16:
            emit_insn(b, 0x53003C00u | ((uint32_t)rn << 5) | (uint32_t)rd);
            break;
        case IR_I32:
            emit_insn(b, 0x93407C00u | ((uint32_t)rn << 5) | (uint32_t)rd);
            break;
        case IR_U32:
            emit_mov_rr32(b, rd, rn);
            break;
        default:
            emit_mov_rr64(b, rd, rn);
            break;
    }
}

static void emit_ldur_simm9(McBuf *b, A64Reg rt, A64Reg rn, int32_t simm9, IRType t) {
    uint32_t imm9 = (uint32_t)(simm9 & 0x1FF);
    size_t sz = a64_type_size(t);
    bool unsig = a64_is_unsigned(t);
    uint32_t opc = 0;
    if (sz == 1) {
        opc = unsig ? 0x38400000u : 0x38800000u;
    } else if (sz == 2) {
        opc = unsig ? 0x78400000u : 0x78800000u;
    } else if (sz == 4) {
        opc = unsig ? 0xB8400000u : 0xB8800000u;
    } else {
        opc = 0xF8400000u;
    }
    emit_insn(b, opc | (imm9 << 12) | ((uint32_t)rn << 5) | (uint32_t)rt);
}

static void emit_stur_simm9(McBuf *b, A64Reg rt, A64Reg rn, int32_t simm9, size_t sz) {
    uint32_t imm9 = (uint32_t)(simm9 & 0x1FF);
    uint32_t opc = 0xF8000000u;
    if (sz == 1) opc = 0x38000000u;
    else if (sz == 2) opc = 0x78000000u;
    else if (sz == 4) opc = 0xB8000000u;
    emit_insn(b, opc | (imm9 << 12) | ((uint32_t)rn << 5) | (uint32_t)rt);
}

static void emit_ldr_uimm12(McBuf *b, A64Reg rt, A64Reg rn, uint32_t byte_off, IRType t) {
    size_t sz = a64_type_size(t);
    bool unsig = a64_is_unsigned(t);
    uint32_t scaled = byte_off / (uint32_t)sz;
    uint32_t opc = 0xF9400000u;
    if (sz == 1) opc = unsig ? 0x39400000u : 0x39800000u;
    else if (sz == 2) opc = unsig ? 0x79400000u : 0x79800000u;
    else if (sz == 4) opc = unsig ? 0xB9400000u : 0xB9800000u;
    emit_insn(b, opc | ((scaled & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt);
}

static void emit_str_uimm12(McBuf *b, A64Reg rt, A64Reg rn, uint32_t byte_off, size_t sz) {
    uint32_t scaled = byte_off / (uint32_t)sz;
    uint32_t opc = 0xF9000000u;
    if (sz == 1) opc = 0x39000000u;
    else if (sz == 2) opc = 0x79000000u;
    else if (sz == 4) opc = 0xB9000000u;
    emit_insn(b, opc | ((scaled & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt);
}

static void emit_compute_fp_neg_addr(McBuf *b, A64Reg rd, size_t neg_off) {
    if (neg_off <= 4095) {
        emit_sub_imm12(b, rd, A64_FP, (uint16_t)neg_off);
    } else {
        emit_mov_imm64(b, rd, (uint64_t)neg_off);
        emit_sub_rr64(b, rd, A64_FP, rd);
    }
}

static void emit_ldr_fp_neg(McBuf *b, A64Reg rt, size_t neg_off, IRType t) {
    if (neg_off <= 256) {
        emit_ldur_simm9(b, rt, A64_FP, -(int32_t)neg_off, t);
    } else {
        emit_compute_fp_neg_addr(b, A64_X11, neg_off);
        emit_ldr_uimm12(b, rt, A64_X11, 0, t);
    }
}

static void emit_str_fp_neg(McBuf *b, A64Reg rt, size_t neg_off, size_t sz) {
    if (neg_off <= 256) {
        emit_stur_simm9(b, rt, A64_FP, -(int32_t)neg_off, sz);
    } else {
        emit_compute_fp_neg_addr(b, A64_X11, neg_off);
        emit_str_uimm12(b, rt, A64_X11, 0, sz);
    }
}

static void emit_str_sp_pos(McBuf *b, A64Reg rt, uint32_t off, size_t sz) {
    if ((off % (uint32_t)sz) == 0 && (off / (uint32_t)sz) < 4096) {
        emit_str_uimm12(b, rt, A64_SP, off, sz);
    } else {
        emit_mov_imm64(b, A64_X11, off);
        emit_mov_sp64(b, A64_X12, A64_SP);
        emit_add_rr64(b, A64_X11, A64_X12, A64_X11);
        emit_str_uimm12(b, rt, A64_X11, 0, sz);
    }
}

static void emit_ldr_fp_pos(McBuf *b, A64Reg rt, uint32_t off, IRType t) {
    size_t sz = a64_type_size(t);
    if ((off % (uint32_t)sz) == 0 && (off / (uint32_t)sz) < 4096) {
        emit_ldr_uimm12(b, rt, A64_FP, off, t);
    } else {
        emit_mov_imm64(b, A64_X11, off);
        emit_add_rr64(b, A64_X11, A64_FP, A64_X11);
        emit_ldr_uimm12(b, rt, A64_X11, 0, t);
    }
}

static void emit_load_sym_addr(McObject *obj, A64Reg rd, const char *sym) {
    size_t adrp_off = obj->text.len;
    emit_insn(&obj->text, 0x90000000u | (uint32_t)rd); /* ADRP Xd, sym */
    a64_add_reloc(obj, adrp_off, sym, false);

    size_t add_off = obj->text.len;
    emit_insn(&obj->text, 0x91000000u | ((uint32_t)rd << 5) | (uint32_t)rd); /* ADD Xd, Xd, :lo12:sym */
    a64_add_reloc(obj, add_off, sym, false);
}

/* =========================================================================
 * AArch64 Floating-Point Encoders
 * ========================================================================= */

static void emit_fmov_d_x(McBuf *b, uint8_t dd, A64Reg rn) {
    emit_insn(b, 0x9E670000u | ((uint32_t)rn << 5) | (uint32_t)(dd & 31));
}

static void emit_fmov_x_d(McBuf *b, A64Reg rd, uint8_t dn) {
    emit_insn(b, 0x9E660000u | ((uint32_t)(dn & 31) << 5) | (uint32_t)rd);
}

static void emit_fmov_s_w(McBuf *b, uint8_t sd, A64Reg rn) {
    emit_insn(b, 0x1E270000u | ((uint32_t)rn << 5) | (uint32_t)(sd & 31));
}

static void emit_fmov_w_s(McBuf *b, A64Reg rd, uint8_t sn) {
    emit_insn(b, 0x1E260000u | ((uint32_t)(sn & 31) << 5) | (uint32_t)rd);
}

static void emit_ldr_fp_flt(McBuf *b, uint8_t vt, size_t neg_off, bool is_f32) {
    if (neg_off <= 256) {
        uint32_t imm9 = (uint32_t)((-(int32_t)neg_off) & 0x1FF);
        uint32_t opc = is_f32 ? 0xBC400000u : 0xFC400000u;
        emit_insn(b, opc | (imm9 << 12) | ((uint32_t)A64_FP << 5) | (uint32_t)(vt & 31));
    } else {
        emit_compute_fp_neg_addr(b, A64_X11, neg_off);
        uint32_t opc = is_f32 ? 0xBD400000u : 0xFD400000u;
        emit_insn(b, opc | ((uint32_t)A64_X11 << 5) | (uint32_t)(vt & 31));
    }
}

static void emit_str_fp_flt(McBuf *b, uint8_t vt, size_t neg_off, bool is_f32) {
    if (neg_off <= 256) {
        uint32_t imm9 = (uint32_t)((-(int32_t)neg_off) & 0x1FF);
        uint32_t opc = is_f32 ? 0xBC000000u : 0xFC000000u;
        emit_insn(b, opc | (imm9 << 12) | ((uint32_t)A64_FP << 5) | (uint32_t)(vt & 31));
    } else {
        emit_compute_fp_neg_addr(b, A64_X11, neg_off);
        uint32_t opc = is_f32 ? 0xBD000000u : 0xFD000000u;
        emit_insn(b, opc | ((uint32_t)A64_X11 << 5) | (uint32_t)(vt & 31));
    }
}

/* =========================================================================
 * Inline ASM Kernel Opcode Encoder (AArch64)
 * ========================================================================= */

static bool a64_emit_asm_mnemonic(McBuf *b, const char *s) {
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
        emit_nop(b);
    } else if (strcmp(cmd, "yield") == 0 || strcmp(cmd, "pause") == 0) {
        emit_insn(b, 0xD503203Fu);
    } else if (strcmp(cmd, "clrex") == 0) {
        emit_insn(b, 0xD5033F5Fu);
    } else if (strcmp(cmd, "dmb ishst") == 0) {
        emit_insn(b, 0xD5033ABFu);
    } else if (strcmp(cmd, "dsb ishst") == 0) {
        emit_insn(b, 0xD5033A9Fu);
    } else if (strcmp(cmd, "tlbi vmalle1") == 0) {
        emit_insn(b, 0xD508871Fu);
    } else if (strcmp(cmd, "tlbi alle1") == 0) {
        emit_insn(b, 0xD50C871Fu);
    } else if (strcmp(cmd, "wfe") == 0) {
        emit_insn(b, 0xD503205Fu);
    } else if (strcmp(cmd, "wfi") == 0) {
        emit_insn(b, 0xD503207Fu);
    } else if (strcmp(cmd, "sev") == 0) {
        emit_insn(b, 0xD503209Fu);
    } else if (strcmp(cmd, "sevl") == 0) {
        emit_insn(b, 0xD50320BFu);
    } else if (strcmp(cmd, "isb") == 0) {
        emit_insn(b, 0xD5033FDFu);
    } else if (strcmp(cmd, "dmb ish") == 0) {
        emit_insn(b, 0xD5033BBFu);
    } else if (strcmp(cmd, "dmb sy") == 0) {
        emit_insn(b, 0xD5033FBFu);
    } else if (strcmp(cmd, "dsb ish") == 0) {
        emit_insn(b, 0xD5033B9Fu);
    } else if (strcmp(cmd, "dsb sy") == 0) {
        emit_insn(b, 0xD5033F9Fu);
    } else if (strcmp(cmd, "ret") == 0) {
        emit_ret(b);
    } else if (strcmp(cmd, "eret") == 0) {
        emit_insn(b, 0xD69F03E0u);
    } else if (strcmp(cmd, "svc #0") == 0 || strcmp(cmd, "svc 0") == 0) {
        emit_insn(b, 0xD4000001u);
    } else if (strcmp(cmd, "brk #0") == 0 || strcmp(cmd, "brk 0") == 0) {
        emit_insn(b, 0xD4200000u);
    } else {
        fprintf(stderr, "Hata: mc_arm64 desteklenmeyen inline asm komutu: '%s'\n", cmd);
        return false;
    }
    return true;
}

static bool a64_emit_inline_asm(McBuf *b, const char *asm_text) {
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
        bool ok = a64_emit_asm_mnemonic(b, line);
        free(line);
        if (!ok) return false;
        p = (*sep) ? sep + 1 : sep;
    }
    return true;
}

/* =========================================================================
 * String ve Float Havuzu (.rodata)
 * ========================================================================= */

typedef struct {
    const char *data;
    size_t      len;
    size_t      rodata_off;
    char        sym_name[32];
} A64StrEntry;

typedef struct {
    A64StrEntry *items;
    size_t       count;
    size_t       cap;
} A64StrPool;

static int a64_pool_add_str(A64StrPool *pool, McObject *obj, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    if (pool->count == pool->cap) {
        size_t ncap = pool->cap ? pool->cap * 2 : 16;
        A64StrEntry *narr = (A64StrEntry *)realloc(pool->items, ncap * sizeof(A64StrEntry));
        if (!narr) return -1;
        pool->items = narr;
        pool->cap = ncap;
    }
    int idx = (int)pool->count++;
    A64StrEntry *e = &pool->items[idx];
    e->data = data;
    e->len = len;
    e->rodata_off = obj->rodata.len;
    snprintf(e->sym_name, sizeof(e->sym_name), ".Lstr_%d", idx);
    mc_buf_push_bytes(&obj->rodata, data, len);
    mc_buf_push_u8(&obj->rodata, 0);
    a64_add_symbol(obj, e->sym_name, MC_SEC_RODATA, e->rodata_off, len + 1, false, false);
    return idx;
}

static int a64_pool_find_str(const A64StrPool *pool, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    return -1;
}

static void a64_collect_strings(const IRModule *mod, A64StrPool *pool, McObject *obj) {
    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *f = &mod->funcs[fi];
        if (f->is_extern) continue;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead) continue;
            if (in->src1.kind == OP_IMM_STR) {
                a64_pool_add_str(pool, obj, in->src1.as.imm_str.data, in->src1.as.imm_str.len);
            }
            if (in->src2.kind == OP_IMM_STR) {
                a64_pool_add_str(pool, obj, in->src2.as.imm_str.data, in->src2.as.imm_str.len);
            }
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_IMM_STR) {
                    a64_pool_add_str(pool, obj, in->args[k].as.imm_str.data, in->args[k].as.imm_str.len);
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
} A64FloatEntry;

typedef struct {
    A64FloatEntry *items;
    size_t         count;
    size_t         cap;
} A64FloatPool;

static int a64_pool_add_float(A64FloatPool *pool, McObject *obj, double val, bool is_f32) {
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
        A64FloatEntry *narr = (A64FloatEntry *)realloc(pool->items, ncap * sizeof(A64FloatEntry));
        if (!narr) return -1;
        pool->items = narr;
        pool->cap = ncap;
    }
    int idx = (int)pool->count++;
    A64FloatEntry *e = &pool->items[idx];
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
    a64_add_symbol(obj, e->sym_name, MC_SEC_RODATA, e->rodata_off, align, false, false);
    return idx;
}

/* =========================================================================
 * Frame Layout ve Operand Yukleme / Saklama
 * ========================================================================= */

typedef struct {
    size_t *local_fp_off;
    size_t *temp_fp_off;
    int    *local_reg;        /* -1 veya A64_X19..A64_X28 */
    size_t  body_size;
    int     used_callee_pairs; /* 0..5 ((x19,x20)..(x27,x28)) */
} A64Frame;

typedef enum {
    A64_PATCH_B26 = 1,
    A64_PATCH_B19 = 2
} A64PatchKind;

typedef struct {
    size_t       insn_off;
    int          label_id;
    A64PatchKind kind;
} A64Patch;

typedef struct {
    A64Patch *items;
    size_t    count;
    size_t    cap;
} A64PatchList;

static void a64_patch_add(A64PatchList *pl, size_t off, int lid, A64PatchKind kind) {
    if (pl->count == pl->cap) {
        size_t ncap = pl->cap ? pl->cap * 2 : 32;
        A64Patch *np = (A64Patch *)realloc(pl->items, ncap * sizeof(A64Patch));
        if (!np) return;
        pl->items = np;
        pl->cap = ncap;
    }
    pl->items[pl->count].insn_off = off;
    pl->items[pl->count].label_id = lid;
    pl->items[pl->count].kind = kind;
    pl->count++;
}

static void a64_load_op(McObject *obj, const IROperand *op, A64Reg rd,
                        const IRFunc *f, const A64Frame *fr, const A64StrPool *pool) {
    McBuf *b = &obj->text;
    switch (op->kind) {
        case OP_IMM_INT:
            emit_mov_imm64(b, rd, (uint64_t)op->as.imm_int);
            break;
        case OP_TEMP:
            emit_ldr_fp_neg(b, rd, fr->temp_fp_off[op->as.temp_id], IR_I64);
            break;
        case OP_LOCAL: {
            int id = op->as.local_id;
            IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : op->type;
            if (fr->local_reg && id >= 0 && (size_t)id < f->local_count && fr->local_reg[id] >= 0) {
                emit_extend_x(b, rd, (A64Reg)fr->local_reg[id], lt);
            } else {
                emit_ldr_fp_neg(b, rd, fr->local_fp_off[id], lt);
            }
            break;
        }
        case OP_GLOBAL:
            emit_load_sym_addr(obj, A64_X11, op->as.global_name);
            emit_ldr_uimm12(b, rd, A64_X11, 0, op->type);
            break;
        case OP_IMM_STR: {
            int sid = a64_pool_find_str(pool, op->as.imm_str.data, op->as.imm_str.len);
            if (sid >= 0) {
                emit_load_sym_addr(obj, rd, pool->items[sid].sym_name);
            } else {
                emit_mov_imm64(b, rd, 0);
            }
            break;
        }
        default:
            emit_mov_imm64(b, rd, 0);
            break;
    }
}

static void a64_store_op(McObject *obj, const IROperand *dst, A64Reg rs,
                         const IRFunc *f, const A64Frame *fr) {
    McBuf *b = &obj->text;
    if (dst->kind == OP_TEMP) {
        emit_str_fp_neg(b, rs, fr->temp_fp_off[dst->as.temp_id], 8);
    } else if (dst->kind == OP_LOCAL) {
        int id = dst->as.local_id;
        if (fr->local_reg && id >= 0 && (size_t)id < f->local_count && fr->local_reg[id] >= 0) {
            emit_mov_rr64(b, (A64Reg)fr->local_reg[id], rs);
        } else {
            size_t sz = (id >= 0 && (size_t)id < f->local_count && f->local_sizes[id] > 0)
                        ? f->local_sizes[id]
                        : a64_type_size(dst->type);
            if (sz > 8) sz = 8;
            emit_str_fp_neg(b, rs, fr->local_fp_off[id], sz);
        }
    } else if (dst->kind == OP_GLOBAL) {
        emit_load_sym_addr(obj, A64_X11, dst->as.global_name);
        emit_str_uimm12(b, rs, A64_X11, 0, a64_type_size(dst->type));
    }
}

static void a64_load_flt(McObject *obj, const IROperand *op, uint8_t vd,
                         const IRFunc *f, const A64Frame *fr, A64FloatPool *fpool,
                         IRType as_type) {
    McBuf *b = &obj->text;
    bool is_f32 = (as_type == IR_F32);
    switch (op->kind) {
        case OP_IMM_FLOAT: {
            int fid = a64_pool_add_float(fpool, obj, op->as.imm_float, is_f32);
            if (fid >= 0) {
                emit_load_sym_addr(obj, A64_X11, fpool->items[fid].sym_name);
                uint32_t opc = is_f32 ? 0xBD400000u : 0xFD400000u;
                emit_insn(b, opc | ((uint32_t)A64_X11 << 5) | (uint32_t)(vd & 31));
            } else {
                emit_mov_imm64(b, A64_X9, 0);
                if (is_f32) emit_fmov_s_w(b, vd, A64_X9);
                else emit_fmov_d_x(b, vd, A64_X9);
            }
            break;
        }
        case OP_TEMP:
            emit_ldr_fp_flt(b, vd, fr->temp_fp_off[op->as.temp_id], is_f32);
            break;
        case OP_LOCAL: {
            int id = op->as.local_id;
            IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : as_type;
            emit_ldr_fp_flt(b, vd, fr->local_fp_off[id], lt == IR_F32);
            break;
        }
        case OP_GLOBAL: {
            emit_load_sym_addr(obj, A64_X11, op->as.global_name);
            uint32_t opc = is_f32 ? 0xBD400000u : 0xFD400000u;
            emit_insn(b, opc | ((uint32_t)A64_X11 << 5) | (uint32_t)(vd & 31));
            break;
        }
        default:
            emit_mov_imm64(b, A64_X9, 0);
            if (is_f32) emit_fmov_s_w(b, vd, A64_X9);
            else emit_fmov_d_x(b, vd, A64_X9);
            break;
    }
}

static void a64_store_flt(McObject *obj, const IROperand *dst, uint8_t vs,
                          const IRFunc *f, const A64Frame *fr, IRType as_type) {
    McBuf *b = &obj->text;
    bool is_f32 = (as_type == IR_F32);
    if (dst->kind == OP_TEMP) {
        emit_str_fp_flt(b, vs, fr->temp_fp_off[dst->as.temp_id], is_f32);
    } else if (dst->kind == OP_LOCAL) {
        int id = dst->as.local_id;
        IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : as_type;
        emit_str_fp_flt(b, vs, fr->local_fp_off[id], lt == IR_F32);
    } else if (dst->kind == OP_GLOBAL) {
        emit_load_sym_addr(obj, A64_X11, dst->as.global_name);
        uint32_t opc = is_f32 ? 0xBD000000u : 0xFD000000u;
        emit_insn(b, opc | ((uint32_t)A64_X11 << 5) | (uint32_t)(vs & 31));
    }
}

static void a64_emit_epilogue(McBuf *b, const A64Frame *fr) {
    if (fr->body_size > 0) {
        emit_mov_sp64(b, A64_SP, A64_FP);
    }
    for (int p = fr->used_callee_pairs - 1; p >= 0; p--) {
        A64Reg r1 = (A64Reg)(A64_X19 + p * 2);
        A64Reg r2 = (A64Reg)(A64_X19 + p * 2 + 1);
        emit_ldp_post64(b, r1, r2, A64_SP, 16);
    }
    emit_ldp_post64(b, A64_FP, A64_LR, A64_SP, 16);
    emit_ret(b);
}

typedef struct {
    int id;
    int score;
} A64RegCand;

static int a64_cmp_cand_desc(const void *a, const void *b) {
    const A64RegCand *ca = (const A64RegCand *)a;
    const A64RegCand *cb = (const A64RegCand *)b;
    if (cb->score != ca->score) return cb->score - ca->score;
    return ca->id - cb->id;
}

static void a64_alloc_regs(const IRFunc *f, A64Frame *fr) {
    size_t n = f->local_count;
    if (n == 0 || !fr->local_reg) return;
    for (size_t i = 0; i < n; i++) fr->local_reg[i] = -1;

    bool *excl = (bool *)calloc(n, sizeof(bool));
    int  *score = (int *)calloc(n, sizeof(int));
    if (!excl || !score) {
        free(excl);
        free(score);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        size_t sz = f->local_sizes[i] > 0 ? f->local_sizes[i] : 8;
        if (sz > 8 || a64_is_float(f->local_types[i])) excl[i] = true;
    }
    int max_lbl = f->next_label_id > 0 ? f->next_label_id : 1;
    int *lbl_pos = (int *)malloc((size_t)max_lbl * sizeof(int));
    int *depth = (int *)calloc(f->instr_count > 0 ? f->instr_count : 1, sizeof(int));
    if (lbl_pos && depth) {
        for (int i = 0; i < max_lbl; i++) lbl_pos[i] = -1;
        for (size_t i = 0; i < f->instr_count; i++) {
            const IRInstr *in = &f->instrs[i];
            if (in->dead) continue;
            if (in->op == IR_LABEL && in->dst.kind == OP_LABEL &&
                in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
                lbl_pos[in->dst.as.label_id] = (int)i;
            }
        }
        for (size_t i = 0; i < f->instr_count; i++) {
            const IRInstr *in = &f->instrs[i];
            if (in->dead) continue;
            if ((in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) &&
                in->dst.kind == OP_LABEL && in->dst.as.label_id >= 0 &&
                in->dst.as.label_id < max_lbl) {
                int lp = lbl_pos[in->dst.as.label_id];
                if (lp >= 0 && (size_t)lp < i) {
                    for (size_t k = (size_t)lp; k <= i; k++) depth[k]++;
                }
            }
        }
    }
    for (size_t i = 0; i < f->instr_count; i++) {
        const IRInstr *in = &f->instrs[i];
        if (in->dead) continue;
        int w = 1;
        if (depth) {
            int d = depth[i];
            if (d >= 2) w = 16;
            else if (d == 1) w = 4;
        }
        if (in->op == IR_ADDR_OF && in->src1.kind == OP_LOCAL && (size_t)in->src1.as.local_id < n) {
            excl[in->src1.as.local_id] = true;
        }
        if (in->dst.kind == OP_LOCAL && (size_t)in->dst.as.local_id < n) score[in->dst.as.local_id] += w;
        if (in->src1.kind == OP_LOCAL && (size_t)in->src1.as.local_id < n) score[in->src1.as.local_id] += w;
        if (in->src2.kind == OP_LOCAL && (size_t)in->src2.as.local_id < n) score[in->src2.as.local_id] += w;
        for (size_t k = 0; k < in->arg_count; k++) {
            if (in->args[k].kind == OP_LOCAL && (size_t)in->args[k].as.local_id < n) {
                score[in->args[k].as.local_id] += w;
            }
        }
    }
    A64RegCand *cands = (A64RegCand *)malloc(n * sizeof(A64RegCand));
    size_t cc = 0;
    if (cands) {
        for (size_t i = 0; i < n; i++) {
            if (!excl[i] && score[i] > 0) {
                cands[cc].id = (int)i;
                cands[cc].score = score[i];
                cc++;
            }
        }
        if (cc > 1) qsort(cands, cc, sizeof(A64RegCand), a64_cmp_cand_desc);
        size_t take = cc < 10 ? cc : 10; /* x19..x28 */
        for (size_t i = 0; i < take; i++) {
            fr->local_reg[cands[i].id] = (int)(A64_X19 + i);
        }
        fr->used_callee_pairs = (int)((take + 1) / 2);
    }
    free(cands);
    free(lbl_pos);
    free(depth);
    free(excl);
    free(score);
}

static A64Cond a64_cmp_cond(IROp op, bool unsig) {
    switch (op) {
        case IR_CMP_EQ: return A64_CC_EQ;
        case IR_CMP_NE: return A64_CC_NE;
        case IR_CMP_LT: return unsig ? A64_CC_CC : A64_CC_LT;
        case IR_CMP_LE: return unsig ? A64_CC_LS : A64_CC_LE;
        case IR_CMP_GT: return unsig ? A64_CC_HI : A64_CC_GT;
        case IR_CMP_GE: return unsig ? A64_CC_CS : A64_CC_GE;
        default:        return A64_CC_EQ;
    }
}

static bool a64_is_intrinsic(const IRInstr *in) {
    if (in->op != IR_CALL || !in->call_name) return false;
    const char *nm = in->call_name;
    return strcmp(nm, "atomic_load_u32") == 0 ||
           strcmp(nm, "atomic_store_u32") == 0 ||
           strcmp(nm, "atomic_add_u32") == 0 ||
           strcmp(nm, "atomic_sub_u32") == 0 ||
           strcmp(nm, "atomic_cas_u32") == 0 ||
           strcmp(nm, "atomic_load_u64") == 0 ||
           strcmp(nm, "atomic_store_u64") == 0 ||
           strcmp(nm, "atomic_add_u64") == 0 ||
           strcmp(nm, "atomic_sub_u64") == 0 ||
           strcmp(nm, "atomic_cas_u64") == 0;
}

static bool a64_emit_intrinsic(McObject *obj, const IRInstr *in,
                               const IRFunc *f, const A64Frame *fr, const A64StrPool *pool) {
    if (!in->call_name) return false;
    McBuf *b = &obj->text;
    const char *nm = in->call_name;

    if (strcmp(nm, "atomic_load_u32") == 0 && in->arg_count >= 1) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        /* ldar w9, [x10] */
        emit_insn(b, 0x88DFFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    if (strcmp(nm, "atomic_store_u32") == 0 && in->arg_count >= 2) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X9, f, fr, pool);
        /* stlr w9, [x10] */
        emit_insn(b, 0x889FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        return true;
    }
    if (strcmp(nm, "atomic_load_u64") == 0 && in->arg_count >= 1) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        /* ldar x9, [x10] */
        emit_insn(b, 0xC8DFFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    if (strcmp(nm, "atomic_store_u64") == 0 && in->arg_count >= 2) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X9, f, fr, pool);
        /* stlr x9, [x10] */
        emit_insn(b, 0xC89FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        return true;
    }
    if ((strcmp(nm, "atomic_add_u32") == 0 || strcmp(nm, "atomic_sub_u32") == 0) &&
        in->arg_count >= 2) {
        bool is_sub = (strcmp(nm, "atomic_sub_u32") == 0);
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X11, f, fr, pool);
        /* loop: ldaxr w9, [x10]; add/sub w12, w9, w11; stlxr w13, w12, [x10]; cbnz w13, loop */
        emit_insn(b, 0x885FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        emit_insn(b, (is_sub ? 0x4B000000u : 0x0B000000u) |
                     ((uint32_t)A64_X11 << 16) | ((uint32_t)A64_X9 << 5) | (uint32_t)A64_X12);
        emit_insn(b, 0x8800FC00u | ((uint32_t)A64_X13 << 16) |
                     ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X12);
        /* cbnz w13, -12 bytes (imm19 = -3 = 0x7FFFD) */
        emit_insn(b, 0x35000000u | (0x7FFFDu << 5) | (uint32_t)A64_X13);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    if ((strcmp(nm, "atomic_add_u64") == 0 || strcmp(nm, "atomic_sub_u64") == 0) &&
        in->arg_count >= 2) {
        bool is_sub = (strcmp(nm, "atomic_sub_u64") == 0);
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X11, f, fr, pool);
        /* loop: ldaxr x9, [x10]; add/sub x12, x9, x11; stlxr w13, x12, [x10]; cbnz w13, loop */
        emit_insn(b, 0xC85FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        if (is_sub) emit_sub_rr64(b, A64_X12, A64_X9, A64_X11);
        else emit_add_rr64(b, A64_X12, A64_X9, A64_X11);
        emit_insn(b, 0xC800FC00u | ((uint32_t)A64_X13 << 16) |
                     ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X12);
        emit_insn(b, 0x35000000u | (0x7FFFDu << 5) | (uint32_t)A64_X13);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    if (strcmp(nm, "atomic_cas_u32") == 0 && in->arg_count >= 3) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X11, f, fr, pool); /* expected */
        a64_load_op(obj, &in->args[2], A64_X12, f, fr, pool); /* desired */
        emit_mov_rr32(b, A64_X11, A64_X11);
        /* loop: ldaxr w9, [x10]; cmp w9, w11; b.ne fail(+4 insns); stlxr w13, w12, [x10]; cbnz w13, loop(-4); mov x9, #1; b done(+2); fail: clrex; mov x9, #0 */
        emit_insn(b, 0x885FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        emit_insn(b, 0x6B00001Fu | ((uint32_t)A64_X11 << 16) | ((uint32_t)A64_X9 << 5));
        emit_insn(b, 0x54000000u | (5u << 5) | A64_CC_NE);
        emit_insn(b, 0x8800FC00u | ((uint32_t)A64_X13 << 16) |
                     ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X12);
        emit_insn(b, 0x35000000u | (0x7FFFCu << 5) | (uint32_t)A64_X13);
        emit_mov_imm64(b, A64_X9, 1);
        emit_insn(b, 0x14000003u); /* b done */
        emit_insn(b, 0xD5033F5Fu); /* clrex */
        emit_mov_imm64(b, A64_X9, 0);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    if (strcmp(nm, "atomic_cas_u64") == 0 && in->arg_count >= 3) {
        a64_load_op(obj, &in->args[0], A64_X10, f, fr, pool);
        a64_load_op(obj, &in->args[1], A64_X11, f, fr, pool);
        a64_load_op(obj, &in->args[2], A64_X12, f, fr, pool);
        emit_insn(b, 0xC85FFC00u | ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X9);
        emit_cmp_rr64(b, A64_X9, A64_X11);
        emit_insn(b, 0x54000000u | (5u << 5) | A64_CC_NE);
        emit_insn(b, 0xC800FC00u | ((uint32_t)A64_X13 << 16) |
                     ((uint32_t)A64_X10 << 5) | (uint32_t)A64_X12);
        emit_insn(b, 0x35000000u | (0x7FFFCu << 5) | (uint32_t)A64_X13);
        emit_mov_imm64(b, A64_X9, 1);
        emit_insn(b, 0x14000003u);
        emit_insn(b, 0xD5033F5Fu);
        emit_mov_imm64(b, A64_X9, 0);
        if (in->dst.kind != OP_NONE) a64_store_op(obj, &in->dst, A64_X9, f, fr);
        return true;
    }
    return false;
}

/* =========================================================================
 * IR -> AArch64 Derleyici
 * ========================================================================= */

bool mc_arm64_compile_ir(const IRModule *mod, const CompilerOptions *opts, McObject *obj) {
    (void)opts;
    if (!mod || !obj) return false;
    mc_object_init(obj);

    A64StrPool pool;
    memset(&pool, 0, sizeof(pool));
    a64_collect_strings(mod, &pool, obj);

    A64FloatPool fpool;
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
            a64_add_symbol(obj, g->name, MC_SEC_RODATA, off, sz, true, false);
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
            a64_add_symbol(obj, g->name, MC_SEC_DATA, off, sz, true, false);
        } else {
            obj->bss_size = a64_align_up(obj->bss_size, al);
            size_t off = obj->bss_size;
            obj->bss_size += sz;
            a64_add_symbol(obj, g->name, MC_SEC_BSS, off, sz, true, false);
        }
    }

    McBuf *b = &obj->text;

    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *f = &mod->funcs[fi];
        if (f->is_extern) continue;

        /* Fonksiyon baslangicini 16-byte hizala */
        while (b->len % 16 != 0) emit_nop(b);
        size_t func_start = b->len;

        A64Frame fr;
        memset(&fr, 0, sizeof(fr));
        fr.local_fp_off = f->local_count ? (size_t *)calloc(f->local_count, sizeof(size_t)) : NULL;
        fr.temp_fp_off = f->next_temp_id > 0 ? (size_t *)calloc((size_t)f->next_temp_id, sizeof(size_t)) : NULL;
        fr.local_reg = f->local_count ? (int *)malloc(f->local_count * sizeof(int)) : NULL;
        fr.used_callee_pairs = 0;
        a64_alloc_regs(f, &fr);

        size_t locals_size = 0;
        for (size_t li = 0; li < f->local_count; li++) {
            if (fr.local_reg && fr.local_reg[li] >= 0) continue;
            size_t sz = f->local_sizes[li] > 0 ? f->local_sizes[li] : 8;
            size_t al = (sz >= 8) ? 8 : (sz >= 4 ? 4 : (sz >= 2 ? 2 : 1));
            locals_size = a64_align_up(locals_size, al);
            locals_size += sz;
            fr.local_fp_off[li] = locals_size;
        }
        locals_size = a64_align_up(locals_size, 8);

        size_t temps_size = 0;
        for (int ti = 0; ti < f->next_temp_id; ti++) {
            temps_size += 8;
            fr.temp_fp_off[ti] = locals_size + temps_size;
        }

        size_t max_stack_args = 0;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (!in->dead && ((in->op == IR_CALL && !a64_is_intrinsic(in)) ||
                              in->op == IR_CALL_INDIRECT)) {
                size_t int_c = 0, flt_c = 0, st_c = 0;
                for (size_t k = 0; k < in->arg_count; k++) {
                    bool flt = a64_is_float(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT;
                    if (flt) {
                        if (flt_c < 8) flt_c++;
                        else st_c++;
                    } else {
                        if (int_c < 8) int_c++;
                        else st_c++;
                    }
                }
                if (st_c > max_stack_args) max_stack_args = st_c;
            }
        }
        size_t out_arg_space = max_stack_args * 8;
        fr.body_size = a64_align_up(locals_size + temps_size + out_arg_space, 16);

        int max_lbl = f->next_label_id > 0 ? f->next_label_id : 1;
        int32_t *label_offsets = (int32_t *)malloc((size_t)max_lbl * sizeof(int32_t));
        for (int li = 0; li < max_lbl; li++) label_offsets[li] = -1;
        A64PatchList patches = {NULL, 0, 0};

        /* AAPCS64 Prologue */
        emit_stp_pre64(b, A64_FP, A64_LR, A64_SP, -16);
        for (int p = 0; p < fr.used_callee_pairs; p++) {
            A64Reg r1 = (A64Reg)(A64_X19 + p * 2);
            A64Reg r2 = (A64Reg)(A64_X19 + p * 2 + 1);
            emit_stp_pre64(b, r1, r2, A64_SP, -16);
        }
        emit_mov_sp64(b, A64_FP, A64_SP);
        if (fr.body_size > 0) {
            emit_sub_sp_imm(b, fr.body_size);
        }

        /* Parametreleri register veya stack yuvalarina kaydet */
        {
            size_t int_idx = 0, flt_idx = 0, stack_idx = 0;
            uint32_t saved_bytes = (uint32_t)(16 + fr.used_callee_pairs * 16);
            for (size_t pi = 0; pi < f->param_count && pi < f->local_count; pi++) {
                IRType pt = f->local_types[pi];
                size_t sz = f->local_sizes[pi] > 0 ? f->local_sizes[pi] : 8;
                if (sz > 8) sz = 8;
                if (a64_is_float(pt)) {
                    if (flt_idx < 8) {
                        emit_str_fp_flt(b, (uint8_t)flt_idx, fr.local_fp_off[pi], pt == IR_F32);
                        flt_idx++;
                    } else {
                        uint32_t caller_off = (uint32_t)(saved_bytes + stack_idx * 8);
                        emit_ldr_fp_pos(b, A64_X9, caller_off, IR_U64);
                        emit_str_fp_neg(b, A64_X9, fr.local_fp_off[pi], sz);
                        stack_idx++;
                    }
                } else {
                    int dst_r = (fr.local_reg && fr.local_reg[pi] >= 0) ? fr.local_reg[pi] : -1;
                    if (int_idx < 8) {
                        if (dst_r >= 0) emit_mov_rr64(b, (A64Reg)dst_r, (A64Reg)int_idx);
                        else emit_str_fp_neg(b, (A64Reg)int_idx, fr.local_fp_off[pi], sz);
                        int_idx++;
                    } else {
                        uint32_t caller_off = (uint32_t)(saved_bytes + stack_idx * 8);
                        if (dst_r >= 0) {
                            emit_ldr_fp_pos(b, (A64Reg)dst_r, caller_off, IR_U64);
                        } else {
                            emit_ldr_fp_pos(b, A64_X9, caller_off, IR_U64);
                            emit_str_fp_neg(b, A64_X9, fr.local_fp_off[pi], sz);
                        }
                        stack_idx++;
                    }
                }
            }
        }

        bool last_was_ret = false;
        bool ok = true;
        for (size_t ii = 0; ii < f->instr_count && ok; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead) continue;
            last_was_ret = (in->op == IR_RET);

            switch (in->op) {
                case IR_NOP:
                    break;

                case IR_LABEL:
                    if (in->dst.as.label_id >= 0 && in->dst.as.label_id < max_lbl) {
                        label_offsets[in->dst.as.label_id] = (int32_t)b->len;
                    }
                    break;

                case IR_JMP: {
                    size_t poff = b->len;
                    emit_insn(b, 0x14000000u); /* b #0 */
                    a64_patch_add(&patches, poff, in->dst.as.label_id, A64_PATCH_B26);
                    break;
                }

                case IR_JZ: {
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    size_t poff = b->len;
                    emit_insn(b, 0xB4000000u | (uint32_t)A64_X9); /* cbz x9, #0 */
                    a64_patch_add(&patches, poff, in->dst.as.label_id, A64_PATCH_B19);
                    break;
                }

                case IR_JNZ: {
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    size_t poff = b->len;
                    emit_insn(b, 0xB5000000u | (uint32_t)A64_X9); /* cbnz x9, #0 */
                    a64_patch_add(&patches, poff, in->dst.as.label_id, A64_PATCH_B19);
                    break;
                }

                case IR_MOV:
                    if (a64_is_float(in->type) || a64_is_float(in->src1.type) ||
                        in->src1.kind == OP_IMM_FLOAT) {
                        IRType ft = a64_is_float(in->type) ? in->type : in->src1.type;
                        if (in->dst.kind == OP_LOCAL && in->dst.as.local_id >= 0 &&
                            (size_t)in->dst.as.local_id < f->local_count &&
                            a64_is_float(f->local_types[in->dst.as.local_id])) {
                            ft = f->local_types[in->dst.as.local_id];
                        }
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, ft);
                        a64_store_flt(obj, &in->dst, 0, f, &fr, ft);
                    } else if (in->dst.kind == OP_LOCAL && in->src1.kind == OP_LOCAL &&
                               in->dst.as.local_id >= 0 && (size_t)in->dst.as.local_id < f->local_count &&
                               f->local_sizes[in->dst.as.local_id] > 8) {
                        size_t sz = f->local_sizes[in->dst.as.local_id];
                        size_t dst_off = fr.local_fp_off[in->dst.as.local_id];
                        size_t src_off = fr.local_fp_off[in->src1.as.local_id];
                        size_t copied = 0;
                        while (copied + 8 <= sz) {
                            emit_ldr_fp_neg(b, A64_X9, src_off - copied, IR_U64);
                            emit_str_fp_neg(b, A64_X9, dst_off - copied, 8);
                            copied += 8;
                        }
                        while (copied < sz) {
                            emit_ldr_fp_neg(b, A64_X9, src_off - copied, IR_U8);
                            emit_str_fp_neg(b, A64_X9, dst_off - copied, 1);
                            copied += 1;
                        }
                    } else {
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    }
                    break;

                case IR_ADD:
                case IR_SUB:
                case IR_MUL:
                case IR_AND:
                case IR_OR:
                case IR_XOR: {
                    if (a64_is_float(in->type) &&
                        (in->op == IR_ADD || in->op == IR_SUB || in->op == IR_MUL)) {
                        bool is_f32 = (in->type == IR_F32);
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, in->type);
                        a64_load_flt(obj, &in->src2, 1, f, &fr, &fpool, in->type);
                        uint32_t opc = 0;
                        if (in->op == IR_ADD) opc = is_f32 ? 0x1E202800u : 0x1E602800u;
                        else if (in->op == IR_SUB) opc = is_f32 ? 0x1E203800u : 0x1E603800u;
                        else opc = is_f32 ? 0x1E200800u : 0x1E600800u;
                        emit_insn(b, opc | (1u << 16) | (0u << 5) | 0u);
                        a64_store_flt(obj, &in->dst, 0, f, &fr, in->type);
                        break;
                    }
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    a64_load_op(obj, &in->src2, A64_X10, f, &fr, &pool);
                    if (in->op == IR_ADD) emit_add_rr64(b, A64_X9, A64_X9, A64_X10);
                    else if (in->op == IR_SUB) emit_sub_rr64(b, A64_X9, A64_X9, A64_X10);
                    else if (in->op == IR_MUL) emit_mul_rr64(b, A64_X9, A64_X9, A64_X10);
                    else if (in->op == IR_AND) emit_and_rr64(b, A64_X9, A64_X9, A64_X10);
                    else if (in->op == IR_OR)  emit_orr_rr64(b, A64_X9, A64_X9, A64_X10);
                    else emit_eor_rr64(b, A64_X9, A64_X9, A64_X10);
                    if (a64_type_size(in->type) < 8) {
                        emit_extend_x(b, A64_X9, A64_X9, in->type);
                    }
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;
                }

                case IR_DIV:
                case IR_MOD: {
                    if (a64_is_float(in->type) && in->op == IR_DIV) {
                        bool is_f32 = (in->type == IR_F32);
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, in->type);
                        a64_load_flt(obj, &in->src2, 1, f, &fr, &fpool, in->type);
                        uint32_t opc = is_f32 ? 0x1E201800u : 0x1E601800u;
                        emit_insn(b, opc | (1u << 16) | (0u << 5) | 0u);
                        a64_store_flt(obj, &in->dst, 0, f, &fr, in->type);
                        break;
                    }
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    a64_load_op(obj, &in->src2, A64_X10, f, &fr, &pool);
                    bool is_32 = (a64_type_size(in->type) <= 4);
                    bool unsig = a64_is_unsigned(in->type);
                    if (is_32) {
                        if (unsig) emit_udiv_rr32(b, A64_X11, A64_X9, A64_X10);
                        else emit_sdiv_rr32(b, A64_X11, A64_X9, A64_X10);
                        if (in->op == IR_MOD) {
                            emit_msub_rr32(b, A64_X9, A64_X11, A64_X10, A64_X9);
                        } else {
                            emit_mov_rr32(b, A64_X9, A64_X11);
                        }
                        if (a64_type_size(in->type) < 8) {
                            emit_extend_x(b, A64_X9, A64_X9, in->type);
                        }
                    } else {
                        if (unsig) emit_udiv_rr64(b, A64_X11, A64_X9, A64_X10);
                        else emit_sdiv_rr64(b, A64_X11, A64_X9, A64_X10);
                        if (in->op == IR_MOD) {
                            emit_msub_rr64(b, A64_X9, A64_X11, A64_X10, A64_X9);
                        } else {
                            emit_mov_rr64(b, A64_X9, A64_X11);
                        }
                    }
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;
                }

                case IR_SHL:
                case IR_SHR: {
                    bool unsig = a64_is_unsigned(in->type);
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    if (in->src2.kind == OP_IMM_INT &&
                        in->src2.as.imm_int >= 0 && in->src2.as.imm_int < 64) {
                        uint8_t sh = (uint8_t)in->src2.as.imm_int;
                        if (in->op == IR_SHL) emit_lsl_imm64(b, A64_X9, A64_X9, sh);
                        else if (unsig) emit_lsr_imm64(b, A64_X9, A64_X9, sh);
                        else emit_asr_imm64(b, A64_X9, A64_X9, sh);
                    } else {
                        a64_load_op(obj, &in->src2, A64_X10, f, &fr, &pool);
                        if (in->op == IR_SHL) emit_lslv_rr64(b, A64_X9, A64_X9, A64_X10);
                        else if (unsig) emit_lsrv_rr64(b, A64_X9, A64_X9, A64_X10);
                        else emit_asrv_rr64(b, A64_X9, A64_X9, A64_X10);
                    }
                    if (a64_type_size(in->type) < 8) {
                        emit_extend_x(b, A64_X9, A64_X9, in->type);
                    }
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;
                }

                case IR_NEG:
                    if (a64_is_float(in->type)) {
                        bool is_f32 = (in->type == IR_F32);
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, in->type);
                        emit_insn(b, is_f32 ? 0x1E214000u : 0x1E614000u);
                        a64_store_flt(obj, &in->dst, 0, f, &fr, in->type);
                    } else {
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        emit_neg_rr64(b, A64_X9, A64_X9);
                        if (a64_type_size(in->type) < 8) {
                            emit_extend_x(b, A64_X9, A64_X9, in->type);
                        }
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    }
                    break;

                case IR_BITNOT:
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    emit_mvn_rr64(b, A64_X9, A64_X9);
                    if (a64_type_size(in->type) < 8) {
                        emit_extend_x(b, A64_X9, A64_X9, in->type);
                    }
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;

                case IR_NOT:
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    emit_cmp_imm12(b, A64_X9, 0);
                    emit_cset(b, A64_X9, A64_CC_EQ);
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;

                case IR_CMP_EQ:
                case IR_CMP_NE:
                case IR_CMP_LT:
                case IR_CMP_LE:
                case IR_CMP_GT:
                case IR_CMP_GE:
                    if (a64_is_float(in->src1.type) || a64_is_float(in->src2.type)) {
                        IRType ft = (in->src1.type == IR_F64 || in->src2.type == IR_F64) ? IR_F64 : IR_F32;
                        bool is_f32 = (ft == IR_F32);
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, ft);
                        a64_load_flt(obj, &in->src2, 1, f, &fr, &fpool, ft);
                        emit_insn(b, (is_f32 ? 0x1E202000u : 0x1E602000u) | (1u << 16));
                        A64Cond cc = A64_CC_EQ;
                        if (in->op == IR_CMP_NE) cc = A64_CC_NE;
                        else if (in->op == IR_CMP_LT) cc = A64_CC_MI;
                        else if (in->op == IR_CMP_LE) cc = A64_CC_LS;
                        else if (in->op == IR_CMP_GT) cc = A64_CC_GT;
                        else if (in->op == IR_CMP_GE) cc = A64_CC_GE;
                        emit_cset(b, A64_X9, cc);
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    } else {
                        bool unsig = a64_is_unsigned(in->src1.type) || a64_is_unsigned(in->src2.type);
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        if (in->src2.kind == OP_IMM_INT &&
                            in->src2.as.imm_int >= 0 && in->src2.as.imm_int <= 4095) {
                            emit_cmp_imm12(b, A64_X9, (uint16_t)in->src2.as.imm_int);
                        } else {
                            a64_load_op(obj, &in->src2, A64_X10, f, &fr, &pool);
                            emit_cmp_rr64(b, A64_X9, A64_X10);
                        }
                        emit_cset(b, A64_X9, a64_cmp_cond(in->op, unsig));
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    }
                    break;

                case IR_LOAD:
                    a64_load_op(obj, &in->src1, A64_X10, f, &fr, &pool);
                    if (a64_is_float(in->type)) {
                        bool is_f32 = (in->type == IR_F32);
                        uint32_t opc = is_f32 ? 0xBD400000u : 0xFD400000u;
                        emit_insn(b, opc | ((uint32_t)A64_X10 << 5) | 0u);
                        a64_store_flt(obj, &in->dst, 0, f, &fr, in->type);
                    } else {
                        emit_ldr_uimm12(b, A64_X9, A64_X10, 0, in->type);
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    }
                    break;

                case IR_STORE:
                    a64_load_op(obj, &in->dst, A64_X10, f, &fr, &pool);
                    if (a64_is_float(in->type)) {
                        bool is_f32 = (in->type == IR_F32);
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, in->type);
                        uint32_t opc = is_f32 ? 0xBD000000u : 0xFD000000u;
                        emit_insn(b, opc | ((uint32_t)A64_X10 << 5) | 0u);
                    } else {
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        emit_str_uimm12(b, A64_X9, A64_X10, 0, a64_type_size(in->type));
                    }
                    break;

                case IR_ADDR_OF:
                    if (in->src1.kind == OP_LOCAL) {
                        emit_compute_fp_neg_addr(b, A64_X9, fr.local_fp_off[in->src1.as.local_id]);
                    } else if (in->src1.kind == OP_GLOBAL) {
                        emit_load_sym_addr(obj, A64_X9, in->src1.as.global_name);
                    } else {
                        emit_mov_imm64(b, A64_X9, 0);
                    }
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;

                case IR_GEP:
                    a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                    a64_load_op(obj, &in->src2, A64_X10, f, &fr, &pool);
                    emit_add_rr64(b, A64_X9, A64_X9, A64_X10);
                    a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    break;

                case IR_CAST: {
                    IRType st = in->src1.type;
                    IRType dt = in->type;
                    bool src_flt = a64_is_float(st) || in->src1.kind == OP_IMM_FLOAT;
                    bool dst_flt = a64_is_float(dt);
                    if (src_flt && dst_flt) {
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, st);
                        if (st == IR_F64 && dt == IR_F32) emit_insn(b, 0x1E624000u); /* fcvt s0, d0 */
                        else if (st == IR_F32 && dt == IR_F64) emit_insn(b, 0x1E22C000u); /* fcvt d0, s0 */
                        a64_store_flt(obj, &in->dst, 0, f, &fr, dt);
                    } else if (!src_flt && dst_flt) {
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        if (a64_type_size(st) < 8) emit_extend_x(b, A64_X9, A64_X9, st);
                        uint32_t opc = (dt == IR_F32) ? 0x9E220000u : 0x9E620000u; /* scvtf s0/d0, x9 */
                        emit_insn(b, opc | ((uint32_t)A64_X9 << 5));
                        a64_store_flt(obj, &in->dst, 0, f, &fr, dt);
                    } else if (src_flt && !dst_flt) {
                        a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, st);
                        uint32_t opc = (st == IR_F32) ? 0x9E380000u : 0x9E780000u; /* fcvtzs x9, s0/d0 */
                        emit_insn(b, opc | (uint32_t)A64_X9);
                        if (a64_type_size(dt) < 8) emit_extend_x(b, A64_X9, A64_X9, dt);
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    } else {
                        a64_load_op(obj, &in->src1, A64_X9, f, &fr, &pool);
                        emit_extend_x(b, A64_X9, A64_X9, dt);
                        a64_store_op(obj, &in->dst, A64_X9, f, &fr);
                    }
                    break;
                }

                case IR_CALL:
                case IR_CALL_INDIRECT: {
                    if (in->op == IR_CALL && a64_emit_intrinsic(obj, in, f, &fr, &pool)) {
                        break;
                    }
                    /* 1. Stack argumanlari [sp, #stack_idx*8] */
                    size_t int_idx = 0, flt_idx = 0, stack_idx = 0;
                    for (size_t k = 0; k < in->arg_count; k++) {
                        bool is_flt = a64_is_float(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT;
                        if (is_flt) {
                            if (flt_idx < 8) {
                                flt_idx++;
                            } else {
                                IRType ft = a64_is_float(in->args[k].type) ? in->args[k].type : IR_F64;
                                a64_load_flt(obj, &in->args[k], 0, f, &fr, &fpool, ft);
                                if (ft == IR_F32) emit_fmov_w_s(b, A64_X9, 0);
                                else emit_fmov_x_d(b, A64_X9, 0);
                                emit_str_sp_pos(b, A64_X9, (uint32_t)(stack_idx * 8), 8);
                                stack_idx++;
                            }
                        } else {
                            if (int_idx < 8) {
                                int_idx++;
                            } else {
                                a64_load_op(obj, &in->args[k], A64_X9, f, &fr, &pool);
                                emit_str_sp_pos(b, A64_X9, (uint32_t)(stack_idx * 8), 8);
                                stack_idx++;
                            }
                        }
                    }

                    /* 2. Indirect cagri hedefini x12'ye al */
                    if (in->op == IR_CALL_INDIRECT) {
                        a64_load_op(obj, &in->src1, A64_X12, f, &fr, &pool);
                    }

                    /* 3. Register argumanlari (x0..x7 / s0..s7, d0..d7) */
                    int_idx = 0;
                    flt_idx = 0;
                    for (size_t k = 0; k < in->arg_count; k++) {
                        bool is_flt = a64_is_float(in->args[k].type) || in->args[k].kind == OP_IMM_FLOAT;
                        if (is_flt) {
                            if (flt_idx < 8) {
                                IRType ft = a64_is_float(in->args[k].type) ? in->args[k].type : IR_F64;
                                a64_load_flt(obj, &in->args[k], (uint8_t)flt_idx, f, &fr, &fpool, ft);
                                flt_idx++;
                            }
                        } else {
                            if (int_idx < 8) {
                                a64_load_op(obj, &in->args[k], (A64Reg)int_idx, f, &fr, &pool);
                                int_idx++;
                            }
                        }
                    }

                    /* 4. BL veya BLR */
                    if (in->op == IR_CALL) {
                        size_t rel_off = b->len;
                        emit_insn(b, 0x94000000u); /* bl #0 */
                        a64_add_reloc(obj, rel_off, in->call_name, true);
                    } else {
                        emit_insn(b, 0xD63F0000u | ((uint32_t)A64_X12 << 5)); /* blr x12 */
                    }

                    /* 5. Donus degeri */
                    if (in->dst.kind != OP_NONE) {
                        if (a64_is_float(in->dst.type) || a64_is_float(in->type)) {
                            IRType rt = a64_is_float(in->dst.type) ? in->dst.type : in->type;
                            a64_store_flt(obj, &in->dst, 0, f, &fr, rt);
                        } else {
                            a64_store_op(obj, &in->dst, A64_X0, f, &fr);
                        }
                    }
                    break;
                }

                case IR_RET:
                    if (in->src1.kind != OP_NONE) {
                        if (a64_is_float(f->return_type)) {
                            a64_load_flt(obj, &in->src1, 0, f, &fr, &fpool, f->return_type);
                        } else {
                            a64_load_op(obj, &in->src1, A64_X0, f, &fr, &pool);
                        }
                    }
                    a64_emit_epilogue(b, &fr);
                    break;

                case IR_ASM:
                    if (!a64_emit_inline_asm(b, in->asm_text)) {
                        ok = false;
                    }
                    break;
            }
        }

        if (ok && !last_was_ret) {
            a64_emit_epilogue(b, &fr);
        }

        /* Label branch yamalarini uygula */
        for (size_t pi = 0; pi < patches.count; pi++) {
            int lid = patches.items[pi].label_id;
            size_t poff = patches.items[pi].insn_off;
            if (lid >= 0 && lid < max_lbl && label_offsets[lid] >= 0) {
                int32_t byte_delta = label_offsets[lid] - (int32_t)poff;
                int32_t imm_words = byte_delta >> 2;
                uint32_t insn = a64_read_u32(b, poff);
                if (patches.items[pi].kind == A64_PATCH_B26) {
                    insn = (insn & 0xFC000000u) | ((uint32_t)imm_words & 0x03FFFFFFu);
                } else {
                    insn = (insn & 0xFF00001Fu) | (((uint32_t)imm_words & 0x7FFFFu) << 5);
                }
                a64_patch_u32(b, poff, insn);
            } else {
                fprintf(stderr, "Hata: cozulemeyen label L%zu_%d\n", fi, lid);
                ok = false;
            }
        }

        size_t func_size = b->len - func_start;
        a64_add_symbol(obj, f->name, MC_SEC_TEXT, func_start, func_size, true, true);

        free(patches.items);
        free(label_offsets);
        free(fr.local_fp_off);
        free(fr.temp_fp_off);
        free(fr.local_reg);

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
 * Flat Binary (.bin) Yazici (AArch64)
 * ========================================================================= */

bool mc_arm64_emit_bin(const McObject *obj, const char *path) {
    if (!obj || !path) return false;

    McBuf flat;
    mc_buf_init(&flat);
    mc_buf_push_bytes(&flat, obj->text.data, obj->text.len);

    while (flat.len % 4096 != 0) mc_buf_push_u8(&flat, 0);
    size_t rodata_base = flat.len;
    mc_buf_push_bytes(&flat, obj->rodata.data, obj->rodata.len);

    while (flat.len % 16 != 0) mc_buf_push_u8(&flat, 0);
    size_t data_base = flat.len;
    mc_buf_push_bytes(&flat, obj->data.data, obj->data.len);

    while (flat.len % 16 != 0) mc_buf_push_u8(&flat, 0);
    size_t bss_base = flat.len;

    for (size_t i = 0; i < obj->reloc_count; i++) {
        const McReloc *r = &obj->relocs[i];
        int si = a64_find_symbol(obj, r->symbol);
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

        uint32_t insn = a64_read_u32(&flat, r->offset);
        if (r->is_call) {
            int32_t imm26 = ((int32_t)target_off - (int32_t)r->offset) >> 2;
            insn = (insn & 0xFC000000u) | ((uint32_t)imm26 & 0x03FFFFFFu);
        } else if ((insn & 0x9F000000u) == 0x90000000u) {
            int64_t pg_delta = (int64_t)(target_off >> 12) - (int64_t)(r->offset >> 12);
            uint32_t immlo = (uint32_t)pg_delta & 3u;
            uint32_t immhi = (uint32_t)(pg_delta >> 2) & 0x7FFFFu;
            insn = (insn & 0x9F00001Fu) | (immlo << 29) | (immhi << 5);
        } else if ((insn & 0xFFC00000u) == 0x91000000u) {
            uint32_t lo12 = (uint32_t)(target_off & 0xFFFu);
            insn = (insn & 0xFFC003FFu) | (lo12 << 10);
        }
        a64_patch_u32(&flat, r->offset, insn);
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
 * ELF64 ET_REL (.o) Yazici (EM_AARCH64 = 183)
 * ========================================================================= */

#define EM_AARCH64_VAL                  183u
#define R_AARCH64_ADR_PREL_PG_HI21_VAL  275u
#define R_AARCH64_ADD_ABS_LO12_NC_VAL   277u
#define R_AARCH64_CALL26_VAL            283u

static uint32_t a64_strtab_add(McBuf *strtab, const char *s) {
    uint32_t off = (uint32_t)strtab->len;
    mc_buf_push_bytes(strtab, s, strlen(s) + 1);
    return off;
}

typedef struct {
    char *name;
    bool  is_func;
} A64ExternSym;

static int a64_collect_externs(const McObject *obj, A64ExternSym **out_list, size_t *out_count) {
    A64ExternSym *list = NULL;
    size_t count = 0, cap = 0;
    for (size_t i = 0; i < obj->reloc_count; i++) {
        const char *sym = obj->relocs[i].symbol;
        if (a64_find_symbol(obj, sym) >= 0) continue;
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
                A64ExternSym *nl = (A64ExternSym *)realloc(list, ncap * sizeof(A64ExternSym));
                if (!nl) {
                    for (size_t k = 0; k < count; k++) free(list[k].name);
                    free(list);
                    return -1;
                }
                list = nl;
                cap = ncap;
            }
            list[count].name = a64_strdup(sym);
            list[count].is_func = obj->relocs[i].is_call;
            count++;
        }
    }
    *out_list = list;
    *out_count = count;
    return 0;
}

static void a64_elf_push_shdr(McBuf *b, uint32_t name, uint32_t type, uint64_t flags,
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

static void a64_elf_push_sym(McBuf *b, uint32_t name, uint8_t info, uint8_t other,
                             uint16_t shndx, uint64_t value, uint64_t size) {
    mc_buf_push_u32(b, name);
    mc_buf_push_u8(b, info);
    mc_buf_push_u8(b, other);
    mc_buf_push_u16(b, shndx);
    mc_buf_push_u64(b, value);
    mc_buf_push_u64(b, size);
}

bool mc_arm64_emit_obj(const McObject *obj, const char *path) {
    if (!obj || !path) return false;

    A64ExternSym *externs = NULL;
    size_t extern_count = 0;
    if (a64_collect_externs(obj, &externs, &extern_count) < 0) return false;

    McBuf shstrtab, strtab, symtab, rela_text;
    mc_buf_init(&shstrtab);
    mc_buf_init(&strtab);
    mc_buf_init(&symtab);
    mc_buf_init(&rela_text);

    mc_buf_push_u8(&shstrtab, 0);
    mc_buf_push_u8(&strtab, 0);

    uint32_t sh_text = a64_strtab_add(&shstrtab, ".text");
    uint32_t sh_rodata = a64_strtab_add(&shstrtab, ".rodata");
    uint32_t sh_data = a64_strtab_add(&shstrtab, ".data");
    uint32_t sh_bss = a64_strtab_add(&shstrtab, ".bss");
    uint32_t sh_rela_text = a64_strtab_add(&shstrtab, ".rela.text");
    uint32_t sh_symtab = a64_strtab_add(&shstrtab, ".symtab");
    uint32_t sh_strtab = a64_strtab_add(&shstrtab, ".strtab");
    uint32_t sh_shstrtab = a64_strtab_add(&shstrtab, ".shstrtab");

    /* Sembol tablosu: NULL(0), LOCAL semboller, GLOBAL semboller, EXTERN semboller */
    a64_elf_push_sym(&symtab, 0, 0, 0, 0, 0, 0);
    uint32_t elf_sym_idx = 1;

    uint32_t *sym_map = obj->sym_count ? (uint32_t *)calloc(obj->sym_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < obj->sym_count; i++) {
        const McSymbol *s = &obj->syms[i];
        if (s->is_global) continue;
        uint32_t nm = a64_strtab_add(&strtab, s->name);
        uint16_t shndx = (uint16_t)s->section;
        uint8_t st_type = s->is_func ? 2 : 1; /* STT_FUNC=2, STT_OBJECT=1 */
        a64_elf_push_sym(&symtab, nm, (uint8_t)((0 << 4) | st_type), 0, shndx, s->offset, s->size);
        sym_map[i] = elf_sym_idx++;
    }

    uint32_t first_global = elf_sym_idx;

    for (size_t i = 0; i < obj->sym_count; i++) {
        const McSymbol *s = &obj->syms[i];
        if (!s->is_global) continue;
        uint32_t nm = a64_strtab_add(&strtab, s->name);
        uint16_t shndx = (uint16_t)s->section;
        uint8_t st_type = s->is_func ? 2 : 1;
        a64_elf_push_sym(&symtab, nm, (uint8_t)((1 << 4) | st_type), 0, shndx, s->offset, s->size);
        sym_map[i] = elf_sym_idx++;
    }

    uint32_t *ext_sym_map = extern_count ? (uint32_t *)calloc(extern_count, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < extern_count; i++) {
        uint32_t nm = a64_strtab_add(&strtab, externs[i].name);
        a64_elf_push_sym(&symtab, nm, (uint8_t)((1 << 4) | 0), 0, 0, 0, 0);
        ext_sym_map[i] = elf_sym_idx++;
    }

    /* .rela.text */
    for (size_t i = 0; i < obj->reloc_count; i++) {
        const McReloc *r = &obj->relocs[i];
        uint32_t sidx = 0;
        int li = a64_find_symbol(obj, r->symbol);
        if (li >= 0) {
            sidx = sym_map[li];
        } else {
            for (size_t j = 0; j < extern_count; j++) {
                if (strcmp(externs[j].name, r->symbol) == 0) {
                    sidx = ext_sym_map[j];
                    break;
                }
            }
        }

        uint32_t rtype = R_AARCH64_CALL26_VAL;
        if (!r->is_call && r->offset + 4 <= obj->text.len) {
            uint32_t insn = a64_read_u32(&obj->text, r->offset);
            if ((insn & 0x9F000000u) == 0x90000000u) {
                rtype = R_AARCH64_ADR_PREL_PG_HI21_VAL;
            } else if ((insn & 0xFFC00000u) == 0x91000000u) {
                rtype = R_AARCH64_ADD_ABS_LO12_NC_VAL;
            }
        }
        uint64_t r_info = ((uint64_t)sidx << 32) | (uint64_t)rtype;
        mc_buf_push_u64(&rela_text, r->offset);
        mc_buf_push_u64(&rela_text, r_info);
        mc_buf_push_u64(&rela_text, 0); /* r_addend = 0 */
    }

    uint64_t off_text = 64;
    uint64_t off_rodata = a64_align_up(off_text + obj->text.len, 8);
    uint64_t off_data = a64_align_up(off_rodata + obj->rodata.len, 8);
    uint64_t off_bss = a64_align_up(off_data + obj->data.len, 8);
    uint64_t off_rela = off_bss;
    uint64_t off_symtab = a64_align_up(off_rela + rela_text.len, 8);
    uint64_t off_strtab = off_symtab + symtab.len;
    uint64_t off_shstrtab = off_strtab + strtab.len;
    uint64_t off_shdrs = a64_align_up(off_shstrtab + shstrtab.len, 8);

    McBuf file_buf;
    mc_buf_init(&file_buf);

    /* ELF64 Header (EM_AARCH64 = 183) */
    uint8_t ident[16] = {
        0x7F, 'E', 'L', 'F',
        2, /* ELFCLASS64 */
        1, /* ELFDATA2LSB */
        1, /* EV_CURRENT */
        0, /* ELFOSABI_NONE */
        0, 0, 0, 0, 0, 0, 0, 0
    };
    mc_buf_push_bytes(&file_buf, ident, 16);
    mc_buf_push_u16(&file_buf, 1); /* ET_REL */
    mc_buf_push_u16(&file_buf, (uint16_t)EM_AARCH64_VAL); /* EM_AARCH64 = 183 */
    mc_buf_push_u32(&file_buf, 1); /* EV_CURRENT */
    mc_buf_push_u64(&file_buf, 0); /* e_entry */
    mc_buf_push_u64(&file_buf, 0); /* e_phoff */
    mc_buf_push_u64(&file_buf, off_shdrs); /* e_shoff */
    mc_buf_push_u32(&file_buf, 0); /* e_flags */
    mc_buf_push_u16(&file_buf, 64); /* e_ehsize */
    mc_buf_push_u16(&file_buf, 0);  /* e_phentsize */
    mc_buf_push_u16(&file_buf, 0);  /* e_phnum */
    mc_buf_push_u16(&file_buf, 64); /* e_shentsize */
    mc_buf_push_u16(&file_buf, 9);  /* e_shnum */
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
    while (file_buf.len < off_shdrs) mc_buf_push_u8(&file_buf, 0);

    /* Section Headers (9 adet) */
    a64_elf_push_shdr(&file_buf, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    a64_elf_push_shdr(&file_buf, sh_text, 1 /*SHT_PROGBITS*/, 6 /*ALLOC|EXEC*/, 0, off_text, obj->text.len, 0, 0, 16, 0);
    a64_elf_push_shdr(&file_buf, sh_rodata, 1 /*SHT_PROGBITS*/, 2 /*ALLOC*/, 0, off_rodata, obj->rodata.len, 0, 0, 8, 0);
    a64_elf_push_shdr(&file_buf, sh_data, 1 /*SHT_PROGBITS*/, 3 /*ALLOC|WRITE*/, 0, off_data, obj->data.len, 0, 0, 8, 0);
    a64_elf_push_shdr(&file_buf, sh_bss, 8 /*SHT_NOBITS*/, 3 /*ALLOC|WRITE*/, 0, off_bss, obj->bss_size, 0, 0, 8, 0);
    a64_elf_push_shdr(&file_buf, sh_rela_text, 4 /*SHT_RELA*/, 0x40 /*INFO_LINK*/, 0, off_rela, rela_text.len, 6 /*.symtab*/, 1 /*.text*/, 8, 24);
    a64_elf_push_shdr(&file_buf, sh_symtab, 2 /*SHT_SYMTAB*/, 0, 0, off_symtab, symtab.len, 7 /*.strtab*/, first_global, 8, 24);
    a64_elf_push_shdr(&file_buf, sh_strtab, 3 /*SHT_STRTAB*/, 0, 0, off_strtab, strtab.len, 0, 0, 1, 0);
    a64_elf_push_shdr(&file_buf, sh_shstrtab, 3 /*SHT_STRTAB*/, 0, 0, off_shstrtab, shstrtab.len, 0, 0, 1, 0);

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
    free(sym_map);
    free(ext_sym_map);
    for (size_t i = 0; i < extern_count; i++) free(externs[i].name);
    free(externs);
    return ok;
}
