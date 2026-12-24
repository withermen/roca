#include "ir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Yardimci Fonksiyonlar
 * ========================================================================= */

static char *ir_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, s, len + 1);
    return out;
}

static size_t ir_align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
}

static IRType sema_to_ir_type(const SemaType *t) {
    if (!t) return IR_I64;
    switch (t->kind) {
        case STYPE_VOID:          return IR_VOID;
        case STYPE_I8:            return IR_I8;
        case STYPE_I16:           return IR_I16;
        case STYPE_I32:
        case STYPE_ENUM:          return IR_I32;
        case STYPE_I64:
        case STYPE_UNTYPED_INT:   return IR_I64;
        case STYPE_U8:            return IR_U8;
        case STYPE_U16:           return IR_U16;
        case STYPE_U32:           return IR_U32;
        case STYPE_U64:
        case STYPE_USIZE:         return IR_U64;
        case STYPE_F32:           return IR_F32;
        case STYPE_F64:
        case STYPE_UNTYPED_FLOAT: return IR_F64;
        case STYPE_BOOL:          return IR_BOOL;
        case STYPE_PTR:
        case STYPE_ARRAY:
        case STYPE_SLICE:
        case STYPE_STRUCT:
        case STYPE_FN:            return IR_PTR;
    }
    return IR_I64;
}

static IROperand op_none(void) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_NONE;
    op.type = IR_VOID;
    return op;
}

static IROperand op_temp(int id, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_TEMP;
    op.type = type;
    op.as.temp_id = id;
    return op;
}

static IROperand op_local(int id, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_LOCAL;
    op.type = type;
    op.as.local_id = id;
    return op;
}

static IROperand op_global(const char *name, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_GLOBAL;
    op.type = type;
    op.as.global_name = ir_strdup(name);
    return op;
}

static IROperand op_imm_int(int64_t val, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_IMM_INT;
    op.type = type;
    op.as.imm_int = val;
    return op;
}

static IROperand op_imm_float(double val, IRType type) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_IMM_FLOAT;
    op.type = type;
    op.as.imm_float = val;
    return op;
}

static IROperand op_imm_str(const char *data, size_t len) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_IMM_STR;
    op.type = IR_PTR;
    op.as.imm_str.data = (char *)malloc(len + 1);
    if (op.as.imm_str.data) {
        memcpy(op.as.imm_str.data, data, len);
        op.as.imm_str.data[len] = '\0';
    }
    op.as.imm_str.len = len;
    return op;
}

static IROperand op_label(int id) {
    IROperand op;
    memset(&op, 0, sizeof(op));
    op.kind = OP_LABEL;
    op.type = IR_VOID;
    op.as.label_id = id;
    return op;
}

static IROperand op_clone(const IROperand *src) {
    IROperand dst = *src;
    if (src->kind == OP_GLOBAL && src->as.global_name) {
        dst.as.global_name = ir_strdup(src->as.global_name);
    } else if (src->kind == OP_IMM_STR && src->as.imm_str.data) {
        dst.as.imm_str.data = (char *)malloc(src->as.imm_str.len + 1);
        if (dst.as.imm_str.data) {
            memcpy(dst.as.imm_str.data, src->as.imm_str.data, src->as.imm_str.len + 1);
        }
    }
    return dst;
}

/* =========================================================================
 * IR Builder Yapisi
 * ========================================================================= */

typedef struct {
    char     *name;
    char     *static_global; /* fonksiyon ici static ise __static_<fn>_<var> */
    int       local_id;
    int       scope_depth;
    SemaType *sema_type;
    IRType    ir_type;
} LocalVar;

typedef struct {
    SemaContext *sema;
    IRModule    *mod;
    IRFunc      *func;
    size_t       current_frame_offset;

    LocalVar    *locals;
    size_t       local_var_count;
    size_t       local_var_cap;
    int          scope_depth;

    /* Defer yigini */
    Stmt       **defer_stack;
    size_t       defer_count;
    size_t       defer_cap;

    /* Dongu kontrolu */
    int          break_label;
    int          continue_label;
    size_t       loop_defer_base;
    int          current_line;
} IRBuilder;

static int new_temp(IRBuilder *b) {
    return b->func->next_temp_id++;
}

static int new_label(IRBuilder *b) {
    return b->func->next_label_id++;
}

static IRInstr *emit_instr(IRBuilder *b, IROp op, IRType type,
                           IROperand dst, IROperand src1, IROperand src2) {
    IRFunc *f = b->func;
    if (f->instr_count == f->instr_cap) {
        size_t ncap = f->instr_cap ? f->instr_cap * 2 : 64;
        IRInstr *narr = (IRInstr *)realloc(f->instrs, ncap * sizeof(IRInstr));
        if (!narr) return NULL;
        f->instrs = narr;
        f->instr_cap = ncap;
    }
    IRInstr *in = &f->instrs[f->instr_count++];
    memset(in, 0, sizeof(*in));
    in->op = op;
    in->type = type;
    in->dst = dst;
    in->src1 = src1;
    in->src2 = src2;
    in->line = b->current_line;
    return in;
}

static void emit_label(IRBuilder *b, int label_id) {
    emit_instr(b, IR_LABEL, IR_VOID, op_label(label_id), op_none(), op_none());
}

static int alloc_local_slot(IRBuilder *b, const char *name, SemaType *st) {
    IRFunc *f = b->func;
    size_t sz = (st && st->size > 0) ? st->size : 8;
    size_t al = (st && st->align > 0) ? st->align : 8;
    IRType irt = sema_to_ir_type(st);

    if (f->local_count == f->local_cap) {
        size_t ncap = f->local_cap ? f->local_cap * 2 : 16;
        f->local_sizes = (size_t *)realloc(f->local_sizes, ncap * sizeof(size_t));
        f->local_offsets = (size_t *)realloc(f->local_offsets, ncap * sizeof(size_t));
        f->local_types = (IRType *)realloc(f->local_types, ncap * sizeof(IRType));
        f->local_cap = ncap;
    }

    int id = (int)f->local_count++;
    b->current_frame_offset = ir_align_up(b->current_frame_offset, al);
    f->local_sizes[id] = sz;
    f->local_offsets[id] = b->current_frame_offset;
    f->local_types[id] = irt;
    b->current_frame_offset += sz;

    if (name) {
        if (b->local_var_count == b->local_var_cap) {
            size_t ncap = b->local_var_cap ? b->local_var_cap * 2 : 16;
            b->locals = (LocalVar *)realloc(b->locals, ncap * sizeof(LocalVar));
            b->local_var_cap = ncap;
        }
        LocalVar *lv = &b->locals[b->local_var_count++];
        lv->name = ir_strdup(name);
        lv->static_global = NULL;
        lv->local_id = id;
        lv->scope_depth = b->scope_depth;
        lv->sema_type = st;
        lv->ir_type = irt;
    }
    return id;
}

static LocalVar *find_local(IRBuilder *b, const char *name) {
    for (size_t i = b->local_var_count; i > 0; i--) {
        if (strcmp(b->locals[i - 1].name, name) == 0) {
            return &b->locals[i - 1];
        }
    }
    return NULL;
}

