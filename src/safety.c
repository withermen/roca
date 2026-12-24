#include "safety.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    STATE_UNKNOWN = 0,
    STATE_UNINIT,
    STATE_INIT,
    STATE_NULL,
    STATE_NONNULL,
    STATE_OWNED,     /* alloc/malloc/kalloc/kmalloc sonucu, henuz serbest birakilmamis */
    STATE_FREED      /* free/kfree/... ile serbest birakilmis */
} VarState;

typedef struct {
    char    *name;
    VarState state;
    bool     is_param;
    bool     has_defer_free;
    bool     escaped;
    int      decl_line;
    int      decl_col;
    int      free_line;
    int      scope_depth;
} TrackedVar;

typedef struct {
    const char *name;
    uint64_t    frees_param_mask;
    bool        returns_owned;
} FnSummary;

typedef struct {
    SemaContext       *sema;
    TrackedVar        *vars;
    size_t             var_count;
    size_t             var_cap;
    FnSummary         *summaries;
    size_t             summary_count;
    size_t             summary_cap;
    int                scope_depth;
    int                error_count;
    int                warning_count;
    bool               had_error;
    bool               in_defer;
    const char        *current_fn;
} SafetyCtx;

static char *sf_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

static void sf_error(SafetyCtx *ctx, int line, int col, const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "Guvenlik Hatasi [%d:%d]: ", line, col);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    ctx->had_error = true;
    ctx->error_count++;
}

static void sf_warn(SafetyCtx *ctx, int line, int col, const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "Guvenlik Uyarisi [%d:%d]: ", line, col);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    ctx->warning_count++;
}

static TrackedVar *sf_find_var(SafetyCtx *ctx, const char *name) {
    if (!name) return NULL;
    for (size_t i = ctx->var_count; i > 0; i--) {
        if (strcmp(ctx->vars[i - 1].name, name) == 0) {
            return &ctx->vars[i - 1];
        }
    }
    return NULL;
}

static TrackedVar *sf_add_var(SafetyCtx *ctx, const char *name, VarState state,
                              bool is_param, int line, int col) {
    if (ctx->var_count == ctx->var_cap) {
        size_t ncap = ctx->var_cap ? ctx->var_cap * 2 : 32;
        TrackedVar *nv = (TrackedVar *)realloc(ctx->vars, ncap * sizeof(TrackedVar));
        if (!nv) return NULL;
        ctx->vars = nv;
        ctx->var_cap = ncap;
    }
    TrackedVar *v = &ctx->vars[ctx->var_count++];
    memset(v, 0, sizeof(*v));
    v->name = sf_strdup(name);
    v->state = state;
    v->is_param = is_param;
    v->decl_line = line;
    v->decl_col = col;
    v->scope_depth = ctx->scope_depth;
    return v;
}

static TrackedVar *sf_snapshot_vars(const SafetyCtx *ctx, size_t *out_count) {
    *out_count = ctx->var_count;
    if (ctx->var_count == 0) return NULL;
    TrackedVar *snap = (TrackedVar *)malloc(ctx->var_count * sizeof(TrackedVar));
    if (!snap) return NULL;
    memcpy(snap, ctx->vars, ctx->var_count * sizeof(TrackedVar));
    return snap;
}

static void sf_restore_vars(SafetyCtx *ctx, const TrackedVar *snap, size_t count) {
    if (!snap) return;
    size_t n = count < ctx->var_count ? count : ctx->var_count;
    for (size_t i = 0; i < n; i++) {
        ctx->vars[i].state = snap[i].state;
        ctx->vars[i].has_defer_free = snap[i].has_defer_free;
        ctx->vars[i].escaped = snap[i].escaped;
        ctx->vars[i].free_line = snap[i].free_line;
    }
}

static VarState sf_merge_state(VarState a, VarState b) {
    if (a == b) return a;
    if (a == STATE_FREED || b == STATE_FREED) {
        /* Bir kolda serbest birakilip digerinde degilse guvensiz degil;
         * yalnizca ikisinde de freed ise kesin freed. */
        return STATE_UNKNOWN;
    }
    if (a == STATE_OWNED || b == STATE_OWNED) {
        return STATE_OWNED;
    }
    if (a == STATE_UNINIT || b == STATE_UNINIT) {
        return STATE_INIT;
    }
    return STATE_INIT;
}

