#include "opt.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static bool is_unsigned_type(IRType t) {
    return t == IR_U8 || t == IR_U16 || t == IR_U32 ||
           t == IR_U64 || t == IR_PTR || t == IR_BOOL;
}

static IROperand make_imm_int(int64_t val, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_IMM_INT;
    op.type = type;
    op.as.imm_int = val;
    return op;
}

static IROperand make_none(void) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_NONE;
    op.type = IR_VOID;
    return op;
}

static IROperand make_local_op(int local_id, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_LOCAL;
    op.type = type;
    op.as.local_id = local_id;
    return op;
}

static IROperand make_label_op(int label_id) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_LABEL;
    op.type = IR_VOID;
    op.as.label_id = label_id;
    return op;
}

static char *opt_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, s, len + 1);
    return out;
}

static void free_op_if_heap(IROperand *op) {
    if (!op) return;
    if (op->kind == OP_GLOBAL) {
        free(op->as.global_name);
        op->as.global_name = NULL;
    } else if (op->kind == OP_IMM_STR) {
        free(op->as.imm_str.data);
        op->as.imm_str.data = NULL;
    }
}

static bool is_power_of_two(int64_t val, int *out_shift) {
    if (val <= 1) return false;
    uint64_t u = (uint64_t)val;
    if ((u & (u - 1)) != 0) return false;
    int shift = 0;
    while ((u >> shift) > 1) {
        shift++;
    }
    *out_shift = shift;
    return true;
}

static bool fold_binary_int(IROp op, IRType instr_type, IRType op_type,
                            int64_t a, int64_t b, int64_t *out) {
    bool unsig = is_unsigned_type(instr_type);
    bool cmp_unsig = is_unsigned_type(op_type);

    switch (op) {
        case IR_ADD:
            *out = (int64_t)((uint64_t)a + (uint64_t)b);
            return true;
        case IR_SUB:
            *out = (int64_t)((uint64_t)a - (uint64_t)b);
            return true;
        case IR_MUL:
            *out = (int64_t)((uint64_t)a * (uint64_t)b);
            return true;
        case IR_DIV:
            if (b == 0) return false;
            if (unsig) {
                *out = (int64_t)((uint64_t)a / (uint64_t)b);
            } else {
                if (a == INT64_MIN && b == -1) return false;
                *out = a / b;
            }
            return true;
        case IR_MOD:
            if (b == 0) return false;
            if (unsig) {
                *out = (int64_t)((uint64_t)a % (uint64_t)b);
            } else {
                if (a == INT64_MIN && b == -1) return false;
                *out = a % b;
            }
            return true;
        case IR_AND:
            *out = a & b;
            return true;
        case IR_OR:
            *out = a | b;
            return true;
        case IR_XOR:
            *out = a ^ b;
            return true;
        case IR_SHL:
            if (b < 0 || b >= 64) return false;
            *out = (int64_t)((uint64_t)a << (unsigned)b);
            return true;
        case IR_SHR:
            if (b < 0 || b >= 64) return false;
            if (unsig) {
                *out = (int64_t)((uint64_t)a >> (unsigned)b);
            } else {
                *out = a >> (unsigned)b;
            }
            return true;
        case IR_CMP_EQ:
            *out = (a == b) ? 1 : 0;
            return true;
        case IR_CMP_NE:
            *out = (a != b) ? 1 : 0;
            return true;
        case IR_CMP_LT:
            *out = (cmp_unsig ? ((uint64_t)a < (uint64_t)b) : (a < b)) ? 1 : 0;
            return true;
        case IR_CMP_LE:
            *out = (cmp_unsig ? ((uint64_t)a <= (uint64_t)b) : (a <= b)) ? 1 : 0;
            return true;
        case IR_CMP_GT:
            *out = (cmp_unsig ? ((uint64_t)a > (uint64_t)b) : (a > b)) ? 1 : 0;
            return true;
        case IR_CMP_GE:
            *out = (cmp_unsig ? ((uint64_t)a >= (uint64_t)b) : (a >= b)) ? 1 : 0;
            return true;
        default:
            return false;
    }
}

