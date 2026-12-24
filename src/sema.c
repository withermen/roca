#include "sema.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Yardimci Fonksiyonlar
 * ========================================================================= */

static char *sema_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, s, len + 1);
    return out;
}

static size_t align_up(size_t val, size_t align) {
    if (align <= 1) return val;
    size_t rem = val % align;
    return rem == 0 ? val : val + (align - rem);
}

static void sema_error(SemaContext *ctx, int line, int col, const char *fmt, ...) {
    ctx->had_error = true;
    ctx->error_count++;
    fprintf(stderr, "Sema Hatasi [%d:%d]: ", line, col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
}

static SemaType *alloc_type(SemaContext *ctx, SemaTypeKind kind, size_t size, size_t align) {
    SemaType *t = (SemaType *)calloc(1, sizeof(SemaType));
    if (!t) return NULL;
    t->kind = kind;
    t->size = size;
    t->align = align;
    if (ctx->type_count == ctx->type_cap) {
        size_t ncap = ctx->type_cap ? ctx->type_cap * 2 : 64;
        SemaType **narr = (SemaType **)realloc(ctx->all_types, ncap * sizeof(SemaType *));
        if (!narr) {
            free(t);
            return NULL;
        }
        ctx->all_types = narr;
        ctx->type_cap = ncap;
    }
    ctx->all_types[ctx->type_count++] = t;
    return t;
}

static SemaType *make_prim_type(SemaContext *ctx, SemaTypeKind kind) {
    switch (kind) {
        case STYPE_VOID:          return alloc_type(ctx, kind, 0, 1);
        case STYPE_I8:
        case STYPE_U8:
        case STYPE_BOOL:          return alloc_type(ctx, kind, 1, 1);
        case STYPE_I16:
        case STYPE_U16:           return alloc_type(ctx, kind, 2, 2);
        case STYPE_I32:
        case STYPE_U32:
        case STYPE_F32:           return alloc_type(ctx, kind, 4, 4);
        case STYPE_I64:
        case STYPE_U64:
        case STYPE_F64:
        case STYPE_USIZE:
        case STYPE_UNTYPED_INT:
        case STYPE_UNTYPED_FLOAT: return alloc_type(ctx, kind, 8, 8);
        default:                  return alloc_type(ctx, kind, 8, 8);
    }
}

static SemaType *make_ptr_type(SemaContext *ctx, SemaType *elem, bool is_volatile) {
    SemaType *t = alloc_type(ctx, STYPE_PTR, 8, 8);
    if (!t) return NULL;
    t->as.ptr.elem = elem;
    t->as.ptr.is_volatile = is_volatile;
    return t;
}

static SemaType *make_array_type(SemaContext *ctx, SemaType *elem, size_t len) {
    size_t elem_sz = elem ? elem->size : 0;
    size_t elem_al = (elem && elem->align > 0) ? elem->align : 1;
    SemaType *t = alloc_type(ctx, STYPE_ARRAY, elem_sz * len, elem_al);
    if (!t) return NULL;
    t->as.array.elem = elem;
    t->as.array.len = len;
    return t;
}

static SemaType *make_slice_type(SemaContext *ctx, SemaType *elem) {
    SemaType *t = alloc_type(ctx, STYPE_SLICE, 16, 8);
    if (!t) return NULL;
    t->as.slice.elem = elem;
    return t;
}

static SemaType *make_struct_type(SemaContext *ctx, SemaStruct *st) {
    SemaType *t = alloc_type(ctx, STYPE_STRUCT, st->size, st->align);
    if (!t) return NULL;
    t->as.struct_info = st;
    return t;
}

static SemaType *make_enum_type(SemaContext *ctx, SemaEnum *en) {
    SemaType *t = alloc_type(ctx, STYPE_ENUM, 4, 4);
    if (!t) return NULL;
    t->as.enum_info = en;
    return t;
}

/* =========================================================================
 * Expr -> SemaType* Hash Tablosu
 * ========================================================================= */

static uint64_t hash_ptr(const void *p) {
    uintptr_t v = (uintptr_t)p;
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdULL;
    v ^= v >> 33;
    return (uint64_t)v;
}

static void record_expr_type(SemaContext *ctx, const Expr *e, SemaType *t) {
    if (!e || !t) return;
    if ((ctx->expr_type_count + 1) * 2 >= ctx->expr_type_cap) {
        size_t ncap = ctx->expr_type_cap ? ctx->expr_type_cap * 2 : 128;
        SemaExprTypeEntry *narr = (SemaExprTypeEntry *)calloc(ncap, sizeof(SemaExprTypeEntry));
        if (!narr) return;
        for (size_t i = 0; i < ctx->expr_type_cap; i++) {
            if (ctx->expr_types[i].key) {
                size_t idx = (size_t)(hash_ptr(ctx->expr_types[i].key) & (ncap - 1));
                while (narr[idx].key) idx = (idx + 1) & (ncap - 1);
                narr[idx] = ctx->expr_types[i];
            }
        }
        free(ctx->expr_types);
        ctx->expr_types = narr;
        ctx->expr_type_cap = ncap;
    }
    size_t idx = (size_t)(hash_ptr(e) & (ctx->expr_type_cap - 1));
    while (ctx->expr_types[idx].key && ctx->expr_types[idx].key != e) {
        idx = (idx + 1) & (ctx->expr_type_cap - 1);
    }
    if (!ctx->expr_types[idx].key) {
        ctx->expr_type_count++;
    }
    ctx->expr_types[idx].key = e;
    ctx->expr_types[idx].val = t;
}

SemaType *sema_get_expr_type(const SemaContext *ctx, const Expr *e) {
    if (!ctx || !e || ctx->expr_type_cap == 0) return NULL;
    size_t idx = (size_t)(hash_ptr(e) & (ctx->expr_type_cap - 1));
    while (ctx->expr_types[idx].key) {
        if (ctx->expr_types[idx].key == e) return ctx->expr_types[idx].val;
        idx = (idx + 1) & (ctx->expr_type_cap - 1);
    }
    return NULL;
}

/* =========================================================================
 * Scope & Sembol Tablosu Yonetimi
 * ========================================================================= */

static SemaScope *push_scope(SemaContext *ctx) {
    SemaScope *sc = (SemaScope *)calloc(1, sizeof(SemaScope));
    if (!sc) return NULL;
    sc->parent = ctx->current_scope;
    ctx->current_scope = sc;

    if (ctx->scope_count == ctx->scope_cap) {
        size_t ncap = ctx->scope_cap ? ctx->scope_cap * 2 : 32;
        SemaScope **narr = (SemaScope **)realloc(ctx->all_scopes, ncap * sizeof(SemaScope *));
        if (narr) {
            ctx->all_scopes = narr;
            ctx->scope_cap = ncap;
        }
    }
    if (ctx->scope_count < ctx->scope_cap) {
        ctx->all_scopes[ctx->scope_count++] = sc;
    }
    return sc;
}

static void pop_scope(SemaContext *ctx) {
    if (ctx->current_scope && ctx->current_scope->parent) {
        ctx->current_scope = ctx->current_scope->parent;
    }
}

static SemaSymbol *scope_find_local(const SemaScope *sc, const char *name) {
    for (SemaSymbol *sym = sc->symbols; sym; sym = sym->next) {
        if (strcmp(sym->name, name) == 0) return sym;
    }
    return NULL;
}

static SemaSymbol *add_symbol(SemaContext *ctx, SemaScope *sc, SemaSymKind kind,
                              const char *name, SemaType *type, bool is_mut,
                              int line, int col) {
    SemaSymbol *existing = scope_find_local(sc, name);
    if (existing) {
        sema_error(ctx, line, col, "'%s' sembolu bu kapsamda zaten tanimli (ilk tanim %d:%d)",
                   name, existing->line, existing->col);
        return existing;
    }
    SemaSymbol *sym = (SemaSymbol *)calloc(1, sizeof(SemaSymbol));
    if (!sym) return NULL;
    sym->kind = kind;
    sym->name = sema_strdup(name);
    sym->type = type;
    sym->is_mut = is_mut;
    sym->is_global = (sc == ctx->global_scope);
    sym->line = line;
    sym->col = col;
    sym->next = sc->symbols;
    sc->symbols = sym;
    return sym;
}

SemaSymbol *sema_lookup(const SemaContext *ctx, const char *name) {
    for (const SemaScope *sc = ctx->current_scope; sc; sc = sc->parent) {
        SemaSymbol *sym = scope_find_local(sc, name);
        if (sym) return sym;
    }
    return NULL;
}

SemaSymbol *sema_lookup_global(const SemaContext *ctx, const char *name) {
    if (!ctx || !ctx->global_scope) return NULL;
    return scope_find_local(ctx->global_scope, name);
}

SemaStruct *sema_find_struct(const SemaContext *ctx, const char *name) {
    for (size_t i = 0; i < ctx->struct_count; i++) {
        if (strcmp(ctx->structs[i]->name, name) == 0) return ctx->structs[i];
    }
    return NULL;
}

SemaEnum *sema_find_enum(const SemaContext *ctx, const char *name) {
    for (size_t i = 0; i < ctx->enum_count; i++) {
        if (strcmp(ctx->enums[i]->name, name) == 0) return ctx->enums[i];
    }
    return NULL;
}

/* =========================================================================
 * Tip Yardimcilari & Uyumluluk
 * ========================================================================= */

static bool type_is_int(const SemaType *t) {
    if (!t) return false;
    switch (t->kind) {
        case STYPE_I8:
        case STYPE_I16:
        case STYPE_I32:
        case STYPE_I64:
        case STYPE_U8:
        case STYPE_U16:
        case STYPE_U32:
        case STYPE_U64:
        case STYPE_USIZE:
        case STYPE_UNTYPED_INT:
        case STYPE_ENUM:
            return true;
        default:
            return false;
    }
}

static bool type_is_float(const SemaType *t) {
    if (!t) return false;
    return t->kind == STYPE_F32 || t->kind == STYPE_F64 || t->kind == STYPE_UNTYPED_FLOAT;
}

static bool type_is_numeric(const SemaType *t) {
    return type_is_int(t) || type_is_float(t);
}

static bool types_equal(const SemaType *a, const SemaType *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
        case STYPE_PTR:
            return types_equal(a->as.ptr.elem, b->as.ptr.elem);
        case STYPE_ARRAY:
            return a->as.array.len == b->as.array.len &&
                   types_equal(a->as.array.elem, b->as.array.elem);
        case STYPE_SLICE:
            return types_equal(a->as.slice.elem, b->as.slice.elem);
        case STYPE_STRUCT:
            return a->as.struct_info == b->as.struct_info;
        case STYPE_ENUM:
            return a->as.enum_info == b->as.enum_info;
        case STYPE_FN:
            if (a->as.fn.param_count != b->as.fn.param_count) return false;
            if (!types_equal(a->as.fn.return_type, b->as.fn.return_type)) return false;
            for (size_t i = 0; i < a->as.fn.param_count; i++) {
                if (!types_equal(a->as.fn.param_types[i], b->as.fn.param_types[i])) return false;
            }
            return true;
        default:
            return true;
    }
}

