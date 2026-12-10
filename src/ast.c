#include "ast.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *ast_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

static char *ast_strdup_n(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    if (n > 0 && s) {
        memcpy(out, s, n);
    }
    out[n] = '\0';
    return out;
}

static void *ast_xcalloc(size_t nmemb, size_t size) {
    void *p = calloc(nmemb, size);
    if (!p) {
        fprintf(stderr, "roca: bellek yetersiz\n");
        exit(1);
    }
    return p;
}

/* =========================================================================
 * TypeNode Olusturucular
 * ========================================================================= */

TypeNode *ast_type_prim(TypeKind kind, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = kind;
    t->line = line;
    t->col = col;
    return t;
}

TypeNode *ast_type_ptr(TypeNode *elem, bool is_volatile, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = TYPE_PTR;
    t->line = line;
    t->col = col;
    t->as.ptr.elem = elem;
    t->as.ptr.is_volatile = is_volatile;
    return t;
}

TypeNode *ast_type_array(TypeNode *elem, Expr *size, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = TYPE_ARRAY;
    t->line = line;
    t->col = col;
    t->as.array.elem = elem;
    t->as.array.size = size;
    return t;
}

TypeNode *ast_type_slice(TypeNode *elem, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = TYPE_SLICE;
    t->line = line;
    t->col = col;
    t->as.slice.elem = elem;
    return t;
}

TypeNode *ast_type_fn(TypeNode **param_types, size_t param_count, TypeNode *ret_type, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = TYPE_FN;
    t->line = line;
    t->col = col;
    t->as.fn.param_types = param_types;
    t->as.fn.param_count = param_count;
    t->as.fn.ret_type = ret_type;
    return t;
}

TypeNode *ast_type_named(const char *name, int line, int col) {
    TypeNode *t = (TypeNode *)ast_xcalloc(1, sizeof(TypeNode));
    t->kind = TYPE_NAMED;
    t->line = line;
    t->col = col;
    t->as.named.name = ast_strdup(name);
    return t;
}

/* =========================================================================
 * Expr Olusturucular
 * ========================================================================= */

static Expr *expr_alloc(ExprKind kind, int line, int col) {
    Expr *e = (Expr *)ast_xcalloc(1, sizeof(Expr));
    e->kind = kind;
    e->line = line;
    e->col = col;
    return e;
}

Expr *ast_expr_int(uint64_t val, int line, int col) {
    Expr *e = expr_alloc(EXPR_INT, line, col);
    e->as.int_val = val;
    return e;
}

Expr *ast_expr_float(double val, int line, int col) {
    Expr *e = expr_alloc(EXPR_FLOAT, line, col);
    e->as.float_val = val;
    return e;
}

Expr *ast_expr_string(const char *data, size_t len, int line, int col) {
    Expr *e = expr_alloc(EXPR_STRING, line, col);
    e->as.str_val.data = ast_strdup_n(data, len);
    e->as.str_val.len = len;
    return e;
}

Expr *ast_expr_char(uint64_t val, int line, int col) {
    Expr *e = expr_alloc(EXPR_CHAR, line, col);
    e->as.char_val = val;
    return e;
}

Expr *ast_expr_bool(bool val, int line, int col) {
    Expr *e = expr_alloc(EXPR_BOOL, line, col);
    e->as.bool_val = val;
    return e;
}

Expr *ast_expr_null(int line, int col) {
    return expr_alloc(EXPR_NULL, line, col);
}

Expr *ast_expr_ident(const char *name, int line, int col) {
    Expr *e = expr_alloc(EXPR_IDENT, line, col);
    e->as.ident.name = ast_strdup(name);
    return e;
}

Expr *ast_expr_binary(BinOp op, Expr *left, Expr *right, int line, int col) {
    Expr *e = expr_alloc(EXPR_BINARY, line, col);
    e->as.binary.op = op;
    e->as.binary.left = left;
    e->as.binary.right = right;
    return e;
}

Expr *ast_expr_unary(UnaryOp op, Expr *operand, int line, int col) {
    Expr *e = expr_alloc(EXPR_UNARY, line, col);
    e->as.unary.op = op;
    e->as.unary.operand = operand;
    return e;
}

Expr *ast_expr_call(Expr *callee, Expr **args, size_t arg_count, int line, int col) {
    Expr *e = expr_alloc(EXPR_CALL, line, col);
    e->as.call.callee = callee;
    e->as.call.args = args;
    e->as.call.arg_count = arg_count;
    return e;
}

