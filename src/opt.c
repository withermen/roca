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

static IROperand make_imm_float(double val, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_IMM_FLOAT;
    op.type = type;
    op.as.imm_float = val;
    return op;
}

static IROperand make_temp_op(int temp_id, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_TEMP;
    op.type = type;
    op.as.temp_id = temp_id;
    return op;
}

static bool is_float_ir_type(IRType t) {
    return t == IR_F32 || t == IR_F64;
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

static bool is_mod2_safe_temp_uses(const IRFunc *f, int temp_id) {
    if (temp_id < 0) return false;
    int defs = 0;
    for (size_t i = 0; i < f->instr_count; i++) {
        const IRInstr *in = &f->instrs[i];
        if (in->dead) continue;
        if (in->op != IR_STORE && in->dst.kind == OP_TEMP && in->dst.as.temp_id == temp_id) {
            defs++;
            if (defs > 1) return false;
        }
    }
    for (size_t i = 0; i < f->instr_count; i++) {
        const IRInstr *in = &f->instrs[i];
        if (in->dead) continue;

        bool used_s1 = (in->src1.kind == OP_TEMP && in->src1.as.temp_id == temp_id);
        bool used_s2 = (in->src2.kind == OP_TEMP && in->src2.as.temp_id == temp_id);
        bool used_dst = (in->op == IR_STORE && in->dst.kind == OP_TEMP && in->dst.as.temp_id == temp_id);
        bool used_arg = false;
        if (in->args) {
            for (size_t k = 0; k < in->arg_count; k++) {
                if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id == temp_id) {
                    used_arg = true;
                    break;
                }
            }
        }
        if (!used_s1 && !used_s2 && !used_dst && !used_arg) continue;
        if (used_dst || used_arg) return false;

        if (in->op == IR_JZ || in->op == IR_JNZ || in->op == IR_NOT) {
            if (!used_s1 || used_s2) return false;
        } else if (in->op == IR_CMP_EQ || in->op == IR_CMP_NE) {
            if (used_s1 && !used_s2) {
                if (in->src2.kind != OP_IMM_INT || in->src2.as.imm_int != 0) return false;
            } else if (used_s2 && !used_s1) {
                if (in->src1.kind != OP_IMM_INT || in->src1.as.imm_int != 0) return false;
            } else {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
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
        } else if (in->op == IR_MOD) {
            if (in->src2.kind == OP_IMM_INT && in->src2.as.imm_int == 2) {
                if (is_unsigned_type(in->type) ||
                    (in->dst.kind == OP_TEMP && is_mod2_safe_temp_uses(f, in->dst.as.temp_id))) {
                    in->op = IR_AND;
                    in->src2 = make_imm_int(1, in->src2.type);
                    changed = true;
                }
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
            in->op == IR_CALL || in->op == IR_CALL_INDIRECT ||
            in->op == IR_RET || in->op == IR_ASM) {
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

            if (in->src1.kind == OP_TEMP && in->src1.as.temp_id >= 0 && in->src1.as.temp_id < num_temps) {
                uses[in->src1.as.temp_id]++;
            }
            if (in->src2.kind == OP_TEMP && in->src2.as.temp_id >= 0 && in->src2.as.temp_id < num_temps) {
                uses[in->src2.as.temp_id]++;
            }
            if (in->op == IR_STORE && in->dst.kind == OP_TEMP && in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps) {
                uses[in->dst.as.temp_id]++;
            }
            if (in->args) {
                for (size_t k = 0; k < in->arg_count; k++) {
                    if (in->args[k].kind == OP_TEMP && in->args[k].as.temp_id >= 0 && in->args[k].as.temp_id < num_temps) {
                        uses[in->args[k].as.temp_id]++;
                    }
                }
            }
        }

        for (size_t i = 0; i < f->instr_count; i++) {
            IRInstr *in = &f->instrs[i];
            if (in->dead || in->is_volatile) continue;

            if (in->op == IR_CALL || in->op == IR_CALL_INDIRECT || in->op == IR_ASM ||
                in->op == IR_STORE || in->op == IR_LABEL || in->op == IR_JMP ||
                in->op == IR_JZ || in->op == IR_JNZ || in->op == IR_RET) {
                continue;
            }

            if (in->dst.kind == OP_TEMP && in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps) {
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
        } else if (in->op == IR_CALL_INDIRECT || in->op == IR_ASM) {
            has_call_or_asm = true;
        }
    }

    if (calls_self) return false;
    if (callee->is_inline) return true;
    return live_count <= 48 && !has_call_or_asm;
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
            !is_inlinable_func(callee) ||
            out_count > 4096 ||
            caller->next_temp_id > 8192 ||
            callee->next_temp_id < 0 ||
            callee->next_temp_id > 1024 ||
            caller->next_label_id > 8192 ||
            callee->next_label_id < 0 ||
            callee->next_label_id > 1024) {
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
            in->op == IR_CALL || in->op == IR_CALL_INDIRECT ||
            in->op == IR_RET || in->op == IR_ASM) {
            for (int t = 0; t < num_temps; t++) copy_of[t] = -1;
        }
    }

    free(copy_of);
}

static IRInstr clone_instr_with_offsets(const IRInstr *cin, int temp_off, int label_off, int local_off) {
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
    return cloned;
}

static size_t next_live_instr(const IRFunc *f, size_t idx) {
    for (size_t j = idx + 1; j < f->instr_count; j++) {
        if (!f->instrs[j].dead) return j;
    }
    return f->instr_count;
}

static int alloc_opt_local(IRFunc *f, IRType type) {
    size_t base_off = 0;
    for (size_t li = 0; li < f->local_count; li++) {
        size_t sz = f->local_sizes[li] > 0 ? f->local_sizes[li] : 8;
        size_t end_off = f->local_offsets[li] + sz;
        if (end_off > base_off) base_off = end_off;
    }
    base_off = opt_align_up(base_off, 8);
    if (f->local_count == f->local_cap) {
        size_t ncap = f->local_cap ? f->local_cap * 2 : 16;
        size_t *nsizes = (size_t *)realloc(f->local_sizes, ncap * sizeof(size_t));
        size_t *noffsets = (size_t *)realloc(f->local_offsets, ncap * sizeof(size_t));
        IRType *ntypes = (IRType *)realloc(f->local_types, ncap * sizeof(IRType));
        if (!nsizes || !noffsets || !ntypes) {
            if (nsizes) f->local_sizes = nsizes;
            if (noffsets) f->local_offsets = noffsets;
            if (ntypes) f->local_types = ntypes;
            return -1;
        }
        f->local_sizes = nsizes;
        f->local_offsets = noffsets;
        f->local_types = ntypes;
        f->local_cap = ncap;
    }
    int id = (int)f->local_count;
    f->local_sizes[id] = 8;
    f->local_offsets[id] = base_off;
    f->local_types[id] = type;
    f->local_count++;
    return id;
}

static void emit_tail_jump(IRFunc *f, const IRInstr *call_in, int loop_lbl,
                           IRInstr **out, size_t *out_count, size_t *out_cap) {
    size_t argc = call_in->arg_count;
    int *tmp_ids = NULL;
    if (argc > 0) {
        tmp_ids = (int *)malloc(argc * sizeof(int));
        for (size_t p = 0; p < argc; p++) {
            tmp_ids[p] = f->next_temp_id++;
            IRType pt = (p < f->local_count) ? f->local_types[p] : call_in->args[p].type;
            IRInstr mov;
            memset(&mov, 0, sizeof(mov));
            mov.op = IR_MOV;
            mov.type = pt;
            mov.dst = make_temp_op(tmp_ids[p], pt);
            mov.src1 = clone_operand(&call_in->args[p], 0, 0, 0);
            mov.src2 = make_none();
            push_instr(out, out_count, out_cap, mov);
        }
        for (size_t p = 0; p < argc; p++) {
            IRType pt = (p < f->local_count) ? f->local_types[p] : call_in->args[p].type;
            IRInstr mov;
            memset(&mov, 0, sizeof(mov));
            mov.op = IR_MOV;
            mov.type = pt;
            mov.dst = make_local_op((int)p, pt);
            mov.src1 = make_temp_op(tmp_ids[p], pt);
            mov.src2 = make_none();
            push_instr(out, out_count, out_cap, mov);
        }
        free(tmp_ids);
    }
    IRInstr jmp;
    memset(&jmp, 0, sizeof(jmp));
    jmp.op = IR_JMP;
    jmp.type = IR_VOID;
    jmp.dst = make_label_op(loop_lbl);
    jmp.src1 = make_none();
    jmp.src2 = make_none();
    push_instr(out, out_count, out_cap, jmp);
}

static void opt_tail_recursion(IRFunc *f) {
    if (!f || f->is_extern || !f->name || f->instr_count == 0) return;

    typedef enum {
        TR_NONE = 0,
        TR_TAIL,
        TR_BIN_FIRST,
        TR_BIN_SECOND,
        TR_SKIP
    } TRTag;

    TRTag *tags = (TRTag *)calloc(f->instr_count, sizeof(TRTag));
    if (!tags) return;

    bool has_tail = false;
    bool has_bin = false;
    bool allow_bin = (f->return_type != IR_VOID && f->return_type != IR_BOOL && f->return_type != IR_PTR);

    for (size_t i = 0; i < f->instr_count; i++) {
        if (tags[i] != TR_NONE) continue;
        const IRInstr *in = &f->instrs[i];
        if (in->dead || in->op != IR_CALL || !in->call_name ||
            strcmp(in->call_name, f->name) != 0 || in->arg_count != f->param_count) {
            continue;
        }

        /* 1. Dogrudan kuyruk ozyinelemesi kontrolu */
        size_t j = next_live_instr(f, i);
        if (j < f->instr_count) {
            const IRInstr *jn = &f->instrs[j];
            if (jn->op == IR_RET &&
                ((f->return_type == IR_VOID && jn->src1.kind == OP_NONE) ||
                 (in->dst.kind == OP_TEMP && jn->src1.kind == OP_TEMP &&
                  in->dst.as.temp_id == jn->src1.as.temp_id))) {
                tags[i] = TR_TAIL;
                tags[j] = TR_SKIP;
                has_tail = true;
                continue;
            }
            if (jn->op == IR_MOV && in->dst.kind == OP_TEMP &&
                jn->src1.kind == OP_TEMP && jn->src1.as.temp_id == in->dst.as.temp_id &&
                jn->dst.kind == OP_TEMP) {
                size_t k = next_live_instr(f, j);
                if (k < f->instr_count && f->instrs[k].op == IR_RET &&
                    f->instrs[k].src1.kind == OP_TEMP &&
                    f->instrs[k].src1.as.temp_id == jn->dst.as.temp_id) {
                    tags[i] = TR_TAIL;
                    tags[j] = TR_SKIP;
                    tags[k] = TR_SKIP;
                    has_tail = true;
                    continue;
                }
            }
        }

        /* 2. fib(n) birlesmeli ikili ozyineleme kontrolu */
        if (!allow_bin || in->dst.kind != OP_TEMP) continue;
        int t1 = in->dst.as.temp_id;
        size_t call2_idx = f->instr_count;
        bool valid_mid = true;

        for (size_t m = i + 1; m < f->instr_count; m++) {
            const IRInstr *mn = &f->instrs[m];
            if (mn->dead) continue;
            if (mn->op == IR_LABEL || mn->op == IR_JMP || mn->op == IR_JZ ||
                mn->op == IR_JNZ || mn->op == IR_RET || mn->op == IR_ASM ||
                mn->op == IR_STORE) {
                valid_mid = false;
                break;
            }
            if (mn->op == IR_CALL_INDIRECT) {
                valid_mid = false;
                break;
            }
            if (mn->op == IR_CALL) {
                if (mn->call_name && strcmp(mn->call_name, f->name) == 0 &&
                    mn->arg_count == f->param_count && mn->dst.kind == OP_TEMP) {
                    call2_idx = m;
                } else {
                    valid_mid = false;
                }
                break;
            }
            if (mn->dst.kind == OP_LOCAL && mn->dst.as.local_id >= 0 &&
                (size_t)mn->dst.as.local_id < f->param_count) {
                valid_mid = false;
                break;
            }
        }

        if (!valid_mid || call2_idx >= f->instr_count) continue;

        int t2 = f->instrs[call2_idx].dst.as.temp_id;
        size_t add_idx = next_live_instr(f, call2_idx);
        if (add_idx >= f->instr_count) continue;
        const IRInstr *add_in = &f->instrs[add_idx];
        if (add_in->op != IR_ADD || add_in->dst.kind != OP_TEMP) continue;

        bool is_t1_t2 = (add_in->src1.kind == OP_TEMP && add_in->src1.as.temp_id == t1 &&
                         add_in->src2.kind == OP_TEMP && add_in->src2.as.temp_id == t2) ||
                        (add_in->src1.kind == OP_TEMP && add_in->src1.as.temp_id == t2 &&
                         add_in->src2.kind == OP_TEMP && add_in->src2.as.temp_id == t1);
        if (!is_t1_t2) continue;

        int r_id = add_in->dst.as.temp_id;
        size_t ret_idx = next_live_instr(f, add_idx);
        size_t mov_idx = f->instr_count;
        if (ret_idx < f->instr_count && f->instrs[ret_idx].op == IR_MOV &&
            f->instrs[ret_idx].src1.kind == OP_TEMP &&
            f->instrs[ret_idx].src1.as.temp_id == r_id &&
            f->instrs[ret_idx].dst.kind == OP_TEMP) {
            mov_idx = ret_idx;
            r_id = f->instrs[mov_idx].dst.as.temp_id;
            ret_idx = next_live_instr(f, mov_idx);
        }
        if (ret_idx >= f->instr_count || f->instrs[ret_idx].op != IR_RET ||
            f->instrs[ret_idx].src1.kind != OP_TEMP ||
            f->instrs[ret_idx].src1.as.temp_id != r_id) {
            continue;
        }

        tags[i] = TR_BIN_FIRST;
        tags[call2_idx] = TR_BIN_SECOND;
        tags[add_idx] = TR_SKIP;
        if (mov_idx < f->instr_count) tags[mov_idx] = TR_SKIP;
        tags[ret_idx] = TR_SKIP;
        has_bin = true;
    }

    if (!has_tail && !has_bin) {
        free(tags);
        return;
    }

    int acc_local = -1;
    if (has_bin) {
        acc_local = alloc_opt_local(f, f->return_type);
        if (acc_local < 0) {
            free(tags);
            return;
        }
    }

    int loop_lbl = f->next_label_id++;
    IRInstr *out = NULL;
    size_t out_count = 0;
    size_t out_cap = 0;

    if (acc_local >= 0) {
        IRInstr init_acc;
        memset(&init_acc, 0, sizeof(init_acc));
        init_acc.op = IR_MOV;
        init_acc.type = f->return_type;
        init_acc.dst = make_local_op(acc_local, f->return_type);
        init_acc.src1 = is_float_ir_type(f->return_type)
                        ? make_imm_float(0.0, f->return_type)
                        : make_imm_int(0, f->return_type);
        init_acc.src2 = make_none();
        push_instr(&out, &out_count, &out_cap, init_acc);
    }

    IRInstr lbl_in;
    memset(&lbl_in, 0, sizeof(lbl_in));
    lbl_in.op = IR_LABEL;
    lbl_in.type = IR_VOID;
    lbl_in.dst = make_label_op(loop_lbl);
    lbl_in.src1 = make_none();
    lbl_in.src2 = make_none();
    push_instr(&out, &out_count, &out_cap, lbl_in);

    for (size_t i = 0; i < f->instr_count; i++) {
        IRInstr *in = &f->instrs[i];
        if (tags[i] == TR_SKIP) {
            free_instr_fields(in);
            continue;
        }
        if (tags[i] == TR_TAIL) {
            emit_tail_jump(f, in, loop_lbl, &out, &out_count, &out_cap);
            free_instr_fields(in);
            continue;
        }
        if (tags[i] == TR_BIN_FIRST) {
            IROperand t1_op = in->dst;
            push_instr(&out, &out_count, &out_cap, *in);

            int t_acc = f->next_temp_id++;
            IRInstr add_acc;
            memset(&add_acc, 0, sizeof(add_acc));
            add_acc.op = IR_ADD;
            add_acc.type = f->return_type;
            add_acc.dst = make_temp_op(t_acc, f->return_type);
            add_acc.src1 = make_local_op(acc_local, f->return_type);
            add_acc.src2 = t1_op;
            push_instr(&out, &out_count, &out_cap, add_acc);

            IRInstr store_acc;
            memset(&store_acc, 0, sizeof(store_acc));
            store_acc.op = IR_MOV;
            store_acc.type = f->return_type;
            store_acc.dst = make_local_op(acc_local, f->return_type);
            store_acc.src1 = make_temp_op(t_acc, f->return_type);
            store_acc.src2 = make_none();
            push_instr(&out, &out_count, &out_cap, store_acc);
            continue;
        }
        if (tags[i] == TR_BIN_SECOND) {
            emit_tail_jump(f, in, loop_lbl, &out, &out_count, &out_cap);
            free_instr_fields(in);
            continue;
        }
        if (acc_local >= 0 && !in->dead && in->op == IR_RET && in->src1.kind != OP_NONE) {
            int t_ret = f->next_temp_id++;
            IRInstr add_ret;
            memset(&add_ret, 0, sizeof(add_ret));
            add_ret.op = IR_ADD;
            add_ret.type = f->return_type;
            add_ret.dst = make_temp_op(t_ret, f->return_type);
            add_ret.src1 = in->src1;
            add_ret.src2 = make_local_op(acc_local, f->return_type);
            push_instr(&out, &out_count, &out_cap, add_ret);

            in->src1 = make_temp_op(t_ret, f->return_type);
            push_instr(&out, &out_count, &out_cap, *in);
            continue;
        }
        push_instr(&out, &out_count, &out_cap, *in);
    }

    free(tags);
    free(f->instrs);
    f->instrs = out;
    f->instr_count = out_count;
    f->instr_cap = out_cap;
}

static bool op_is_same_local_or_temp(const IROperand *a, const IROperand *b) {
    if (a->kind != b->kind) return false;
    if (a->kind == OP_LOCAL) return a->as.local_id == b->as.local_id;
    if (a->kind == OP_TEMP) return a->as.temp_id == b->as.temp_id;
    return false;
}

static void opt_unroll_loops(IRFunc *f) {
    if (!f || f->is_extern || f->instr_count == 0) return;

    for (size_t hdr = 0; hdr < f->instr_count; hdr++) {
        if (f->instrs[hdr].dead || f->instrs[hdr].op != IR_LABEL ||
            f->instrs[hdr].dst.kind != OP_LABEL) {
            continue;
        }
        int lbl_cond = f->instrs[hdr].dst.as.label_id;

        /* En yakin geri dallanan IR_JMP lbl_cond bul */
        size_t back = f->instr_count;
        for (size_t k = hdr + 1; k < f->instr_count; k++) {
            if (f->instrs[k].dead) continue;
            if (f->instrs[k].op == IR_JMP && f->instrs[k].dst.kind == OP_LABEL &&
                f->instrs[k].dst.as.label_id == lbl_cond) {
                back = k;
                break;
            }
        }
        if (back >= f->instr_count) continue;

        size_t end_idx = next_live_instr(f, back);
        if (end_idx >= f->instr_count || f->instrs[end_idx].op != IR_LABEL ||
            f->instrs[end_idx].dst.kind != OP_LABEL) {
            continue;
        }
        int lbl_end = f->instrs[end_idx].dst.as.label_id;

        /* Canli komut sayisi <= 24 ve cagrisiz olmali */
        size_t live_cnt = 0;
        bool has_forbidden = false;
        for (size_t k = hdr; k <= back; k++) {
            if (f->instrs[k].dead) continue;
            live_cnt++;
            IROp op = f->instrs[k].op;
            if (op == IR_CALL || op == IR_CALL_INDIRECT || op == IR_ASM || op == IR_RET) {
                has_forbidden = true;
                break;
            }
        }
        if (has_forbidden || live_cnt < 4 || live_cnt > 24) continue;

        /* Tek giris: disaridan dongu icine veya lbl_cond'a sicrama olmamali */
        bool external_entry = false;
        for (size_t k = 0; k < f->instr_count; k++) {
            if (k >= hdr && k <= back) continue;
            const IRInstr *in = &f->instrs[k];
            if (in->dead) continue;
            if ((in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) &&
                in->dst.kind == OP_LABEL) {
                int target = in->dst.as.label_id;
                for (size_t m = hdr; m <= back; m++) {
                    if (!f->instrs[m].dead && f->instrs[m].op == IR_LABEL &&
                        f->instrs[m].dst.kind == OP_LABEL &&
                        f->instrs[m].dst.as.label_id == target) {
                        external_entry = true;
                        break;
                    }
                }
                if (external_entry) break;
            }
        }
        if (external_entry) continue;
        if (f->next_temp_id > 1024 || f->next_label_id > 1024) return;

        /* Baslik karsilastirmasi ve cikis dallanmasi */
        size_t cmp_idx = next_live_instr(f, hdr);
        if (cmp_idx >= back) continue;
        size_t jz_idx = next_live_instr(f, cmp_idx);
        if (jz_idx >= back) continue;

        const IRInstr *cmp_in = &f->instrs[cmp_idx];
        const IRInstr *jz_in = &f->instrs[jz_idx];

        if (cmp_in->op != IR_CMP_LT && cmp_in->op != IR_CMP_LE &&
            cmp_in->op != IR_CMP_GT && cmp_in->op != IR_CMP_GE) {
            continue;
        }
        if (cmp_in->dst.kind != OP_TEMP || cmp_in->src1.kind != OP_LOCAL) continue;
        if (cmp_in->src2.kind != OP_IMM_INT && cmp_in->src2.kind != OP_LOCAL &&
            cmp_in->src2.kind != OP_TEMP) {
            continue;
        }
        if (jz_in->op != IR_JZ || jz_in->dst.kind != OP_LABEL ||
            jz_in->dst.as.label_id != lbl_end || jz_in->src1.kind != OP_TEMP ||
            jz_in->src1.as.temp_id != cmp_in->dst.as.temp_id) {
            continue;
        }

        int var_id = cmp_in->src1.as.local_id;
        IROperand bound = cmp_in->src2;
        if (bound.kind == OP_LOCAL && bound.as.local_id == var_id) continue;

        /* Dongu sonundaki adim komutu */
        size_t step_idx = back;
        for (size_t k = back; k > jz_idx; k--) {
            if (!f->instrs[k - 1].dead) {
                step_idx = k - 1;
                break;
            }
        }
        if (step_idx <= jz_idx || step_idx >= back) continue;
        const IRInstr *step_in = &f->instrs[step_idx];
        if ((cmp_in->op == IR_CMP_LT || cmp_in->op == IR_CMP_LE) && step_in->op != IR_ADD) continue;
        if ((cmp_in->op == IR_CMP_GT || cmp_in->op == IR_CMP_GE) && step_in->op != IR_SUB) continue;
        if (step_in->dst.kind != OP_LOCAL || step_in->dst.as.local_id != var_id ||
            step_in->src1.kind != OP_LOCAL || step_in->src1.as.local_id != var_id ||
            step_in->src2.kind != OP_IMM_INT || step_in->src2.as.imm_int <= 0) {
            continue;
        }

        /* Opsiyonel L_step etiketi kontrolu */
        size_t body_end = step_idx;
        int lbl_step = -1;
        for (size_t k = step_idx; k > jz_idx + 1; k--) {
            if (!f->instrs[k - 1].dead) {
                if (f->instrs[k - 1].op == IR_LABEL && f->instrs[k - 1].dst.kind == OP_LABEL) {
                    lbl_step = f->instrs[k - 1].dst.as.label_id;
                    body_end = k - 1;
                }
                break;
            }
        }

        /* Govdede tek cikis, sayac/sinir degismemesi ve dallanma kontrolu */
        bool bad_body = false;
        for (size_t k = jz_idx + 1; k < body_end; k++) {
            const IRInstr *in = &f->instrs[k];
            if (in->dead) continue;
            if (in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) {
                if (in->dst.kind != OP_LABEL) { bad_body = true; break; }
                int t = in->dst.as.label_id;
                if (t == lbl_cond || t == lbl_end || (lbl_step >= 0 && t == lbl_step)) {
                    bad_body = true;
                    break;
                }
                bool inside = false;
                for (size_t m = jz_idx + 1; m < body_end; m++) {
                    if (!f->instrs[m].dead && f->instrs[m].op == IR_LABEL &&
                        f->instrs[m].dst.kind == OP_LABEL &&
                        f->instrs[m].dst.as.label_id == t) {
                        inside = true;
                        break;
                    }
                }
                if (!inside) { bad_body = true; break; }
            }
            if (in->op != IR_STORE && in->dst.kind == OP_LOCAL && in->dst.as.local_id == var_id) {
                bad_body = true;
                break;
            }
            if (in->op == IR_ADDR_OF && in->src1.kind == OP_LOCAL && in->src1.as.local_id == var_id) {
                bad_body = true;
                break;
            }
            if (bound.kind == OP_LOCAL || bound.kind == OP_TEMP) {
                if (in->op != IR_STORE && op_is_same_local_or_temp(&in->dst, &bound)) {
                    bad_body = true;
                    break;
                }
                if (in->op == IR_ADDR_OF && op_is_same_local_or_temp(&in->src1, &bound)) {
                    bad_body = true;
                    break;
                }
            }
        }
        if (bad_body) continue;

        /* bound2 hesapla */
        int64_t step_val = step_in->src2.as.imm_int;
        bool cmp_unsig = is_unsigned_type(cmp_in->src1.type);
        bool need_runtime_bound = (bound.kind != OP_IMM_INT);
        IROperand bound2 = make_none();
        bool need_unsig_guard = false;

        if (!need_runtime_bound) {
            if (step_in->op == IR_ADD) {
                if (cmp_unsig) {
                    if ((uint64_t)bound.as.imm_int < (uint64_t)step_val) continue;
                    bound2 = make_imm_int((int64_t)((uint64_t)bound.as.imm_int - (uint64_t)step_val), bound.type);
                } else {
                    if (bound.as.imm_int < INT64_MIN + step_val) continue;
                    bound2 = make_imm_int(bound.as.imm_int - step_val, bound.type);
                }
            } else {
                if (cmp_unsig) {
                    if ((uint64_t)bound.as.imm_int > UINT64_MAX - (uint64_t)step_val) continue;
                    bound2 = make_imm_int((int64_t)((uint64_t)bound.as.imm_int + (uint64_t)step_val), bound.type);
                } else {
                    if (bound.as.imm_int > INT64_MAX - step_val) continue;
                    bound2 = make_imm_int(bound.as.imm_int + step_val, bound.type);
                }
            }
        } else {
            if (cmp_unsig && step_in->op == IR_SUB) continue;
            if (cmp_unsig && step_in->op == IR_ADD) need_unsig_guard = true;
            int t_b2 = f->next_temp_id++;
            bound2 = make_temp_op(t_b2, cmp_in->src1.type);
        }

        /* 2x unrolled donguyu hdr oncesine yerlestir */
        IRInstr *out = NULL;
        size_t out_count = 0;
        size_t out_cap = 0;

        for (size_t k = 0; k < hdr; k++) {
            push_instr(&out, &out_count, &out_cap, f->instrs[k]);
        }

        if (need_unsig_guard) {
            int t_ok = f->next_temp_id++;
            IRInstr gcmp;
            memset(&gcmp, 0, sizeof(gcmp));
            gcmp.op = IR_CMP_GE;
            gcmp.type = IR_BOOL;
            gcmp.dst = make_temp_op(t_ok, IR_BOOL);
            gcmp.src1 = clone_operand(&bound, 0, 0, 0);
            gcmp.src2 = make_imm_int(step_val, cmp_in->src1.type);
            push_instr(&out, &out_count, &out_cap, gcmp);

            IRInstr gjz;
            memset(&gjz, 0, sizeof(gjz));
            gjz.op = IR_JZ;
            gjz.type = IR_VOID;
            gjz.dst = make_label_op(lbl_cond);
            gjz.src1 = make_temp_op(t_ok, IR_BOOL);
            gjz.src2 = make_none();
            push_instr(&out, &out_count, &out_cap, gjz);
        }

        if (need_runtime_bound) {
            IRInstr bcalc;
            memset(&bcalc, 0, sizeof(bcalc));
            bcalc.op = (step_in->op == IR_ADD) ? IR_SUB : IR_ADD;
            bcalc.type = cmp_in->src1.type;
            bcalc.dst = bound2;
            bcalc.src1 = clone_operand(&bound, 0, 0, 0);
            bcalc.src2 = make_imm_int(step_val, cmp_in->src1.type);
            push_instr(&out, &out_count, &out_cap, bcalc);
        }

        int lbl_unroll = f->next_label_id++;
        IRInstr ulbl;
        memset(&ulbl, 0, sizeof(ulbl));
        ulbl.op = IR_LABEL;
        ulbl.type = IR_VOID;
        ulbl.dst = make_label_op(lbl_unroll);
        ulbl.src1 = make_none();
        ulbl.src2 = make_none();
        push_instr(&out, &out_count, &out_cap, ulbl);

        int t_ucmp = f->next_temp_id++;
        IRInstr ucmp;
        memset(&ucmp, 0, sizeof(ucmp));
        ucmp.op = cmp_in->op;
        ucmp.type = IR_BOOL;
        ucmp.dst = make_temp_op(t_ucmp, IR_BOOL);
        ucmp.src1 = make_local_op(var_id, cmp_in->src1.type);
        ucmp.src2 = clone_operand(&bound2, 0, 0, 0);
        push_instr(&out, &out_count, &out_cap, ucmp);

        IRInstr ujz;
        memset(&ujz, 0, sizeof(ujz));
        ujz.op = IR_JZ;
        ujz.type = IR_VOID;
        ujz.dst = make_label_op(lbl_cond);
        ujz.src1 = make_temp_op(t_ucmp, IR_BOOL);
        ujz.src2 = make_none();
        push_instr(&out, &out_count, &out_cap, ujz);

        /* 2 kopya govde + adim */
        int base_temps = f->next_temp_id;
        int base_labels = f->next_label_id;
        for (int rep = 0; rep < 2; rep++) {
            int toff = f->next_temp_id;
            int loff = f->next_label_id;
            f->next_temp_id += base_temps;
            f->next_label_id += base_labels;

            for (size_t k = jz_idx + 1; k < body_end; k++) {
                if (f->instrs[k].dead) continue;
                push_instr(&out, &out_count, &out_cap,
                           clone_instr_with_offsets(&f->instrs[k], toff, loff, 0));
            }
            push_instr(&out, &out_count, &out_cap,
                       clone_instr_with_offsets(step_in, toff, loff, 0));
        }

        IRInstr ujmp;
        memset(&ujmp, 0, sizeof(ujmp));
        ujmp.op = IR_JMP;
        ujmp.type = IR_VOID;
        ujmp.dst = make_label_op(lbl_unroll);
        ujmp.src1 = make_none();
        ujmp.src2 = make_none();
        push_instr(&out, &out_count, &out_cap, ujmp);

        size_t new_back = out_count + (back - hdr);
        for (size_t k = hdr; k < f->instr_count; k++) {
            push_instr(&out, &out_count, &out_cap, f->instrs[k]);
        }

        free(f->instrs);
        f->instrs = out;
        f->instr_count = out_count;
        f->instr_cap = out_cap;

        hdr = new_back;
    }
}

typedef struct {
    bool     is_float;
    IRType   type;
    int64_t  int_val;
    uint64_t flt_bits;
    double   flt_val;
    int      temp_id;
} LicmConstEntry;

static uint64_t double_to_bits(double d) {
    uint64_t u = 0;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static void opt_licm(IRFunc *f) {
    if (!f || f->is_extern || f->instr_count == 0) return;

    for (size_t hdr = 0; hdr < f->instr_count; hdr++) {
        if (f->instrs[hdr].dead || f->instrs[hdr].op != IR_LABEL ||
            f->instrs[hdr].dst.kind != OP_LABEL) {
            continue;
        }
        int lbl_cond = f->instrs[hdr].dst.as.label_id;

        /* Bu etikete geri dallanan en son komutu bul */
        size_t back = 0;
        bool found_back = false;
        for (size_t k = hdr + 1; k < f->instr_count; k++) {
            const IRInstr *in = &f->instrs[k];
            if (in->dead) continue;
            if ((in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) &&
                in->dst.kind == OP_LABEL && in->dst.as.label_id == lbl_cond) {
                back = k;
                found_back = true;
            }
        }
        if (!found_back) continue;

        /* Dongu disindan lbl_cond'a sicrama varsa atla */
        bool ext_jump = false;
        bool has_call_or_asm = false;
        for (size_t k = 0; k < f->instr_count; k++) {
            const IRInstr *in = &f->instrs[k];
            if (in->dead) continue;
            if (k < hdr || k > back) {
                if ((in->op == IR_JMP || in->op == IR_JZ || in->op == IR_JNZ) &&
                    in->dst.kind == OP_LABEL && in->dst.as.label_id == lbl_cond) {
                    ext_jump = true;
                    break;
                }
            } else {
                if (in->op == IR_CALL || in->op == IR_CALL_INDIRECT || in->op == IR_ASM) {
                    has_call_or_asm = true;
                    break;
                }
            }
        }
        if (ext_jump || has_call_or_asm) continue;

        /* Dongudeki her temp kac kez tanimlaniyor say */
        int num_temps = f->next_temp_id > 0 ? f->next_temp_id : 1;
        int *temp_defs = (int *)calloc((size_t)num_temps, sizeof(int));
        if (!temp_defs) continue;
        for (size_t k = 0; k < f->instr_count; k++) {
            const IRInstr *in = &f->instrs[k];
            if (!in->dead && in->op != IR_STORE && in->dst.kind == OP_TEMP &&
                in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps) {
                temp_defs[in->dst.as.temp_id]++;
            }
        }

        IRInstr *hoisted = NULL;
        size_t hoisted_count = 0;
        size_t hoisted_cap = 0;
        LicmConstEntry flt_cache[4];
        int flt_cache_count = 0;

        for (size_t k = hdr + 1; k <= back; k++) {
            IRInstr *in = &f->instrs[k];
            if (in->dead) continue;

            /* 1. IR_MOV temp, OP_IMM_INT / OP_IMM_FLOAT */
            if (in->op == IR_MOV && in->dst.kind == OP_TEMP &&
                in->dst.as.temp_id >= 0 && in->dst.as.temp_id < num_temps &&
                temp_defs[in->dst.as.temp_id] == 1 &&
                (in->src1.kind == OP_IMM_INT || in->src1.kind == OP_IMM_FLOAT)) {
                push_instr(&hoisted, &hoisted_count, &hoisted_cap, *in);
                in->dead = true;
                continue;
            }

            /* 2. OP_IMM_FLOAT operandlarini dongu oncesine tasi (max 4 XMM sabiti) */
            IROperand *ops[2] = { &in->src1, &in->src2 };
            for (int oi = 0; oi < 2; oi++) {
                if (ops[oi]->kind != OP_IMM_FLOAT) continue;
                uint64_t bits = double_to_bits(ops[oi]->as.imm_float);
                IRType ft = is_float_ir_type(ops[oi]->type) ? ops[oi]->type : IR_F64;
                int found_tid = -1;
                for (int ci = 0; ci < flt_cache_count; ci++) {
                    if (flt_cache[ci].type == ft && flt_cache[ci].flt_bits == bits) {
                        found_tid = flt_cache[ci].temp_id;
                        break;
                    }
                }
                if (found_tid < 0 && flt_cache_count < 4) {
                    found_tid = f->next_temp_id++;
                    flt_cache[flt_cache_count].is_float = true;
                    flt_cache[flt_cache_count].type = ft;
                    flt_cache[flt_cache_count].flt_bits = bits;
                    flt_cache[flt_cache_count].flt_val = ops[oi]->as.imm_float;
                    flt_cache[flt_cache_count].temp_id = found_tid;
                    flt_cache_count++;

                    IRInstr mov;
                    memset(&mov, 0, sizeof(mov));
                    mov.op = IR_MOV;
                    mov.type = ft;
                    mov.dst = make_temp_op(found_tid, ft);
                    mov.src1 = make_imm_float(ops[oi]->as.imm_float, ft);
                    mov.src2 = make_none();
                    push_instr(&hoisted, &hoisted_count, &hoisted_cap, mov);
                }
                if (found_tid >= 0) {
                    *ops[oi] = make_temp_op(found_tid, ft);
                }
            }
        }

        free(temp_defs);
        if (hoisted_count == 0) {
            free(hoisted);
            continue;
        }

        IRInstr *out = NULL;
        size_t out_count = 0;
        size_t out_cap = 0;
        for (size_t k = 0; k < hdr; k++) {
            push_instr(&out, &out_count, &out_cap, f->instrs[k]);
        }
        for (size_t k = 0; k < hoisted_count; k++) {
            push_instr(&out, &out_count, &out_cap, hoisted[k]);
        }
        for (size_t k = hdr; k < f->instr_count; k++) {
            push_instr(&out, &out_count, &out_cap, f->instrs[k]);
        }
        free(hoisted);
        free(f->instrs);
        f->instrs = out;
        f->instr_count = out_count;
        f->instr_cap = out_cap;

        hdr += hoisted_count;
    }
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

static void opt_inline_self_once(IRModule *mod) {
    if (!mod) return;
    for (size_t fi = 0; fi < mod->func_count; fi++) {
        IRFunc *f = &mod->funcs[fi];
        if (f->is_extern || f->instr_count == 0 || !f->name) continue;

        size_t live_count = 0;
        size_t self_calls = 0;
        size_t first_self_idx = f->instr_count;
        bool has_asm = false;

        for (size_t i = 0; i < f->instr_count; i++) {
            const IRInstr *in = &f->instrs[i];
            if (in->dead) continue;
            live_count++;
            if (in->op == IR_ASM) {
                has_asm = true;
                break;
            }
            if (in->op == IR_CALL && in->call_name &&
                strcmp(in->call_name, f->name) == 0) {
                if (self_calls == 0) {
                    first_self_idx = i;
                }
                self_calls++;
            }
        }

        if (has_asm || live_count > 56 || self_calls == 0 || self_calls > 4 ||
            f->next_temp_id > 2048 || f->next_label_id > 2048) {
            continue;
        }
        if (first_self_idx >= f->instr_count ||
            f->instrs[first_self_idx].arg_count != f->param_count) {
            continue;
        }

        size_t orig_local_count = f->local_count;
        int orig_next_temp = f->next_temp_id;
        int orig_next_label = f->next_label_id;
        size_t orig_instr_count = f->instr_count;

        int local_off = 0;
        if (!append_callee_locals(f, f, &local_off)) {
            continue;
        }

        int temp_off = orig_next_temp;
        f->next_temp_id = orig_next_temp * 2;

        int label_off = orig_next_label;
        int inline_end_label = label_off + orig_next_label;
        f->next_label_id = inline_end_label + 1;

        IRInstr *out = NULL;
        size_t out_count = 0;
        size_t out_cap = 0;
        bool alloc_ok = true;

        for (size_t i = 0; i < orig_instr_count; i++) {
            IRInstr *in = &f->instrs[i];
            if (i != first_self_idx) {
                if (!push_instr(&out, &out_count, &out_cap, *in)) {
                    alloc_ok = false;
                    break;
                }
                continue;
            }

            for (size_t p = 0; p < f->param_count; p++) {
                IRInstr mov;
                memset(&mov, 0, sizeof(mov));
                IRType pt = (p < orig_local_count) ? f->local_types[p] : in->args[p].type;
                mov.op = IR_MOV;
                mov.type = pt;
                mov.dst = make_local_op(local_off + (int)p, pt);
                mov.src1 = clone_operand(&in->args[p], 0, 0, 0);
                mov.src2 = make_none();
                if (!push_instr(&out, &out_count, &out_cap, mov)) {
                    alloc_ok = false;
                    break;
                }
            }
            if (!alloc_ok) break;

            for (size_t k = 0; k < orig_instr_count; k++) {
                const IRInstr *cin = &f->instrs[k];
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
                        if (!push_instr(&out, &out_count, &out_cap, rmov)) {
                            alloc_ok = false;
                            break;
                        }
                    }

                    IRInstr jmp;
                    memset(&jmp, 0, sizeof(jmp));
                    jmp.op = IR_JMP;
                    jmp.type = IR_VOID;
                    jmp.dst = make_label_op(inline_end_label);
                    jmp.src1 = make_none();
                    jmp.src2 = make_none();
                    if (!push_instr(&out, &out_count, &out_cap, jmp)) {
                        alloc_ok = false;
                        break;
                    }
                } else {
                    IRInstr cloned = clone_instr_with_offsets(cin, temp_off, label_off, local_off);
                    if (!push_instr(&out, &out_count, &out_cap, cloned)) {
                        free_instr_fields(&cloned);
                        alloc_ok = false;
                        break;
                    }
                }
            }
            if (!alloc_ok) break;

            IRInstr end_lbl;
            memset(&end_lbl, 0, sizeof(end_lbl));
            end_lbl.op = IR_LABEL;
            end_lbl.type = IR_VOID;
            end_lbl.dst = make_label_op(inline_end_label);
            end_lbl.src1 = make_none();
            end_lbl.src2 = make_none();
            if (!push_instr(&out, &out_count, &out_cap, end_lbl)) {
                alloc_ok = false;
                break;
            }

            free_instr_fields(in);
        }

        if (!alloc_ok) {
            free(out);
            continue;
        }

        free(f->instrs);
        f->instrs = out;
        f->instr_count = out_count;
        f->instr_cap = out_cap;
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
        for (size_t i = 0; i < mod->func_count; i++) {
            IRFunc *f = &mod->funcs[i];
            if (f->is_extern || f->instr_count == 0) continue;
            opt_tail_recursion(f);
            for (int iter = 0; iter < 4; iter++) {
                if (!opt_const_fold_and_prop(f)) break;
            }
            opt_dce(f);
        }
        opt_inline_self_once(mod);
        opt_inline_self_once(mod);
        for (size_t i = 0; i < mod->func_count; i++) {
            IRFunc *f = &mod->funcs[i];
            if (f->is_extern || f->instr_count == 0) continue;
            for (int iter = 0; iter < 4; iter++) {
                if (!opt_const_fold_and_prop(f)) break;
            }
            opt_dce(f);
            opt_unroll_loops(f);
            opt_licm(f);
            opt_copy_prop_func(f);
            opt_dce(f);
        }
    }
}