static bool types_compatible(const SemaType *expected, const SemaType *actual) {
    if (!expected || !actual) return true; /* hata yayilimini onle */
    if (types_equal(expected, actual)) return true;

    /* Untyped int her tam sayiya ve float'a uyumlu */
    if (actual->kind == STYPE_UNTYPED_INT && type_is_numeric(expected)) return true;
    if (expected->kind == STYPE_UNTYPED_INT && type_is_int(actual)) return true;

    /* Untyped float float tiplerine uyumlu */
    if (actual->kind == STYPE_UNTYPED_FLOAT && type_is_float(expected)) return true;

    /* Tam sayilar arasi ortuk genisletme/donusum (sistem dilinde literal/degisken esnekligi) */
    if (type_is_int(expected) && type_is_int(actual)) {
        if (expected->kind != STYPE_ENUM && actual->kind != STYPE_ENUM) return true;
        if (expected->kind == STYPE_ENUM && actual->kind == STYPE_UNTYPED_INT) return true;
    }

    /* null (*void) her pointer ve fonksiyon isaretcisi tipine uyumlu */
    if (expected->kind == STYPE_PTR && actual->kind == STYPE_PTR) {
        if (expected->as.ptr.elem && expected->as.ptr.elem->kind == STYPE_VOID) return true;
        if (actual->as.ptr.elem && actual->as.ptr.elem->kind == STYPE_VOID) return true;
    }
    if (expected->kind == STYPE_FN && actual->kind == STYPE_PTR &&
        actual->as.ptr.elem && actual->as.ptr.elem->kind == STYPE_VOID) {
        return true;
    }
    if (actual->kind == STYPE_FN && expected->kind == STYPE_PTR &&
        expected->as.ptr.elem && expected->as.ptr.elem->kind == STYPE_VOID) {
        return true;
    }

    /* String literal (*u8) <-> []u8 uyumu */
    if (expected->kind == STYPE_SLICE && expected->as.slice.elem &&
        expected->as.slice.elem->kind == STYPE_U8 &&
        actual->kind == STYPE_PTR && actual->as.ptr.elem &&
        actual->as.ptr.elem->kind == STYPE_U8) {
        return true;
    }

    /* Array <-> Slice uyumu */
    if (expected->kind == STYPE_SLICE && actual->kind == STYPE_ARRAY) {
        return types_equal(expected->as.slice.elem, actual->as.array.elem);
    }

    return false;
}

static SemaType *concrete_type(SemaContext *ctx, SemaType *t) {
    if (!t) return make_prim_type(ctx, STYPE_I64);
    if (t->kind == STYPE_UNTYPED_INT) return make_prim_type(ctx, STYPE_I64);
    if (t->kind == STYPE_UNTYPED_FLOAT) return make_prim_type(ctx, STYPE_F64);
    return t;
}

/* =========================================================================
 * Sabit Ifade Degerlendirme & Tip Cozumu
 * ========================================================================= */

bool sema_eval_const_int(SemaContext *ctx, const Expr *e, int64_t *out_val) {
    if (!e) return false;
    switch (e->kind) {
        case EXPR_INT:
            *out_val = (int64_t)e->as.int_val;
            return true;
        case EXPR_CHAR:
            *out_val = (int64_t)e->as.char_val;
            return true;
        case EXPR_BOOL:
            *out_val = e->as.bool_val ? 1 : 0;
            return true;
        case EXPR_IDENT: {
            SemaSymbol *sym = sema_lookup(ctx, e->as.ident.name);
            if (sym && sym->kind == SYM_CONST && sym->has_const_val) {
                *out_val = sym->const_int_val;
                return true;
            }
            return false;
        }
        case EXPR_SIZEOF: {
            SemaType *t = sema_resolve_type(ctx, e->as.type_op.type);
            if (!t) return false;
            *out_val = (int64_t)t->size;
            return true;
        }
        case EXPR_ALIGNOF: {
            SemaType *t = sema_resolve_type(ctx, e->as.type_op.type);
            if (!t) return false;
            *out_val = (int64_t)t->align;
            return true;
        }
        case EXPR_UNARY: {
            int64_t v = 0;
            if (!sema_eval_const_int(ctx, e->as.unary.operand, &v)) return false;
            if (e->as.unary.op == UN_NEG) { *out_val = -v; return true; }
            if (e->as.unary.op == UN_BIT_NOT) { *out_val = ~v; return true; }
            if (e->as.unary.op == UN_NOT) { *out_val = !v; return true; }
            return false;
        }
        case EXPR_BINARY: {
            int64_t l = 0, r = 0;
            if (!sema_eval_const_int(ctx, e->as.binary.left, &l)) return false;
            if (!sema_eval_const_int(ctx, e->as.binary.right, &r)) return false;
            switch (e->as.binary.op) {
                case BIN_ADD:     *out_val = l + r; return true;
                case BIN_SUB:     *out_val = l - r; return true;
                case BIN_MUL:     *out_val = l * r; return true;
                case BIN_DIV:     if (r == 0) return false; *out_val = l / r; return true;
                case BIN_MOD:     if (r == 0) return false; *out_val = l % r; return true;
                case BIN_BIT_AND: *out_val = l & r; return true;
                case BIN_BIT_OR:  *out_val = l | r; return true;
                case BIN_BIT_XOR: *out_val = l ^ r; return true;
                case BIN_SHL:     *out_val = l << r; return true;
                case BIN_SHR:     *out_val = l >> r; return true;
                default:          return false;
            }
        }
        case EXPR_CAST:
            return sema_eval_const_int(ctx, e->as.cast.expr, out_val);
        default:
            return false;
    }
}