static void push_local_scope(IRBuilder *b) {
    b->scope_depth++;
}

static void pop_local_scope(IRBuilder *b) {
    while (b->local_var_count > 0 &&
           b->locals[b->local_var_count - 1].scope_depth == b->scope_depth) {
        free(b->locals[b->local_var_count - 1].name);
        b->local_var_count--;
    }
    b->scope_depth--;
}

static void push_defer(IRBuilder *b, Stmt *stmt) {
    if (b->defer_count == b->defer_cap) {
        size_t ncap = b->defer_cap ? b->defer_cap * 2 : 16;
        b->defer_stack = (Stmt **)realloc(b->defer_stack, ncap * sizeof(Stmt *));
        b->defer_cap = ncap;
    }
    b->defer_stack[b->defer_count++] = stmt;
}

/* =========================================================================
 * Ifade ve Deyim Indirgeme (Lowering)
 * ========================================================================= */

static IROperand lower_expr(IRBuilder *b, const Expr *e);
static void lower_stmt(IRBuilder *b, const Stmt *s);

static void emit_defers_down_to(IRBuilder *b, size_t base) {
    for (size_t i = b->defer_count; i > base; i--) {
        lower_stmt(b, b->defer_stack[i - 1]);
    }
}

static IROperand lower_lvalue_addr(IRBuilder *b, const Expr *e,
                                   bool *out_volatile, IRType *out_elem_type) {
    if (out_volatile) *out_volatile = false;
    if (!e) return op_none();

    SemaType *et = sema_get_expr_type(b->sema, e);
    if (out_elem_type) *out_elem_type = sema_to_ir_type(et);

    switch (e->kind) {
        case EXPR_IDENT: {
            LocalVar *lv = find_local(b, e->as.ident.name);
            IROperand dst = op_temp(new_temp(b), IR_PTR);
            if (lv && lv->static_global) {
                emit_instr(b, IR_ADDR_OF, IR_PTR, dst,
                           op_global(lv->static_global, IR_PTR), op_none());
            } else if (lv) {
                emit_instr(b, IR_ADDR_OF, IR_PTR, dst,
                           op_local(lv->local_id, lv->ir_type), op_none());
            } else {
                emit_instr(b, IR_ADDR_OF, IR_PTR, dst,
                           op_global(e->as.ident.name, IR_PTR), op_none());
            }
            return dst;
        }
        case EXPR_UNARY:
            if (e->as.unary.op == UN_DEREF) {
                SemaType *pt = sema_get_expr_type(b->sema, e->as.unary.operand);
                if (out_volatile && pt && pt->kind == STYPE_PTR) {
                    *out_volatile = pt->as.ptr.is_volatile;
                }
                return lower_expr(b, e->as.unary.operand);
            }
            break;
        case EXPR_FIELD: {
            SemaType *tt = sema_get_expr_type(b->sema, e->as.field.target);
            IROperand base;
            SemaStruct *st = NULL;
            if (tt && tt->kind == STYPE_PTR) {
                if (out_volatile) *out_volatile = tt->as.ptr.is_volatile;
                base = lower_expr(b, e->as.field.target);
                if (tt->as.ptr.elem && tt->as.ptr.elem->kind == STYPE_STRUCT) {
                    st = tt->as.ptr.elem->as.struct_info;
                }
            } else {
                base = lower_lvalue_addr(b, e->as.field.target, out_volatile, NULL);
                if (tt && tt->kind == STYPE_STRUCT) st = tt->as.struct_info;
            }
            size_t off = 0;
            if (st) {
                for (size_t i = 0; i < st->field_count; i++) {
                    if (strcmp(st->fields[i].name, e->as.field.field) == 0) {
                        off = st->fields[i].offset;
                        break;
                    }
                }
            }
            IROperand dst = op_temp(new_temp(b), IR_PTR);
            emit_instr(b, IR_GEP, IR_PTR, dst, base, op_imm_int((int64_t)off, IR_U64));
            return dst;
        }
        case EXPR_INDEX: {
            SemaType *tt = sema_get_expr_type(b->sema, e->as.index.target);
            IROperand base;
            size_t elem_sz = 8;
            if (tt && tt->kind == STYPE_PTR) {
                if (out_volatile) *out_volatile = tt->as.ptr.is_volatile;
                base = lower_expr(b, e->as.index.target);
                if (tt->as.ptr.elem) elem_sz = tt->as.ptr.elem->size;
            } else if (tt && tt->kind == STYPE_SLICE) {
                base = lower_expr(b, e->as.index.target);
                if (tt->as.slice.elem) elem_sz = tt->as.slice.elem->size;
            } else {
                base = lower_lvalue_addr(b, e->as.index.target, out_volatile, NULL);
                if (tt && tt->kind == STYPE_ARRAY && tt->as.array.elem) {
                    elem_sz = tt->as.array.elem->size;
                }
            }
            IROperand idx = lower_expr(b, e->as.index.index);
            IROperand off = op_temp(new_temp(b), IR_U64);
            emit_instr(b, IR_MUL, IR_U64, off, idx, op_imm_int((int64_t)elem_sz, IR_U64));
            IROperand dst = op_temp(new_temp(b), IR_PTR);
            emit_instr(b, IR_GEP, IR_PTR, dst, base, off);
            return dst;
        }
        default:
            break;
    }
    return op_none();
}

static IROp binop_to_irop(BinOp op) {
    switch (op) {
        case BIN_ADD:     return IR_ADD;
        case BIN_SUB:     return IR_SUB;
        case BIN_MUL:     return IR_MUL;
        case BIN_DIV:     return IR_DIV;
        case BIN_MOD:     return IR_MOD;
        case BIN_BIT_AND: return IR_AND;
        case BIN_BIT_OR:  return IR_OR;
        case BIN_BIT_XOR: return IR_XOR;
        case BIN_SHL:     return IR_SHL;
        case BIN_SHR:     return IR_SHR;
        case BIN_EQ:      return IR_CMP_EQ;
        case BIN_NEQ:     return IR_CMP_NE;
        case BIN_LT:      return IR_CMP_LT;
        case BIN_LE:      return IR_CMP_LE;
        case BIN_GT:      return IR_CMP_GT;
        case BIN_GE:      return IR_CMP_GE;
        case BIN_AND:     return IR_AND;
        case BIN_OR:      return IR_OR;
    }
    return IR_NOP;
}

