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

void opt_run(IRModule *mod, int opt_level) {
    if (!mod || opt_level <= 0) return;

    for (size_t i = 0; i < mod->func_count; i++) {
        IRFunc *f = &mod->funcs[i];
        if (f->is_extern || f->instr_count == 0) continue;

        if (opt_level >= 1) {
            for (int iter = 0; iter < 4; iter++) {
                if (!opt_const_fold_and_prop(f)) break;
            }
        }

        if (opt_level >= 2) {
            opt_dce(f);
        }
    }
}