static void sf_merge_from(SafetyCtx *ctx, const TrackedVar *other, size_t count) {
    if (!other) return;
    size_t n = count < ctx->var_count ? count : ctx->var_count;
    for (size_t i = 0; i < n; i++) {
        ctx->vars[i].state = sf_merge_state(ctx->vars[i].state, other[i].state);
        ctx->vars[i].has_defer_free = ctx->vars[i].has_defer_free || other[i].has_defer_free;
        ctx->vars[i].escaped = ctx->vars[i].escaped || other[i].escaped;
    }
}

static bool is_alloc_fn_name(const char *name) {
    if (!name) return false;
    return strcmp(name, "alloc") == 0 ||
           strcmp(name, "malloc") == 0 ||
           strcmp(name, "calloc") == 0 ||
           strcmp(name, "kalloc") == 0 ||
           strcmp(name, "kmalloc") == 0;
}

static bool is_free_fn_name(const char *name) {
    if (!name) return false;
    return strcmp(name, "free") == 0 ||
           strcmp(name, "kfree") == 0 ||
           strcmp(name, "heap_free") == 0 ||
           strcmp(name, "pmm_free") == 0;
}

static const Expr *unwrap_cast(const Expr *e) {
    while (e && e->kind == EXPR_CAST) {
        e = e->as.cast.expr;
    }
    return e;
}

static bool is_null_check_expr(const Expr *cond, const char **out_name, bool *out_is_eq) {
    if (!cond || cond->kind != EXPR_BINARY) return false;
    if (cond->as.binary.op != BIN_EQ && cond->as.binary.op != BIN_NEQ) return false;
    const Expr *l = unwrap_cast(cond->as.binary.left);
    const Expr *r = unwrap_cast(cond->as.binary.right);
    if (l && l->kind == EXPR_IDENT && r && r->kind == EXPR_NULL) {
        *out_name = l->as.ident.name;
        *out_is_eq = (cond->as.binary.op == BIN_EQ);
        return true;
    }
    if (r && r->kind == EXPR_IDENT && l && l->kind == EXPR_NULL) {
        *out_name = r->as.ident.name;
        *out_is_eq = (cond->as.binary.op == BIN_EQ);
        return true;
    }
    return false;
}

static bool is_local_addr_of(SafetyCtx *ctx, const Expr *e, const char **out_name) {
    const Expr *u = unwrap_cast(e);
    if (!u || u->kind != EXPR_UNARY || u->as.unary.op != UN_ADDR) return false;
    const Expr *inner = unwrap_cast(u->as.unary.operand);
    if (!inner || inner->kind != EXPR_IDENT) return false;
    TrackedVar *v = sf_find_var(ctx, inner->as.ident.name);
    if (v) {
        *out_name = v->name;
        return true;
    }
    return false;
}

static void sf_check_expr(SafetyCtx *ctx, const Expr *e, bool is_deref_target);

static FnSummary *sf_find_summary(const SafetyCtx *ctx, const char *name) {
    if (!name) return NULL;
    for (size_t i = 0; i < ctx->summary_count; i++) {
        if (strcmp(ctx->summaries[i].name, name) == 0) {
            return &ctx->summaries[i];
        }
    }
    return NULL;
}

static void sf_collect_stmt_summary(const Decl *fn_decl, const Stmt *s, FnSummary *sum) {
    if (!s) return;
    switch (s->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) {
                sf_collect_stmt_summary(fn_decl, s->as.block.stmts[i], sum);
            }
            break;
        case STMT_EXPR: {
            const Expr *e = s->as.expr_stmt.expr;
            if (e && e->kind == EXPR_CALL && e->as.call.callee &&
                e->as.call.callee->kind == EXPR_IDENT &&
                is_free_fn_name(e->as.call.callee->as.ident.name) &&
                e->as.call.arg_count == 1) {
                const Expr *arg = unwrap_cast(e->as.call.args[0]);
                if (arg && arg->kind == EXPR_IDENT) {
                    for (size_t p = 0; p < fn_decl->as.fn.param_count && p < 64; p++) {
                        if (strcmp(fn_decl->as.fn.params[p].name, arg->as.ident.name) == 0) {
                            sum->frees_param_mask |= (1ULL << p);
                        }
                    }
                }
            }
            break;
        }
        case STMT_DEFER:
            sf_collect_stmt_summary(fn_decl, s->as.defer_stmt.stmt, sum);
            break;
        case STMT_RETURN: {
            const Expr *rv = unwrap_cast(s->as.ret.value);
            if (rv && rv->kind == EXPR_CALL && rv->as.call.callee &&
                rv->as.call.callee->kind == EXPR_IDENT &&
                is_alloc_fn_name(rv->as.call.callee->as.ident.name)) {
                sum->returns_owned = true;
            }
            break;
        }
        default:
            break;
    }
}