SemaType *sema_resolve_type(SemaContext *ctx, const TypeNode *tn) {
    if (!tn) return make_prim_type(ctx, STYPE_VOID);
    switch (tn->kind) {
        case TYPE_I8:    return make_prim_type(ctx, STYPE_I8);
        case TYPE_I16:   return make_prim_type(ctx, STYPE_I16);
        case TYPE_I32:   return make_prim_type(ctx, STYPE_I32);
        case TYPE_I64:   return make_prim_type(ctx, STYPE_I64);
        case TYPE_U8:    return make_prim_type(ctx, STYPE_U8);
        case TYPE_U16:   return make_prim_type(ctx, STYPE_U16);
        case TYPE_U32:   return make_prim_type(ctx, STYPE_U32);
        case TYPE_U64:   return make_prim_type(ctx, STYPE_U64);
        case TYPE_F32:   return make_prim_type(ctx, STYPE_F32);
        case TYPE_F64:   return make_prim_type(ctx, STYPE_F64);
        case TYPE_BOOL:  return make_prim_type(ctx, STYPE_BOOL);
        case TYPE_USIZE: return make_prim_type(ctx, STYPE_USIZE);
        case TYPE_VOID:  return make_prim_type(ctx, STYPE_VOID);
        case TYPE_PTR: {
            SemaType *elem = sema_resolve_type(ctx, tn->as.ptr.elem);
            return make_ptr_type(ctx, elem, tn->as.ptr.is_volatile);
        }
        case TYPE_ARRAY: {
            SemaType *elem = sema_resolve_type(ctx, tn->as.array.elem);
            int64_t len = 0;
            if (!sema_eval_const_int(ctx, tn->as.array.size, &len) || len < 0) {
                sema_error(ctx, tn->line, tn->col, "Dizi boyutu sabit ve negatif olmayan bir tamsayi olmalidir");
                len = 0;
            }
            return make_array_type(ctx, elem, (size_t)len);
        }
        case TYPE_SLICE: {
            SemaType *elem = sema_resolve_type(ctx, tn->as.slice.elem);
            return make_slice_type(ctx, elem);
        }
        case TYPE_FN: {
            SemaType *ft = alloc_type(ctx, STYPE_FN, 8, 8);
            ft->as.fn.param_count = tn->as.fn.param_count;
            if (tn->as.fn.param_count > 0) {
                ft->as.fn.param_types = (SemaType **)calloc(tn->as.fn.param_count, sizeof(SemaType *));
                for (size_t i = 0; i < tn->as.fn.param_count; i++) {
                    ft->as.fn.param_types[i] = sema_resolve_type(ctx, tn->as.fn.param_types[i]);
                }
            }
            ft->as.fn.return_type = tn->as.fn.ret_type
                                    ? sema_resolve_type(ctx, tn->as.fn.ret_type)
                                    : make_prim_type(ctx, STYPE_VOID);
            ft->as.fn.is_extern = false;
            return ft;
        }
        case TYPE_NAMED: {
            SemaStruct *st = sema_find_struct(ctx, tn->as.named.name);
            if (st) return make_struct_type(ctx, st);
            SemaEnum *en = sema_find_enum(ctx, tn->as.named.name);
            if (en) return make_enum_type(ctx, en);
            SemaSymbol *alias = sema_lookup_global(ctx, tn->as.named.name);
            if (alias && alias->kind == SYM_TYPE_ALIAS) {
                if (alias->type) return alias->type;
                if (alias->has_const_val) {
                    sema_error(ctx, tn->line, tn->col, "Dongusel tip takma adi: '%s'", tn->as.named.name);
                    return NULL;
                }
                alias->has_const_val = true;
                alias->type = sema_resolve_type(ctx, alias->decl->as.type_alias.target);
                alias->has_const_val = false;
                return alias->type;
            }
            sema_error(ctx, tn->line, tn->col, "Bilinmeyen tip: '%s'", tn->as.named.name);
            return NULL;
        }
    }
    return NULL;
}

/* =========================================================================
 * Ifade & Deyim Analizi
 * ========================================================================= */

static SemaType *analyze_expr(SemaContext *ctx, Expr *e);
static void analyze_stmt(SemaContext *ctx, Stmt *s);

static bool check_lvalue_mutable(SemaContext *ctx, const Expr *target) {
    if (!target) return false;
    switch (target->kind) {
        case EXPR_IDENT: {
            SemaSymbol *sym = sema_lookup(ctx, target->as.ident.name);
            if (!sym) return false;
            if (sym->kind == SYM_CONST || sym->kind == SYM_FN) return false;
            return sym->is_mut;
        }
        case EXPR_UNARY:
            if (target->as.unary.op == UN_DEREF) {
                /* Pointer uzerinden yazma (*p = val) her zaman mumkun */
                return true;
            }
            return false;
        case EXPR_INDEX: {
            SemaType *t = sema_get_expr_type(ctx, target->as.index.target);
            if (t && (t->kind == STYPE_PTR || t->kind == STYPE_SLICE)) return true;
            return check_lvalue_mutable(ctx, target->as.index.target);
        }
        case EXPR_FIELD: {
            SemaType *t = sema_get_expr_type(ctx, target->as.field.target);
            if (t && t->kind == STYPE_PTR) return true;
            return check_lvalue_mutable(ctx, target->as.field.target);
        }
        default:
            return false;
    }
}

static bool is_valid_lvalue(const Expr *e) {
    if (!e) return false;
    return e->kind == EXPR_IDENT ||
           (e->kind == EXPR_UNARY && e->as.unary.op == UN_DEREF) ||
           e->kind == EXPR_INDEX ||
           e->kind == EXPR_FIELD;
}