static bool fold_unary_int(IROp op, int64_t a, int64_t *out) {
    switch (op) {
        case IR_NEG:
            *out = (int64_t)(0ULL - (uint64_t)a);
            return true;
        case IR_NOT:
            *out = (a == 0) ? 1 : 0;
            return true;
        case IR_BITNOT:
            *out = ~a;
            return true;
        default:
            return false;
    }
}

static bool opt_const_fold_and_prop(IRFunc *f) {
    if (!f || f->instr_count == 0) return false;

    int num_temps = f->next_temp_id > 0 ? f->next_temp_id : 1;
    bool *has_const = (bool *)calloc((size_t)num_temps, sizeof(bool));
    int64_t *const_val = (int64_t *)calloc((size_t)num_temps, sizeof(int64_t));
    if (!has_const || !const_val) {
        free(has_const);
        free(const_val);
        return false;
    }

    bool changed = false;

    for (size_t i = 0; i < f->instr_count; i++) {
        IRInstr *in = &f->instrs[i];
        if (in->dead) continue;

        /* Temel blok sinirlari */
        if (in->op == IR_LABEL) {
            memset(has_const, 0, (size_t)num_temps * sizeof(bool));
            continue;
        }

        /* Kaynak operandlara sabit yayilimi (Constant Propagation) */
        if (in->src1.kind == OP_TEMP && in->src1.as.temp_id < num_temps &&
            has_const[in->src1.as.temp_id]) {
            in->src1 = make_imm_int(const_val[in->src1.as.temp_id], in->src1.type);
            changed = true;
        }
        if (in->src2.kind == OP_TEMP && in->src2.as.temp_id < num_temps &&
            has_const[in->src2.as.temp_id]) {
            in->src2 = make_imm_int(const_val[in->src2.as.temp_id], in->src2.type);
            changed = true;
        }
        if (in->args && in->arg_count > 0) {
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id < num_temps &&
                    has_const[in->args[k].as.temp_id]) {
                    in->args[k] = make_imm_int(const_val[in->args[k].as.temp_id], in->args[k].type);
                    changed = true;
                }
            }
        }

        /* Sabit katlama (Constant Folding) */
        if (in->src1.kind == OP_IMM_INT && in->src2.kind == OP_IMM_INT) {
            int64_t res = 0;
            IRType cmp_t = is_unsigned_type(in->src1.type) || is_unsigned_type(in->src2.type)
                           ? IR_U64 : IR_I64;
            if (fold_binary_int(in->op, in->type, cmp_t,
                                in->src1.as.imm_int, in->src2.as.imm_int, &res)) {
                in->op = IR_MOV;
                in->src1 = make_imm_int(res, in->dst.type);
                in->src2 = make_none();
                changed = true;
            }
        } else if (in->src1.kind == OP_IMM_INT && in->src2.kind == OP_NONE) {
            int64_t res = 0;
            if (fold_unary_int(in->op, in->src1.as.imm_int, &res)) {
                in->op = IR_MOV;
                in->src1 = make_imm_int(res, in->dst.type);
                changed = true;
            }
        }

        /* Cebirsel sadelestirme & Guc azaltma (Strength Reduction) */
        if (in->op == IR_ADD) {
            if (in->src2.kind == OP_IMM_INT && in->src2.as.imm_int == 0) {
                in->op = IR_MOV;
                in->src2 = make_none();
                changed = true;
            } else if (in->src1.kind == OP_IMM_INT && in->src1.as.imm_int == 0) {
                in->op = IR_MOV;
                in->src1 = in->src2;
                in->src2 = make_none();
                changed = true;
            }
        } else if (in->op == IR_SUB) {
            if (in->src2.kind == OP_IMM_INT && in->src2.as.imm_int == 0) {
                in->op = IR_MOV;
                in->src2 = make_none();
                changed = true;
            }
        } else if (in->op == IR_MUL) {
            int shift = 0;
            if (in->src2.kind == OP_IMM_INT && in->src2.as.imm_int == 1) {
                in->op = IR_MOV;
                in->src2 = make_none();
                changed = true;
            } else if (in->src1.kind == OP_IMM_INT && in->src1.as.imm_int == 1) {
                in->op = IR_MOV;
                in->src1 = in->src2;
                in->src2 = make_none();
                changed = true;
            } else if ((in->src2.kind == OP_IMM_INT && in->src2.as.imm_int == 0) ||
                       (in->src1.kind == OP_IMM_INT && in->src1.as.imm_int == 0)) {
                free_op_if_heap(&in->src1);
                free_op_if_heap(&in->src2);
                in->op = IR_MOV;
                in->src1 = make_imm_int(0, in->dst.type);
                in->src2 = make_none();
                changed = true;
            } else if (in->src2.kind == OP_IMM_INT && is_power_of_two(in->src2.as.imm_int, &shift)) {
                in->op = IR_SHL;
                in->src2 = make_imm_int(shift, IR_U64);
                changed = true;
            } else if (in->src1.kind == OP_IMM_INT && is_power_of_two(in->src1.as.imm_int, &shift)) {
                in->op = IR_SHL;
                in->src1 = in->src2;
                in->src2 = make_imm_int(shift, IR_U64);
                changed = true;
            }
        }

        /* Sabit tablosunu guncelle */
        if (in->op == IR_MOV && in->dst.kind == OP_TEMP && in->dst.as.temp_id < num_temps) {
            if (in->src1.kind == OP_IMM_INT) {
                has_const[in->dst.as.temp_id] = true;
                const_val[in->dst.as.temp_id] = in->src1.as.imm_int;
            } else {
                has_const[in->dst.as.temp_id] = false;
            }
        } else if (in->op != IR_STORE && in->dst.kind == OP_TEMP && in->dst.as.temp_id < num_temps) {
            has_const[in->dst.as.temp_id] = false;
        }

        /* Kontrol akisi / yan etki sinirlarinda sabit bilgisini sifirla */
        if (in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ ||
            in->op == IR_CALL || in->op == IR_RET || in->op == IR_ASM) {
            memset(has_const, 0, (size_t)num_temps * sizeof(bool));
        }
    }

    free(has_const);
    free(const_val);
    return changed;
}