static void sf_build_summaries(SafetyCtx *ctx, const Program *prog) {
    for (size_t i = 0; i < prog->count; i++) {
        const Decl *d = prog->decls[i];
        if (!d || d->kind != DECL_FN || d->as.fn.is_extern || !d->as.fn.body) continue;
        if (ctx->summary_count == ctx->summary_cap) {
            size_t ncap = ctx->summary_cap ? ctx->summary_cap * 2 : 32;
            FnSummary *ns = (FnSummary *)realloc(ctx->summaries, ncap * sizeof(FnSummary));
            if (!ns) return;
            ctx->summaries = ns;
            ctx->summary_cap = ncap;
        }
        FnSummary *sum = &ctx->summaries[ctx->summary_count++];
        memset(sum, 0, sizeof(*sum));
        sum->name = d->as.fn.name;
        sf_collect_stmt_summary(d, d->as.fn.body, sum);
    }
}

static void sf_check_free_arg(SafetyCtx *ctx, int line, int col, const Expr *raw_arg) {
    const Expr *arg = unwrap_cast(raw_arg);
    if (!arg || arg->kind != EXPR_IDENT) return;
    TrackedVar *v = sf_find_var(ctx, arg->as.ident.name);
    if (!v) return;

    if (ctx->in_defer) {
        v->has_defer_free = true;
        return;
    }

    if (v->state == STATE_FREED) {
        sf_error(ctx, line, col,
                 "Cift serbest birakma (double-free): '%s' daha once satir %d'de serbest birakildi.",
                 v->name, v->free_line);
        return;
    }
    v->state = STATE_FREED;
    v->free_line = line;
}

static void sf_check_free_call(SafetyCtx *ctx, const Expr *e) {
    if (e->as.call.arg_count != 1) return;
    sf_check_free_arg(ctx, e->line, e->col, e->as.call.args[0]);
}