static SemaType *analyze_expr(SemaContext *ctx, Expr *e) {
    if (!e) return NULL;
    SemaType *res = NULL;

    switch (e->kind) {
        case EXPR_INT:
            res = make_prim_type(ctx, STYPE_UNTYPED_INT);
            break;
        case EXPR_FLOAT:
            res = make_prim_type(ctx, STYPE_UNTYPED_FLOAT);
            break;
        case EXPR_STRING:
            res = make_ptr_type(ctx, make_prim_type(ctx, STYPE_U8), false);
            break;
        case EXPR_CHAR:
            res = make_prim_type(ctx, STYPE_U8);
            break;
        case EXPR_BOOL:
            res = make_prim_type(ctx, STYPE_BOOL);
            break;
        case EXPR_NULL:
            res = make_ptr_type(ctx, make_prim_type(ctx, STYPE_VOID), false);
            break;
        case EXPR_IDENT: {
            SemaSymbol *sym = sema_lookup(ctx, e->as.ident.name);
            if (!sym) {
                sema_error(ctx, e->line, e->col, "Tanimsiz degisken veya sembol: '%s'",
                           e->as.ident.name);
                res = NULL;
            } else {
                res = sym->type;
            }
            break;
        }
        case EXPR_BINARY: {
            SemaType *lt = analyze_expr(ctx, e->as.binary.left);
            SemaType *rt = analyze_expr(ctx, e->as.binary.right);
            BinOp op = e->as.binary.op;

            if (op == BIN_AND || op == BIN_OR) {
                if (lt && lt->kind != STYPE_BOOL) {
                    sema_error(ctx, e->line, e->col, "Mantiksal operator sol tarafi 'bool' olmalidir");
                }
                if (rt && rt->kind != STYPE_BOOL) {
                    sema_error(ctx, e->line, e->col, "Mantiksal operator sag tarafi 'bool' olmalidir");
                }
                res = make_prim_type(ctx, STYPE_BOOL);
            } else if (op == BIN_EQ || op == BIN_NEQ || op == BIN_LT ||
                       op == BIN_LE || op == BIN_GT || op == BIN_GE) {
                if (lt && rt && !types_compatible(lt, rt) && !types_compatible(rt, lt)) {
                    sema_error(ctx, e->line, e->col, "Karsilastirma ifadelerinde uyumsuz tipler");
                }
                res = make_prim_type(ctx, STYPE_BOOL);
            } else if (op == BIN_BIT_AND || op == BIN_BIT_OR || op == BIN_BIT_XOR ||
                       op == BIN_SHL || op == BIN_SHR) {
                if ((lt && !type_is_int(lt)) || (rt && !type_is_int(rt))) {
                    sema_error(ctx, e->line, e->col, "Bitsel operatorler yalnizca tamsayilarla kullanilabilir");
                }
                if (lt && lt->kind != STYPE_UNTYPED_INT) res = lt;
                else if (rt && rt->kind != STYPE_UNTYPED_INT) res = rt;
                else res = make_prim_type(ctx, STYPE_UNTYPED_INT);
            } else {
                /* +, -, *, /, % */
                if ((lt && !type_is_numeric(lt) && lt->kind != STYPE_PTR) ||
                    (rt && !type_is_numeric(rt) && rt->kind != STYPE_PTR)) {
                    sema_error(ctx, e->line, e->col, "Aritmetik operator icin gecersiz tip");
                }
                if (lt && lt->kind != STYPE_UNTYPED_INT && lt->kind != STYPE_UNTYPED_FLOAT) {
                    res = lt;
                } else if (rt && rt->kind != STYPE_UNTYPED_INT && rt->kind != STYPE_UNTYPED_FLOAT) {
                    res = rt;
                } else {
                    res = lt ? lt : rt;
                }
            }
            break;
        }
        case EXPR_UNARY: {
            SemaType *ot = analyze_expr(ctx, e->as.unary.operand);
            switch (e->as.unary.op) {
                case UN_NEG:
                    if (ot && !type_is_numeric(ot)) {
                        sema_error(ctx, e->line, e->col, "'-' operatoru sayisal tip gerektirir");
                    }
                    res = ot;
                    break;
                case UN_NOT:
                    if (ot && ot->kind != STYPE_BOOL) {
                        sema_error(ctx, e->line, e->col, "'not' operatoru 'bool' tip gerektirir");
                    }
                    res = make_prim_type(ctx, STYPE_BOOL);
                    break;
                case UN_BIT_NOT:
                    if (ot && !type_is_int(ot)) {
                        sema_error(ctx, e->line, e->col, "'~' operatoru tamsayi tip gerektirir");
                    }
                    res = ot;
                    break;
                case UN_DEREF:
                    if (ot && ot->kind != STYPE_PTR) {
                        sema_error(ctx, e->line, e->col, "'*' yalnizca isaretci (pointer) tiplerinde kullanilabilir");
                        res = NULL;
                    } else if (ot) {
                        res = ot->as.ptr.elem;
                    }
                    break;
                case UN_ADDR:
                    if (!is_valid_lvalue(e->as.unary.operand)) {
                        sema_error(ctx, e->line, e->col, "'&' yalnizca lvalue ifadelerin adresini alabilir");
                    }
                    res = ot ? make_ptr_type(ctx, ot, false) : NULL;
                    break;
            }
            break;
        }
        case EXPR_CALL: {
            SemaType *fn_type = NULL;
            if (e->as.call.callee->kind == EXPR_FIELD) {
                /* Metod cagrisi: obj.method(...) */
                Expr *fe = e->as.call.callee;
                SemaType *obj_t = analyze_expr(ctx, fe->as.field.target);
                SemaStruct *st = NULL;
                if (obj_t && obj_t->kind == STYPE_STRUCT) st = obj_t->as.struct_info;
                else if (obj_t && obj_t->kind == STYPE_PTR && obj_t->as.ptr.elem &&
                         obj_t->as.ptr.elem->kind == STYPE_STRUCT) {
                    st = obj_t->as.ptr.elem->as.struct_info;
                }
                if (st) {
                    char mangled[256];
                    snprintf(mangled, sizeof(mangled), "%s.%s", st->name, fe->as.field.field);
                    SemaSymbol *msym = sema_lookup_global(ctx, mangled);
                    if (msym && msym->type && msym->type->kind == STYPE_FN) {
                        fn_type = msym->type;
                        record_expr_type(ctx, fe, fn_type);
                    } else {
                        SemaType *field_t = NULL;
                        for (size_t i = 0; i < st->field_count; i++) {
                            if (strcmp(st->fields[i].name, fe->as.field.field) == 0) {
                                field_t = st->fields[i].type;
                                break;
                            }
                        }
                        if (field_t) {
                            fn_type = field_t;
                            record_expr_type(ctx, fe, fn_type);
                        } else {
                            sema_error(ctx, fe->line, fe->col, "'%s' yapisinda '%s' metodu bulunamadi",
                                       st->name, fe->as.field.field);
                        }
                    }
                } else if (obj_t) {
                    sema_error(ctx, fe->line, fe->col, "Metod cagrisi icin struct tipi bekleniyordu");
                }
            } else {
                fn_type = analyze_expr(ctx, e->as.call.callee);
            }

            if (fn_type && fn_type->kind == STYPE_FN) {
                if (e->as.call.arg_count != fn_type->as.fn.param_count) {
                    sema_error(ctx, e->line, e->col,
                               "Fonksiyon cagrisinda yanlis arguman sayisi: %zu bekleniyor, %zu verildi",
                               fn_type->as.fn.param_count, e->as.call.arg_count);
                }
                size_t n = e->as.call.arg_count < fn_type->as.fn.param_count
                           ? e->as.call.arg_count : fn_type->as.fn.param_count;
                for (size_t i = 0; i < e->as.call.arg_count; i++) {
                    SemaType *at = analyze_expr(ctx, e->as.call.args[i]);
                    if (i < n && at && !types_compatible(fn_type->as.fn.param_types[i], at)) {
                        sema_error(ctx, e->as.call.args[i]->line, e->as.call.args[i]->col,
                                   "%zu. arguman tipi uyumsuz", i + 1);
                    }
                }
                res = fn_type->as.fn.return_type;
            } else {
                for (size_t i = 0; i < e->as.call.arg_count; i++) {
                    analyze_expr(ctx, e->as.call.args[i]);
                }
                if (fn_type) {
                    sema_error(ctx, e->line, e->col, "Cagrilabilir fonksiyon bekleniyordu");
                }
            }
            break;
        }
        case EXPR_INDEX: {
            SemaType *tt = analyze_expr(ctx, e->as.index.target);
            SemaType *it = analyze_expr(ctx, e->as.index.index);
            if (it && !type_is_int(it)) {
                sema_error(ctx, e->as.index.index->line, e->as.index.index->col,
                           "Dizi indeksi tamsayi olmalidir");
            }
            if (tt) {
                if (tt->kind == STYPE_ARRAY) res = tt->as.array.elem;
                else if (tt->kind == STYPE_SLICE) res = tt->as.slice.elem;
                else if (tt->kind == STYPE_PTR) res = tt->as.ptr.elem;
                else {
                    sema_error(ctx, e->line, e->col, "Indeksleme yalnizca dizi, slice veya pointer uzerinde yapilabilir");
                }
            }
            break;
        }
        case EXPR_FIELD: {
            SemaType *tt = analyze_expr(ctx, e->as.field.target);
            if (tt) {
                SemaStruct *st = NULL;
                if (tt->kind == STYPE_STRUCT) st = tt->as.struct_info;
                else if (tt->kind == STYPE_PTR && tt->as.ptr.elem &&
                         tt->as.ptr.elem->kind == STYPE_STRUCT) {
                    st = tt->as.ptr.elem->as.struct_info;
                }
                if (!st) {
                    sema_error(ctx, e->line, e->col, "Alan erisimi ('.%s') icin struct tipi gerekli",
                               e->as.field.field);
                } else {
                    bool found = false;
                    for (size_t i = 0; i < st->field_count; i++) {
                        if (strcmp(st->fields[i].name, e->as.field.field) == 0) {
                            res = st->fields[i].type;
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        sema_error(ctx, e->line, e->col, "'%s' yapisinda '%s' alani bulunamadi",
                                   st->name, e->as.field.field);
                    }
                }
            }
            break;
        }
        case EXPR_CAST: {
            analyze_expr(ctx, e->as.cast.expr);
            res = sema_resolve_type(ctx, e->as.cast.target_type);
            break;
        }
        case EXPR_SIZEOF:
            sema_resolve_type(ctx, e->as.type_op.type);
            res = make_prim_type(ctx, STYPE_USIZE);
            break;
        case EXPR_ALIGNOF:
            sema_resolve_type(ctx, e->as.type_op.type);
            res = make_prim_type(ctx, STYPE_USIZE);
            break;
        case EXPR_STRUCT_LIT: {
            SemaStruct *st = sema_find_struct(ctx, e->as.struct_lit.type_name);
            if (!st) {
                sema_error(ctx, e->line, e->col, "Bilinmeyen struct tipi: '%s'",
                           e->as.struct_lit.type_name);
            }
            for (size_t i = 0; i < e->as.struct_lit.field_count; i++) {
                FieldInit *fi = &e->as.struct_lit.fields[i];
                SemaType *vt = analyze_expr(ctx, fi->value);
                if (st) {
                    SemaField *sf = NULL;
                    for (size_t j = 0; j < st->field_count; j++) {
                        if (strcmp(st->fields[j].name, fi->name) == 0) {
                            sf = &st->fields[j];
                            break;
                        }
                    }
                    if (!sf) {
                        sema_error(ctx, e->line, e->col, "'%s' yapisinda '%s' alani yok",
                                   st->name, fi->name);
                    } else if (vt && !types_compatible(sf->type, vt)) {
                        sema_error(ctx, fi->value->line, fi->value->col,
                                   "'%s.%s' alani icin uyumsuz tip", st->name, fi->name);
                    }
                }
            }
            if (st) res = make_struct_type(ctx, st);
            break;
        }
        case EXPR_ARRAY_LIT: {
            SemaType *elem_t = NULL;
            for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                SemaType *et = analyze_expr(ctx, e->as.array_lit.elems[i]);
                if (!elem_t && et) {
                    elem_t = concrete_type(ctx, et);
                } else if (elem_t && et && !types_compatible(elem_t, et)) {
                    sema_error(ctx, e->as.array_lit.elems[i]->line,
                               e->as.array_lit.elems[i]->col,
                               "Dizi literalindeki eleman tipleri uyumsuz");
                }
            }
            if (!elem_t) elem_t = make_prim_type(ctx, STYPE_I64);
            res = make_array_type(ctx, elem_t, e->as.array_lit.elem_count);
            break;
        }
        case EXPR_IF: {
            SemaType *ct = analyze_expr(ctx, e->as.if_expr.cond);
            if (ct && ct->kind != STYPE_BOOL) {
                sema_error(ctx, e->as.if_expr.cond->line, e->as.if_expr.cond->col,
                           "if ifadesi kosulu 'bool' tipinde olmalidir");
            }
            SemaType *tt = analyze_expr(ctx, e->as.if_expr.then_expr);
            SemaType *et = analyze_expr(ctx, e->as.if_expr.else_expr);
            if (tt && et && !types_compatible(tt, et) && !types_compatible(et, tt)) {
                sema_error(ctx, e->line, e->col, "if/else ifadesi dallari uyumsuz tipler donduruyor");
            }
            if (tt && tt->kind != STYPE_UNTYPED_INT && tt->kind != STYPE_UNTYPED_FLOAT) {
                res = tt;
            } else if (et && et->kind != STYPE_UNTYPED_INT && et->kind != STYPE_UNTYPED_FLOAT) {
                res = et;
            } else {
                res = tt ? tt : et;
            }
            break;
        }
    }

    if (res) record_expr_type(ctx, e, res);
    return res;
}