static void opt_dce(IRFunc *f) {
    if (!f || f->instr_count == 0) return;

    /* 1. IR_JMP / IR_RET sonrasindaki erisilemez komutlari bir sonraki IR_LABEL'a kadar sil */
    bool unreachable = false;
    for (size_t i = 0; i < f->instr_count; i++) {
        IRInstr *in = &f->instrs[i];
        if (in->op == IR_LABEL) {
            unreachable = false;
            continue;
        }
        if (in->dead) continue;
        if (unreachable) {
            in->dead = true;
            continue;
        }
        if (in->op == IR_JMP || in->op == IR_RET) {
            unreachable = true;
        }
    }

    /* 2. Kullanilmayan OP_TEMP tanimlarini yinelemeli olarak temizle */
    int num_temps = f->next_temp_id > 0 ? f->next_temp_id : 1;
    int *uses = (int *)malloc((size_t)num_temps * sizeof(int));
    if (!uses) return;

    bool changed = true;
    while (changed) {
        changed = false;
        memset(uses, 0, (size_t)num_temps * sizeof(int));

        for (size_t i = 0; i < f->instr_count; i++) {
            const IRInstr *in = &f->instrs[i];
            if (in->dead) continue;

            if (in->src1.kind == OP_TEMP && in->src1.as.temp_id < num_temps) {
                uses[in->src1.as.temp_id]++;
            }
            if (in->src2.kind == OP_TEMP && in->src2.as.temp_id < num_temps) {
                uses[in->src2.as.temp_id]++;
            }
            if (in->op == IR_STORE && in->dst.kind == OP_TEMP && in->dst.as.temp_id < num_temps) {
                uses[in->dst.as.temp_id]++;
            }
            if (in->args) {
                for (size_t k = 0; k < in->arg_count; k++) {
                    if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id < num_temps) {
                        uses[in->args[k].as.temp_id]++;
                    }
                }
            }
        }

        for (size_t i = 0; i < f->instr_count; i++) {
            IRInstr *in = &f->instrs[i];
            if (in->dead || in->is_volatile) continue;

            if (in->op == IR_CALL || in->op == IR_ASM || in->op == IR_STORE ||
                in->op == IR_LABEL || in->op == IR_JMP || in->op == IR_JZ ||
                in->op == IR_JNZ || in->op == IR_RET) {
                continue;
            }

            if (in->dst.kind == OP_TEMP && in->dst.as.temp_id < num_temps) {
                if (uses[in->dst.as.temp_id] == 0) {
                    in->dead = true;
                    changed = true;
                }
            }
        }
    }

    free(uses);
}

