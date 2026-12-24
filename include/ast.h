#ifndef ROCA_AST_H
#define ROCA_AST_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Forward declarations */
typedef struct TypeNode TypeNode;
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Decl Decl;

/* =========================================================================
 * Dekoratorler (Attributes)
 * ========================================================================= */

typedef enum {
    ATTR_NONE     = 0,
    ATTR_PACKED   = (1u << 0),
    ATTR_INLINE   = (1u << 1),
    ATTR_VOLATILE = (1u << 2),
    ATTR_EXPORT   = (1u << 3),
    ATTR_LIKELY   = (1u << 4),
    ATTR_UNLIKELY = (1u << 5)
} AttrFlags;

typedef struct {
    uint32_t flags;        /* AttrFlags bitmask */
    uint32_t align;        /* @align(N), 0 = belirtilmedi */
    char    *section_name; /* @section("..."), NULL = belirtilmedi */
} Attrs;

/* =========================================================================
 * Tip Sistemi (TypeNode)
 * ========================================================================= */

typedef enum {
    TYPE_I8,
    TYPE_I16,
    TYPE_I32,
    TYPE_I64,
    TYPE_U8,
    TYPE_U16,
    TYPE_U32,
    TYPE_U64,
    TYPE_F32,
    TYPE_F64,
    TYPE_BOOL,
    TYPE_USIZE,
    TYPE_VOID,
    TYPE_PTR,    /* *T veya *volatile T */
    TYPE_ARRAY,  /* [N]T */
    TYPE_SLICE,  /* []T */
    TYPE_FN,     /* fn(T1, T2) -> R */
    TYPE_NAMED   /* Kullanici tanimli tip (struct, enum, alias) */
} TypeKind;

struct TypeNode {
    TypeKind kind;
    int      line;
    int      col;
    union {
        struct {
            TypeNode *elem;
            bool      is_volatile;
        } ptr;
        struct {
            TypeNode *elem;
            Expr     *size; /* [N]T icin N ifadesi */
        } array;
        struct {
            TypeNode *elem;
        } slice;
        struct {
            TypeNode **param_types;
            size_t     param_count;
            TypeNode  *ret_type; /* NULL ise void */
        } fn;
        struct {
            char *name;
        } named;
    } as;
};

/* =========================================================================
 * Ifadeler (Expr)
 * ========================================================================= */

typedef enum {
    EXPR_INT,
    EXPR_FLOAT,
    EXPR_STRING,
    EXPR_CHAR,
    EXPR_BOOL,
    EXPR_NULL,
    EXPR_IDENT,
    EXPR_BINARY,
    EXPR_UNARY,
    EXPR_CALL,
    EXPR_INDEX,
    EXPR_FIELD,
    EXPR_CAST,
    EXPR_SIZEOF,
    EXPR_ALIGNOF,
    EXPR_STRUCT_LIT,
    EXPR_ARRAY_LIT,
    EXPR_IF
} ExprKind;

typedef enum {
    BIN_ADD,
    BIN_SUB,
    BIN_MUL,
    BIN_DIV,
    BIN_MOD,
    BIN_BIT_AND,
    BIN_BIT_OR,
    BIN_BIT_XOR,
    BIN_SHL,
    BIN_SHR,
    BIN_EQ,
    BIN_NEQ,
    BIN_LT,
    BIN_LE,
    BIN_GT,
    BIN_GE,
    BIN_AND,
    BIN_OR
} BinOp;

typedef enum {
    UN_NEG,
    UN_NOT,
    UN_BIT_NOT,
    UN_DEREF,
    UN_ADDR
} UnaryOp;

typedef struct {
    char *name;
    Expr *value;
} FieldInit;

struct Expr {
    ExprKind kind;
    int      line;
    int      col;
    union {
        uint64_t int_val;
        double   float_val;
        struct {
            char  *data;
            size_t len;
        } str_val;
        uint64_t char_val;
        bool     bool_val;
        struct {
            char *name;
        } ident;
        struct {
            BinOp op;
            Expr *left;
            Expr *right;
        } binary;
        struct {
            UnaryOp op;
            Expr   *operand;
        } unary;
        struct {
            Expr   *callee;
            Expr  **args;
            size_t  arg_count;
        } call;
        struct {
            Expr *target;
            Expr *index;
        } index;
        struct {
            Expr *target;
            char *field;
        } field;
        struct {
            Expr     *expr;
            TypeNode *target_type;
        } cast;
        struct {
            TypeNode *type;
        } type_op; /* EXPR_SIZEOF, EXPR_ALIGNOF */
        struct {
            char      *type_name;
            FieldInit *fields;
            size_t     field_count;
        } struct_lit;
        struct {
            Expr  **elems;
            size_t  elem_count;
        } array_lit;
        struct {
            Expr *cond;
            Expr *then_expr;
            Expr *else_expr;
        } if_expr;
    } as;
};