static void analyze_block(SemaContext *ctx, Stmt *b, bool new_scope) {
    if (!b || b->kind != STMT_BLOCK) return;
    if (new_scope) push_scope(ctx);
    for (size_t i = 0; i < b->as.block.count; i++) {
        analyze_stmt(ctx, b->as.block.stmts[i]);
    }
    if (new_scope) pop_scope(ctx);
}

static void analyze_stmt(SemaContext *ctx, Stmt *s) {
    if (!s) return;
    switch (s->kind) {
        case STMT_BLOCK:
            analyze_block(ctx, s, true);
            break;

        case STMT_LET: {
            SemaType *decl_t = s->as.let.type ? sema_resolve_type(ctx, s->as.let.type) : NULL;
            SemaType *init_t = s->as.let.init ? analyze_expr(ctx, s->as.let.init) : NULL;

            if (decl_t && init_t && !types_compatible(decl_t, init_t)) {
                sema_error(ctx, s->line, s->col, "'%s' degiskeni icin baslangic degeri tipi uyumsuz",
                           s->as.let.name);
            }
            SemaType *final_t = decl_t ? decl_t : concrete_type(ctx, init_t);
            if (!decl_t && !init_t) {
                sema_error(ctx, s->line, s->col, "'%s' degiskeni icin tip veya baslangic degeri gerekli",
                           s->as.let.name);
            }
            add_symbol(ctx, ctx->current_scope, SYM_VAR, s->as.let.name, final_t,
                       s->as.let.is_mut, s->line, s->col);
            break;
        }

        case STMT_ASSIGN: {
            SemaType *lt = analyze_expr(ctx, s->as.assign.target);
            SemaType *rt = analyze_expr(ctx, s->as.assign.value);

            if (!is_valid_lvalue(s->as.assign.target)) {
                sema_error(ctx, s->line, s->col, "Atama hedefi gecerli bir lvalue degil");
            } else if (!check_lvalue_mutable(ctx, s->as.assign.target)) {
                const char *vname = (s->as.assign.target->kind == EXPR_IDENT)
                                    ? s->as.assign.target->as.ident.name : "<ifade>";
                sema_error(ctx, s->line, s->col,
                           "'%s' degiskenine yeniden atama yapilamaz ('mut' ile tanimlanmali)",
                           vname);
            }

            if (lt && rt && !types_compatible(lt, rt)) {
                sema_error(ctx, s->line, s->col, "Atama isleminde tip uyumsuzlugu");
            }
            break;
        }

        case STMT_IF: {
            SemaType *ct = analyze_expr(ctx, s->as.if_stmt.cond);
            if (ct && ct->kind != STYPE_BOOL) {
                sema_error(ctx, s->as.if_stmt.cond->line, s->as.if_stmt.cond->col,
                           "'if' kosulu 'bool' tipinde olmalidir");
            }
            analyze_block(ctx, s->as.if_stmt.then_block, true);
            for (size_t i = 0; i < s->as.if_stmt.elif_count; i++) {
                SemaType *ect = analyze_expr(ctx, s->as.if_stmt.elifs[i].cond);
                if (ect && ect->kind != STYPE_BOOL) {
                    sema_error(ctx, s->as.if_stmt.elifs[i].cond->line,
                               s->as.if_stmt.elifs[i].cond->col,
                               "'elif' kosulu 'bool' tipinde olmalidir");
                }
                analyze_block(ctx, s->as.if_stmt.elifs[i].block, true);
            }
            if (s->as.if_stmt.else_block) {
                analyze_block(ctx, s->as.if_stmt.else_block, true);
            }
            break;
        }

        case STMT_MATCH: {
            SemaType *et = analyze_expr(ctx, s->as.match_stmt.expr);
            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                MatchArm *arm = &s->as.match_stmt.arms[i];
                if (arm->pattern) {
                    SemaType *pt = analyze_expr(ctx, arm->pattern);
                    if (et && pt && !types_compatible(et, pt) && !types_compatible(pt, et)) {
                        sema_error(ctx, arm->pattern->line, arm->pattern->col,
                                   "match kolu deseni ifade tipiyle uyumsuz");
                    }
                }
                if (arm->body) {
                    if (arm->body->kind == STMT_BLOCK) {
                        analyze_block(ctx, arm->body, true);
                    } else {
                        push_scope(ctx);
                        analyze_stmt(ctx, arm->body);
                        pop_scope(ctx);
                    }
                }
            }
            break;
        }

        case STMT_WHILE: {
            SemaType *ct = analyze_expr(ctx, s->as.while_stmt.cond);
            if (ct && ct->kind != STYPE_BOOL) {
                sema_error(ctx, s->as.while_stmt.cond->line, s->as.while_stmt.cond->col,
                           "'while' kosulu 'bool' tipinde olmalidir");
            }
            ctx->loop_depth++;
            analyze_block(ctx, s->as.while_stmt.body, true);
            ctx->loop_depth--;
            break;
        }

        case STMT_FOR_RANGE: {
            SemaType *st = analyze_expr(ctx, s->as.for_range.start);
            SemaType *et = analyze_expr(ctx, s->as.for_range.end);
            if (st && !type_is_int(st)) {
                sema_error(ctx, s->as.for_range.start->line, s->as.for_range.start->col,
                           "'for' baslangic degeri tamsayi olmalidir");
            }
            if (et && !type_is_int(et)) {
                sema_error(ctx, s->as.for_range.end->line, s->as.for_range.end->col,
                           "'for' bitis degeri tamsayi olmalidir");
            }
            SemaType *var_t = (st && st->kind != STYPE_UNTYPED_INT) ? st
                            : (et && et->kind != STYPE_UNTYPED_INT) ? et
                            : make_prim_type(ctx, STYPE_I64);
            push_scope(ctx);
            add_symbol(ctx, ctx->current_scope, SYM_VAR, s->as.for_range.var_name,
                       var_t, false, s->line, s->col);
            ctx->loop_depth++;
            analyze_block(ctx, s->as.for_range.body, false);
            ctx->loop_depth--;
            pop_scope(ctx);
            break;
        }

        case STMT_RETURN: {
            SemaType *ret_t = ctx->current_return_type;
            if (s->as.ret.value) {
                SemaType *vt = analyze_expr(ctx, s->as.ret.value);
                if (ret_t && ret_t->kind == STYPE_VOID) {
                    sema_error(ctx, s->line, s->col, "void fonksiyon deger donduremez");
                } else if (ret_t && vt && !types_compatible(ret_t, vt)) {
                    sema_error(ctx, s->line, s->col, "return degeri fonksiyonun donus tipiyle uyumsuz");
                }
            } else {
                if (ret_t && ret_t->kind != STYPE_VOID) {
                    sema_error(ctx, s->line, s->col, "void olmayan fonksiyonda return degeri eksik");
                }
            }
            break;
        }

        case STMT_BREAK:
            if (ctx->loop_depth <= 0) {
                sema_error(ctx, s->line, s->col, "'break' dongu disinda kullanilamaz");
            }
            break;

        case STMT_CONTINUE:
            if (ctx->loop_depth <= 0) {
                sema_error(ctx, s->line, s->col, "'continue' dongu disinda kullanilamaz");
            }
            break;

        case STMT_DEFER:
            analyze_stmt(ctx, s->as.defer_stmt.stmt);
            break;

        case STMT_ASM:
            for (size_t i = 0; i < s->as.asm_stmt.arg_count; i++) {
                analyze_expr(ctx, s->as.asm_stmt.args[i]);
            }
            break;

        case STMT_EXPR:
            analyze_expr(ctx, s->as.expr_stmt.expr);
            break;
    }
}