Expr *ast_expr_index(Expr *target, Expr *index, int line, int col) {
    Expr *e = expr_alloc(EXPR_INDEX, line, col);
    e->as.index.target = target;
    e->as.index.index = index;
    return e;
}

Expr *ast_expr_field(Expr *target, const char *field, int line, int col) {
    Expr *e = expr_alloc(EXPR_FIELD, line, col);
    e->as.field.target = target;
    e->as.field.field = ast_strdup(field);
    return e;
}

Expr *ast_expr_cast(Expr *expr, TypeNode *target_type, int line, int col) {
    Expr *e = expr_alloc(EXPR_CAST, line, col);
    e->as.cast.expr = expr;
    e->as.cast.target_type = target_type;
    return e;
}

Expr *ast_expr_sizeof(TypeNode *type, int line, int col) {
    Expr *e = expr_alloc(EXPR_SIZEOF, line, col);
    e->as.type_op.type = type;
    return e;
}

Expr *ast_expr_alignof(TypeNode *type, int line, int col) {
    Expr *e = expr_alloc(EXPR_ALIGNOF, line, col);
    e->as.type_op.type = type;
    return e;
}

Expr *ast_expr_struct_lit(const char *type_name, FieldInit *fields, size_t field_count, int line, int col) {
    Expr *e = expr_alloc(EXPR_STRUCT_LIT, line, col);
    e->as.struct_lit.type_name = ast_strdup(type_name);
    e->as.struct_lit.fields = fields;
    e->as.struct_lit.field_count = field_count;
    return e;
}

Expr *ast_expr_array_lit(Expr **elems, size_t elem_count, int line, int col) {
    Expr *e = expr_alloc(EXPR_ARRAY_LIT, line, col);
    e->as.array_lit.elems = elems;
    e->as.array_lit.elem_count = elem_count;
    return e;
}

Expr *ast_expr_if(Expr *cond, Expr *then_expr, Expr *else_expr, int line, int col) {
    Expr *e = expr_alloc(EXPR_IF, line, col);
    e->as.if_expr.cond = cond;
    e->as.if_expr.then_expr = then_expr;
    e->as.if_expr.else_expr = else_expr;
    return e;
}

/* =========================================================================
 * Stmt Olusturucular
 * ========================================================================= */

static Stmt *stmt_alloc(StmtKind kind, int line, int col) {
    Stmt *s = (Stmt *)ast_xcalloc(1, sizeof(Stmt));
    s->kind = kind;
    s->line = line;
    s->col = col;
    return s;
}

Stmt *ast_stmt_block(Stmt **stmts, size_t count, int line, int col) {
    Stmt *s = stmt_alloc(STMT_BLOCK, line, col);
    s->as.block.stmts = stmts;
    s->as.block.count = count;
    return s;
}

Stmt *ast_stmt_let(bool is_mut, const char *name, TypeNode *type, Expr *init, int line, int col) {
    Stmt *s = stmt_alloc(STMT_LET, line, col);
    s->as.let.is_mut = is_mut;
    s->as.let.name = ast_strdup(name);
    s->as.let.type = type;
    s->as.let.init = init;
    return s;
}

Stmt *ast_stmt_assign(AssignOp op, Expr *target, Expr *value, int line, int col) {
    Stmt *s = stmt_alloc(STMT_ASSIGN, line, col);
    s->as.assign.op = op;
    s->as.assign.target = target;
    s->as.assign.value = value;
    return s;
}

Stmt *ast_stmt_if(Expr *cond, Stmt *then_block, ElifBranch *elifs, size_t elif_count, Stmt *else_block, int line, int col) {
    Stmt *s = stmt_alloc(STMT_IF, line, col);
    s->as.if_stmt.cond = cond;
    s->as.if_stmt.then_block = then_block;
    s->as.if_stmt.elifs = elifs;
    s->as.if_stmt.elif_count = elif_count;
    s->as.if_stmt.else_block = else_block;
    return s;
}

Stmt *ast_stmt_match(Expr *expr, MatchArm *arms, size_t arm_count, int line, int col) {
    Stmt *s = stmt_alloc(STMT_MATCH, line, col);
    s->as.match_stmt.expr = expr;
    s->as.match_stmt.arms = arms;
    s->as.match_stmt.arm_count = arm_count;
    return s;
}

