#include "codegen.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *data;
    size_t      len;
} StrLitEntry;

typedef struct {
    StrLitEntry *items;
    size_t       count;
    size_t       cap;
} StrLitPool;

static size_t cg_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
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

static const char *reg32_of(const char *reg64) {
    if (strcmp(reg64, "rax") == 0) return "eax";
    if (strcmp(reg64, "rcx") == 0) return "ecx";
    if (strcmp(reg64, "rdx") == 0) return "edx";
    if (strcmp(reg64, "rsi") == 0) return "esi";
    if (strcmp(reg64, "rdi") == 0) return "edi";
    if (strcmp(reg64, "r8") == 0)  return "r8d";
    if (strcmp(reg64, "r9") == 0)  return "r9d";
    return "eax";
}

static const char *reg16_of(const char *reg64) {
    if (strcmp(reg64, "rax") == 0) return "ax";
    if (strcmp(reg64, "rcx") == 0) return "cx";
    if (strcmp(reg64, "rdx") == 0) return "dx";
    if (strcmp(reg64, "rsi") == 0) return "si";
    if (strcmp(reg64, "rdi") == 0) return "di";
    if (strcmp(reg64, "r8") == 0)  return "r8w";
    if (strcmp(reg64, "r9") == 0)  return "r9w";
    return "ax";
}

static const char *reg8_of(const char *reg64) {
    if (strcmp(reg64, "rax") == 0) return "al";
    if (strcmp(reg64, "rcx") == 0) return "cl";
    if (strcmp(reg64, "rdx") == 0) return "dl";
    if (strcmp(reg64, "rsi") == 0) return "sil";
    if (strcmp(reg64, "rdi") == 0) return "dil";
    if (strcmp(reg64, "r8") == 0)  return "r8b";
    if (strcmp(reg64, "r9") == 0)  return "r9b";
    return "al";
}

static int pool_add_str(StrLitPool *pool, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    if (pool->count == pool->cap) {
        size_t ncap = pool->cap ? pool->cap * 2 : 16;
        StrLitEntry *narr = (StrLitEntry *)realloc(pool->items, ncap * sizeof(StrLitEntry));
        if (!narr) return -1;
        pool->items = narr;
        pool->cap = ncap;
    }
    int idx = (int)pool->count++;
    pool->items[idx].data = data;
    pool->items[idx].len = len;
    return idx;
}

static int pool_find_str(const StrLitPool *pool, const char *data, size_t len) {
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i].len == len &&
            (len == 0 || memcmp(pool->items[i].data, data, len) == 0)) {
            return (int)i;
        }
    }
    return -1;
}

static void collect_strings(const IRModule *mod, StrLitPool *pool) {
    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *f = &mod->funcs[fi];
        if (f->is_extern) continue;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead) continue;
            if (in->src1.kind == OP_IMM_STR) {
                pool_add_str(pool, in->src1.as.imm_str.data, in->src1.as.imm_str.len);
            }
            if (in->src2.kind == OP_IMM_STR) {
                pool_add_str(pool, in->src2.as.imm_str.data, in->src2.as.imm_str.len);
            }
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_IMM_STR) {
                    pool_add_str(pool, in->args[k].as.imm_str.data, in->args[k].as.imm_str.len);
                }
            }
        }
    }
}

typedef struct {
    size_t *local_rbp_off;
    size_t *temp_rbp_off;
    size_t  frame_size;
} FrameLayout;

static void emit_load_mem(FILE *out, const char *reg64, const char *mem_expr, IRType t) {
    size_t sz = ir_type_size(t);
    bool unsig = is_unsigned_type(t);
    if (sz == 1) {
        if (unsig) {
            fprintf(out, "    movzx %s, byte ptr [%s]\n", reg32_of(reg64), mem_expr);
        } else {
            fprintf(out, "    movsx %s, byte ptr [%s]\n", reg64, mem_expr);
        }
    } else if (sz == 2) {
        if (unsig) {
            fprintf(out, "    movzx %s, word ptr [%s]\n", reg32_of(reg64), mem_expr);
        } else {
            fprintf(out, "    movsx %s, word ptr [%s]\n", reg64, mem_expr);
        }
    } else if (sz == 4) {
        if (unsig) {
            fprintf(out, "    mov %s, dword ptr [%s]\n", reg32_of(reg64), mem_expr);
        } else {
            fprintf(out, "    movsxd %s, dword ptr [%s]\n", reg64, mem_expr);
        }
    } else {
        fprintf(out, "    mov %s, qword ptr [%s]\n", reg64, mem_expr);
    }
}