/* =========================================================================
 * Ust Duzey Bildirimlerin Analizi (Pass 1 & Pass 2)
 * ========================================================================= */

static void register_fn_sig(SemaContext *ctx, Decl *d, const char *full_name) {
    SemaType *ft = alloc_type(ctx, STYPE_FN, 8, 8);
    ft->as.fn.param_count = d->as.fn.param_count;
    ft->as.fn.is_extern = d->as.fn.is_extern;
    if (d->as.fn.param_count > 0) {
        ft->as.fn.param_types = (SemaType **)calloc(d->as.fn.param_count, sizeof(SemaType *));
        for (size_t i = 0; i < d->as.fn.param_count; i++) {
            ft->as.fn.param_types[i] = sema_resolve_type(ctx, d->as.fn.params[i].type);
        }
    }
    ft->as.fn.return_type = d->as.fn.return_type
                            ? sema_resolve_type(ctx, d->as.fn.return_type)
                            : make_prim_type(ctx, STYPE_VOID);
    SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_FN, full_name, ft, false, d->line, d->col);
    if (sym) sym->decl = d;
}

static void compute_struct_layout(SemaContext *ctx, SemaStruct *st) {
    Decl *d = st->decl;
    st->is_packed = (d->attrs.flags & ATTR_PACKED) != 0;
    st->is_union = (d->kind == DECL_UNION);
    st->field_count = d->as.struct_decl.field_count;
    if (st->field_count > 0) {
        st->fields = (SemaField *)calloc(st->field_count, sizeof(SemaField));
    }

    size_t offset = 0;
    size_t max_size = 0;
    size_t max_align = 1;

    for (size_t i = 0; i < st->field_count; i++) {
        StructField *sf = &d->as.struct_decl.fields[i];
        SemaType *ft = sema_resolve_type(ctx, sf->type);
        size_t fsize = ft ? ft->size : 0;
        size_t falign = (ft && ft->align > 0) ? ft->align : 1;

        if (st->is_packed) {
            falign = 1;
        } else if (falign > max_align) {
            max_align = falign;
        }

        if (st->is_union) {
            st->fields[i].name = sema_strdup(sf->name);
            st->fields[i].type = ft;
            st->fields[i].offset = 0;
            st->fields[i].is_pub = sf->is_pub;
            if (fsize > max_size) max_size = fsize;
        } else {
            if (!st->is_packed) {
                offset = align_up(offset, falign);
            }
            st->fields[i].name = sema_strdup(sf->name);
            st->fields[i].type = ft;
            st->fields[i].offset = offset;
            st->fields[i].is_pub = sf->is_pub;
            offset += fsize;
        }
    }

    if (st->is_union) {
        offset = max_size;
    }

    if (d->attrs.align > 0) {
        if (st->is_packed) {
            max_align = d->attrs.align;
        } else if (d->attrs.align > max_align) {
            max_align = d->attrs.align;
        }
    }

    st->align = max_align;
    st->size = st->is_packed ? (d->attrs.align > 0 ? align_up(offset, max_align) : offset)
                             : align_up(offset, max_align);
}