static IROperand lower_expr(IRBuilder *b, const Expr *e) {
    if (!e) return op_none();
    SemaType *st = sema_get_expr_type(b->sema, e);
    IRType irt = sema_to_ir_type(st);

    switch (e->kind) {
        case EXPR_INT:
            return op_imm_int((int64_t)e->as.int_val, irt);
        case EXPR_FLOAT:
            return op_imm_float(e->as.float_val, irt);
        case EXPR_CHAR:
            return op_imm_int((int64_t)e->as.char_val, IR_U8);
        case EXPR_BOOL:
            return op_imm_int(e->as.bool_val ? 1 : 0, IR_BOOL);
        case EXPR_NULL:
            return op_imm_int(0, IR_PTR);
        case EXPR_STRING:
            return op_imm_str(e->as.str_val.data, e->as.str_val.len);

        case EXPR_IDENT: {
            LocalVar *lv = find_local(b, e->as.ident.name);
            if (lv && lv->static_global) {
                return op_global(lv->static_global, lv->ir_type);
            }
            if (lv) {
                return op_local(lv->local_id, lv->ir_type);
            }
            SemaSymbol *sym = sema_lookup_global(b->sema, e->as.ident.name);
            if (sym && sym->kind == SYM_CONST && sym->has_const_val) {
                return op_imm_int(sym->const_int_val, sema_to_ir_type(sym->type));
            }
            if (sym && sym->kind == SYM_FN) {
                IROperand dst = op_temp(new_temp(b), IR_PTR);
                emit_instr(b, IR_ADDR_OF, IR_PTR, dst, op_global(e->as.ident.name, IR_PTR), op_none());
                return dst;
            }
            return op_global(e->as.ident.name, irt);
        }

        case EXPR_SIZEOF: {
            int64_t val = 0;
            sema_eval_const_int(b->sema, e, &val);
            return op_imm_int(val, IR_U64);
        }
        case EXPR_ALIGNOF: {
            int64_t val = 0;
            sema_eval_const_int(b->sema, e, &val);
            return op_imm_int(val, IR_U64);
        }

        case EXPR_BINARY: {
            /* Short-circuit 'and' / 'or' */
            if (e->as.binary.op == BIN_AND || e->as.binary.op == BIN_OR) {
                IROperand res = op_temp(new_temp(b), IR_BOOL);
                int l_rhs = new_label(b);
                int l_short = new_label(b);
                int l_end = new_label(b);

                IROperand lhs = lower_expr(b, e->as.binary.left);
                if (e->as.binary.op == BIN_AND) {
                    emit_instr(b, IR_JZ, IR_VOID, op_label(l_short), lhs, op_none());
                } else {
                    emit_instr(b, IR_JNZ, IR_VOID, op_label(l_short), lhs, op_none());
                }
                emit_label(b, l_rhs);
                IROperand rhs = lower_expr(b, e->as.binary.right);
                emit_instr(b, IR_MOV, IR_BOOL, res, rhs, op_none());
                emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());

                emit_label(b, l_short);
                emit_instr(b, IR_MOV, IR_BOOL, res,
                           op_imm_int(e->as.binary.op == BIN_AND ? 0 : 1, IR_BOOL), op_none());
                emit_label(b, l_end);
                return res;
            }

            IROperand lhs = lower_expr(b, e->as.binary.left);
            IROperand rhs = lower_expr(b, e->as.binary.right);
            IROperand dst = op_temp(new_temp(b), irt);
            emit_instr(b, binop_to_irop(e->as.binary.op), irt, dst, lhs, rhs);
            return dst;
        }

        case EXPR_UNARY: {
            switch (e->as.unary.op) {
                case UN_NEG: {
                    IROperand src = lower_expr(b, e->as.unary.operand);
                    IROperand dst = op_temp(new_temp(b), irt);
                    emit_instr(b, IR_NEG, irt, dst, src, op_none());
                    return dst;
                }
                case UN_NOT: {
                    IROperand src = lower_expr(b, e->as.unary.operand);
                    IROperand dst = op_temp(new_temp(b), IR_BOOL);
                    emit_instr(b, IR_NOT, IR_BOOL, dst, src, op_none());
                    return dst;
                }
                case UN_BIT_NOT: {
                    IROperand src = lower_expr(b, e->as.unary.operand);
                    IROperand dst = op_temp(new_temp(b), irt);
                    emit_instr(b, IR_BITNOT, irt, dst, src, op_none());
                    return dst;
                }
                case UN_DEREF: {
                    SemaType *pt = sema_get_expr_type(b->sema, e->as.unary.operand);
                    bool is_vol = (pt && pt->kind == STYPE_PTR) ? pt->as.ptr.is_volatile : false;
                    IROperand addr = lower_expr(b, e->as.unary.operand);
                    IROperand dst = op_temp(new_temp(b), irt);
                    IRInstr *in = emit_instr(b, IR_LOAD, irt, dst, addr, op_none());
                    if (in) in->is_volatile = is_vol;
                    return dst;
                }
                case UN_ADDR: {
                    bool is_vol = false;
                    return lower_lvalue_addr(b, e->as.unary.operand, &is_vol, NULL);
                }
            }
            break;
        }

        case EXPR_CAST: {
            IROperand src = lower_expr(b, e->as.cast.expr);
            IROperand dst = op_temp(new_temp(b), irt);
            emit_instr(b, IR_CAST, irt, dst, src, op_none());
            return dst;
        }

        case EXPR_FIELD:
        case EXPR_INDEX: {
            bool is_vol = false;
            IRType elem_t = irt;
            IROperand addr = lower_lvalue_addr(b, e, &is_vol, &elem_t);
            IROperand dst = op_temp(new_temp(b), elem_t);
            IRInstr *in = emit_instr(b, IR_LOAD, elem_t, dst, addr, op_none());
            if (in) in->is_volatile = is_vol;
            return dst;
        }

        case EXPR_CALL: {
            const char *cname = NULL;
            char mangled[256];
            if (e->as.call.callee->kind == EXPR_IDENT) {
                const char *id = e->as.call.callee->as.ident.name;
                if (!find_local(b, id)) {
                    SemaSymbol *sym = sema_lookup_global(b->sema, id);
                    if (!sym || sym->kind == SYM_FN) {
                        cname = id;
                    }
                }
            } else if (e->as.call.callee->kind == EXPR_FIELD) {
                Expr *fe = e->as.call.callee;
                SemaType *obj_t = sema_get_expr_type(b->sema, fe->as.field.target);
                SemaStruct *sst = NULL;
                if (obj_t && obj_t->kind == STYPE_STRUCT) sst = obj_t->as.struct_info;
                else if (obj_t && obj_t->kind == STYPE_PTR && obj_t->as.ptr.elem &&
                         obj_t->as.ptr.elem->kind == STYPE_STRUCT) {
                    sst = obj_t->as.ptr.elem->as.struct_info;
                }
                if (sst) {
                    snprintf(mangled, sizeof(mangled), "%s.%s", sst->name, fe->as.field.field);
                    SemaSymbol *msym = sema_lookup_global(b->sema, mangled);
                    if (msym && msym->kind == SYM_FN) {
                        cname = mangled;
                    }
                }
            }

            size_t argc = e->as.call.arg_count;
            IROperand *args = argc ? (IROperand *)calloc(argc, sizeof(IROperand)) : NULL;
            for (size_t i = 0; i < argc; i++) {
                args[i] = lower_expr(b, e->as.call.args[i]);
            }

            IROperand dst = (irt == IR_VOID) ? op_none() : op_temp(new_temp(b), irt);
            if (cname) {
                IRInstr *in = emit_instr(b, IR_CALL, irt, dst, op_none(), op_none());
                if (in) {
                    in->call_name = ir_strdup(cname);
                    in->args = args;
                    in->arg_count = argc;
                } else {
                    free(args);
                }
            } else {
                IROperand fn_ptr = lower_expr(b, e->as.call.callee);
                IRInstr *in = emit_instr(b, IR_CALL_INDIRECT, irt, dst, fn_ptr, op_none());
                if (in) {
                    in->args = args;
                    in->arg_count = argc;
                } else {
                    free(args);
                }
            }
            return dst;
        }

        case EXPR_STRUCT_LIT: {
            SemaStruct *sst = sema_find_struct(b->sema, e->as.struct_lit.type_name);
            int loc_id = alloc_local_slot(b, NULL, st);
            IROperand base = op_temp(new_temp(b), IR_PTR);
            emit_instr(b, IR_ADDR_OF, IR_PTR, base, op_local(loc_id, IR_PTR), op_none());

            for (size_t i = 0; i < e->as.struct_lit.field_count; i++) {
                FieldInit *fi = &e->as.struct_lit.fields[i];
                IROperand val = lower_expr(b, fi->value);
                size_t off = 0;
                IRType ft = val.type;
                if (sst) {
                    for (size_t j = 0; j < sst->field_count; j++) {
                        if (strcmp(sst->fields[j].name, fi->name) == 0) {
                            off = sst->fields[j].offset;
                            ft = sema_to_ir_type(sst->fields[j].type);
                            break;
                        }
                    }
                }
                IROperand fptr = op_temp(new_temp(b), IR_PTR);
                emit_instr(b, IR_GEP, IR_PTR, fptr, op_clone(&base),
                           op_imm_int((int64_t)off, IR_U64));
                emit_instr(b, IR_STORE, ft, fptr, val, op_none());
            }
            return op_local(loc_id, IR_PTR);
        }

        case EXPR_ARRAY_LIT: {
            int loc_id = alloc_local_slot(b, NULL, st);
            IROperand base = op_temp(new_temp(b), IR_PTR);
            emit_instr(b, IR_ADDR_OF, IR_PTR, base, op_local(loc_id, IR_PTR), op_none());
            size_t elem_sz = (st && st->kind == STYPE_ARRAY && st->as.array.elem)
                             ? st->as.array.elem->size : 8;
            IRType elem_irt = (st && st->kind == STYPE_ARRAY && st->as.array.elem)
                              ? sema_to_ir_type(st->as.array.elem) : IR_I64;

            for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                IROperand val = lower_expr(b, e->as.array_lit.elems[i]);
                IROperand eptr = op_temp(new_temp(b), IR_PTR);
                emit_instr(b, IR_GEP, IR_PTR, eptr, op_clone(&base),
                           op_imm_int((int64_t)(i * elem_sz), IR_U64));
                emit_instr(b, IR_STORE, elem_irt, eptr, val, op_none());
            }
            return op_local(loc_id, IR_PTR);
        }
        case EXPR_IF: {
            int l_else = new_label(b);
            int l_end = new_label(b);
            IROperand res = (irt == IR_VOID) ? op_none() : op_temp(new_temp(b), irt);
            IROperand cond = lower_expr(b, e->as.if_expr.cond);
            emit_instr(b, IR_JZ, IR_VOID, op_label(l_else), cond, op_none());
            IROperand tv = lower_expr(b, e->as.if_expr.then_expr);
            if (irt != IR_VOID) {
                emit_instr(b, IR_MOV, irt, res, tv, op_none());
            }
            emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());
            emit_label(b, l_else);
            IROperand ev = lower_expr(b, e->as.if_expr.else_expr);
            if (irt != IR_VOID) {
                emit_instr(b, IR_MOV, irt, res, ev, op_none());
            }
            emit_label(b, l_end);
            return res;
        }
    }
    return op_none();
}