static IROperand clone_operand(const IROperand *src, int temp_off, int label_off, int local_off) {
    IROperand op = *src;
    switch (op.kind) {
        case OP_TEMP:
            op.as.temp_id += temp_off;
            break;
        case OP_LABEL:
            op.as.label_id += label_off;
            break;
        case OP_LOCAL:
            op.as.local_id += local_off;
            break;
        case OP_GLOBAL:
            op.as.global_name = opt_strdup(src->as.global_name);
            break;
        case OP_IMM_STR:
            if (src->as.imm_str.data) {
                op.as.imm_str.data = (char *)malloc(src->as.imm_str.len + 1);
                if (op.as.imm_str.data) {
                    memcpy(op.as.imm_str.data, src->as.imm_str.data, src->as.imm_str.len + 1);
                }
            }
            break;
        default:
            break;
    }
    return op;
}

static void free_instr_fields(IRInstr *in) {
    if (!in) return;
    free_op_if_heap(&in->dst);
    free_op_if_heap(&in->src1);
    free_op_if_heap(&in->src2);
    free(in->call_name);
    in->call_name = NULL;
    free(in->asm_text);
    in->asm_text = NULL;
    for (size_t k = 0; k < in->arg_count; k++) {
        free_op_if_heap(&in->args[k]);
    }
    free(in->args);
    in->args = NULL;
    in->arg_count = 0;
}

static size_t opt_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
}

static IRFunc *find_func_by_name(IRModule *mod, const char *name) {
    if (!mod || !name) return NULL;
    for (size_t i = 0; i < mod->func_count; i++) {
        if (mod->funcs[i].name && strcmp(mod->funcs[i].name, name) == 0) {
            return &mod->funcs[i];
        }
    }
    return NULL;
}

static bool is_inlinable_func(const IRFunc *callee) {
    if (!callee || callee->is_extern || callee->instr_count == 0 || !callee->name) {
        return false;
    }

    size_t live_count = 0;
    bool has_call_or_asm = false;
    bool calls_self = false;

    for (size_t i = 0; i < callee->instr_count; i++) {
        const IRInstr *in = &callee->instrs[i];
        if (in->dead) continue;
        live_count++;
        if (in->op == IR_CALL) {
            has_call_or_asm = true;
            if (in->call_name && strcmp(in->call_name, callee->name) == 0) {
                calls_self = true;
            }
        } else if (in->op == IR_ASM) {
            has_call_or_asm = true;
        }
    }

    if (calls_self) return false;
    if (callee->is_inline) return true;
    return live_count <= 28 && !has_call_or_asm;
}