static void analyze_fn_body(SemaContext *ctx, Decl *d) {
    if (!d->as.fn.body) return;
    SemaType *ret_t = d->as.fn.return_type
                      ? sema_resolve_type(ctx, d->as.fn.return_type)
                      : make_prim_type(ctx, STYPE_VOID);
    SemaType *prev_ret = ctx->current_return_type;
    ctx->current_return_type = ret_t;

    push_scope(ctx);
    for (size_t i = 0; i < d->as.fn.param_count; i++) {
        SemaType *pt = sema_resolve_type(ctx, d->as.fn.params[i].type);
        add_symbol(ctx, ctx->current_scope, SYM_PARAM, d->as.fn.params[i].name,
                   pt, false, d->line, d->col);
    }
    analyze_block(ctx, d->as.fn.body, false);
    pop_scope(ctx);

    ctx->current_return_type = prev_ret;
}

/* =========================================================================
 * Public API
 * ========================================================================= */

static void register_builtin_fn(SemaContext *ctx, const char *name,
                                SemaType *ret_type, size_t param_count, ...) {
    SemaType *ft = alloc_type(ctx, STYPE_FN, 8, 8);
    if (!ft) return;
    ft->as.fn.param_count = param_count;
    ft->as.fn.is_extern = true;
    ft->as.fn.return_type = ret_type ? ret_type : make_prim_type(ctx, STYPE_VOID);
    if (param_count > 0) {
        ft->as.fn.param_types = (SemaType **)calloc(param_count, sizeof(SemaType *));
        if (!ft->as.fn.param_types) return;
        va_list ap;
        va_start(ap, param_count);
        for (size_t i = 0; i < param_count; i++) {
            ft->as.fn.param_types[i] = va_arg(ap, SemaType *);
        }
        va_end(ap);
    }
    add_symbol(ctx, ctx->global_scope, SYM_FN, name, ft, false, 0, 0);
}

static void register_builtins(SemaContext *ctx) {
    SemaType *t_void    = make_prim_type(ctx, STYPE_VOID);
    SemaType *t_bool    = make_prim_type(ctx, STYPE_BOOL);
    SemaType *t_u8      = make_prim_type(ctx, STYPE_U8);
    SemaType *t_u16     = make_prim_type(ctx, STYPE_U16);
    SemaType *t_u32     = make_prim_type(ctx, STYPE_U32);
    SemaType *t_u64     = make_prim_type(ctx, STYPE_U64);
    SemaType *t_ptr_u32 = make_ptr_type(ctx, t_u32, false);
    SemaType *t_ptr_u64 = make_ptr_type(ctx, t_u64, false);

    register_builtin_fn(ctx, "atomic_load_u32",  t_u32,  1, t_ptr_u32);
    register_builtin_fn(ctx, "atomic_store_u32", t_void, 2, t_ptr_u32, t_u32);
    register_builtin_fn(ctx, "atomic_add_u32",   t_u32,  2, t_ptr_u32, t_u32);
    register_builtin_fn(ctx, "atomic_sub_u32",   t_u32,  2, t_ptr_u32, t_u32);
    register_builtin_fn(ctx, "atomic_cas_u32",   t_bool, 3, t_ptr_u32, t_u32, t_u32);

    register_builtin_fn(ctx, "atomic_load_u64",  t_u64,  1, t_ptr_u64);
    register_builtin_fn(ctx, "atomic_store_u64", t_void, 2, t_ptr_u64, t_u64);
    register_builtin_fn(ctx, "atomic_add_u64",   t_u64,  2, t_ptr_u64, t_u64);
    register_builtin_fn(ctx, "atomic_sub_u64",   t_u64,  2, t_ptr_u64, t_u64);
    register_builtin_fn(ctx, "atomic_cas_u64",   t_bool, 3, t_ptr_u64, t_u64, t_u64);

    register_builtin_fn(ctx, "inb",  t_u8,   1, t_u16);
    register_builtin_fn(ctx, "outb", t_void, 2, t_u16, t_u8);
    register_builtin_fn(ctx, "inw",  t_u16,  1, t_u16);
    register_builtin_fn(ctx, "outw", t_void, 2, t_u16, t_u16);
    register_builtin_fn(ctx, "inl",  t_u32,  1, t_u16);
    register_builtin_fn(ctx, "outl", t_void, 2, t_u16, t_u32);

    register_builtin_fn(ctx, "rdtsc",       t_u64,  0);
    register_builtin_fn(ctx, "read_cr0",    t_u64,  0);
    register_builtin_fn(ctx, "read_cr2",    t_u64,  0);
    register_builtin_fn(ctx, "read_cr3",    t_u64,  0);
    register_builtin_fn(ctx, "read_cr4",    t_u64,  0);
    register_builtin_fn(ctx, "write_cr0",   t_void, 1, t_u64);
    register_builtin_fn(ctx, "write_cr3",   t_void, 1, t_u64);
    register_builtin_fn(ctx, "write_cr4",   t_void, 1, t_u64);
    register_builtin_fn(ctx, "invlpg",      t_void, 1, t_u64);
    register_builtin_fn(ctx, "lgdt",        t_void, 1, t_u64);
    register_builtin_fn(ctx, "lidt",        t_void, 1, t_u64);
    register_builtin_fn(ctx, "ltr",         t_void, 1, t_u16);
    register_builtin_fn(ctx, "irq_save",    t_u64,  0);
    register_builtin_fn(ctx, "irq_restore", t_void, 1, t_u64);
    register_builtin_fn(ctx, "rdmsr",       t_u64,  1, t_u32);
    register_builtin_fn(ctx, "wrmsr",       t_void, 2, t_u32, t_u64);
    register_builtin_fn(ctx, "swapgs",      t_void, 0);
    register_builtin_fn(ctx, "sgdt",        t_void, 1, t_u64);
    register_builtin_fn(ctx, "sidt",        t_void, 1, t_u64);
    register_builtin_fn(ctx, "fxsave",      t_void, 1, t_u64);
    register_builtin_fn(ctx, "fxrstor",     t_void, 1, t_u64);
    register_builtin_fn(ctx, "rdfsbase",    t_u64,  0);
    register_builtin_fn(ctx, "wrfsbase",    t_void, 1, t_u64);
    register_builtin_fn(ctx, "cpuid_eax",   t_u32,  2, t_u32, t_u32);
    register_builtin_fn(ctx, "cpuid_ebx",   t_u32,  2, t_u32, t_u32);
    register_builtin_fn(ctx, "cpuid_ecx",   t_u32,  2, t_u32, t_u32);
    register_builtin_fn(ctx, "cpuid_edx",   t_u32,  2, t_u32, t_u32);
    register_builtin_fn(ctx, "xgetbv",      t_u64,  1, t_u32);
    register_builtin_fn(ctx, "xsetbv",      t_void, 2, t_u32, t_u64);
}

void sema_init(SemaContext *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->global_scope = push_scope(ctx);
    ctx->current_scope = ctx->global_scope;
    register_builtins(ctx);
}