Stmt *ast_stmt_while(Expr *cond, Stmt *body, int line, int col) {
    Stmt *s = stmt_alloc(STMT_WHILE, line, col);
    s->as.while_stmt.cond = cond;
    s->as.while_stmt.body = body;
    return s;
}

Stmt *ast_stmt_for_range(const char *var_name, Expr *start, Expr *end, bool inclusive, Stmt *body, int line, int col) {
    Stmt *s = stmt_alloc(STMT_FOR_RANGE, line, col);
    s->as.for_range.var_name = ast_strdup(var_name);
    s->as.for_range.start = start;
    s->as.for_range.end = end;
    s->as.for_range.inclusive = inclusive;
    s->as.for_range.body = body;
    return s;
}

Stmt *ast_stmt_return(Expr *value, int line, int col) {
    Stmt *s = stmt_alloc(STMT_RETURN, line, col);
    s->as.ret.value = value;
    return s;
}

Stmt *ast_stmt_simple(StmtKind kind, int line, int col) {
    return stmt_alloc(kind, line, col);
}

Stmt *ast_stmt_defer(Stmt *stmt, int line, int col) {
    Stmt *s = stmt_alloc(STMT_DEFER, line, col);
    s->as.defer_stmt.stmt = stmt;
    return s;
}

Stmt *ast_stmt_asm(char **lines, size_t line_count, Expr **args, size_t arg_count, int line, int col) {
    Stmt *s = stmt_alloc(STMT_ASM, line, col);
    s->as.asm_stmt.lines = lines;
    s->as.asm_stmt.line_count = line_count;
    s->as.asm_stmt.args = args;
    s->as.asm_stmt.arg_count = arg_count;
    return s;
}

Stmt *ast_stmt_expr(Expr *expr, int line, int col) {
    Stmt *s = stmt_alloc(STMT_EXPR, line, col);
    s->as.expr_stmt.expr = expr;
    return s;
}

Decl *ast_decl_alloc(DeclKind kind, int line, int col) {
    Decl *d = (Decl *)ast_xcalloc(1, sizeof(Decl));
    d->kind = kind;
    d->line = line;
    d->col = col;
    return d;
}

/* =========================================================================
 * Bellek Temizleme (Free)
 * ========================================================================= */

static void free_attrs(Attrs *attrs) {
    if (!attrs) return;
    free(attrs->section_name);
    attrs->section_name = NULL;
}

void ast_free_type(TypeNode *type) {
    if (!type) return;
    switch (type->kind) {
        case TYPE_PTR:
            ast_free_type(type->as.ptr.elem);
            break;
        case TYPE_ARRAY:
            ast_free_type(type->as.array.elem);
            ast_free_expr(type->as.array.size);
            break;
        case TYPE_SLICE:
            ast_free_type(type->as.slice.elem);
            break;
        case TYPE_FN:
            for (size_t i = 0; i < type->as.fn.param_count; i++) {
                ast_free_type(type->as.fn.param_types[i]);
            }
            free(type->as.fn.param_types);
            ast_free_type(type->as.fn.ret_type);
            break;
        case TYPE_NAMED:
            free(type->as.named.name);
            break;
        default:
            break;
    }
    free(type);
}