static IROp assignop_to_irop(AssignOp op) {
    switch (op) {
        case ASSIGN_ADD_EQ: return IR_ADD;
        case ASSIGN_SUB_EQ: return IR_SUB;
        case ASSIGN_MUL_EQ: return IR_MUL;
        case ASSIGN_DIV_EQ: return IR_DIV;
        case ASSIGN_AND_EQ: return IR_AND;
        case ASSIGN_OR_EQ:  return IR_OR;
        case ASSIGN_XOR_EQ: return IR_XOR;
        default:            return IR_NOP;
    }
}

static void lower_block(IRBuilder *b, const Stmt *blk, bool new_scope) {
    if (!blk || blk->kind != STMT_BLOCK) return;
    if (new_scope) push_local_scope(b);
    size_t defer_base = b->defer_count;

    for (size_t i = 0; i < blk->as.block.count; i++) {
        lower_stmt(b, blk->as.block.stmts[i]);
    }

    bool terminated = false;
    if (blk->as.block.count > 0) {
        StmtKind last_k = blk->as.block.stmts[blk->as.block.count - 1]->kind;
        if (last_k == STMT_RETURN || last_k == STMT_BREAK || last_k == STMT_CONTINUE) {
            terminated = true;
        }
    }

    /* Blok cikisinda ertelenen (defer) deyimleri ters sirada yay */
    if (!terminated) {
        emit_defers_down_to(b, defer_base);
    }
    b->defer_count = defer_base;
    if (new_scope) pop_local_scope(b);
}

static bool is_struct_lvalue_expr(const Expr *e) {
    if (!e) return false;
    if (e->kind == EXPR_IDENT || e->kind == EXPR_FIELD || e->kind == EXPR_INDEX) return true;
    if (e->kind == EXPR_UNARY && e->as.unary.op == UN_DEREF) return true;
    return false;
}