static bool append_callee_locals(IRFunc *caller, const IRFunc *callee, int *out_local_off) {
    *out_local_off = (int)caller->local_count;
    if (callee->local_count == 0) return true;

    size_t base_off = 0;
    for (size_t li = 0; li < caller->local_count; li++) {
        size_t sz = caller->local_sizes[li] > 0 ? caller->local_sizes[li] : 8;
        size_t end_off = caller->local_offsets[li] + sz;
        if (end_off > base_off) base_off = end_off;
    }
    base_off = opt_align_up(base_off, 16);

    size_t needed = caller->local_count + callee->local_count;
    if (needed > caller->local_cap) {
        size_t ncap = caller->local_cap ? caller->local_cap * 2 : 16;
        while (ncap < needed) ncap *= 2;
        size_t *nsizes = (size_t *)realloc(caller->local_sizes, ncap * sizeof(size_t));
        size_t *noffsets = (size_t *)realloc(caller->local_offsets, ncap * sizeof(size_t));
        IRType *ntypes = (IRType *)realloc(caller->local_types, ncap * sizeof(IRType));
        if (!nsizes || !noffsets || !ntypes) {
            if (nsizes) caller->local_sizes = nsizes;
            if (noffsets) caller->local_offsets = noffsets;
            if (ntypes) caller->local_types = ntypes;
            return false;
        }
        caller->local_sizes = nsizes;
        caller->local_offsets = noffsets;
        caller->local_types = ntypes;
        caller->local_cap = ncap;
    }

    for (size_t j = 0; j < callee->local_count; j++) {
        size_t dst_id = caller->local_count + j;
        caller->local_sizes[dst_id] = callee->local_sizes[j];
        caller->local_types[dst_id] = callee->local_types[j];
        caller->local_offsets[dst_id] = base_off + callee->local_offsets[j];
    }
    caller->local_count = needed;
    return true;
}

static bool push_instr(IRInstr **arr, size_t *count, size_t *cap, IRInstr in) {
    if (*count == *cap) {
        size_t ncap = *cap ? (*cap * 2) : 32;
        IRInstr *narr = (IRInstr *)realloc(*arr, ncap * sizeof(IRInstr));
        if (!narr) return false;
        *arr = narr;
        *cap = ncap;
    }
    (*arr)[(*count)++] = in;
    return true;
}