static void emit_store_mem(FILE *out, const char *mem_expr, const char *reg64, size_t sz) {
    if (sz == 1) {
        fprintf(out, "    mov byte ptr [%s], %s\n", mem_expr, reg8_of(reg64));
    } else if (sz == 2) {
        fprintf(out, "    mov word ptr [%s], %s\n", mem_expr, reg16_of(reg64));
    } else if (sz == 4) {
        fprintf(out, "    mov dword ptr [%s], %s\n", mem_expr, reg32_of(reg64));
    } else {
        fprintf(out, "    mov qword ptr [%s], %s\n", mem_expr, reg64);
    }
}

static void emit_load_op(FILE *out, const IROperand *op, const char *reg64,
                         const IRFunc *f, const FrameLayout *fl,
                         const StrLitPool *pool) {
    char mem[128];
    switch (op->kind) {
        case OP_IMM_INT: {
            int64_t v = op->as.imm_int;
            if (v == 0) {
                fprintf(out, "    xor %s, %s\n", reg32_of(reg64), reg32_of(reg64));
            } else if (v >= INT32_MIN && v <= INT32_MAX) {
                fprintf(out, "    mov %s, %lld\n", reg64, (long long)v);
            } else {
                fprintf(out, "    movabs %s, %lld\n", reg64, (long long)v);
            }
            break;
        }
        case OP_TEMP: {
            size_t off = fl->temp_rbp_off[op->as.temp_id];
            fprintf(out, "    mov %s, qword ptr [rbp - %zu]\n", reg64, off);
            break;
        }
        case OP_LOCAL: {
            int id = op->as.local_id;
            size_t off = fl->local_rbp_off[id];
            IRType lt = (id >= 0 && (size_t)id < f->local_count) ? f->local_types[id] : op->type;
            snprintf(mem, sizeof(mem), "rbp - %zu", off);
            emit_load_mem(out, reg64, mem, lt);
            break;
        }
        case OP_GLOBAL: {
            snprintf(mem, sizeof(mem), "rip + %s", op->as.global_name);
            emit_load_mem(out, reg64, mem, op->type);
            break;
        }
        case OP_IMM_STR: {
            int sid = pool_find_str(pool, op->as.imm_str.data, op->as.imm_str.len);
            fprintf(out, "    lea %s, [rip + .Lstr_%d]\n", reg64, sid);
            break;
        }
        default:
            fprintf(out, "    xor %s, %s\n", reg32_of(reg64), reg32_of(reg64));
            break;
    }
}

static void emit_store_op(FILE *out, const IROperand *dst, const char *reg64,
                          const IRFunc *f, const FrameLayout *fl) {
    char mem[128];
    if (dst->kind == OP_TEMP) {
        size_t off = fl->temp_rbp_off[dst->as.temp_id];
        fprintf(out, "    mov qword ptr [rbp - %zu], %s\n", off, reg64);
    } else if (dst->kind == OP_LOCAL) {
        int id = dst->as.local_id;
        size_t off = fl->local_rbp_off[id];
        size_t sz = (id >= 0 && (size_t)id < f->local_count && f->local_sizes[id] > 0)
                    ? f->local_sizes[id]
                    : ir_type_size(dst->type);
        snprintf(mem, sizeof(mem), "rbp - %zu", off);
        emit_store_mem(out, mem, reg64, sz);
    } else if (dst->kind == OP_GLOBAL) {
        snprintf(mem, sizeof(mem), "rip + %s", dst->as.global_name);
        emit_store_mem(out, mem, reg64, ir_type_size(dst->type));
    }
}

static const char *cmp_cc(IROp op, bool unsig) {
    switch (op) {
        case IR_CMP_EQ: return "e";
        case IR_CMP_NE: return "ne";
        case IR_CMP_LT: return unsig ? "b" : "l";
        case IR_CMP_LE: return unsig ? "be" : "le";
        case IR_CMP_GT: return unsig ? "a" : "g";
        case IR_CMP_GE: return unsig ? "ae" : "ge";
        default:        return "e";
    }
}