static void sf_check_expr(SafetyCtx *ctx, const Expr *e, bool is_deref_target) {
    if (!e) return;

    switch (e->kind) {
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_STRING:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_NULL:
        case EXPR_SIZEOF:
        case EXPR_ALIGNOF:
            break;

        case EXPR_IDENT: {
            TrackedVar *v = sf_find_var(ctx, e->as.ident.name);
            if (!v) break;
            if (v->state == STATE_UNINIT) {
                sf_error(ctx, e->line, e->col,
                         "Baslatilmamis degisken kullanimi: '%s' deger atanmadan okunuyor.",
                         v->name);
            } else if (v->state == STATE_FREED) {
                sf_error(ctx, e->line, e->col,
                         "Use-after-free hatasi: '%s' satir %d'de serbest birakildiktan sonra kullaniliyor.",
                         v->name, v->free_line);
            } else if (is_deref_target && v->state == STATE_NULL) {
                sf_error(ctx, e->line, e->col,
                         "Null pointer dereferans: '%s' kesinlikle null iken erisilmeye calisiliyor.",
                         v->name);
            }
            break;
        }

        case EXPR_BINARY: {
            sf_check_expr(ctx, e->as.binary.left, false);
            sf_check_expr(ctx, e->as.binary.right, false);
            if (e->as.binary.op == BIN_DIV || e->as.binary.op == BIN_MOD) {
                int64_t rval = 0;
                if (sema_eval_const_int(ctx->sema, e->as.binary.right, &rval) && rval == 0) {
                    sf_error(ctx, e->line, e->col,
                             "Sifira bolme/mod alma hatasi: sag operand sabit 0.");
                }
            }
            break;
        }

        case EXPR_UNARY: {
            if (e->as.unary.op == UN_DEREF) {
                sf_check_expr(ctx, e->as.unary.operand, true);
            } else if (e->as.unary.op == UN_ADDR) {
                /* &x durumunda x'in adresini almak deger okumasi degildir */
                const Expr *inner = e->as.unary.operand;
                if (inner && inner->kind != EXPR_IDENT) {
                    sf_check_expr(ctx, inner, false);
                } else if (inner && inner->kind == EXPR_IDENT) {
                    TrackedVar *v = sf_find_var(ctx, inner->as.ident.name);
                    if (v && v->state == STATE_FREED) {
                        sf_error(ctx, e->line, e->col,
                                 "Use-after-free hatasi: '%s' satir %d'de serbest birakildiktan sonra adresi aliniyor.",
                                 v->name, v->free_line);
                    }
                }
            } else {
                sf_check_expr(ctx, e->as.unary.operand, false);
            }
            break;
        }

        case EXPR_CALL: {
            const Expr *callee = e->as.call.callee;
            const char *fname = (callee && callee->kind == EXPR_IDENT) ? callee->as.ident.name : NULL;
            if (fname && is_free_fn_name(fname)) {
                sf_check_free_call(ctx, e);
                break;
            }
            sf_check_expr(ctx, callee, false);
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                sf_check_expr(ctx, e->as.call.args[i], false);
            }
            if (fname) {
                FnSummary *sum = sf_find_summary(ctx, fname);
                if (sum && sum->frees_param_mask != 0) {
                    for (size_t i = 0; i < e->as.call.arg_count && i < 64; i++) {
                        if (sum->frees_param_mask & (1ULL << i)) {
                            sf_check_free_arg(ctx, e->line, e->col, e->as.call.args[i]);
                        }
                    }
                }
            }
            break;
        }

        case EXPR_INDEX: {
            sf_check_expr(ctx, e->as.index.target, true);
            sf_check_expr(ctx, e->as.index.index, false);
            const SemaType *t = sema_get_expr_type(ctx->sema, e->as.index.target);
            if (t && t->kind == STYPE_ARRAY && t->as.array.len > 0) {
                int64_t idx = 0;
                if (sema_eval_const_int(ctx->sema, e->as.index.index, &idx)) {
                    if (idx < 0 || (uint64_t)idx >= (uint64_t)t->as.array.len) {
                        sf_error(ctx, e->line, e->col,
                                 "Dizi sinir asimi (out-of-bounds): indeks %lld, dizi boyutu %zu.",
                                 (long long)idx, t->as.array.len);
                    }
                }
            }
            break;
        }

        case EXPR_FIELD:
            sf_check_expr(ctx, e->as.field.target, true);
            break;

        case EXPR_CAST:
            sf_check_expr(ctx, e->as.cast.expr, is_deref_target);
            break;

        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->as.struct_lit.field_count; i++) {
                sf_check_expr(ctx, e->as.struct_lit.fields[i].value, false);
            }
            break;

        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                sf_check_expr(ctx, e->as.array_lit.elems[i], false);
            }
            break;

        case EXPR_IF: {
            sf_check_expr(ctx, e->as.if_expr.cond, false);
            const char *chk_name = NULL;
            bool is_eq = false;
            bool has_null_chk = is_null_check_expr(e->as.if_expr.cond, &chk_name, &is_eq);

            size_t snap_n = 0;
            TrackedVar *snap = sf_snapshot_vars(ctx, &snap_n);
            if (has_null_chk) {
                TrackedVar *cv = sf_find_var(ctx, chk_name);
                if (cv && cv->state != STATE_FREED) {
                    cv->state = is_eq ? STATE_NULL : STATE_NONNULL;
                }
            }
            sf_check_expr(ctx, e->as.if_expr.then_expr, false);
            sf_restore_vars(ctx, snap, snap_n);
            if (has_null_chk) {
                TrackedVar *cv = sf_find_var(ctx, chk_name);
                if (cv && cv->state != STATE_FREED) {
                    cv->state = is_eq ? STATE_NONNULL : STATE_NULL;
                }
            }
            sf_check_expr(ctx, e->as.if_expr.else_expr, false);
            sf_restore_vars(ctx, snap, snap_n);
            free(snap);
            break;
        }
    }
}