static bool inline_into_func(IRModule *mod, IRFunc *caller) {
    bool has_candidate = false;
    for (size_t i = 0; i < caller->instr_count; i++) {
        const IRInstr *in = &caller->instrs[i];
        if (!in->dead && in->op == IR_CALL && in->call_name) {
            IRFunc *callee = find_func_by_name(mod, in->call_name);
            if (callee && callee != caller &&
                in->arg_count == callee->param_count &&
                is_inlinable_func(callee)) {
                has_candidate = true;
                break;
            }
        }
    }
    if (!has_candidate) return false;

    IRInstr *out = NULL;
    size_t out_count = 0;
    size_t out_cap = 0;
    bool inlined_any = false;

    for (size_t i = 0; i < caller->instr_count; i++) {
        IRInstr *in = &caller->instrs[i];
        if (in->dead || in->op != IR_CALL || !in->call_name) {
            push_instr(&out, &out_count, &out_cap, *in);
            continue;
        }

        IRFunc *callee = find_func_by_name(mod, in->call_name);
        if (!callee || callee == caller ||
            in->arg_count != callee->param_count ||
            !is_inlinable_func(callee)) {
            push_instr(&out, &out_count, &out_cap, *in);
            continue;
        }

        int local_off = 0;
        if (!append_callee_locals(caller, callee, &local_off)) {
            push_instr(&out, &out_count, &out_cap, *in);
            continue;
        }

        int temp_off = caller->next_temp_id;
        caller->next_temp_id += callee->next_temp_id;

        int label_off = caller->next_label_id;
        int inline_end_label = label_off + callee->next_label_id;
        caller->next_label_id = inline_end_label + 1;

        for (size_t p = 0; p < callee->param_count; p++) {
            IRInstr mov;
            memset(&mov, 0, sizeof(mov));
            IRType pt = (p < callee->local_count) ? callee->local_types[p] : in->args[p].type;
            mov.op = IR_MOV;
            mov.type = pt;
            mov.dst = make_local_op(local_off + (int)p, pt);
            mov.src1 = clone_operand(&in->args[p], 0, 0, 0);
            mov.src2 = make_none();
            push_instr(&out, &out_count, &out_cap, mov);
        }

        for (size_t k = 0; k < callee->instr_count; k++) {
            const IRInstr *cin = &callee->instrs[k];
            if (cin->dead) continue;

            if (cin->op == IR_RET) {
                if (in->dst.kind != OP_NONE && cin->src1.kind != OP_NONE) {
                    IRInstr rmov;
                    memset(&rmov, 0, sizeof(rmov));
                    rmov.op = IR_MOV;
                    rmov.type = in->dst.type;
                    rmov.dst = clone_operand(&in->dst, 0, 0, 0);
                    rmov.src1 = clone_operand(&cin->src1, temp_off, label_off, local_off);
                    rmov.src2 = make_none();
                    push_instr(&out, &out_count, &out_cap, rmov);
                }

                IRInstr jmp;
                memset(&jmp, 0, sizeof(jmp));
                jmp.op = IR_JMP;
                jmp.type = IR_VOID;
                jmp.dst = make_label_op(inline_end_label);
                jmp.src1 = make_none();
                jmp.src2 = make_none();
                push_instr(&out, &out_count, &out_cap, jmp);
            } else {
                IRInstr cloned;
                memset(&cloned, 0, sizeof(cloned));
                cloned.op = cin->op;
                cloned.type = cin->type;
                cloned.dst = clone_operand(&cin->dst, temp_off, label_off, local_off);
                cloned.src1 = clone_operand(&cin->src1, temp_off, label_off, local_off);
                cloned.src2 = clone_operand(&cin->src2, temp_off, label_off, local_off);
                cloned.call_name = opt_strdup(cin->call_name);
                cloned.asm_text = opt_strdup(cin->asm_text);
                cloned.is_volatile = cin->is_volatile;
                cloned.arg_count = cin->arg_count;
                if (cin->arg_count > 0 && cin->args) {
                    cloned.args = (IROperand *)calloc(cin->arg_count, sizeof(IROperand));
                    if (cloned.args) {
                        for (size_t a = 0; a < cin->arg_count; a++) {
                            cloned.args[a] = clone_operand(&cin->args[a], temp_off, label_off, local_off);
                        }
                    }
                }
                push_instr(&out, &out_count, &out_cap, cloned);
            }
        }

        IRInstr end_lbl;
        memset(&end_lbl, 0, sizeof(end_lbl));
        end_lbl.op = IR_LABEL;
        end_lbl.type = IR_VOID;
        end_lbl.dst = make_label_op(inline_end_label);
        end_lbl.src1 = make_none();
        end_lbl.src2 = make_none();
        push_instr(&out, &out_count, &out_cap, end_lbl);

        free_instr_fields(in);
        inlined_any = true;
    }

    free(caller->instrs);
    caller->instrs = out;
    caller->instr_count = out_count;
    caller->instr_cap = out_cap;
    return inlined_any;
}

static void opt_inline_functions(IRModule *mod) {
    if (!mod) return;
    for (int pass = 0; pass < 2; pass++) {
        bool changed = false;
        for (size_t i = 0; i < mod->func_count; i++) {
            IRFunc *caller = &mod->funcs[i];
            if (caller->is_extern || caller->instr_count == 0) continue;
            if (inline_into_func(mod, caller)) {
                changed = true;
            }
        }
        if (!changed) break;
    }
}