void ast_free_expr(Expr *expr) {
    if (!expr) return;
    switch (expr->kind) {
        case EXPR_STRING:
            free(expr->as.str_val.data);
            break;
        case EXPR_IDENT:
            free(expr->as.ident.name);
            break;
        case EXPR_BINARY:
            ast_free_expr(expr->as.binary.left);
            ast_free_expr(expr->as.binary.right);
            break;
        case EXPR_UNARY:
            ast_free_expr(expr->as.unary.operand);
            break;
        case EXPR_CALL:
            ast_free_expr(expr->as.call.callee);
            for (size_t i = 0; i < expr->as.call.arg_count; i++) {
                ast_free_expr(expr->as.call.args[i]);
            }
            free(expr->as.call.args);
            break;
        case EXPR_INDEX:
            ast_free_expr(expr->as.index.target);
            ast_free_expr(expr->as.index.index);
            break;
        case EXPR_FIELD:
            ast_free_expr(expr->as.field.target);
            free(expr->as.field.field);
            break;
        case EXPR_CAST:
            ast_free_expr(expr->as.cast.expr);
            ast_free_type(expr->as.cast.target_type);
            break;
        case EXPR_SIZEOF:
        case EXPR_ALIGNOF:
            ast_free_type(expr->as.type_op.type);
            break;
        case EXPR_STRUCT_LIT:
            free(expr->as.struct_lit.type_name);
            for (size_t i = 0; i < expr->as.struct_lit.field_count; i++) {
                free(expr->as.struct_lit.fields[i].name);
                ast_free_expr(expr->as.struct_lit.fields[i].value);
            }
            free(expr->as.struct_lit.fields);
            break;
        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < expr->as.array_lit.elem_count; i++) {
                ast_free_expr(expr->as.array_lit.elems[i]);
            }
            free(expr->as.array_lit.elems);
            break;
        case EXPR_IF:
            ast_free_expr(expr->as.if_expr.cond);
            ast_free_expr(expr->as.if_expr.then_expr);
            ast_free_expr(expr->as.if_expr.else_expr);
            break;
        default:
            break;
    }
    free(expr);
}

void ast_free_stmt(Stmt *stmt) {
    if (!stmt) return;
    switch (stmt->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < stmt->as.block.count; i++) {
                ast_free_stmt(stmt->as.block.stmts[i]);
            }
            free(stmt->as.block.stmts);
            break;
        case STMT_LET:
            free(stmt->as.let.name);
            ast_free_type(stmt->as.let.type);
            ast_free_expr(stmt->as.let.init);
            break;
        case STMT_ASSIGN:
            ast_free_expr(stmt->as.assign.target);
            ast_free_expr(stmt->as.assign.value);
            break;
        case STMT_IF:
            ast_free_expr(stmt->as.if_stmt.cond);
            ast_free_stmt(stmt->as.if_stmt.then_block);
            for (size_t i = 0; i < stmt->as.if_stmt.elif_count; i++) {
                ast_free_expr(stmt->as.if_stmt.elifs[i].cond);
                ast_free_stmt(stmt->as.if_stmt.elifs[i].block);
            }
            free(stmt->as.if_stmt.elifs);
            ast_free_stmt(stmt->as.if_stmt.else_block);
            break;
        case STMT_MATCH:
            ast_free_expr(stmt->as.match_stmt.expr);
            for (size_t i = 0; i < stmt->as.match_stmt.arm_count; i++) {
                ast_free_expr(stmt->as.match_stmt.arms[i].pattern);
                ast_free_stmt(stmt->as.match_stmt.arms[i].body);
            }
            free(stmt->as.match_stmt.arms);
            break;
        case STMT_WHILE:
            ast_free_expr(stmt->as.while_stmt.cond);
            ast_free_stmt(stmt->as.while_stmt.body);
            break;
        case STMT_FOR_RANGE:
            free(stmt->as.for_range.var_name);
            ast_free_expr(stmt->as.for_range.start);
            ast_free_expr(stmt->as.for_range.end);
            ast_free_stmt(stmt->as.for_range.body);
            break;
        case STMT_RETURN:
            ast_free_expr(stmt->as.ret.value);
            break;
        case STMT_DEFER:
            ast_free_stmt(stmt->as.defer_stmt.stmt);
            break;
        case STMT_ASM:
            for (size_t i = 0; i < stmt->as.asm_stmt.line_count; i++) {
                free(stmt->as.asm_stmt.lines[i]);
            }
            free(stmt->as.asm_stmt.lines);
            for (size_t i = 0; i < stmt->as.asm_stmt.arg_count; i++) {
                ast_free_expr(stmt->as.asm_stmt.args[i]);
            }
            free(stmt->as.asm_stmt.args);
            break;
        case STMT_EXPR:
            ast_free_expr(stmt->as.expr_stmt.expr);
            break;
        case STMT_BREAK:
        case STMT_CONTINUE:
            break;
    }
    free(stmt);
}