static bool expr_is_alloc_call(const Expr *e) {
    const Expr *u = unwrap_cast(e);
    if (!u || u->kind != EXPR_CALL || !u->as.call.callee) return false;
    if (u->as.call.callee->kind != EXPR_IDENT) return false;
    return is_alloc_fn_name(u->as.call.callee->as.ident.name);
}

static VarState state_for_init(const Expr *init) {
    if (!init) return STATE_UNINIT;
    const Expr *u = unwrap_cast(init);
    if (u && u->kind == EXPR_NULL) return STATE_NULL;
    if (expr_is_alloc_call(init)) return STATE_OWNED;
    return STATE_INIT;
}

static bool stmt_definitely_terminates(const Stmt *s) {
    if (!s) return false;
    if (s->kind == STMT_RETURN || s->kind == STMT_BREAK || s->kind == STMT_CONTINUE) return true;
    if (s->kind == STMT_BLOCK && s->as.block.count > 0) {
        return stmt_definitely_terminates(s->as.block.stmts[s->as.block.count - 1]);
    }
    return false;
}

static void sf_pop_scope(SafetyCtx *ctx, size_t saved_count) {
    while (ctx->var_count > saved_count) {
        TrackedVar *v = &ctx->vars[ctx->var_count - 1];
        if (v->state == STATE_OWNED && !v->has_defer_free && !v->escaped) {
            sf_warn(ctx, v->decl_line, v->decl_col,
                    "Olasi bellek sizintisi: '%s' serbest birakilmadan ('free'/'defer free') kapsamdan cikiyor.",
                    v->name);
        }
        free(v->name);
        ctx->var_count--;
    }
}