void sema_free(SemaContext *ctx) {
    if (!ctx) return;

    for (size_t i = 0; i < ctx->scope_count; i++) {
        SemaScope *sc = ctx->all_scopes[i];
        SemaSymbol *sym = sc->symbols;
        while (sym) {
            SemaSymbol *next = sym->next;
            free(sym->name);
            free(sym);
            sym = next;
        }
        free(sc);
    }
    free(ctx->all_scopes);

    for (size_t i = 0; i < ctx->struct_count; i++) {
        SemaStruct *st = ctx->structs[i];
        for (size_t j = 0; j < st->field_count; j++) {
            free(st->fields[j].name);
        }
        free(st->fields);
        free(st->name);
        free(st);
    }
    free(ctx->structs);

    for (size_t i = 0; i < ctx->enum_count; i++) {
        SemaEnum *en = ctx->enums[i];
        for (size_t j = 0; j < en->variant_count; j++) {
            free(en->variants[j].name);
        }
        free(en->variants);
        free(en->name);
        free(en);
    }
    free(ctx->enums);

    for (size_t i = 0; i < ctx->type_count; i++) {
        SemaType *t = ctx->all_types[i];
        if (t->kind == STYPE_FN) {
            free(t->as.fn.param_types);
        }
        free(t);
    }
    free(ctx->all_types);

    free(ctx->expr_types);
    memset(ctx, 0, sizeof(*ctx));
}

bool sema_analyze(Program *prog, SemaContext *ctx) {
    if (!ctx->global_scope) sema_init(ctx);
    if (!prog) return false;

    /* Pass 1a: Struct ve Enum isimlerini kaydet */
    for (size_t i = 0; i < prog->count; i++) {
        Decl *d = prog->decls[i];
        if (d->kind == DECL_STRUCT || d->kind == DECL_UNION) {
            SemaStruct *st = (SemaStruct *)calloc(1, sizeof(SemaStruct));
            st->name = sema_strdup(d->as.struct_decl.name);
            st->decl = d;
            if (ctx->struct_count == ctx->struct_cap) {
                size_t ncap = ctx->struct_cap ? ctx->struct_cap * 2 : 16;
                ctx->structs = (SemaStruct **)realloc(ctx->structs, ncap * sizeof(SemaStruct *));
                ctx->struct_cap = ncap;
            }
            ctx->structs[ctx->struct_count++] = st;
            SemaType *st_type = make_struct_type(ctx, st);
            SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_STRUCT,
                                         st->name, st_type, false, d->line, d->col);
            if (sym) sym->decl = d;
        } else if (d->kind == DECL_ENUM) {
            SemaEnum *en = (SemaEnum *)calloc(1, sizeof(SemaEnum));
            en->name = sema_strdup(d->as.enum_decl.name);
            en->decl = d;
            if (ctx->enum_count == ctx->enum_cap) {
                size_t ncap = ctx->enum_cap ? ctx->enum_cap * 2 : 16;
                ctx->enums = (SemaEnum **)realloc(ctx->enums, ncap * sizeof(SemaEnum *));
                ctx->enum_cap = ncap;
            }
            ctx->enums[ctx->enum_count++] = en;
            SemaType *en_type = make_enum_type(ctx, en);
            SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_ENUM,
                                         en->name, en_type, false, d->line, d->col);
            if (sym) sym->decl = d;
        } else if (d->kind == DECL_TYPE_ALIAS) {
            SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_TYPE_ALIAS,
                                         d->as.type_alias.name, NULL, false, d->line, d->col);
            if (sym) sym->decl = d;
        }
    }

    /* Pass 1b: Enum degerleri, Struct alanlari/boyutlari, Const, Global, Fonksiyon imzalari */
    for (size_t i = 0; i < prog->count; i++) {
        Decl *d = prog->decls[i];
        switch (d->kind) {
            case DECL_ENUM: {
                SemaEnum *en = sema_find_enum(ctx, d->as.enum_decl.name);
                en->variant_count = d->as.enum_decl.variant_count;
                if (en->variant_count > 0) {
                    en->variants = (SemaEnumVariant *)calloc(en->variant_count, sizeof(SemaEnumVariant));
                }
                int64_t next_val = 0;
                for (size_t v = 0; v < en->variant_count; v++) {
                    EnumVariant *ev = &d->as.enum_decl.variants[v];
                    en->variants[v].name = sema_strdup(ev->name);
                    if (ev->value) {
                        int64_t val = 0;
                        if (!sema_eval_const_int(ctx, ev->value, &val)) {
                            sema_error(ctx, ev->value->line, ev->value->col,
                                       "Enum degeri sabit tamsayi olmalidir");
                        }
                        en->variants[v].value = val;
                        next_val = val + 1;
                    } else {
                        en->variants[v].value = next_val++;
                    }
                }
                break;
            }
            case DECL_STRUCT:
            case DECL_UNION: {
                SemaStruct *st = sema_find_struct(ctx, d->as.struct_decl.name);
                compute_struct_layout(ctx, st);
                for (size_t m = 0; m < d->as.struct_decl.method_count; m++) {
                    Decl *md = d->as.struct_decl.methods[m];
                    char mangled[256];
                    snprintf(mangled, sizeof(mangled), "%s.%s", st->name, md->as.fn.name);
                    register_fn_sig(ctx, md, mangled);
                }
                break;
            }
            case DECL_TYPE_ALIAS: {
                SemaSymbol *sym = sema_lookup_global(ctx, d->as.type_alias.name);
                if (sym && sym->kind == SYM_TYPE_ALIAS && !sym->type) {
                    sym->has_const_val = true;
                    sym->type = sema_resolve_type(ctx, d->as.type_alias.target);
                    sym->has_const_val = false;
                }
                break;
            }
            case DECL_CONST: {
                SemaType *ct = d->as.const_decl.type
                               ? sema_resolve_type(ctx, d->as.const_decl.type)
                               : NULL;
                SemaType *vt = analyze_expr(ctx, d->as.const_decl.value);
                if (ct && vt && !types_compatible(ct, vt)) {
                    sema_error(ctx, d->line, d->col, "'%s' sabiti icin tip uyumsuzlugu",
                               d->as.const_decl.name);
                }
                SemaType *final_t = ct ? ct : concrete_type(ctx, vt);
                SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_CONST,
                                             d->as.const_decl.name, final_t, false,
                                             d->line, d->col);
                if (sym) {
                    sym->decl = d;
                    int64_t cval = 0;
                    if (sema_eval_const_int(ctx, d->as.const_decl.value, &cval)) {
                        sym->has_const_val = true;
                        sym->const_int_val = cval;
                    }
                }
                break;
            }
            case DECL_GLOBAL: {
                SemaType *gt = d->as.global_decl.type
                               ? sema_resolve_type(ctx, d->as.global_decl.type)
                               : NULL;
                SemaType *it = d->as.global_decl.init
                               ? analyze_expr(ctx, d->as.global_decl.init)
                               : NULL;
                if (gt && it && !types_compatible(gt, it)) {
                    sema_error(ctx, d->line, d->col, "'%s' global degiskeni icin tip uyumsuzlugu",
                               d->as.global_decl.name);
                }
                SemaType *final_t = gt ? gt : concrete_type(ctx, it);
                SemaSymbol *sym = add_symbol(ctx, ctx->global_scope, SYM_VAR,
                                             d->as.global_decl.name, final_t,
                                             d->as.global_decl.is_mut, d->line, d->col);
                if (sym) sym->decl = d;
                break;
            }
            case DECL_FN:
                register_fn_sig(ctx, d, d->as.fn.name);
                break;
            case DECL_IMPORT:
                break;
        }
    }

    /* Pass 2: Fonksiyon ve metod govdelerini analiz et */
    for (size_t i = 0; i < prog->count; i++) {
        Decl *d = prog->decls[i];
        if (d->kind == DECL_FN) {
            analyze_fn_body(ctx, d);
        } else if (d->kind == DECL_STRUCT || d->kind == DECL_UNION) {
            for (size_t m = 0; m < d->as.struct_decl.method_count; m++) {
                analyze_fn_body(ctx, d->as.struct_decl.methods[m]);
            }
        }
    }

    return !ctx->had_error;
}
