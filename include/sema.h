#ifndef ROCA_SEMA_H
#define ROCA_SEMA_H

#include "ast.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SemaType   SemaType;
typedef struct SemaStruct SemaStruct;
typedef struct SemaEnum   SemaEnum;
typedef struct SemaSymbol SemaSymbol;
typedef struct SemaScope  SemaScope;

typedef enum {
    STYPE_VOID = 0,
    STYPE_I8,
    STYPE_I16,
    STYPE_I32,
    STYPE_I64,
    STYPE_U8,
    STYPE_U16,
    STYPE_U32,
    STYPE_U64,
    STYPE_F32,
    STYPE_F64,
    STYPE_BOOL,
    STYPE_USIZE,
    STYPE_PTR,
    STYPE_ARRAY,
    STYPE_SLICE,
    STYPE_STRUCT,
    STYPE_ENUM,
    STYPE_FN,
    STYPE_UNTYPED_INT,
    STYPE_UNTYPED_FLOAT
} SemaTypeKind;

typedef struct {
    char     *name;
    SemaType *type;
    size_t    offset;
    bool      is_pub;
} SemaField;

struct SemaStruct {
    char       *name;
    SemaField  *fields;
    size_t      field_count;
    size_t      size;
    size_t      align;
    bool        is_packed;
    bool        is_union;
    Decl       *decl;
};

typedef struct {
    char    *name;
    int64_t  value;
} SemaEnumVariant;

struct SemaEnum {
    char            *name;
    SemaEnumVariant *variants;
    size_t           variant_count;
    Decl            *decl;
};

struct SemaType {
    SemaTypeKind kind;
    size_t       size;
    size_t       align;
    union {
        struct {
            SemaType *elem;
            bool      is_volatile;
        } ptr;
        struct {
            SemaType *elem;
            size_t    len;
        } array;
        struct {
            SemaType *elem;
        } slice;
        SemaStruct *struct_info;
        SemaEnum   *enum_info;
        struct {
            SemaType **param_types;
            size_t     param_count;
            SemaType  *return_type;
            bool       is_extern;
        } fn;
    } as;
};

typedef enum {
    SYM_VAR = 0,
    SYM_PARAM,
    SYM_CONST,
    SYM_FN,
    SYM_STRUCT,
    SYM_ENUM,
    SYM_TYPE_ALIAS
} SemaSymKind;

struct SemaSymbol {
    SemaSymKind  kind;
    char        *name;
    SemaType    *type;
    bool         is_mut;
    bool         is_global;
    bool         has_const_val;
    int64_t      const_int_val;
    Decl        *decl;
    int          line;
    int          col;
    SemaSymbol  *next;
};

struct SemaScope {
    SemaSymbol *symbols;
    SemaScope  *parent;
};

typedef struct {
    const Expr *key;
    SemaType   *val;
} SemaExprTypeEntry;

typedef struct SemaContext {
    SemaScope  *global_scope;
    SemaScope  *current_scope;
    SemaType   *current_return_type;
    int         loop_depth;
    bool        had_error;
    int         error_count;

    /* Bellek yonetimi (arena/listeler) */
    SemaType  **all_types;
    size_t      type_count;
    size_t      type_cap;

    SemaStruct **structs;
    size_t       struct_count;
    size_t       struct_cap;

    SemaEnum   **enums;
    size_t       enum_count;
    size_t       enum_cap;

    SemaScope  **all_scopes;
    size_t       scope_count;
    size_t       scope_cap;

    /* Expr -> SemaType* esleme tablosu (IR uretimi icin) */
    SemaExprTypeEntry *expr_types;
    size_t             expr_type_cap;
    size_t             expr_type_count;
} SemaContext;

void sema_init(SemaContext *ctx);
void sema_free(SemaContext *ctx);
bool sema_analyze(Program *prog, SemaContext *ctx);

/* Yardimci sorgular (IR ve testler icin) */
SemaSymbol *sema_lookup(const SemaContext *ctx, const char *name);
SemaSymbol *sema_lookup_global(const SemaContext *ctx, const char *name);
SemaStruct *sema_find_struct(const SemaContext *ctx, const char *name);
SemaEnum   *sema_find_enum(const SemaContext *ctx, const char *name);
SemaType   *sema_resolve_type(SemaContext *ctx, const TypeNode *tn);
SemaType   *sema_get_expr_type(const SemaContext *ctx, const Expr *e);
bool        sema_eval_const_int(SemaContext *ctx, const Expr *e, int64_t *out_val);

#endif /* ROCA_SEMA_H */