bool codegen_x64(const IRModule *mod, const CompilerOptions *opts, const char *asm_path) {
    if (!mod || !opts || !asm_path) return false;

    FILE *out = fopen(asm_path, "wb");
    if (!out) return false;

    RocaTarget target = opts->target;
    if (target == TARGET_HOST) {
#ifdef _WIN32
        target = TARGET_WIN_X64;
#else
        target = TARGET_LINUX_X64;
#endif
    }
    bool is_win64 = (target == TARGET_WIN_X64);
    bool is_elf = !is_win64;

    StrLitPool pool;
    memset(&pool, 0, sizeof(pool));
    collect_strings(mod, &pool);

    fprintf(out, ".intel_syntax noprefix\n\n");

    /* String literalleri */
    if (pool.count > 0) {
        if (is_win64) {
            fprintf(out, ".section .rdata,\"dr\"\n");
        } else {
            fprintf(out, ".section .rodata\n");
        }
        for (size_t i = 0; i < pool.count; i++) {
            fprintf(out, ".Lstr_%zu:\n    .byte ", i);
            for (size_t j = 0; j < pool.items[i].len; j++) {
                fprintf(out, "%u, ", (unsigned char)pool.items[i].data[j]);
            }
            fprintf(out, "0\n");
        }
        fprintf(out, "\n");
    }

    /* Globaller */
    if (mod->global_count > 0) {
        for (size_t i = 0; i < mod->global_count; i++) {
            const IRGlobal *g = &mod->globals[i];
            if (g->section) {
                fprintf(out, ".section %s\n", g->section);
            } else if (g->is_const) {
                if (is_win64) {
                    fprintf(out, ".section .rdata,\"dr\"\n");
                } else {
                    fprintf(out, ".section .rodata\n");
                }
            } else if (g->has_init && g->init_int != 0) {
                fprintf(out, ".data\n");
            } else {
                fprintf(out, ".bss\n");
            }

            size_t al = g->align > 0 ? g->align : 8;
            size_t sz = g->size > 0 ? g->size : 8;
            fprintf(out, ".balign %zu\n", al);
            fprintf(out, ".globl %s\n", g->name);
            fprintf(out, "%s:\n", g->name);

            if (g->has_init && g->init_int != 0) {
                if (sz == 1) {
                    fprintf(out, "    .byte %lld\n", (long long)g->init_int);
                } else if (sz == 2) {
                    fprintf(out, "    .word %lld\n", (long long)g->init_int);
                } else if (sz == 4) {
                    fprintf(out, "    .long %lld\n", (long long)g->init_int);
                } else {
                    fprintf(out, "    .quad %lld\n", (long long)g->init_int);
                    if (sz > 8) {
                        fprintf(out, "    .zero %zu\n", sz - 8);
                    }
                }
            } else {
                fprintf(out, "    .zero %zu\n", sz);
            }
            fprintf(out, "\n");
        }
    }

    /* Kod bolumu */
    fprintf(out, ".text\n");

    static const char *const win64_regs[4] = {"rcx", "rdx", "r8", "r9"};
    static const char *const sysv_regs[6]  = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    const char *const *arg_regs = is_win64 ? win64_regs : sysv_regs;
    size_t reg_limit = is_win64 ? 4 : 6;

    for (size_t fi = 0; fi < mod->func_count; fi++) {
        const IRFunc *f = &mod->funcs[fi];
        if (f->is_extern) continue;

        FrameLayout fl;
        memset(&fl, 0, sizeof(fl));
        fl.local_rbp_off = f->local_count ? (size_t *)calloc(f->local_count, sizeof(size_t)) : NULL;
        fl.temp_rbp_off = f->next_temp_id > 0 ? (size_t *)calloc((size_t)f->next_temp_id, sizeof(size_t)) : NULL;

        size_t locals_size = 0;
        for (size_t li = 0; li < f->local_count; li++) {
            size_t sz = f->local_sizes[li] > 0 ? f->local_sizes[li] : 8;
            size_t end_off = f->local_offsets[li] + sz;
            fl.local_rbp_off[li] = end_off;
            if (end_off > locals_size) locals_size = end_off;
        }
        locals_size = cg_align_up(locals_size, 8);

        for (int ti = 0; ti < f->next_temp_id; ti++) {
            fl.temp_rbp_off[ti] = locals_size + (size_t)(ti + 1) * 8;
        }
        size_t temps_size = (size_t)(f->next_temp_id > 0 ? f->next_temp_id : 0) * 8;

        size_t max_call_args = 0;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (!in->dead && in->op == IR_CALL && in->arg_count > max_call_args) {
                max_call_args = in->arg_count;
            }
        }
        size_t out_arg_space = 0;
        if (is_win64) {
            out_arg_space = 32 + (max_call_args > 4 ? (max_call_args - 4) * 8 : 0);
        } else {
            out_arg_space = (max_call_args > 6 ? (max_call_args - 6) * 8 : 0);
        }

        fl.frame_size = cg_align_up(locals_size + temps_size + out_arg_space, 16);

        fprintf(out, ".globl %s\n", f->name);
#ifndef _WIN32
        if (is_elf) {
            fprintf(out, ".type %s, @function\n", f->name);
        }
#else
        (void)is_elf;
#endif
        fprintf(out, "%s:\n", f->name);
        fprintf(out, "    push rbp\n");
        fprintf(out, "    mov rbp, rsp\n");
        if (fl.frame_size > 0) {
            fprintf(out, "    sub rsp, %zu\n", fl.frame_size);
        }

        /* Parametreleri stack yuvalarina kaydet */
        for (size_t pi = 0; pi < f->param_count && pi < f->local_count; pi++) {
            char mem[64];
            size_t sz = f->local_sizes[pi] > 0 ? f->local_sizes[pi] : 8;
            snprintf(mem, sizeof(mem), "rbp - %zu", fl.local_rbp_off[pi]);
            if (pi < reg_limit) {
                emit_store_mem(out, mem, arg_regs[pi], sz);
            } else {
                size_t caller_off = (is_win64 ? 48 : 16) + (pi - reg_limit) * 8;
                fprintf(out, "    mov rax, qword ptr [rbp + %zu]\n", caller_off);
                emit_store_mem(out, mem, "rax", sz);
            }
        }

        bool last_was_ret = false;
        for (size_t ii = 0; ii < f->instr_count; ii++) {
            const IRInstr *in = &f->instrs[ii];
            if (in->dead) continue;
            last_was_ret = (in->op == IR_RET);

            switch (in->op) {
                case IR_NOP:
                    break;

                case IR_LABEL:
                    fprintf(out, ".L%zu_%d:\n", fi, in->dst.as.label_id);
                    break;

                case IR_JMP:
                    fprintf(out, "    jmp .L%zu_%d\n", fi, in->dst.as.label_id);
                    break;

                case IR_JZ:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    fprintf(out, "    test rax, rax\n");
                    fprintf(out, "    jz .L%zu_%d\n", fi, in->dst.as.label_id);
                    break;

                case IR_JNZ:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    fprintf(out, "    test rax, rax\n");
                    fprintf(out, "    jnz .L%zu_%d\n", fi, in->dst.as.label_id);
                    break;

                case IR_MOV:
                    if (in->dst.kind == OP_LOCAL && in->src1.kind == OP_LOCAL &&
                        in->dst.as.local_id >= 0 && (size_t)in->dst.as.local_id < f->local_count &&
                        f->local_sizes[in->dst.as.local_id] > 8) {
                        size_t sz = f->local_sizes[in->dst.as.local_id];
                        size_t dst_off = fl.local_rbp_off[in->dst.as.local_id];
                        size_t src_off = fl.local_rbp_off[in->src1.as.local_id];
                        size_t copied = 0;
                        while (copied + 8 <= sz) {
                            fprintf(out, "    mov rax, qword ptr [rbp - %zu]\n", src_off - copied);
                            fprintf(out, "    mov qword ptr [rbp - %zu], rax\n", dst_off - copied);
                            copied += 8;
                        }
                        while (copied < sz) {
                            fprintf(out, "    mov al, byte ptr [rbp - %zu]\n", src_off - copied);
                            fprintf(out, "    mov byte ptr [rbp - %zu], al\n", dst_off - copied);
                            copied += 1;
                        }
                    } else {
                        emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                        emit_store_op(out, &in->dst, "rax", f, &fl);
                    }
                    break;

                case IR_ADD:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    add rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_SUB:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    sub rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_MUL:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    imul rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_DIV:
                case IR_MOD:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    if (is_unsigned_type(in->type)) {
                        fprintf(out, "    xor edx, edx\n");
                        fprintf(out, "    div rcx\n");
                    } else {
                        fprintf(out, "    cqo\n");
                        fprintf(out, "    idiv rcx\n");
                    }
                    if (in->op == IR_MOD) {
                        fprintf(out, "    mov rax, rdx\n");
                    }
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_AND:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    and rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_OR:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    or rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_XOR:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    xor rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_SHL:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    shl rax, cl\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_SHR:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    if (is_unsigned_type(in->type)) {
                        fprintf(out, "    shr rax, cl\n");
                    } else {
                        fprintf(out, "    sar rax, cl\n");
                    }
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_NEG:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    fprintf(out, "    neg rax\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_BITNOT:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    fprintf(out, "    not rax\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_NOT:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    fprintf(out, "    test rax, rax\n");
                    fprintf(out, "    sete al\n");
                    fprintf(out, "    movzx rax, al\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_CMP_EQ:
                case IR_CMP_NE:
                case IR_CMP_LT:
                case IR_CMP_LE:
                case IR_CMP_GT:
                case IR_CMP_GE: {
                    bool unsig = is_unsigned_type(in->src1.type) || is_unsigned_type(in->src2.type);
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    cmp rax, rcx\n");
                    fprintf(out, "    set%s al\n", cmp_cc(in->op, unsig));
                    fprintf(out, "    movzx rax, al\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;
                }

                case IR_LOAD:
                    emit_load_op(out, &in->src1, "rcx", f, &fl, &pool);
                    emit_load_mem(out, "rax", "rcx", in->type);
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_STORE:
                    emit_load_op(out, &in->dst, "rcx", f, &fl, &pool);
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_store_mem(out, "rcx", "rax", ir_type_size(in->type));
                    break;

                case IR_ADDR_OF:
                    if (in->src1.kind == OP_LOCAL) {
                        size_t off = fl.local_rbp_off[in->src1.as.local_id];
                        fprintf(out, "    lea rax, [rbp - %zu]\n", off);
                    } else if (in->src1.kind == OP_GLOBAL) {
                        fprintf(out, "    lea rax, [rip + %s]\n", in->src1.as.global_name);
                    } else {
                        fprintf(out, "    xor eax, eax\n");
                    }
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_GEP:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    emit_load_op(out, &in->src2, "rcx", f, &fl, &pool);
                    fprintf(out, "    add rax, rcx\n");
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_CAST:
                    emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    switch (in->type) {
                        case IR_I8:
                            fprintf(out, "    movsx rax, al\n");
                            break;
                        case IR_U8:
                        case IR_BOOL:
                            fprintf(out, "    movzx eax, al\n");
                            break;
                        case IR_I16:
                            fprintf(out, "    movsx rax, ax\n");
                            break;
                        case IR_U16:
                            fprintf(out, "    movzx eax, ax\n");
                            break;
                        case IR_I32:
                            fprintf(out, "    movsxd rax, eax\n");
                            break;
                        case IR_U32:
                            fprintf(out, "    mov eax, eax\n");
                            break;
                        default:
                            break;
                    }
                    emit_store_op(out, &in->dst, "rax", f, &fl);
                    break;

                case IR_CALL: {
                    /* Stack argumanlari (limit ustu) */
                    for (size_t k = reg_limit; k < in->arg_count; k++) {
                        size_t stack_off = (is_win64 ? 32 : 0) + (k - reg_limit) * 8;
                        emit_load_op(out, &in->args[k], "rax", f, &fl, &pool);
                        fprintf(out, "    mov qword ptr [rsp + %zu], rax\n", stack_off);
                    }
                    /* Register argumanlari */
                    size_t reg_args = in->arg_count < reg_limit ? in->arg_count : reg_limit;
                    for (size_t k = 0; k < reg_args; k++) {
                        emit_load_op(out, &in->args[k], arg_regs[k], f, &fl, &pool);
                    }
                    fprintf(out, "    call %s\n", in->call_name);
                    if (in->dst.kind != OP_NONE) {
                        emit_store_op(out, &in->dst, "rax", f, &fl);
                    }
                    break;
                }

                case IR_RET:
                    if (in->src1.kind != OP_NONE) {
                        emit_load_op(out, &in->src1, "rax", f, &fl, &pool);
                    }
                    fprintf(out, "    mov rsp, rbp\n");
                    fprintf(out, "    pop rbp\n");
                    fprintf(out, "    ret\n");
                    break;

                case IR_ASM:
                    if (in->asm_text && in->asm_text[0] != '\0') {
                        fprintf(out, "    %s\n", in->asm_text);
                    }
                    break;
            }
        }

        if (!last_was_ret) {
            fprintf(out, "    mov rsp, rbp\n");
            fprintf(out, "    pop rbp\n");
            fprintf(out, "    ret\n");
        }
        fprintf(out, "\n");

        free(fl.local_rbp_off);
        free(fl.temp_rbp_off);
    }

    free(pool.items);
    fclose(out);
    return true;
}