/* =========================================================================
 * Deyimler (Stmt)
 * ========================================================================= */

typedef enum {
    STMT_BLOCK,
    STMT_LET,
    STMT_ASSIGN,
    STMT_IF,
    STMT_MATCH,
    STMT_WHILE,
    STMT_FOR_RANGE,
    STMT_RETURN,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_DEFER,
    STMT_ASM,
    STMT_EXPR
} StmtKind;

typedef enum {
    ASSIGN_EQ,
    ASSIGN_ADD_EQ,
    ASSIGN_SUB_EQ,
    ASSIGN_MUL_EQ,
    ASSIGN_DIV_EQ,
    ASSIGN_AND_EQ,
    ASSIGN_OR_EQ,
    ASSIGN_XOR_EQ
} AssignOp;

typedef struct {
    Expr *cond;
    Stmt *block;
} ElifBranch;

typedef struct {
    Expr *pattern; /* NULL ise wildcard ('_' veya 'else') */
    Stmt *body;
} MatchArm;

struct Stmt {
    StmtKind kind;
    int      line;
    int      col;
    union {
        struct {
            Stmt  **stmts;
            size_t  count;
        } block;
        struct {
            bool      is_mut;
            bool      is_static;
            char     *name;
            TypeNode *type; /* NULL olabilir (tip cikarimi) */
            Expr     *init; /* NULL olabilir */
        } let;
        struct {
            AssignOp op;
            Expr    *target; /* ident, *p, a[i], s.x */
            Expr    *value;
        } assign;
        struct {
            Expr       *cond;
            Stmt       *then_block;
            ElifBranch *elifs;
            size_t      elif_count;
            Stmt       *else_block; /* NULL olabilir */
        } if_stmt;
        struct {
            Expr     *expr;
            MatchArm *arms;
            size_t    arm_count;
        } match_stmt;
        struct {
            Expr *cond;
            Stmt *body;
        } while_stmt;
        struct {
            char *var_name;
            Expr *start;
            Expr *end;
            bool  inclusive; /* ..= icin true, .. icin false */
            Stmt *body;
        } for_range;
        struct {
            Expr *value; /* NULL olabilir */
        } ret;
        struct {
            Stmt *stmt;
        } defer_stmt;
        struct {
            char  **lines;      /* asm { "..." } veya asm("...", ...) sablon/satirlari */
            size_t  line_count;
            Expr  **args;       /* asm("...", arg0, ...) operandlari */
            size_t  arg_count;
        } asm_stmt;
        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

/* =========================================================================
 * Ust Duzey Bildirimler (Decl) & Program
 * ========================================================================= */

typedef enum {
    DECL_FN,
    DECL_STRUCT,
    DECL_UNION,
    DECL_ENUM,
    DECL_TYPE_ALIAS,
    DECL_CONST,
    DECL_GLOBAL,
    DECL_IMPORT
} DeclKind;

typedef struct {
    char     *name;
    TypeNode *type;
} Param;

typedef struct {
    char     *name;
    TypeNode *type;
    bool      is_pub;
} StructField;

typedef struct {
    char *name;
    Expr *value; /* NULL olabilir */
} EnumVariant;

struct Decl {
    DeclKind kind;
    int      line;
    int      col;
    bool     is_pub;
    Attrs    attrs;
    union {
        struct {
            char     *name;
            Param    *params;
            size_t    param_count;
            TypeNode *return_type; /* NULL ise void */
            Stmt     *body;        /* extern fn icin NULL */
            bool      is_extern;
            char     *extern_abi;  /* orn. "C", NULL olabilir */
        } fn;
        struct {
            char        *name;
            StructField *fields;
            size_t       field_count;
            Decl       **methods;
            size_t       method_count;
        } struct_decl;
        struct {
            char        *name;
            EnumVariant *variants;
            size_t       variant_count;
        } enum_decl;
        struct {
            char     *name;
            TypeNode *target;
        } type_alias;
        struct {
            char     *name;
            TypeNode *type; /* NULL olabilir */
            Expr     *value;
        } const_decl;
        struct {
            bool      is_mut;
            bool      is_static;
            char     *name;
            TypeNode *type; /* NULL olabilir */
            Expr     *init; /* NULL olabilir */
        } global_decl;
        struct {
            char  **parts;
            size_t  part_count;
        } import_decl;
    } as;
};

typedef struct {
    Decl  **decls;
    size_t  count;
} Program;

/* =========================================================================
 * AST Olusturma, Yazdirma ve Bellek Temizleme
 * ========================================================================= */

TypeNode *ast_type_prim(TypeKind kind, int line, int col);
TypeNode *ast_type_ptr(TypeNode *elem, bool is_volatile, int line, int col);
TypeNode *ast_type_array(TypeNode *elem, Expr *size, int line, int col);
TypeNode *ast_type_slice(TypeNode *elem, int line, int col);
TypeNode *ast_type_fn(TypeNode **param_types, size_t param_count, TypeNode *ret_type, int line, int col);
TypeNode *ast_type_named(const char *name, int line, int col);

Expr *ast_expr_int(uint64_t val, int line, int col);
Expr *ast_expr_float(double val, int line, int col);
Expr *ast_expr_string(const char *data, size_t len, int line, int col);
Expr *ast_expr_char(uint64_t val, int line, int col);
Expr *ast_expr_bool(bool val, int line, int col);
Expr *ast_expr_null(int line, int col);
Expr *ast_expr_ident(const char *name, int line, int col);
Expr *ast_expr_binary(BinOp op, Expr *left, Expr *right, int line, int col);
Expr *ast_expr_unary(UnaryOp op, Expr *operand, int line, int col);
Expr *ast_expr_call(Expr *callee, Expr **args, size_t arg_count, int line, int col);
Expr *ast_expr_index(Expr *target, Expr *index, int line, int col);
Expr *ast_expr_field(Expr *target, const char *field, int line, int col);
Expr *ast_expr_cast(Expr *expr, TypeNode *target_type, int line, int col);
Expr *ast_expr_sizeof(TypeNode *type, int line, int col);
Expr *ast_expr_alignof(TypeNode *type, int line, int col);
Expr *ast_expr_struct_lit(const char *type_name, FieldInit *fields, size_t field_count, int line, int col);
Expr *ast_expr_array_lit(Expr **elems, size_t elem_count, int line, int col);
Expr *ast_expr_if(Expr *cond, Expr *then_expr, Expr *else_expr, int line, int col);

Stmt *ast_stmt_block(Stmt **stmts, size_t count, int line, int col);
Stmt *ast_stmt_let(bool is_mut, const char *name, TypeNode *type, Expr *init, int line, int col);
Stmt *ast_stmt_assign(AssignOp op, Expr *target, Expr *value, int line, int col);
Stmt *ast_stmt_if(Expr *cond, Stmt *then_block, ElifBranch *elifs, size_t elif_count, Stmt *else_block, int line, int col);
Stmt *ast_stmt_match(Expr *expr, MatchArm *arms, size_t arm_count, int line, int col);
Stmt *ast_stmt_while(Expr *cond, Stmt *body, int line, int col);
Stmt *ast_stmt_for_range(const char *var_name, Expr *start, Expr *end, bool inclusive, Stmt *body, int line, int col);
Stmt *ast_stmt_return(Expr *value, int line, int col);
Stmt *ast_stmt_simple(StmtKind kind, int line, int col); /* BREAK, CONTINUE */
Stmt *ast_stmt_defer(Stmt *stmt, int line, int col);
Stmt *ast_stmt_asm(char **lines, size_t line_count, Expr **args, size_t arg_count, int line, int col);
Stmt *ast_stmt_expr(Expr *expr, int line, int col);

Decl *ast_decl_alloc(DeclKind kind, int line, int col);

void ast_free_type(TypeNode *type);
void ast_free_expr(Expr *expr);
void ast_free_stmt(Stmt *stmt);
void ast_free_decl(Decl *decl);
void ast_free_program(Program *prog);

void ast_dump(const Program *prog);

#endif /* ROCA_AST_H */