static void emit_struct_copy(IRBuilder *b, IROperand dst_addr, IROperand src_addr, size_t size) {
    size_t off = 0;
    while (off + 8 <= size) {
        IROperand sa = op_temp(new_temp(b), IR_PTR);
        IROperand da = op_temp(new_temp(b), IR_PTR);
        IROperand v  = op_temp(new_temp(b), IR_U64);
        emit_instr(b, IR_GEP, IR_PTR, sa, op_clone(&src_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_LOAD, IR_U64, v, sa, op_none());
        emit_instr(b, IR_GEP, IR_PTR, da, op_clone(&dst_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_STORE, IR_U64, da, v, op_none());
        off += 8;
    }
    if (off + 4 <= size) {
        IROperand sa = op_temp(new_temp(b), IR_PTR);
        IROperand da = op_temp(new_temp(b), IR_PTR);
        IROperand v  = op_temp(new_temp(b), IR_U32);
        emit_instr(b, IR_GEP, IR_PTR, sa, op_clone(&src_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_LOAD, IR_U32, v, sa, op_none());
        emit_instr(b, IR_GEP, IR_PTR, da, op_clone(&dst_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_STORE, IR_U32, da, v, op_none());
        off += 4;
    }
    if (off + 2 <= size) {
        IROperand sa = op_temp(new_temp(b), IR_PTR);
        IROperand da = op_temp(new_temp(b), IR_PTR);
        IROperand v  = op_temp(new_temp(b), IR_U16);
        emit_instr(b, IR_GEP, IR_PTR, sa, op_clone(&src_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_LOAD, IR_U16, v, sa, op_none());
        emit_instr(b, IR_GEP, IR_PTR, da, op_clone(&dst_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_STORE, IR_U16, da, v, op_none());
        off += 2;
    }
    if (off < size) {
        IROperand sa = op_temp(new_temp(b), IR_PTR);
        IROperand da = op_temp(new_temp(b), IR_PTR);
        IROperand v  = op_temp(new_temp(b), IR_U8);
        emit_instr(b, IR_GEP, IR_PTR, sa, op_clone(&src_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_LOAD, IR_U8, v, sa, op_none());
        emit_instr(b, IR_GEP, IR_PTR, da, op_clone(&dst_addr), op_imm_int((int64_t)off, IR_U64));
        emit_instr(b, IR_STORE, IR_U8, da, v, op_none());
    }
}

static void lower_stmt(IRBuilder *b, const Stmt *s) {
    if (!s) return;
    if (s->line > 0) b->current_line = s->line;
    switch (s->kind) {
        case STMT_BLOCK:
            lower_block(b, s, true);
            break;

        case STMT_LET: {
            SemaType *lt = NULL;
            if (s->as.let.type) lt = sema_resolve_type(b->sema, s->as.let.type);
            else if (s->as.let.init) lt = sema_get_expr_type(b->sema, s->as.let.init);

            IRType irt = sema_to_ir_type(lt);
            if (s->as.let.is_static) {
                char gname[256];
                snprintf(gname, sizeof(gname), "__static_%s_%s",
                         b->func && b->func->name ? b->func->name : "fn",
                         s->as.let.name);
                IRModule *m = b->mod;
                if (m->global_count == m->global_cap) {
                    size_t ncap = m->global_cap ? m->global_cap * 2 : 16;
                    IRGlobal *ng = (IRGlobal *)realloc(m->globals, ncap * sizeof(IRGlobal));
                    if (ng) { m->globals = ng; m->global_cap = ncap; }
                }
                if (m->global_count < m->global_cap) {
                    IRGlobal *g = &m->globals[m->global_count++];
                    memset(g, 0, sizeof(*g));
                    g->name = ir_strdup(gname);
                    g->size = (lt && lt->size > 0) ? lt->size : 8;
                    g->align = (lt && lt->align > 0) ? lt->align : 8;
                    g->type = irt;
                    g->is_const = !s->as.let.is_mut;
                    if (s->as.let.init) {
                        int64_t cv = 0;
                        if (sema_eval_const_int(b->sema, s->as.let.init, &cv)) {
                            g->has_init = true;
                            g->init_int = cv;
                        }
                    }
                }
                int loc_id = alloc_local_slot(b, s->as.let.name, lt);
                (void)loc_id;
                if (b->local_var_count > 0) {
                    b->locals[b->local_var_count - 1].static_global = ir_strdup(gname);
                }
                break;
            }

            int loc_id = alloc_local_slot(b, s->as.let.name, lt);
            if (s->as.let.init) {
                if (lt && lt->kind == STYPE_STRUCT && lt->size > 8 &&
                    is_struct_lvalue_expr(s->as.let.init)) {
                    IROperand dst_addr = op_temp(new_temp(b), IR_PTR);
                    emit_instr(b, IR_ADDR_OF, IR_PTR, dst_addr,
                               op_local(loc_id, IR_PTR), op_none());
                    IROperand src_addr = lower_lvalue_addr(b, s->as.let.init, NULL, NULL);
                    emit_struct_copy(b, dst_addr, src_addr, lt->size);
                } else {
                    IROperand val = lower_expr(b, s->as.let.init);
                    emit_instr(b, IR_MOV, irt, op_local(loc_id, irt), val, op_none());
                }
            }
            break;
        }

        case STMT_ASSIGN: {
            Expr *target = s->as.assign.target;
            SemaType *rhs_t = sema_get_expr_type(b->sema, s->as.assign.value);
            if (s->as.assign.op == ASSIGN_EQ && rhs_t && rhs_t->kind == STYPE_STRUCT &&
                rhs_t->size > 8 && is_struct_lvalue_expr(target) &&
                is_struct_lvalue_expr(s->as.assign.value)) {
                IROperand dst_addr = lower_lvalue_addr(b, target, NULL, NULL);
                IROperand src_addr = lower_lvalue_addr(b, s->as.assign.value, NULL, NULL);
                emit_struct_copy(b, dst_addr, src_addr, rhs_t->size);
                break;
            }
            IROperand rhs = lower_expr(b, s->as.assign.value);

            if (target->kind == EXPR_IDENT) {
                LocalVar *lv = find_local(b, target->as.ident.name);
                if (lv && lv->static_global) {
                    IROperand gop = op_global(lv->static_global, lv->ir_type);
                    if (s->as.assign.op == ASSIGN_EQ) {
                        emit_instr(b, IR_MOV, lv->ir_type, gop, rhs, op_none());
                    } else {
                        IROperand tmp = op_temp(new_temp(b), lv->ir_type);
                        emit_instr(b, assignop_to_irop(s->as.assign.op), lv->ir_type,
                                   tmp, op_global(lv->static_global, lv->ir_type), rhs);
                        emit_instr(b, IR_MOV, lv->ir_type, gop, tmp, op_none());
                    }
                    break;
                }
                if (lv) {
                    if (s->as.assign.op == ASSIGN_EQ) {
                        emit_instr(b, IR_MOV, lv->ir_type,
                                   op_local(lv->local_id, lv->ir_type), rhs, op_none());
                    } else {
                        IROperand dst = op_local(lv->local_id, lv->ir_type);
                        emit_instr(b, assignop_to_irop(s->as.assign.op), lv->ir_type,
                                   dst, op_local(lv->local_id, lv->ir_type), rhs);
                    }
                    break;
                }
            }

            bool is_vol = false;
            IRType elem_t = rhs.type;
            IROperand addr = lower_lvalue_addr(b, target, &is_vol, &elem_t);
            if (s->as.assign.op == ASSIGN_EQ) {
                IRInstr *in = emit_instr(b, IR_STORE, elem_t, addr, rhs, op_none());
                if (in) in->is_volatile = is_vol;
            } else {
                IROperand old_val = op_temp(new_temp(b), elem_t);
                IRInstr *ld = emit_instr(b, IR_LOAD, elem_t, old_val, op_clone(&addr), op_none());
                if (ld) ld->is_volatile = is_vol;
                IROperand new_val = op_temp(new_temp(b), elem_t);
                emit_instr(b, assignop_to_irop(s->as.assign.op), elem_t, new_val, old_val, rhs);
                IRInstr *st = emit_instr(b, IR_STORE, elem_t, addr, new_val, op_none());
                if (st) st->is_volatile = is_vol;
            }
            break;
        }

        case STMT_IF: {
            int l_end = new_label(b);
            int l_next = new_label(b);

            IROperand cond = lower_expr(b, s->as.if_stmt.cond);
            emit_instr(b, IR_JZ, IR_VOID, op_label(l_next), cond, op_none());
            lower_block(b, s->as.if_stmt.then_block, true);
            emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());

            for (size_t i = 0; i < s->as.if_stmt.elif_count; i++) {
                emit_label(b, l_next);
                l_next = new_label(b);
                IROperand ec = lower_expr(b, s->as.if_stmt.elifs[i].cond);
                emit_instr(b, IR_JZ, IR_VOID, op_label(l_next), ec, op_none());
                lower_block(b, s->as.if_stmt.elifs[i].block, true);
                emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());
            }

            emit_label(b, l_next);
            if (s->as.if_stmt.else_block) {
                lower_block(b, s->as.if_stmt.else_block, true);
            }
            emit_label(b, l_end);
            break;
        }

        case STMT_MATCH: {
            int l_end = new_label(b);
            IROperand raw_val = lower_expr(b, s->as.match_stmt.expr);
            IROperand val = raw_val;
            if (raw_val.kind == OP_GLOBAL || raw_val.kind == OP_IMM_STR) {
                val = op_temp(new_temp(b), raw_val.type);
                emit_instr(b, IR_MOV, raw_val.type, val, raw_val, op_none());
            }

            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                const MatchArm *arm = &s->as.match_stmt.arms[i];
                if (arm->pattern) {
                    int l_next = new_label(b);
                    IROperand pat = lower_expr(b, arm->pattern);
                    IROperand cmp = op_temp(new_temp(b), IR_BOOL);
                    emit_instr(b, IR_CMP_EQ, IR_BOOL, cmp, val, pat);
                    emit_instr(b, IR_JZ, IR_VOID, op_label(l_next), cmp, op_none());
                    if (arm->body) {
                        if (arm->body->kind == STMT_BLOCK) {
                            lower_block(b, arm->body, true);
                        } else {
                            push_local_scope(b);
                            lower_stmt(b, arm->body);
                            pop_local_scope(b);
                        }
                    }
                    emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());
                    emit_label(b, l_next);
                } else {
                    if (arm->body) {
                        if (arm->body->kind == STMT_BLOCK) {
                            lower_block(b, arm->body, true);
                        } else {
                            push_local_scope(b);
                            lower_stmt(b, arm->body);
                            pop_local_scope(b);
                        }
                    }
                    emit_instr(b, IR_JMP, IR_VOID, op_label(l_end), op_none(), op_none());
                }
            }

            emit_label(b, l_end);
            break;
        }

        case STMT_WHILE: {
            int l_cond = new_label(b);
            int l_end = new_label(b);

            int prev_brk = b->break_label;
            int prev_cont = b->continue_label;
            size_t prev_ldef = b->loop_defer_base;
            b->break_label = l_end;
            b->continue_label = l_cond;
            b->loop_defer_base = b->defer_count;

            emit_label(b, l_cond);
            IROperand cond = lower_expr(b, s->as.while_stmt.cond);
            emit_instr(b, IR_JZ, IR_VOID, op_label(l_end), cond, op_none());
            lower_block(b, s->as.while_stmt.body, true);
            emit_instr(b, IR_JMP, IR_VOID, op_label(l_cond), op_none(), op_none());
            emit_label(b, l_end);

            b->break_label = prev_brk;
            b->continue_label = prev_cont;
            b->loop_defer_base = prev_ldef;
            break;
        }

        case STMT_FOR_RANGE: {
            push_local_scope(b);
            SemaType *st = sema_get_expr_type(b->sema, s->as.for_range.start);
            IRType irt = (st && st->kind != STYPE_UNTYPED_INT) ? sema_to_ir_type(st) : IR_I64;

            IROperand start_v = lower_expr(b, s->as.for_range.start);
            IROperand end_v = lower_expr(b, s->as.for_range.end);

            int var_id = alloc_local_slot(b, s->as.for_range.var_name, st);
            IROperand var_op = op_local(var_id, irt);
            emit_instr(b, IR_MOV, irt, var_op, start_v, op_none());

            int l_cond = new_label(b);
            int l_step = new_label(b);
            int l_end = new_label(b);

            int prev_brk = b->break_label;
            int prev_cont = b->continue_label;
            size_t prev_ldef = b->loop_defer_base;
            b->break_label = l_end;
            b->continue_label = l_step;
            b->loop_defer_base = b->defer_count;

            emit_label(b, l_cond);
            IROperand cmp_res = op_temp(new_temp(b), IR_BOOL);
            IROp cmp_op = s->as.for_range.inclusive ? IR_CMP_LE : IR_CMP_LT;
            emit_instr(b, cmp_op, IR_BOOL, cmp_res, var_op, end_v);
            emit_instr(b, IR_JZ, IR_VOID, op_label(l_end), cmp_res, op_none());

            lower_block(b, s->as.for_range.body, false);

            emit_label(b, l_step);
            emit_instr(b, IR_ADD, irt, var_op, var_op, op_imm_int(1, irt));
            emit_instr(b, IR_JMP, IR_VOID, op_label(l_cond), op_none(), op_none());
            emit_label(b, l_end);

            b->break_label = prev_brk;
            b->continue_label = prev_cont;
            b->loop_defer_base = prev_ldef;
            pop_local_scope(b);
            break;
        }

        case STMT_RETURN: {
            IROperand ret_val = op_none();
            if (s->as.ret.value) {
                ret_val = lower_expr(b, s->as.ret.value);
            }
            /* return oncesinde tum aktif defer deyimlerini ters sirada yay */
            emit_defers_down_to(b, 0);
            emit_instr(b, IR_RET, b->func->return_type, op_none(), ret_val, op_none());
            break;
        }

        case STMT_BREAK:
            emit_defers_down_to(b, b->loop_defer_base);
            emit_instr(b, IR_JMP, IR_VOID, op_label(b->break_label), op_none(), op_none());
            break;

        case STMT_CONTINUE:
            emit_defers_down_to(b, b->loop_defer_base);
            emit_instr(b, IR_JMP, IR_VOID, op_label(b->continue_label), op_none(), op_none());
            break;

        case STMT_DEFER:
            push_defer(b, s->as.defer_stmt.stmt);
            break;

        case STMT_ASM: {
            size_t total_len = 1;
            for (size_t i = 0; i < s->as.asm_stmt.line_count; i++) {
                total_len += strlen(s->as.asm_stmt.lines[i]) + 1;
            }
            char *buf = (char *)malloc(total_len);
            buf[0] = '\0';
            for (size_t i = 0; i < s->as.asm_stmt.line_count; i++) {
                if (i > 0) strcat(buf, "\n");
                strcat(buf, s->as.asm_stmt.lines[i]);
            }
            size_t argc = s->as.asm_stmt.arg_count;
            IROperand *args = argc ? (IROperand *)calloc(argc, sizeof(IROperand)) : NULL;
            for (size_t i = 0; i < argc; i++) {
                args[i] = lower_expr(b, s->as.asm_stmt.args[i]);
            }
            IRInstr *in = emit_instr(b, IR_ASM, IR_VOID, op_none(), op_none(), op_none());
            if (in) {
                in->asm_text = buf;
                in->args = args;
                in->arg_count = argc;
                in->is_volatile = true;
            } else {
                free(buf);
                free(args);
            }
            break;
        }

        case STMT_EXPR:
            lower_expr(b, s->as.expr_stmt.expr);
            break;
    }
}

/* =========================================================================
 * Fonksiyon ve Global Olusturma
 * ========================================================================= */

static void add_global(IRModule *mod, const char *name, size_t size, size_t align,
                       bool is_const, const char *section, bool has_init,
                       int64_t init_int, IRType type) {
    if (mod->global_count == mod->global_cap) {
        size_t ncap = mod->global_cap ? mod->global_cap * 2 : 16;
        mod->globals = (IRGlobal *)realloc(mod->globals, ncap * sizeof(IRGlobal));
        mod->global_cap = ncap;
    }
    IRGlobal *g = &mod->globals[mod->global_count++];
    memset(g, 0, sizeof(*g));
    g->name = ir_strdup(name);
    g->size = size;
    g->align = align;
    g->is_const = is_const;
    g->section = section ? ir_strdup(section) : NULL;
    g->has_init = has_init;
    g->init_int = init_int;
    g->type = type;
}

static void build_func(IRModule *mod, SemaContext *sema, const Decl *d, const char *full_name) {
    if (mod->func_count == mod->func_cap) {
        size_t ncap = mod->func_cap ? mod->func_cap * 2 : 16;
        mod->funcs = (IRFunc *)realloc(mod->funcs, ncap * sizeof(IRFunc));
        mod->func_cap = ncap;
    }
    IRFunc *f = &mod->funcs[mod->func_count++];
    memset(f, 0, sizeof(*f));
    f->name = ir_strdup(full_name);
    f->param_count = d->as.fn.param_count;
    f->is_extern = d->as.fn.is_extern;
    f->is_inline = (d->attrs.flags & ATTR_INLINE) != 0;
    f->is_export = (d->attrs.flags & ATTR_EXPORT) != 0;

    SemaType *ret_st = d->as.fn.return_type
                       ? sema_resolve_type(sema, d->as.fn.return_type)
                       : NULL;
    f->return_type = ret_st ? sema_to_ir_type(ret_st) : IR_VOID;

    if (d->as.fn.is_extern || !d->as.fn.body) {
        return;
    }

    IRBuilder b;
    memset(&b, 0, sizeof(b));
    b.sema = sema;
    b.mod = mod;
    b.func = f;

    for (size_t i = 0; i < d->as.fn.param_count; i++) {
        SemaType *pt = sema_resolve_type(sema, d->as.fn.params[i].type);
        alloc_local_slot(&b, d->as.fn.params[i].name, pt);
    }

    lower_block(&b, d->as.fn.body, false);

    /* Void fonksiyonda sonda ret yoksa ekle */
    if (f->return_type == IR_VOID &&
        (f->instr_count == 0 || f->instrs[f->instr_count - 1].op != IR_RET)) {
        emit_instr(&b, IR_RET, IR_VOID, op_none(), op_none(), op_none());
    }

    for (size_t i = 0; i < b.local_var_count; i++) {
        free(b.locals[i].name);
    }
    free(b.locals);
    free(b.defer_stack);
}

IRModule *ir_build(Program *prog, SemaContext *sema) {
    if (!prog || !sema) return NULL;
    IRModule *mod = (IRModule *)calloc(1, sizeof(IRModule));
    if (!mod) return NULL;

    for (size_t i = 0; i < prog->count; i++) {
        const Decl *d = prog->decls[i];
        switch (d->kind) {
            case DECL_CONST: {
                SemaSymbol *sym = sema_lookup_global(sema, d->as.const_decl.name);
                size_t sz = (sym && sym->type) ? sym->type->size : 8;
                size_t al = (sym && sym->type) ? sym->type->align : 8;
                IRType irt = (sym && sym->type) ? sema_to_ir_type(sym->type) : IR_I64;
                int64_t val = sym ? sym->const_int_val : 0;
                bool has_val = sym ? sym->has_const_val : false;
                add_global(mod, d->as.const_decl.name, sz, al, true,
                           d->attrs.section_name, has_val, val, irt);
                break;
            }
            case DECL_GLOBAL: {
                SemaSymbol *sym = sema_lookup_global(sema, d->as.global_decl.name);
                size_t sz = (sym && sym->type) ? sym->type->size : 8;
                size_t al = (sym && sym->type) ? sym->type->align : 8;
                if (d->attrs.align > al) al = d->attrs.align;
                IRType irt = (sym && sym->type) ? sema_to_ir_type(sym->type) : IR_I64;
                int64_t val = 0;
                bool has_val = d->as.global_decl.init &&
                               sema_eval_const_int(sema, d->as.global_decl.init, &val);
                add_global(mod, d->as.global_decl.name, sz, al, !d->as.global_decl.is_mut,
                           d->attrs.section_name, has_val, val, irt);
                break;
            }
            case DECL_FN:
                build_func(mod, sema, d, d->as.fn.name);
                break;
            case DECL_STRUCT:
            case DECL_UNION:
                for (size_t m = 0; m < d->as.struct_decl.method_count; m++) {
                    const Decl *md = d->as.struct_decl.methods[m];
                    char mangled[256];
                    snprintf(mangled, sizeof(mangled), "%s.%s",
                             d->as.struct_decl.name, md->as.fn.name);
                    build_func(mod, sema, md, mangled);
                }
                break;
            default:
                break;
        }
    }

    return mod;
}

/* =========================================================================
 * IR Yazdirma (ir_dump)
 * ========================================================================= */

static const char *ir_type_str(IRType t) {
    switch (t) {
        case IR_I8:   return "i8";
        case IR_I16:  return "i16";
        case IR_I32:  return "i32";
        case IR_I64:  return "i64";
        case IR_U8:   return "u8";
        case IR_U16:  return "u16";
        case IR_U32:  return "u32";
        case IR_U64:  return "u64";
        case IR_F32:  return "f32";
        case IR_F64:  return "f64";
        case IR_BOOL: return "bool";
        case IR_PTR:  return "ptr";
        case IR_VOID: return "void";
    }
    return "?";
}

static const char *ir_op_str(IROp op) {
    switch (op) {
        case IR_NOP:     return "nop";
        case IR_MOV:     return "mov";
        case IR_ADD:     return "add";
        case IR_SUB:     return "sub";
        case IR_MUL:     return "mul";
        case IR_DIV:     return "div";
        case IR_MOD:     return "mod";
        case IR_AND:     return "and";
        case IR_OR:      return "or";
        case IR_XOR:     return "xor";
        case IR_SHL:     return "shl";
        case IR_SHR:     return "shr";
        case IR_NEG:     return "neg";
        case IR_NOT:     return "not";
        case IR_BITNOT:  return "bitnot";
        case IR_CMP_EQ:  return "cmp_eq";
        case IR_CMP_NE:  return "cmp_ne";
        case IR_CMP_LT:  return "cmp_lt";
        case IR_CMP_LE:  return "cmp_le";
        case IR_CMP_GT:  return "cmp_gt";
        case IR_CMP_GE:  return "cmp_ge";
        case IR_LOAD:    return "load";
        case IR_STORE:   return "store";
        case IR_ADDR_OF: return "addr_of";
        case IR_GEP:     return "gep";
        case IR_CAST:    return "cast";
        case IR_LABEL:   return "label";
        case IR_JMP:     return "jmp";
        case IR_JZ:      return "jz";
        case IR_JNZ:     return "jnz";
        case IR_CALL:    return "call";
        case IR_CALL_INDIRECT: return "call_indirect";
        case IR_RET:     return "ret";
        case IR_ASM:     return "asm";
    }
    return "?";
}

static void dump_operand(const IROperand *op, FILE *out) {
    switch (op->kind) {
        case OP_NONE:      fprintf(out, "_"); break;
        case OP_TEMP:      fprintf(out, "v%d", op->as.temp_id); break;
        case OP_LOCAL:     fprintf(out, "loc%d", op->as.local_id); break;
        case OP_GLOBAL:    fprintf(out, "@%s", op->as.global_name); break;
        case OP_IMM_INT:   fprintf(out, "%lld", (long long)op->as.imm_int); break;
        case OP_IMM_FLOAT: fprintf(out, "%g", op->as.imm_float); break;
        case OP_IMM_STR:   fprintf(out, "\"%s\"", op->as.imm_str.data); break;
        case OP_LABEL:     fprintf(out, "L%d", op->as.label_id); break;
    }
}

void ir_dump(const IRModule *mod, FILE *out) {
    if (!mod || !out) return;

    for (size_t i = 0; i < mod->global_count; i++) {
        const IRGlobal *g = &mod->globals[i];
        fprintf(out, "global %s @%s : %s (size=%zu, align=%zu",
                g->is_const ? "const" : "mut", g->name, ir_type_str(g->type),
                g->size, g->align);
        if (g->section) fprintf(out, ", section=\"%s\"", g->section);
        if (g->has_init) fprintf(out, ", init=%lld", (long long)g->init_int);
        fprintf(out, ")\n");
    }
    if (mod->global_count > 0) fprintf(out, "\n");

    for (size_t i = 0; i < mod->func_count; i++) {
        const IRFunc *f = &mod->funcs[i];
        if (f->is_export) fprintf(out, "@export ");
        if (f->is_inline) fprintf(out, "@inline ");
        if (f->is_extern) fprintf(out, "extern ");
        fprintf(out, "fn @%s(params=%zu, locals=%zu) -> %s",
                f->name, f->param_count, f->local_count, ir_type_str(f->return_type));
        if (f->is_extern) {
            fprintf(out, ";\n\n");
            continue;
        }
        fprintf(out, " {\n");
        for (size_t j = 0; j < f->instr_count; j++) {
            const IRInstr *in = &f->instrs[j];
            if (in->dead) continue;
            if (in->op == IR_LABEL) {
                fprintf(out, "L%d:\n", in->dst.as.label_id);
                continue;
            }
            fprintf(out, "  ");
            if (in->op == IR_ASM) {
                fprintf(out, "asm \"%s\"", in->asm_text ? in->asm_text : "");
                if (in->arg_count > 0) {
                    fprintf(out, " (");
                    for (size_t k = 0; k < in->arg_count; k++) {
                        if (k > 0) fprintf(out, ", ");
                        dump_operand(&in->args[k], out);
                    }
                    fprintf(out, ")");
                }
                fprintf(out, "\n");
                continue;
            }
            if (in->op == IR_CALL) {
                if (in->dst.kind != OP_NONE) {
                    dump_operand(&in->dst, out);
                    fprintf(out, " = ");
                }
                fprintf(out, "call.%s @%s(", ir_type_str(in->type),
                        in->call_name ? in->call_name : "");
                for (size_t k = 0; k < in->arg_count; k++) {
                    if (k > 0) fprintf(out, ", ");
                    dump_operand(&in->args[k], out);
                }
                fprintf(out, ")\n");
                continue;
            }
            if (in->op == IR_CALL_INDIRECT) {
                if (in->dst.kind != OP_NONE) {
                    dump_operand(&in->dst, out);
                    fprintf(out, " = ");
                }
                fprintf(out, "call_indirect.%s ", ir_type_str(in->type));
                dump_operand(&in->src1, out);
                fprintf(out, "(");
                for (size_t k = 0; k < in->arg_count; k++) {
                    if (k > 0) fprintf(out, ", ");
                    dump_operand(&in->args[k], out);
                }
                fprintf(out, ")\n");
                continue;
            }
            if (in->op == IR_STORE) {
                fprintf(out, "store%s.%s ",
                        in->is_volatile ? ".volatile" : "", ir_type_str(in->type));
                dump_operand(&in->dst, out);
                fprintf(out, ", ");
                dump_operand(&in->src1, out);
                fprintf(out, "\n");
                continue;
            }
            if (in->op == IR_RET) {
                fprintf(out, "ret");
                if (in->src1.kind != OP_NONE) {
                    fprintf(out, ".%s ", ir_type_str(in->type));
                    dump_operand(&in->src1, out);
                }
                fprintf(out, "\n");
                continue;
            }
            if (in->op == IR_JMP) {
                fprintf(out, "jmp ");
                dump_operand(&in->dst, out);
                fprintf(out, "\n");
                continue;
            }
            if (in->op == IR_JZ || in->op == IR_JNZ) {
                fprintf(out, "%s ", ir_op_str(in->op));
                dump_operand(&in->src1, out);
                fprintf(out, ", ");
                dump_operand(&in->dst, out);
                fprintf(out, "\n");
                continue;
            }

            if (in->dst.kind != OP_NONE) {
                dump_operand(&in->dst, out);
                fprintf(out, " = ");
            }
            fprintf(out, "%s%s.%s ",
                    ir_op_str(in->op),
                    in->is_volatile ? ".volatile" : "",
                    ir_type_str(in->type));
            if (in->src1.kind != OP_NONE) dump_operand(&in->src1, out);
            if (in->src2.kind != OP_NONE) {
                fprintf(out, ", ");
                dump_operand(&in->src2, out);
            }
            fprintf(out, "\n");
        }
        fprintf(out, "}\n\n");
    }
}

/* =========================================================================
 * Bellek Temizleme (ir_free)
 * ========================================================================= */

static void free_operand(IROperand *op) {
    if (!op) return;
    if (op->kind == OP_GLOBAL) {
        free(op->as.global_name);
        op->as.global_name = NULL;
    } else if (op->kind == OP_IMM_STR) {
        free(op->as.imm_str.data);
        op->as.imm_str.data = NULL;
    }
}

void ir_free(IRModule *mod) {
    if (!mod) return;

    for (size_t i = 0; i < mod->global_count; i++) {
        free(mod->globals[i].name);
        free(mod->globals[i].section);
    }
    free(mod->globals);

    for (size_t i = 0; i < mod->func_count; i++) {
        IRFunc *f = &mod->funcs[i];
        free(f->name);
        free(f->local_sizes);
        free(f->local_offsets);
        free(f->local_types);
        for (size_t j = 0; j < f->instr_count; j++) {
            IRInstr *in = &f->instrs[j];
            free_operand(&in->dst);
            free_operand(&in->src1);
            free_operand(&in->src2);
            free(in->call_name);
            free(in->asm_text);
            for (size_t k = 0; k < in->arg_count; k++) {
                free_operand(&in->args[k]);
            }
            free(in->args);
        }
        free(f->instrs);
    }
    free(mod->funcs);
    free(mod);
}