static void sf_check_stmt(SafetyCtx *ctx, const Stmt *s) {
    if (!s) return;

    switch (s->kind) {
        case STMT_BLOCK: {
            size_t saved = ctx->var_count;
            ctx->scope_depth++;
            for (size_t i = 0; i < s->as.block.count; i++) {
                sf_check_stmt(ctx, s->as.block.stmts[i]);
            }
            ctx->scope_depth--;
            sf_pop_scope(ctx, saved);
            break;
        }

        case STMT_LET: {
            if (s->as.let.init) {
                sf_check_expr(ctx, s->as.let.init, false);
            }
            VarState st = state_for_init(s->as.let.init);
            if (st == STATE_UNINIT && s->as.let.type) {
                SemaType *lt = sema_resolve_type(ctx->sema, s->as.let.type);
                if (lt && (lt->kind == STYPE_ARRAY || lt->kind == STYPE_STRUCT)) {
                    /* Dizi, struct ve union degiskenleri alan/indeks bazli doldurulabilir */
                    st = STATE_INIT;
                }
            }
            sf_add_var(ctx, s->as.let.name, st, false, s->line, s->col);
            break;
        }

        case STMT_ASSIGN: {
            sf_check_expr(ctx, s->as.assign.value, false);
            const Expr *tgt = s->as.assign.target;
            if (tgt && tgt->kind == EXPR_IDENT) {
                TrackedVar *v = sf_find_var(ctx, tgt->as.ident.name);
                if (v) {
                    if (s->as.assign.op != ASSIGN_EQ) {
                        if (v->state == STATE_UNINIT) {
                            sf_error(ctx, tgt->line, tgt->col,
                                     "Baslatilmamis degisken kullanimi: '%s' bilesik atama oncesinde deger almamis.",
                                     v->name);
                        } else if (v->state == STATE_FREED) {
                            sf_error(ctx, tgt->line, tgt->col,
                                     "Use-after-free hatasi: '%s' satir %d'de serbest birakildiktan sonra kullaniliyor.",
                                     v->name, v->free_line);
                        }
                    } else {
                        v->state = state_for_init(s->as.assign.value);
                        v->free_line = 0;
                    }
                } else {
                    /* Global degiskene yerel adres kacisi kontrolu */
                    const char *local_name = NULL;
                    if (is_local_addr_of(ctx, s->as.assign.value, &local_name)) {
                        sf_error(ctx, s->line, s->col,
                                 "Sarkan isaretci (dangling pointer): yerel degisken '%s' adresi global '%s' degiskenine ataniyor.",
                                 local_name, tgt->as.ident.name);
                    }
                }
            } else {
                sf_check_expr(ctx, tgt, false);
                /* Dis isaretciye yerel degisken adresi kacisi kontrolu (*out = &local) */
                if (tgt && tgt->kind == EXPR_UNARY && tgt->as.unary.op == UN_DEREF) {
                    const char *local_name = NULL;
                    if (is_local_addr_of(ctx, s->as.assign.value, &local_name)) {
                        sf_error(ctx, s->line, s->col,
                                 "Sarkan isaretci (dangling pointer): yerel degisken '%s' adresi dis isaretciye yaziliyor.",
                                 local_name);
                    }
                }
            }
            break;
        }

        case STMT_IF: {
            sf_check_expr(ctx, s->as.if_stmt.cond, false);
            const char *chk_name = NULL;
            bool is_eq = false;
            bool has_null_chk = is_null_check_expr(s->as.if_stmt.cond, &chk_name, &is_eq);

            size_t base_n = 0;
            TrackedVar *base_snap = sf_snapshot_vars(ctx, &base_n);

            if (has_null_chk) {
                TrackedVar *cv = sf_find_var(ctx, chk_name);
                if (cv && cv->state != STATE_FREED) {
                    cv->state = is_eq ? STATE_NULL : STATE_NONNULL;
                }
            }
            sf_check_stmt(ctx, s->as.if_stmt.then_block);
            bool then_term = stmt_definitely_terminates(s->as.if_stmt.then_block);

            size_t then_n = 0;
            TrackedVar *then_snap = sf_snapshot_vars(ctx, &then_n);

            sf_restore_vars(ctx, base_snap, base_n);
            if (has_null_chk) {
                TrackedVar *cv = sf_find_var(ctx, chk_name);
                if (cv && cv->state != STATE_FREED) {
                    cv->state = is_eq ? STATE_NONNULL : STATE_NULL;
                }
            }

            if (s->as.if_stmt.elif_count > 0 || s->as.if_stmt.else_block) {
                for (size_t i = 0; i < s->as.if_stmt.elif_count; i++) {
                    sf_check_expr(ctx, s->as.if_stmt.elifs[i].cond, false);
                    size_t es_n = 0;
                    TrackedVar *es_snap = sf_snapshot_vars(ctx, &es_n);
                    sf_check_stmt(ctx, s->as.if_stmt.elifs[i].block);
                    if (!stmt_definitely_terminates(s->as.if_stmt.elifs[i].block)) {
                        sf_merge_from(ctx, then_snap, base_n);
                    }
                    sf_restore_vars(ctx, es_snap, es_n);
                    free(es_snap);
                }
                if (s->as.if_stmt.else_block) {
                    sf_check_stmt(ctx, s->as.if_stmt.else_block);
                    bool else_term = stmt_definitely_terminates(s->as.if_stmt.else_block);
                    if (then_term && !else_term) {
                        /* Yalnizca else kolu devam ediyor -> else durumunu koru */
                    } else if (!then_term && else_term) {
                        sf_restore_vars(ctx, then_snap, base_n);
                    } else if (!then_term && !else_term) {
                        sf_merge_from(ctx, then_snap, base_n);
                    }
                } else if (!then_term) {
                    sf_merge_from(ctx, then_snap, base_n);
                }
            } else {
                /* Else yok: then erken donuyorsa ve if p == null { return } ise
                 * sonrasi kesinlikle NONNULL! */
                if (then_term && has_null_chk && is_eq) {
                    /* base_snap uzerinde zaten NONNULL ayarlandi */
                } else if (!then_term) {
                    sf_restore_vars(ctx, base_snap, base_n);
                    sf_merge_from(ctx, then_snap, base_n);
                }
            }

            free(base_snap);
            free(then_snap);
            break;
        }

        case STMT_MATCH: {
            sf_check_expr(ctx, s->as.match_stmt.expr, false);
            size_t base_n = 0;
            TrackedVar *base_snap = sf_snapshot_vars(ctx, &base_n);
            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                sf_restore_vars(ctx, base_snap, base_n);
                if (s->as.match_stmt.arms[i].pattern) {
                    sf_check_expr(ctx, s->as.match_stmt.arms[i].pattern, false);
                }
                sf_check_stmt(ctx, s->as.match_stmt.arms[i].body);
            }
            sf_restore_vars(ctx, base_snap, base_n);
            free(base_snap);
            break;
        }

        case STMT_WHILE:
            sf_check_expr(ctx, s->as.while_stmt.cond, false);
            sf_check_stmt(ctx, s->as.while_stmt.body);
            break;

        case STMT_FOR_RANGE: {
            sf_check_expr(ctx, s->as.for_range.start, false);
            sf_check_expr(ctx, s->as.for_range.end, false);
            size_t saved = ctx->var_count;
            ctx->scope_depth++;
            sf_add_var(ctx, s->as.for_range.var_name, STATE_INIT, false, s->line, s->col);
            sf_check_stmt(ctx, s->as.for_range.body);
            ctx->scope_depth--;
            sf_pop_scope(ctx, saved);
            break;
        }

        case STMT_RETURN: {
            if (s->as.ret.value) {
                const char *local_name = NULL;
                if (is_local_addr_of(ctx, s->as.ret.value, &local_name)) {
                    sf_error(ctx, s->line, s->col,
                             "Sarkan isaretci (dangling pointer): yerel degisken '%s' adresi fonksiyondan dondurulemez.",
                             local_name);
                }
                sf_check_expr(ctx, s->as.ret.value, false);
                const Expr *u = unwrap_cast(s->as.ret.value);
                if (u && u->kind == EXPR_IDENT) {
                    TrackedVar *v = sf_find_var(ctx, u->as.ident.name);
                    if (v) v->escaped = true;
                }
            }
            break;
        }

        case STMT_DEFER: {
            bool prev = ctx->in_defer;
            ctx->in_defer = true;
            sf_check_stmt(ctx, s->as.defer_stmt.stmt);
            ctx->in_defer = prev;
            break;
        }

        case STMT_ASM:
            for (size_t i = 0; i < s->as.asm_stmt.arg_count; i++) {
                sf_check_expr(ctx, s->as.asm_stmt.args[i], false);
            }
            break;

        case STMT_EXPR:
            sf_check_expr(ctx, s->as.expr_stmt.expr, false);
            break;

        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
    }
}