static void opt_copy_prop_func(IRFunc *f) {
    if (!f || f->instr_count == 0) return;

    int num_temps = f->next_temp_id > 0 ? f->next_temp_id : 1;
    int *copy_of = (int *)malloc((size_t)num_temps * sizeof(int));
    if (!copy_of) return;
    for (int t = 0; t < num_temps; t++) copy_of[t] = -1;

    for (size_t i = 0; i < f->instr_count; i++) {
        IRInstr *in = &f->instrs[i];
        if (in->dead) continue;

        if (in->op == IR_LABEL) {
            for (int t = 0; t < num_temps; t++) copy_of[t] = -1;
            continue;
        }

        if (in->src1.kind == OP_TEMP && in->src1.as.temp_id >= 0 &&
            in->src1.as.temp_id < num_temps && copy_of[in->src1.as.temp_id] >= 0) {
            in->src1.as.temp_id = copy_of[in->src1.as.temp_id];
        }
        if (in->src2.kind == OP_TEMP && in->src2.as.temp_id >= 0 &&
            in->src2.as.temp_id < num_temps && copy_of[in->src2.as.temp_id] >= 0) {
            in->src2.as.temp_id = copy_of[in->src2.as.temp_id];
        }
        if (in->op == IR_STORE && in->dst.kind == OP_TEMP &&
            in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps &&
            copy_of[in->dst.as.temp_id] >= 0) {
            in->dst.as.temp_id = copy_of[in->dst.as.temp_id];
        }
        if (in->args && in->arg_count > 0) {
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id >= 0 &&
                    in->args[k].as.temp_id < num_temps && copy_of[in->args[k].as.temp_id] >= 0) {
                    in->args[k].as.temp_id = copy_of[in->args[k].as.temp_id];
                }
            }
        }

        if (in->op == IR_MOV && in->dst.kind == OP_TEMP && in->src1.kind == OP_TEMP &&
            in->dst.as.temp_id == in->src1.as.temp_id) {
            in->dead = true;
            continue;
        }

        if (in->op != IR_STORE && in->dst.kind == OP_TEMP &&
            in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps) {
            int dst_id = in->dst.as.temp_id;
            for (int t = 0; t < num_temps; t++) {
                if (copy_of[t] == dst_id) copy_of[t] = -1;
            }
            copy_of[dst_id] = -1;

            if (in->op == IR_MOV && in->src1.kind == OP_TEMP &&
                in->src1.as.temp_id >= 0 && in->src1.as.temp_id < num_temps &&
                in->src1.as.temp_id != dst_id) {
                copy_of[dst_id] = in->src1.as.temp_id;
            }
        }

        if (in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ ||
            in->op == IR_CALL || in->op == IR_RET || in->op == IR_ASM) {
            for (int t = 0; t < num_temps; t++) copy_of[t] = -1;
        }
    }

    free(copy_of);
}

static void opt_copy_prop(IRModule *mod) {
    if (!mod) return;
    for (size_t i = 0; i < mod->func_count; i++) {
        IRFunc *f = &mod->funcs[i];
        if (f->is_extern || f->instr_count == 0) continue;

        opt_copy_prop_func(f);
        for (int iter = 0; iter < 4; iter++) {
            if (!opt_const_fold_and_prop(f)) break;
        }
        opt_dce(f);
    }
}

void opt_run(IRModule *mod, int opt_level) {
    if (!mod || opt_level <= 0) return;

    if (opt_level >= 2) {
        opt_inline_functions(mod);
    }

    for (size_t i = 0; i < mod->func_count; i++) {
        IRFunc *f = &mod->funcs[i];
        if (f->is_extern || f->instr_count == 0) continue;

        if (opt_level >= 1) {
            for (int iter = 0; iter < 4; iter++) {
                if (!opt_const_fold_and_prop(f)) break;
            }
        }
    }

    if (opt_level >= 2) {
        opt_copy_prop(mod);
    }
}