void ast_free_decl(Decl *decl) {
    if (!decl) return;
    free_attrs(&decl->attrs);
    switch (decl->kind) {
        case DECL_FN:
            free(decl->as.fn.name);
            for (size_t i = 0; i < decl->as.fn.param_count; i++) {
                free(decl->as.fn.params[i].name);
                ast_free_type(decl->as.fn.params[i].type);
            }
            free(decl->as.fn.params);
            ast_free_type(decl->as.fn.return_type);
            ast_free_stmt(decl->as.fn.body);
            free(decl->as.fn.extern_abi);
            break;
        case DECL_STRUCT:
        case DECL_UNION:
            free(decl->as.struct_decl.name);
            for (size_t i = 0; i < decl->as.struct_decl.field_count; i++) {
                free(decl->as.struct_decl.fields[i].name);
                ast_free_type(decl->as.struct_decl.fields[i].type);
            }
            free(decl->as.struct_decl.fields);
            for (size_t i = 0; i < decl->as.struct_decl.method_count; i++) {
                ast_free_decl(decl->as.struct_decl.methods[i]);
            }
            free(decl->as.struct_decl.methods);
            break;
        case DECL_ENUM:
            free(decl->as.enum_decl.name);
            for (size_t i = 0; i < decl->as.enum_decl.variant_count; i++) {
                free(decl->as.enum_decl.variants[i].name);
                ast_free_expr(decl->as.enum_decl.variants[i].value);
            }
            free(decl->as.enum_decl.variants);
            break;
        case DECL_TYPE_ALIAS:
            free(decl->as.type_alias.name);
            ast_free_type(decl->as.type_alias.target);
            break;
        case DECL_CONST:
            free(decl->as.const_decl.name);
            ast_free_type(decl->as.const_decl.type);
            ast_free_expr(decl->as.const_decl.value);
            break;
        case DECL_GLOBAL:
            free(decl->as.global_decl.name);
            ast_free_type(decl->as.global_decl.type);
            ast_free_expr(decl->as.global_decl.init);
            break;
        case DECL_IMPORT:
            for (size_t i = 0; i < decl->as.import_decl.part_count; i++) {
                free(decl->as.import_decl.parts[i]);
            }
            free(decl->as.import_decl.parts);
            break;
    }
    free(decl);
}

void ast_free_program(Program *prog) {
    if (!prog) return;
    for (size_t i = 0; i < prog->count; i++) {
        ast_free_decl(prog->decls[i]);
    }
    free(prog->decls);
    prog->decls = NULL;
    prog->count = 0;
}

/* =========================================================================
 * AST Dump (Hata Ayiklama Yazdirici)
 * ========================================================================= */

static void indent(int depth) {
    for (int i = 0; i < depth; i++) printf("  ");
}

static const char *binop_str(BinOp op) {
    switch (op) {
        case BIN_ADD:     return "+";
        case BIN_SUB:     return "-";
        case BIN_MUL:     return "*";
        case BIN_DIV:     return "/";
        case BIN_MOD:     return "%";
        case BIN_BIT_AND: return "&";
        case BIN_BIT_OR:  return "|";
        case BIN_BIT_XOR: return "^";
        case BIN_SHL:     return "<<";
        case BIN_SHR:     return ">>";
        case BIN_EQ:      return "==";
        case BIN_NEQ:     return "!=";
        case BIN_LT:      return "<";
        case BIN_LE:      return "<=";
        case BIN_GT:      return ">";
        case BIN_GE:      return ">=";
        case BIN_AND:     return "and";
        case BIN_OR:      return "or";
    }
    return "?";
}

static const char *unop_str(UnaryOp op) {
    switch (op) {
        case UN_NEG:     return "-";
        case UN_NOT:     return "not";
        case UN_BIT_NOT: return "~";
        case UN_DEREF:   return "*";
        case UN_ADDR:    return "&";
    }
    return "?";
}

static const char *assignop_str(AssignOp op) {
    switch (op) {
        case ASSIGN_EQ:     return "=";
        case ASSIGN_ADD_EQ: return "+=";
        case ASSIGN_SUB_EQ: return "-=";
        case ASSIGN_MUL_EQ: return "*=";
        case ASSIGN_DIV_EQ: return "/=";
        case ASSIGN_AND_EQ: return "&=";
        case ASSIGN_OR_EQ:  return "|=";
        case ASSIGN_XOR_EQ: return "^=";
    }
    return "?";
}

static void dump_expr(const Expr *e, int depth);