static void sf_check_fn(SafetyCtx *ctx, const Decl *d) {
    if (!d || d->as.fn.is_extern || !d->as.fn.body) return;
    ctx->current_fn = d->as.fn.name;
    size_t saved = ctx->var_count;
    ctx->scope_depth++;
    for (size_t i = 0; i < d->as.fn.param_count; i++) {
        sf_add_var(ctx, d->as.fn.params[i].name, STATE_INIT, true, d->line, d->col);
    }
    sf_check_stmt(ctx, d->as.fn.body);
    ctx->scope_depth--;
    sf_pop_scope(ctx, saved);
    ctx->current_fn = NULL;
}

bool safety_analyze(const Program *prog, SemaContext *sema, SafetyReport *out_report) {
    if (!prog || !sema) return false;
    SafetyCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.sema = sema;
    sf_build_summaries(&ctx, prog);

    for (size_t i = 0; i < prog->count; i++) {
        const Decl *d = prog->decls[i];
        if (!d) continue;
        if (d->kind == DECL_FN) {
            sf_check_fn(&ctx, d);
        } else if (d->kind == DECL_STRUCT || d->kind == DECL_UNION) {
            for (size_t m = 0; m < d->as.struct_decl.method_count; m++) {
                sf_check_fn(&ctx, d->as.struct_decl.methods[m]);
            }
        }
    }

    if (out_report) {
        out_report->error_count = ctx.error_count;
        out_report->warning_count = ctx.warning_count;
        out_report->had_error = ctx.had_error;
    }

    free(ctx.vars);
    free(ctx.summaries);
    return !ctx.had_error;
}