static void dump_type(const TypeNode *t) {
    if (!t) {
        printf("void");
        return;
    }
    switch (t->kind) {
        case TYPE_I8:    printf("i8"); break;
        case TYPE_I16:   printf("i16"); break;
        case TYPE_I32:   printf("i32"); break;
        case TYPE_I64:   printf("i64"); break;
        case TYPE_U8:    printf("u8"); break;
        case TYPE_U16:   printf("u16"); break;
        case TYPE_U32:   printf("u32"); break;
        case TYPE_U64:   printf("u64"); break;
        case TYPE_F32:   printf("f32"); break;
        case TYPE_F64:   printf("f64"); break;
        case TYPE_BOOL:  printf("bool"); break;
        case TYPE_USIZE: printf("usize"); break;
        case TYPE_VOID:  printf("void"); break;
        case TYPE_PTR:
            printf("*%s", t->as.ptr.is_volatile ? "volatile " : "");
            dump_type(t->as.ptr.elem);
            break;
        case TYPE_ARRAY:
            printf("[");
            if (t->as.array.size && t->as.array.size->kind == EXPR_INT) {
                printf("%llu", (unsigned long long)t->as.array.size->as.int_val);
            } else {
                printf("...");
            }
            printf("]");
            dump_type(t->as.array.elem);
            break;
        case TYPE_SLICE:
            printf("[]");
            dump_type(t->as.slice.elem);
            break;
        case TYPE_FN:
            printf("fn(");
            for (size_t i = 0; i < t->as.fn.param_count; i++) {
                if (i > 0) printf(", ");
                dump_type(t->as.fn.param_types[i]);
            }
            printf(")");
            if (t->as.fn.ret_type) {
                printf(" -> ");
                dump_type(t->as.fn.ret_type);
            }
            break;
        case TYPE_NAMED:
            printf("%s", t->as.named.name);
            break;
    }
}

static void dump_attrs(const Attrs *a, int depth) {
    if (a->flags == 0 && a->align == 0 && !a->section_name) return;
    indent(depth);
    printf("Attrs:");
    if (a->flags & ATTR_PACKED)   printf(" @packed");
    if (a->flags & ATTR_INLINE)   printf(" @inline");
    if (a->flags & ATTR_VOLATILE) printf(" @volatile");
    if (a->flags & ATTR_EXPORT)   printf(" @export");
    if (a->flags & ATTR_LIKELY)   printf(" @likely");
    if (a->flags & ATTR_UNLIKELY) printf(" @unlikely");
    if (a->align > 0)             printf(" @align(%u)", a->align);
    if (a->section_name)          printf(" @section(\"%s\")", a->section_name);
    printf("\n");
}

static void dump_expr(const Expr *e, int depth) {
    if (!e) return;
    indent(depth);
    switch (e->kind) {
        case EXPR_INT:
            printf("Int(%llu)\n", (unsigned long long)e->as.int_val);
            break;
        case EXPR_FLOAT:
            printf("Float(%g)\n", e->as.float_val);
            break;
        case EXPR_STRING:
            printf("String(\"%s\")\n", e->as.str_val.data);
            break;
        case EXPR_CHAR:
            printf("Char(%llu)\n", (unsigned long long)e->as.char_val);
            break;
        case EXPR_BOOL:
            printf("Bool(%s)\n", e->as.bool_val ? "true" : "false");
            break;
        case EXPR_NULL:
            printf("Null\n");
            break;
        case EXPR_IDENT:
            printf("Ident(%s)\n", e->as.ident.name);
            break;
        case EXPR_BINARY:
            printf("Binary(%s)\n", binop_str(e->as.binary.op));
            dump_expr(e->as.binary.left, depth + 1);
            dump_expr(e->as.binary.right, depth + 1);
            break;
        case EXPR_UNARY:
            printf("Unary(%s)\n", unop_str(e->as.unary.op));
            dump_expr(e->as.unary.operand, depth + 1);
            break;
        case EXPR_CALL:
            printf("Call(%zu args)\n", e->as.call.arg_count);
            dump_expr(e->as.call.callee, depth + 1);
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                dump_expr(e->as.call.args[i], depth + 1);
            }
            break;
        case EXPR_INDEX:
            printf("Index\n");
            dump_expr(e->as.index.target, depth + 1);
            dump_expr(e->as.index.index, depth + 1);
            break;
        case EXPR_FIELD:
            printf("Field(.%s)\n", e->as.field.field);
            dump_expr(e->as.field.target, depth + 1);
            break;
        case EXPR_CAST:
            printf("Cast(as ");
            dump_type(e->as.cast.target_type);
            printf(")\n");
            dump_expr(e->as.cast.expr, depth + 1);
            break;
        case EXPR_SIZEOF:
            printf("Sizeof(");
            dump_type(e->as.type_op.type);
            printf(")\n");
            break;
        case EXPR_ALIGNOF:
            printf("Alignof(");
            dump_type(e->as.type_op.type);
            printf(")\n");
            break;
        case EXPR_STRUCT_LIT:
            printf("StructLit(%s, %zu fields)\n", e->as.struct_lit.type_name, e->as.struct_lit.field_count);
            for (size_t i = 0; i < e->as.struct_lit.field_count; i++) {
                indent(depth + 1);
                printf(".%s:\n", e->as.struct_lit.fields[i].name);
                dump_expr(e->as.struct_lit.fields[i].value, depth + 2);
            }
            break;
        case EXPR_ARRAY_LIT:
            printf("ArrayLit(%zu elems)\n", e->as.array_lit.elem_count);
            for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                dump_expr(e->as.array_lit.elems[i], depth + 1);
            }
            break;
        case EXPR_IF:
            printf("IfExpr\n");
            dump_expr(e->as.if_expr.cond, depth + 1);
            dump_expr(e->as.if_expr.then_expr, depth + 1);
            dump_expr(e->as.if_expr.else_expr, depth + 1);
            break;
    }
}

static void dump_stmt(const Stmt *s, int depth) {
    if (!s) return;
    indent(depth);
    switch (s->kind) {
        case STMT_BLOCK:
            printf("Block(%zu stmts)\n", s->as.block.count);
            for (size_t i = 0; i < s->as.block.count; i++) {
                dump_stmt(s->as.block.stmts[i], depth + 1);
            }
            break;
        case STMT_LET:
            printf("Let(%s %s", s->as.let.is_mut ? "mut" : "let", s->as.let.name);
            if (s->as.let.type) {
                printf(": ");
                dump_type(s->as.let.type);
            }
            printf(")\n");
            if (s->as.let.init) dump_expr(s->as.let.init, depth + 1);
            break;
        case STMT_ASSIGN:
            printf("Assign(%s)\n", assignop_str(s->as.assign.op));
            dump_expr(s->as.assign.target, depth + 1);
            dump_expr(s->as.assign.value, depth + 1);
            break;
        case STMT_IF:
            printf("If\n");
            dump_expr(s->as.if_stmt.cond, depth + 1);
            dump_stmt(s->as.if_stmt.then_block, depth + 1);
            for (size_t i = 0; i < s->as.if_stmt.elif_count; i++) {
                indent(depth);
                printf("Elif\n");
                dump_expr(s->as.if_stmt.elifs[i].cond, depth + 1);
                dump_stmt(s->as.if_stmt.elifs[i].block, depth + 1);
            }
            if (s->as.if_stmt.else_block) {
                indent(depth);
                printf("Else\n");
                dump_stmt(s->as.if_stmt.else_block, depth + 1);
            }
            break;
        case STMT_MATCH:
            printf("Match\n");
            dump_expr(s->as.match_stmt.expr, depth + 1);
            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                indent(depth + 1);
                if (s->as.match_stmt.arms[i].pattern) {
                    printf("Arm\n");
                    dump_expr(s->as.match_stmt.arms[i].pattern, depth + 2);
                } else {
                    printf("Arm(_)\n");
                }
                dump_stmt(s->as.match_stmt.arms[i].body, depth + 2);
            }
            break;
        case STMT_WHILE:
            printf("While\n");
            dump_expr(s->as.while_stmt.cond, depth + 1);
            dump_stmt(s->as.while_stmt.body, depth + 1);
            break;
        case STMT_FOR_RANGE:
            printf("ForRange(%s in %s)\n", s->as.for_range.var_name,
                   s->as.for_range.inclusive ? "..=" : "..");
            dump_expr(s->as.for_range.start, depth + 1);
            dump_expr(s->as.for_range.end, depth + 1);
            dump_stmt(s->as.for_range.body, depth + 1);
            break;
        case STMT_RETURN:
            printf("Return\n");
            if (s->as.ret.value) dump_expr(s->as.ret.value, depth + 1);
            break;
        case STMT_BREAK:
            printf("Break\n");
            break;
        case STMT_CONTINUE:
            printf("Continue\n");
            break;
        case STMT_DEFER:
            printf("Defer\n");
            dump_stmt(s->as.defer_stmt.stmt, depth + 1);
            break;
        case STMT_ASM:
            printf("Asm(%zu lines, %zu args)\n", s->as.asm_stmt.line_count, s->as.asm_stmt.arg_count);
            for (size_t i = 0; i < s->as.asm_stmt.line_count; i++) {
                indent(depth + 1);
                printf("\"%s\"\n", s->as.asm_stmt.lines[i]);
            }
            for (size_t i = 0; i < s->as.asm_stmt.arg_count; i++) {
                dump_expr(s->as.asm_stmt.args[i], depth + 1);
            }
            break;
        case STMT_EXPR:
            printf("ExprStmt\n");
            dump_expr(s->as.expr_stmt.expr, depth + 1);
            break;
    }
}

static void dump_decl(const Decl *d, int depth) {
    if (!d) return;
    dump_attrs(&d->attrs, depth);
    indent(depth);
    switch (d->kind) {
        case DECL_FN:
            printf("Fn(%s%s%s", d->as.fn.is_extern ? "extern " : "",
                   d->is_pub ? "pub " : "", d->as.fn.name);
            printf(", %zu params -> ", d->as.fn.param_count);
            dump_type(d->as.fn.return_type);
            printf(")\n");
            for (size_t i = 0; i < d->as.fn.param_count; i++) {
                indent(depth + 1);
                printf("Param(%s: ", d->as.fn.params[i].name);
                dump_type(d->as.fn.params[i].type);
                printf(")\n");
            }
            if (d->as.fn.body) dump_stmt(d->as.fn.body, depth + 1);
            break;
        case DECL_STRUCT:
        case DECL_UNION:
            printf("%s(%s, %zu fields, %zu methods)\n",
                   d->kind == DECL_UNION ? "Union" : "Struct",
                   d->as.struct_decl.name,
                   d->as.struct_decl.field_count,
                   d->as.struct_decl.method_count);
            for (size_t i = 0; i < d->as.struct_decl.field_count; i++) {
                indent(depth + 1);
                printf("Field(%s: ", d->as.struct_decl.fields[i].name);
                dump_type(d->as.struct_decl.fields[i].type);
                printf(")\n");
            }
            for (size_t i = 0; i < d->as.struct_decl.method_count; i++) {
                dump_decl(d->as.struct_decl.methods[i], depth + 1);
            }
            break;
        case DECL_ENUM:
            printf("Enum(%s, %zu variants)\n", d->as.enum_decl.name, d->as.enum_decl.variant_count);
            for (size_t i = 0; i < d->as.enum_decl.variant_count; i++) {
                indent(depth + 1);
                printf("Variant(%s)\n", d->as.enum_decl.variants[i].name);
                if (d->as.enum_decl.variants[i].value) {
                    dump_expr(d->as.enum_decl.variants[i].value, depth + 2);
                }
            }
            break;
        case DECL_TYPE_ALIAS:
            printf("TypeAlias(%s = ", d->as.type_alias.name);
            dump_type(d->as.type_alias.target);
            printf(")\n");
            break;
        case DECL_CONST:
            printf("Const(%s", d->as.const_decl.name);
            if (d->as.const_decl.type) {
                printf(": ");
                dump_type(d->as.const_decl.type);
            }
            printf(")\n");
            dump_expr(d->as.const_decl.value, depth + 1);
            break;
        case DECL_GLOBAL:
            printf("Global(%s %s", d->as.global_decl.is_mut ? "mut" : "let", d->as.global_decl.name);
            if (d->as.global_decl.type) {
                printf(": ");
                dump_type(d->as.global_decl.type);
            }
            printf(")\n");
            if (d->as.global_decl.init) dump_expr(d->as.global_decl.init, depth + 1);
            break;
        case DECL_IMPORT:
            printf("Import(");
            for (size_t i = 0; i < d->as.import_decl.part_count; i++) {
                printf("%s%s", i > 0 ? "." : "", d->as.import_decl.parts[i]);
            }
            printf(")\n");
            break;
    }
}

void ast_dump(const Program *prog) {
    if (!prog) return;
    printf("Program(%zu decls)\n", prog->count);
    for (size_t i = 0; i < prog->count; i++) {
        dump_decl(prog->decls[i], 1);
    }
}
