#include "parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Yardimci Fonksiyonlar
 * ========================================================================= */

static char *p_strdup_n(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1);
    if (!out) {
        fprintf(stderr, "roca: bellek yetersiz\n");
        exit(1);
    }
    if (n > 0 && s) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static char *p_tok_str(const Token *t) {
    return p_strdup_n(t->start, t->length);
}

static void *p_xrealloc(void *ptr, size_t size) {
    void *n = realloc(ptr, size);
    if (!n) {
        fprintf(stderr, "roca: bellek yetersiz\n");
        exit(1);
    }
    return n;
}

static bool tok_eq_str(const Token *t, const char *s) {
    size_t slen = strlen(s);
    return t->length == slen && memcmp(t->start, s, slen) == 0;
}

static void advance_tok(Parser *p) {
    if (p->has_peek) {
        p->cur = p->peek;
        p->has_peek = false;
    } else {
        p->cur = lexer_next(p->lex);
    }
    if (p->cur.kind == TOK_ERROR && !p->panic_mode) {
        p->had_error = true;
        p->panic_mode = true;
        fprintf(stderr, "Hata [%d:%d]: Gecersiz token '%.*s'\n",
                p->cur.line, p->cur.col, (int)p->cur.length, p->cur.start);
    }
}

static Token peek_tok(Parser *p) {
    if (!p->has_peek) {
        p->peek = lexer_next(p->lex);
        p->has_peek = true;
    }
    return p->peek;
}

static void error_at(Parser *p, const Token *t, const char *msg) {
    if (p->panic_mode) return;
    p->had_error = true;
    p->panic_mode = true;
    if (t->kind == TOK_EOF) {
        fprintf(stderr, "Hata [%d:%d]: %s (dosya sonu)\n", t->line, t->col, msg);
    } else if (t->kind == TOK_NEWLINE) {
        fprintf(stderr, "Hata [%d:%d]: %s (satir sonu)\n", t->line, t->col, msg);
    } else {
        fprintf(stderr, "Hata [%d:%d]: %s (bulunan: %s '%.*s')\n",
                t->line, t->col, msg, token_kind_name(t->kind),
                (int)t->length, t->start);
    }
}

static void error_cur(Parser *p, const char *msg) {
    error_at(p, &p->cur, msg);
}

static bool match(Parser *p, TokenKind kind) {
    if (p->cur.kind == kind) {
        advance_tok(p);
        return true;
    }
    return false;
}

static bool expect(Parser *p, TokenKind kind, const char *msg) {
    if (p->cur.kind == kind) {
        advance_tok(p);
        return true;
    }
    error_cur(p, msg);
    return false;
}

static void skip_newlines(Parser *p) {
    while (p->cur.kind == TOK_NEWLINE) {
        advance_tok(p);
    }
}

static void skip_separators(Parser *p) {
    while (p->cur.kind == TOK_NEWLINE || p->cur.kind == TOK_SEMI) {
        advance_tok(p);
    }
}

static void synchronize_stmt(Parser *p) {
    p->panic_mode = false;
    while (p->cur.kind != TOK_EOF) {
        if (p->cur.kind == TOK_NEWLINE || p->cur.kind == TOK_SEMI) {
            advance_tok(p);
            return;
        }
        if (p->cur.kind == TOK_RBRACE) {
            return;
        }
        switch (p->cur.kind) {
            case TOK_LET:
            case TOK_MUT:
            case TOK_IF:
            case TOK_MATCH:
            case TOK_WHILE:
            case TOK_FOR:
            case TOK_RETURN:
            case TOK_BREAK:
            case TOK_CONTINUE:
            case TOK_DEFER:
            case TOK_ASM:
            case TOK_FN:
            case TOK_STRUCT:
            case TOK_UNION:
            case TOK_ENUM:
            case TOK_TYPE:
            case TOK_CONST:
            case TOK_IMPORT:
                return;
            default:
                advance_tok(p);
                break;
        }
    }
}

static char *decode_string_token(const Token *t, size_t *out_len) {
    if (t->length < 2) {
        *out_len = 0;
        return p_strdup_n("", 0);
    }
    const char *src = t->start + 1;
    size_t raw_len = t->length - 2;
    char *buf = (char *)malloc(raw_len + 1);
    if (!buf) {
        fprintf(stderr, "roca: bellek yetersiz\n");
        exit(1);
    }
    size_t j = 0;
    for (size_t i = 0; i < raw_len; i++) {
        if (src[i] == '\\' && i + 1 < raw_len) {
            i++;
            switch (src[i]) {
                case 'n':  buf[j++] = '\n'; break;
                case 'r':  buf[j++] = '\r'; break;
                case 't':  buf[j++] = '\t'; break;
                case '\\': buf[j++] = '\\'; break;
                case '"':  buf[j++] = '"';  break;
                case '\'': buf[j++] = '\''; break;
                case '0':  buf[j++] = '\0'; break;
                case 'x':
                    if (i + 2 < raw_len) {
                        char hex[3] = { src[i + 1], src[i + 2], '\0' };
                        buf[j++] = (char)strtol(hex, NULL, 16);
                        i += 2;
                    }
                    break;
                default:
                    buf[j++] = src[i];
                    break;
            }
        } else {
            buf[j++] = src[i];
        }
    }
    buf[j] = '\0';
    *out_len = j;
    return buf;
}

/* =========================================================================
 * Forward Declarations
 * ========================================================================= */

static TypeNode *parse_type(Parser *p);
static Expr     *parse_expr(Parser *p);
static Stmt     *parse_stmt(Parser *p);
static Stmt     *parse_block(Parser *p);
static Decl     *parse_decl(Parser *p);

/* =========================================================================
 * Tip Cozucu (TypeNode)
 * ========================================================================= */

typedef struct {
    const char *name;
    TypeKind    kind;
} PrimTypeEntry;

static const PrimTypeEntry PRIM_TYPES[] = {
    { "i8",    TYPE_I8 },
    { "i16",   TYPE_I16 },
    { "i32",   TYPE_I32 },
    { "i64",   TYPE_I64 },
    { "u8",    TYPE_U8 },
    { "u16",   TYPE_U16 },
    { "u32",   TYPE_U32 },
    { "u64",   TYPE_U64 },
    { "f32",   TYPE_F32 },
    { "f64",   TYPE_F64 },
    { "bool",  TYPE_BOOL },
    { "usize", TYPE_USIZE },
    { "void",  TYPE_VOID }
};

static TypeNode *parse_type(Parser *p) {
    int line = p->cur.line;
    int col = p->cur.col;

    if (match(p, TOK_STAR)) {
        bool is_vol = match(p, TOK_VOLATILE);
        TypeNode *elem = parse_type(p);
        return ast_type_ptr(elem, is_vol, line, col);
    }

    if (match(p, TOK_LBRACKET)) {
        if (match(p, TOK_RBRACKET)) {
            TypeNode *elem = parse_type(p);
            return ast_type_slice(elem, line, col);
        }
        Expr *size_expr = parse_expr(p);
        expect(p, TOK_RBRACKET, "Dizi tipi boyutundan sonra ']' bekleniyordu");
        TypeNode *elem = parse_type(p);
        return ast_type_array(elem, size_expr, line, col);
    }

    if (match(p, TOK_FN)) {
        expect(p, TOK_LPAREN, "'fn' tipi sonrasinda '(' bekleniyordu");
        TypeNode **params = NULL;
        size_t param_count = 0;
        size_t cap = 0;
        if (p->cur.kind != TOK_RPAREN) {
            do {
                if (p->cur.kind == TOK_IDENT && peek_tok(p).kind == TOK_COLON) {
                    advance_tok(p);
                    advance_tok(p);
                }
                TypeNode *pt = parse_type(p);
                if (param_count == cap) {
                    cap = cap == 0 ? 4 : cap * 2;
                    params = (TypeNode **)p_xrealloc(params, cap * sizeof(TypeNode *));
                }
                params[param_count++] = pt;
            } while (match(p, TOK_COMMA));
        }
        expect(p, TOK_RPAREN, "'fn' parametre tiplerinden sonra ')' bekleniyordu");
        TypeNode *ret = NULL;
        if (match(p, TOK_ARROW)) {
            ret = parse_type(p);
        }
        return ast_type_fn(params, param_count, ret, line, col);
    }

    if (p->cur.kind == TOK_IDENT) {
        Token t = p->cur;
        advance_tok(p);
        size_t n = sizeof(PRIM_TYPES) / sizeof(PRIM_TYPES[0]);
        for (size_t i = 0; i < n; i++) {
            if (tok_eq_str(&t, PRIM_TYPES[i].name)) {
                return ast_type_prim(PRIM_TYPES[i].kind, line, col);
            }
        }
        char *name = p_tok_str(&t);
        TypeNode *tn = ast_type_named(name, line, col);
        free(name);
        return tn;
    }

    error_cur(p, "Tip adi bekleniyordu");
    return ast_type_prim(TYPE_VOID, line, col);
}

/* =========================================================================
 * Dekorator Cozucu (Attrs)
 * ========================================================================= */

static Attrs parse_attrs(Parser *p) {
    Attrs attrs;
    attrs.flags = ATTR_NONE;
    attrs.align = 0;
    attrs.section_name = NULL;

    while (p->cur.kind == TOK_AT) {
        advance_tok(p); /* '@' */
        if (p->cur.kind != TOK_IDENT && p->cur.kind != TOK_VOLATILE) {
            error_cur(p, "'@' sonrasinda dekorator adi bekleniyordu");
            break;
        }
        Token name_tok = p->cur;
        advance_tok(p);

        if (tok_eq_str(&name_tok, "packed")) {
            attrs.flags |= ATTR_PACKED;
        } else if (tok_eq_str(&name_tok, "inline")) {
            attrs.flags |= ATTR_INLINE;
        } else if (tok_eq_str(&name_tok, "volatile")) {
            attrs.flags |= ATTR_VOLATILE;
        } else if (tok_eq_str(&name_tok, "export")) {
            attrs.flags |= ATTR_EXPORT;
        } else if (tok_eq_str(&name_tok, "likely")) {
            attrs.flags |= ATTR_LIKELY;
        } else if (tok_eq_str(&name_tok, "unlikely")) {
            attrs.flags |= ATTR_UNLIKELY;
        } else if (tok_eq_str(&name_tok, "align")) {
            expect(p, TOK_LPAREN, "@align sonrasinda '(' bekleniyordu");
            if (p->cur.kind == TOK_INT) {
                attrs.align = (uint32_t)p->cur.int_val;
                advance_tok(p);
            } else {
                error_cur(p, "@align icinde tamsayi bekleniyordu");
            }
            expect(p, TOK_RPAREN, "@align sonrasinda ')' bekleniyordu");
        } else if (tok_eq_str(&name_tok, "section")) {
            expect(p, TOK_LPAREN, "@section sonrasinda '(' bekleniyordu");
            if (p->cur.kind == TOK_STRING) {
                size_t slen = 0;
                free(attrs.section_name);
                attrs.section_name = decode_string_token(&p->cur, &slen);
                advance_tok(p);
            } else {
                error_cur(p, "@section icinde string literal bekleniyordu");
            }
            expect(p, TOK_RPAREN, "@section sonrasinda ')' bekleniyordu");
        } else {
            error_at(p, &name_tok, "Bilinmeyen dekorator");
        }

        skip_newlines(p);
    }

    return attrs;
}

/* =========================================================================
 * Ifade Cozucu (Pratt / Precedence Climbing)
 * ========================================================================= */

static Expr *parse_struct_lit(Parser *p, const Token *name_tok) {
    char *type_name = p_tok_str(name_tok);
    advance_tok(p); /* '{' */

    FieldInit *fields = NULL;
    size_t count = 0;
    size_t cap = 0;

    skip_newlines(p);
    while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
        if (p->cur.kind != TOK_IDENT) {
            error_cur(p, "Struct literal alan adi bekleniyordu");
            break;
        }
        Token ftok = p->cur;
        advance_tok(p);
        expect(p, TOK_COLON, "Struct literal alan adindan sonra ':' bekleniyordu");
        skip_newlines(p);

        bool prev_allow = p->allow_struct_lit;
        p->allow_struct_lit = true;
        Expr *val = parse_expr(p);
        p->allow_struct_lit = prev_allow;

        if (count == cap) {
            cap = cap == 0 ? 4 : cap * 2;
            fields = (FieldInit *)p_xrealloc(fields, cap * sizeof(FieldInit));
        }
        fields[count].name = p_tok_str(&ftok);
        fields[count].value = val;
        count++;

        skip_newlines(p);
        if (!match(p, TOK_COMMA)) {
            skip_newlines(p);
            break;
        }
        skip_newlines(p);
    }
    expect(p, TOK_RBRACE, "Struct literal sonunda '}' bekleniyordu");

    Expr *e = ast_expr_struct_lit(type_name, fields, count, name_tok->line, name_tok->col);
    free(type_name);
    return e;
}

static Expr *parse_array_lit(Parser *p, int line, int col) {
    Expr **elems = NULL;
    size_t count = 0;
    size_t cap = 0;

    skip_newlines(p);
    while (p->cur.kind != TOK_RBRACKET && p->cur.kind != TOK_EOF) {
        bool prev_allow = p->allow_struct_lit;
        p->allow_struct_lit = true;
        Expr *el = parse_expr(p);
        p->allow_struct_lit = prev_allow;

        if (count == cap) {
            cap = cap == 0 ? 4 : cap * 2;
            elems = (Expr **)p_xrealloc(elems, cap * sizeof(Expr *));
        }
        elems[count++] = el;

        skip_newlines(p);
        if (!match(p, TOK_COMMA)) {
            skip_newlines(p);
            break;
        }
        skip_newlines(p);
    }
    expect(p, TOK_RBRACKET, "Dizi literal sonunda ']' bekleniyordu");
    return ast_expr_array_lit(elems, count, line, col);
}

static Expr *parse_primary(Parser *p) {
    Token t = p->cur;

    switch (t.kind) {
        case TOK_INT:
            advance_tok(p);
            return ast_expr_int(t.int_val, t.line, t.col);

        case TOK_FLOAT:
            advance_tok(p);
            return ast_expr_float(t.float_val, t.line, t.col);

        case TOK_STRING: {
            size_t slen = 0;
            char *s = decode_string_token(&t, &slen);
            advance_tok(p);
            Expr *e = ast_expr_string(s, slen, t.line, t.col);
            free(s);
            return e;
        }

        case TOK_CHAR:
            advance_tok(p);
            return ast_expr_char(t.int_val, t.line, t.col);

        case TOK_TRUE:
            advance_tok(p);
            return ast_expr_bool(true, t.line, t.col);

        case TOK_FALSE:
            advance_tok(p);
            return ast_expr_bool(false, t.line, t.col);

        case TOK_NULL:
            advance_tok(p);
            return ast_expr_null(t.line, t.col);

        case TOK_IDENT: {
            advance_tok(p);
            if (p->allow_struct_lit && p->cur.kind == TOK_LBRACE) {
                return parse_struct_lit(p, &t);
            }
            char *name = p_tok_str(&t);
            Expr *e = ast_expr_ident(name, t.line, t.col);
            free(name);
            return e;
        }

        case TOK_LPAREN: {
            advance_tok(p);
            skip_newlines(p);
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            Expr *inner = parse_expr(p);
            p->allow_struct_lit = prev_allow;
            skip_newlines(p);
            expect(p, TOK_RPAREN, "Parantez ifadesi sonunda ')' bekleniyordu");
            return inner;
        }

        case TOK_LBRACKET:
            advance_tok(p);
            return parse_array_lit(p, t.line, t.col);

        case TOK_SIZEOF: {
            advance_tok(p);
            expect(p, TOK_LPAREN, "sizeof sonrasinda '(' bekleniyordu");
            TypeNode *tn = parse_type(p);
            expect(p, TOK_RPAREN, "sizeof sonrasinda ')' bekleniyordu");
            return ast_expr_sizeof(tn, t.line, t.col);
        }

        case TOK_ALIGNOF: {
            advance_tok(p);
            expect(p, TOK_LPAREN, "alignof sonrasinda '(' bekleniyordu");
            TypeNode *tn = parse_type(p);
            expect(p, TOK_RPAREN, "alignof sonrasinda ')' bekleniyordu");
            return ast_expr_alignof(tn, t.line, t.col);
        }

        case TOK_IF:
        case TOK_ELIF: {
            advance_tok(p);
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = false;
            Expr *cond = parse_expr(p);
            p->allow_struct_lit = prev_allow;

            expect(p, TOK_LBRACE, "if ifadesinde kosuldan sonra '{' bekleniyordu");
            skip_newlines(p);
            p->allow_struct_lit = true;
            Expr *then_expr = parse_expr(p);
            p->allow_struct_lit = prev_allow;
            skip_newlines(p);
            expect(p, TOK_RBRACE, "if ifadesi blogu sonunda '}' bekleniyordu");

            skip_newlines(p);
            Expr *else_expr = NULL;
            if (p->cur.kind == TOK_ELIF) {
                else_expr = parse_primary(p);
            } else {
                expect(p, TOK_ELSE, "if ifadesinde 'else' dali zorunludur");
                expect(p, TOK_LBRACE, "else ifadesinde '{' bekleniyordu");
                skip_newlines(p);
                p->allow_struct_lit = true;
                else_expr = parse_expr(p);
                p->allow_struct_lit = prev_allow;
                skip_newlines(p);
                expect(p, TOK_RBRACE, "else ifadesi blogu sonunda '}' bekleniyordu");
            }
            return ast_expr_if(cond, then_expr, else_expr, t.line, t.col);
        }

        default:
            error_cur(p, "Ifade bekleniyordu");
            advance_tok(p);
            return ast_expr_int(0, t.line, t.col);
    }
}

static Expr *parse_postfix(Parser *p) {
    Expr *expr = parse_primary(p);

    for (;;) {
        if (match(p, TOK_LPAREN)) {
            int line = expr->line;
            int col = expr->col;
            Expr **args = NULL;
            size_t count = 0;
            size_t cap = 0;

            skip_newlines(p);
            while (p->cur.kind != TOK_RPAREN && p->cur.kind != TOK_EOF) {
                bool prev_allow = p->allow_struct_lit;
                p->allow_struct_lit = true;
                Expr *arg = parse_expr(p);
                p->allow_struct_lit = prev_allow;

                if (count == cap) {
                    cap = cap == 0 ? 4 : cap * 2;
                    args = (Expr **)p_xrealloc(args, cap * sizeof(Expr *));
                }
                args[count++] = arg;

                skip_newlines(p);
                if (!match(p, TOK_COMMA)) {
                    skip_newlines(p);
                    break;
                }
                skip_newlines(p);
            }
            expect(p, TOK_RPAREN, "Fonksiyon cagrisinda ')' bekleniyordu");
            expr = ast_expr_call(expr, args, count, line, col);
        } else if (match(p, TOK_LBRACKET)) {
            int line = expr->line;
            int col = expr->col;
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            Expr *idx = parse_expr(p);
            p->allow_struct_lit = prev_allow;
            expect(p, TOK_RBRACKET, "Indeks ifadesinden sonra ']' bekleniyordu");
            expr = ast_expr_index(expr, idx, line, col);
        } else if (match(p, TOK_DOT)) {
            int line = expr->line;
            int col = expr->col;
            if (p->cur.kind != TOK_IDENT) {
                error_cur(p, "'.' sonrasinda alan adi bekleniyordu");
                break;
            }
            char *fname = p_tok_str(&p->cur);
            advance_tok(p);
            expr = ast_expr_field(expr, fname, line, col);
            free(fname);
        } else {
            break;
        }
    }

    return expr;
}

static Expr *parse_unary(Parser *p) {
    Token t = p->cur;
    if (match(p, TOK_MINUS)) {
        return ast_expr_unary(UN_NEG, parse_unary(p), t.line, t.col);
    }
    if (match(p, TOK_NOT)) {
        return ast_expr_unary(UN_NOT, parse_unary(p), t.line, t.col);
    }
    if (match(p, TOK_TILDE)) {
        return ast_expr_unary(UN_BIT_NOT, parse_unary(p), t.line, t.col);
    }
    if (match(p, TOK_STAR)) {
        return ast_expr_unary(UN_DEREF, parse_unary(p), t.line, t.col);
    }
    if (match(p, TOK_AMP)) {
        return ast_expr_unary(UN_ADDR, parse_unary(p), t.line, t.col);
    }
    return parse_postfix(p);
}

static Expr *parse_cast(Parser *p) {
    Expr *expr = parse_unary(p);
    while (p->cur.kind == TOK_AS) {
        Token t = p->cur;
        advance_tok(p);
        TypeNode *target = parse_type(p);
        expr = ast_expr_cast(expr, target, t.line, t.col);
    }
    return expr;
}

static int get_bin_prec(TokenKind kind, BinOp *out_op) {
    switch (kind) {
        case TOK_OR:      *out_op = BIN_OR;      return 1;
        case TOK_AND:     *out_op = BIN_AND;     return 2;
        case TOK_EQEQ:    *out_op = BIN_EQ;      return 3;
        case TOK_NEQ:     *out_op = BIN_NEQ;     return 3;
        case TOK_LT:      *out_op = BIN_LT;      return 4;
        case TOK_LE:      *out_op = BIN_LE;      return 4;
        case TOK_GT:      *out_op = BIN_GT;      return 4;
        case TOK_GE:      *out_op = BIN_GE;      return 4;
        case TOK_PIPE:    *out_op = BIN_BIT_OR;  return 5;
        case TOK_CARET:   *out_op = BIN_BIT_XOR; return 6;
        case TOK_AMP:     *out_op = BIN_BIT_AND; return 7;
        case TOK_SHL:     *out_op = BIN_SHL;     return 8;
        case TOK_SHR:     *out_op = BIN_SHR;     return 8;
        case TOK_PLUS:    *out_op = BIN_ADD;     return 9;
        case TOK_MINUS:   *out_op = BIN_SUB;     return 9;
        case TOK_STAR:    *out_op = BIN_MUL;     return 10;
        case TOK_SLASH:   *out_op = BIN_DIV;     return 10;
        case TOK_PERCENT: *out_op = BIN_MOD;     return 10;
        default:          return 0;
    }
}

static Expr *parse_bin_rhs(Parser *p, int min_prec, Expr *lhs) {
    for (;;) {
        BinOp op;
        int prec = get_bin_prec(p->cur.kind, &op);
        if (prec < min_prec) {
            return lhs;
        }
        Token op_tok = p->cur;
        advance_tok(p);

        Expr *rhs = parse_cast(p);
        BinOp next_op;
        int next_prec = get_bin_prec(p->cur.kind, &next_op);
        if (prec < next_prec) {
            rhs = parse_bin_rhs(p, prec + 1, rhs);
        }
        lhs = ast_expr_binary(op, lhs, rhs, op_tok.line, op_tok.col);
    }
}

static Expr *parse_expr(Parser *p) {
    Expr *lhs = parse_cast(p);
    return parse_bin_rhs(p, 1, lhs);
}

/* =========================================================================
 * Deyim Cozucu (Stmt)
 * ========================================================================= */

static void expect_stmt_end(Parser *p) {
    if (p->cur.kind == TOK_NEWLINE || p->cur.kind == TOK_SEMI) {
        skip_separators(p);
    } else if (p->cur.kind == TOK_RBRACE || p->cur.kind == TOK_EOF) {
        /* Blok veya dosya sonu */
    } else {
        error_cur(p, "Deyim sonunda yeni satir veya ';' bekleniyordu");
    }
}

static bool is_valid_lvalue(const Expr *e) {
    if (!e) return false;
    switch (e->kind) {
        case EXPR_IDENT:
        case EXPR_INDEX:
        case EXPR_FIELD:
            return true;
        case EXPR_UNARY:
            return e->as.unary.op == UN_DEREF;
        default:
            return false;
    }
}

static bool token_to_assign_op(TokenKind kind, AssignOp *out_op) {
    switch (kind) {
        case TOK_EQ:       *out_op = ASSIGN_EQ;     return true;
        case TOK_PLUS_EQ:  *out_op = ASSIGN_ADD_EQ; return true;
        case TOK_MINUS_EQ: *out_op = ASSIGN_SUB_EQ; return true;
        case TOK_STAR_EQ:  *out_op = ASSIGN_MUL_EQ; return true;
        case TOK_SLASH_EQ: *out_op = ASSIGN_DIV_EQ; return true;
        case TOK_AMP_EQ:   *out_op = ASSIGN_AND_EQ; return true;
        case TOK_PIPE_EQ:  *out_op = ASSIGN_OR_EQ;  return true;
        case TOK_CARET_EQ: *out_op = ASSIGN_XOR_EQ; return true;
        default:           return false;
    }
}

static Stmt *parse_block(Parser *p) {
    int line = p->cur.line;
    int col = p->cur.col;
    expect(p, TOK_LBRACE, "Blok baslangicinda '{' bekleniyordu");

    Stmt **stmts = NULL;
    size_t count = 0;
    size_t cap = 0;

    skip_separators(p);
    while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
        Stmt *st = parse_stmt(p);
        if (st) {
            if (count == cap) {
                cap = cap == 0 ? 8 : cap * 2;
                stmts = (Stmt **)p_xrealloc(stmts, cap * sizeof(Stmt *));
            }
            stmts[count++] = st;
        }
        if (p->panic_mode) {
            synchronize_stmt(p);
        }
        skip_separators(p);
    }

    expect(p, TOK_RBRACE, "Blok sonunda '}' bekleniyordu");
    return ast_stmt_block(stmts, count, line, col);
}

static Stmt *parse_let_stmt(Parser *p, bool is_mut, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Degisken adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    TypeNode *type = NULL;
    if (match(p, TOK_COLON)) {
        type = parse_type(p);
    }

    Expr *init = NULL;
    if (match(p, TOK_EQ)) {
        init = parse_expr(p);
    }

    expect_stmt_end(p);
    Stmt *s = ast_stmt_let(is_mut, name, type, init, line, col);
    free(name);
    return s;
}

static Stmt *parse_if_stmt(Parser *p, int line, int col) {
    bool prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = false;
    Expr *cond = parse_expr(p);
    p->allow_struct_lit = prev_allow;

    Stmt *then_block = parse_block(p);

    ElifBranch *elifs = NULL;
    size_t elif_count = 0;
    size_t elif_cap = 0;

    skip_newlines(p);
    while (match(p, TOK_ELIF)) {
        p->allow_struct_lit = false;
        Expr *econd = parse_expr(p);
        p->allow_struct_lit = prev_allow;
        Stmt *eblock = parse_block(p);

        if (elif_count == elif_cap) {
            elif_cap = elif_cap == 0 ? 2 : elif_cap * 2;
            elifs = (ElifBranch *)p_xrealloc(elifs, elif_cap * sizeof(ElifBranch));
        }
        elifs[elif_count].cond = econd;
        elifs[elif_count].block = eblock;
        elif_count++;

        skip_newlines(p);
    }

    Stmt *else_block = NULL;
    if (match(p, TOK_ELSE)) {
        else_block = parse_block(p);
    }

    return ast_stmt_if(cond, then_block, elifs, elif_count, else_block, line, col);
}

static Stmt *parse_match_stmt(Parser *p, int line, int col) {
    bool prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = false;
    Expr *expr = parse_expr(p);
    p->allow_struct_lit = prev_allow;

    expect(p, TOK_LBRACE, "match ifadesinden sonra '{' bekleniyordu");

    MatchArm *arms = NULL;
    size_t arm_count = 0;
    size_t arm_cap = 0;

    while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
        while (p->cur.kind == TOK_NEWLINE || p->cur.kind == TOK_SEMI || p->cur.kind == TOK_COMMA) {
            advance_tok(p);
        }
        if (p->cur.kind == TOK_RBRACE || p->cur.kind == TOK_EOF) {
            break;
        }

        Expr *pattern = NULL;
        if (match(p, TOK_ELSE)) {
            pattern = NULL;
        } else if (p->cur.kind == TOK_IDENT && p->cur.length == 1 && p->cur.start[0] == '_') {
            advance_tok(p);
            pattern = NULL;
        } else {
            pattern = parse_expr(p);
        }

        expect(p, TOK_FAT_ARROW, "match kolunda '=>' bekleniyordu");
        skip_newlines(p);

        Stmt *body = parse_stmt(p);
        if (arm_count == arm_cap) {
            arm_cap = arm_cap == 0 ? 4 : arm_cap * 2;
            arms = (MatchArm *)p_xrealloc(arms, arm_cap * sizeof(MatchArm));
        }
        arms[arm_count].pattern = pattern;
        arms[arm_count].body = body;
        arm_count++;
    }

    expect(p, TOK_RBRACE, "match blogu sonunda '}' bekleniyordu");
    return ast_stmt_match(expr, arms, arm_count, line, col);
}

static Stmt *parse_while_stmt(Parser *p, int line, int col) {
    bool prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = false;
    Expr *cond = parse_expr(p);
    p->allow_struct_lit = prev_allow;

    Stmt *body = parse_block(p);
    return ast_stmt_while(cond, body, line, col);
}

static Stmt *parse_for_stmt(Parser *p, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Dongu degiskeni adi bekleniyordu");
        return NULL;
    }
    char *var_name = p_tok_str(&p->cur);
    advance_tok(p);

    expect(p, TOK_IN, "for degiskeninden sonra 'in' bekleniyordu");

    bool prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = false;
    Expr *start = parse_expr(p);

    bool inclusive = false;
    if (match(p, TOK_DOTDOT_EQ)) {
        inclusive = true;
    } else if (match(p, TOK_DOTDOT)) {
        inclusive = false;
    } else {
        error_cur(p, "for araliginda '..' veya '..=' bekleniyordu");
    }

    Expr *end = parse_expr(p);
    p->allow_struct_lit = prev_allow;

    Stmt *body = parse_block(p);
    Stmt *s = ast_stmt_for_range(var_name, start, end, inclusive, body, line, col);
    free(var_name);
    return s;
}

static Stmt *parse_asm_stmt(Parser *p, int line, int col) {
    char **lines = NULL;
    size_t line_count = 0;
    size_t line_cap = 0;
    Expr **args = NULL;
    size_t arg_count = 0;
    size_t arg_cap = 0;

    if (match(p, TOK_LBRACE)) {
        skip_separators(p);
        while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
            if (p->cur.kind == TOK_STRING) {
                size_t slen = 0;
                char *s = decode_string_token(&p->cur, &slen);
                advance_tok(p);
                if (line_count == line_cap) {
                    line_cap = line_cap == 0 ? 4 : line_cap * 2;
                    lines = (char **)p_xrealloc(lines, line_cap * sizeof(char *));
                }
                lines[line_count++] = s;
            } else {
                error_cur(p, "asm { ... } icinde string literal bekleniyordu");
                advance_tok(p);
            }
            skip_separators(p);
        }
        expect(p, TOK_RBRACE, "asm blogu sonunda '}' bekleniyordu");
    } else if (match(p, TOK_LPAREN)) {
        skip_newlines(p);
        if (p->cur.kind == TOK_STRING) {
            size_t slen = 0;
            char *s = decode_string_token(&p->cur, &slen);
            advance_tok(p);
            lines = (char **)p_xrealloc(lines, sizeof(char *));
            lines[0] = s;
            line_count = 1;
        } else {
            error_cur(p, "asm(...) ilk argumani string literal olmalidir");
        }
        skip_newlines(p);
        while (match(p, TOK_COMMA)) {
            skip_newlines(p);
            Expr *arg = parse_expr(p);
            if (arg_count == arg_cap) {
                arg_cap = arg_cap == 0 ? 4 : arg_cap * 2;
                args = (Expr **)p_xrealloc(args, arg_cap * sizeof(Expr *));
            }
            args[arg_count++] = arg;
            skip_newlines(p);
        }
        expect(p, TOK_RPAREN, "asm(...) sonunda ')' bekleniyordu");
        expect_stmt_end(p);
    } else {
        error_cur(p, "asm sonrasinda '{' veya '(' bekleniyordu");
    }

    return ast_stmt_asm(lines, line_count, args, arg_count, line, col);
}

static Stmt *parse_stmt(Parser *p) {
    Token t = p->cur;

    if (t.kind == TOK_LBRACE) {
        return parse_block(p);
    }
    if (match(p, TOK_STATIC)) {
        bool is_mut = false;
        if (match(p, TOK_LET)) {
            is_mut = match(p, TOK_MUT);
        } else {
            is_mut = match(p, TOK_MUT);
        }
        Stmt *s = parse_let_stmt(p, is_mut, t.line, t.col);
        if (s) s->as.let.is_static = true;
        return s;
    }
    if (match(p, TOK_LET)) {
        bool is_mut = match(p, TOK_MUT);
        return parse_let_stmt(p, is_mut, t.line, t.col);
    }
    if (match(p, TOK_MUT)) {
        return parse_let_stmt(p, true, t.line, t.col);
    }
    if (match(p, TOK_IF)) {
        return parse_if_stmt(p, t.line, t.col);
    }
    if (match(p, TOK_MATCH)) {
        return parse_match_stmt(p, t.line, t.col);
    }
    if (match(p, TOK_WHILE)) {
        return parse_while_stmt(p, t.line, t.col);
    }
    if (match(p, TOK_FOR)) {
        return parse_for_stmt(p, t.line, t.col);
    }
    if (match(p, TOK_RETURN)) {
        Expr *val = NULL;
        if (p->cur.kind != TOK_NEWLINE && p->cur.kind != TOK_SEMI &&
            p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
            val = parse_expr(p);
        }
        expect_stmt_end(p);
        return ast_stmt_return(val, t.line, t.col);
    }
    if (match(p, TOK_BREAK)) {
        expect_stmt_end(p);
        return ast_stmt_simple(STMT_BREAK, t.line, t.col);
    }
    if (match(p, TOK_CONTINUE)) {
        expect_stmt_end(p);
        return ast_stmt_simple(STMT_CONTINUE, t.line, t.col);
    }
    if (match(p, TOK_DEFER)) {
        Stmt *inner = parse_stmt(p);
        return ast_stmt_defer(inner, t.line, t.col);
    }
    if (match(p, TOK_ASM)) {
        return parse_asm_stmt(p, t.line, t.col);
    }

    Expr *lhs = parse_expr(p);
    AssignOp aop;
    if (token_to_assign_op(p->cur.kind, &aop)) {
        Token op_tok = p->cur;
        advance_tok(p);
        if (!is_valid_lvalue(lhs)) {
            error_at(p, &op_tok, "Gecersiz atama hedefi");
        }
        Expr *rhs = parse_expr(p);
        expect_stmt_end(p);
        return ast_stmt_assign(aop, lhs, rhs, t.line, t.col);
    }

    expect_stmt_end(p);
    return ast_stmt_expr(lhs, t.line, t.col);
}

/* =========================================================================
 * Ust Duzey Bildirim Cozucu (Decl)
 * ========================================================================= */

static Decl *parse_fn_decl(Parser *p, bool is_pub, Attrs attrs, bool is_extern, char *extern_abi, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Fonksiyon adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    expect(p, TOK_LPAREN, "Fonksiyon adindan sonra '(' bekleniyordu");

    Param *params = NULL;
    size_t param_count = 0;
    size_t param_cap = 0;

    skip_newlines(p);
    while (p->cur.kind != TOK_RPAREN && p->cur.kind != TOK_EOF) {
        if (p->cur.kind != TOK_IDENT) {
            error_cur(p, "Parametre adi bekleniyordu");
            break;
        }
        Token ptok = p->cur;
        advance_tok(p);
        expect(p, TOK_COLON, "Parametre adindan sonra ':' bekleniyordu");
        TypeNode *ptype = parse_type(p);

        if (param_count == param_cap) {
            param_cap = param_cap == 0 ? 4 : param_cap * 2;
            params = (Param *)p_xrealloc(params, param_cap * sizeof(Param));
        }
        params[param_count].name = p_tok_str(&ptok);
        params[param_count].type = ptype;
        param_count++;

        skip_newlines(p);
        if (!match(p, TOK_COMMA)) {
            skip_newlines(p);
            break;
        }
        skip_newlines(p);
    }
    expect(p, TOK_RPAREN, "Parametre listesinden sonra ')' bekleniyordu");

    TypeNode *ret_type = NULL;
    if (match(p, TOK_ARROW)) {
        ret_type = parse_type(p);
    }

    Stmt *body = NULL;
    if (is_extern) {
        if (p->cur.kind == TOK_LBRACE) {
            body = parse_block(p);
        } else {
            expect_stmt_end(p);
        }
    } else {
        body = parse_block(p);
    }

    Decl *d = ast_decl_alloc(DECL_FN, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.fn.name = name;
    d->as.fn.params = params;
    d->as.fn.param_count = param_count;
    d->as.fn.return_type = ret_type;
    d->as.fn.body = body;
    d->as.fn.is_extern = is_extern;
    d->as.fn.extern_abi = extern_abi;
    return d;
}

static Decl *parse_struct_decl(Parser *p, bool is_pub, Attrs attrs, bool is_union, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, is_union ? "Union adi bekleniyordu" : "Struct adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    expect(p, TOK_LBRACE, is_union ? "Union adindan sonra '{' bekleniyordu" : "Struct adindan sonra '{' bekleniyordu");

    StructField *fields = NULL;
    size_t field_count = 0;
    size_t field_cap = 0;

    Decl **methods = NULL;
    size_t method_count = 0;
    size_t method_cap = 0;

    skip_separators(p);
    while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
        Attrs mattrs = parse_attrs(p);
        bool mpub = match(p, TOK_PUB);

        if (match(p, TOK_FN)) {
            int mline = p->cur.line;
            int mcol = p->cur.col;
            Decl *m = parse_fn_decl(p, mpub, mattrs, false, NULL, mline, mcol);
            if (m) {
                if (method_count == method_cap) {
                    method_cap = method_cap == 0 ? 4 : method_cap * 2;
                    methods = (Decl **)p_xrealloc(methods, method_cap * sizeof(Decl *));
                }
                methods[method_count++] = m;
            }
        } else if (p->cur.kind == TOK_IDENT) {
            if (mattrs.flags != ATTR_NONE || mattrs.align != 0 || mattrs.section_name != NULL) {
                free(mattrs.section_name);
            }
            Token ftok = p->cur;
            advance_tok(p);
            expect(p, TOK_COLON, "Struct alan adindan sonra ':' bekleniyordu");
            TypeNode *ftype = parse_type(p);

            if (field_count == field_cap) {
                field_cap = field_cap == 0 ? 4 : field_cap * 2;
                fields = (StructField *)p_xrealloc(fields, field_cap * sizeof(StructField));
            }
            fields[field_count].name = p_tok_str(&ftok);
            fields[field_count].type = ftype;
            fields[field_count].is_pub = mpub;
            field_count++;

            match(p, TOK_COMMA);
        } else {
            free(mattrs.section_name);
            error_cur(p, "Struct icinde alan veya metot bekleniyordu");
            advance_tok(p);
        }
        skip_separators(p);
    }
    expect(p, TOK_RBRACE, is_union ? "Union sonunda '}' bekleniyordu" : "Struct sonunda '}' bekleniyordu");

    Decl *d = ast_decl_alloc(is_union ? DECL_UNION : DECL_STRUCT, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.struct_decl.name = name;
    d->as.struct_decl.fields = fields;
    d->as.struct_decl.field_count = field_count;
    d->as.struct_decl.methods = methods;
    d->as.struct_decl.method_count = method_count;
    return d;
}

static Decl *parse_enum_decl(Parser *p, bool is_pub, Attrs attrs, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Enum adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    expect(p, TOK_LBRACE, "Enum adindan sonra '{' bekleniyordu");

    EnumVariant *variants = NULL;
    size_t count = 0;
    size_t cap = 0;

    skip_separators(p);
    while (p->cur.kind != TOK_RBRACE && p->cur.kind != TOK_EOF) {
        if (p->cur.kind != TOK_IDENT) {
            error_cur(p, "Enum varyant adi bekleniyordu");
            advance_tok(p);
            skip_separators(p);
            continue;
        }
        Token vtok = p->cur;
        advance_tok(p);

        Expr *val = NULL;
        if (match(p, TOK_EQ)) {
            val = parse_expr(p);
        }

        if (count == cap) {
            cap = cap == 0 ? 4 : cap * 2;
            variants = (EnumVariant *)p_xrealloc(variants, cap * sizeof(EnumVariant));
        }
        variants[count].name = p_tok_str(&vtok);
        variants[count].value = val;
        count++;

        match(p, TOK_COMMA);
        skip_separators(p);
    }
    expect(p, TOK_RBRACE, "Enum sonunda '}' bekleniyordu");

    Decl *d = ast_decl_alloc(DECL_ENUM, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.enum_decl.name = name;
    d->as.enum_decl.variants = variants;
    d->as.enum_decl.variant_count = count;
    return d;
}

static Decl *parse_type_alias_decl(Parser *p, bool is_pub, Attrs attrs, int line, int col) {
    free(attrs.section_name);
    attrs.section_name = NULL;
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Tip takma adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    expect(p, TOK_EQ, "Tip takma adindan sonra '=' bekleniyordu");
    TypeNode *target = parse_type(p);
    match(p, TOK_SEMI);

    Decl *d = ast_decl_alloc(DECL_TYPE_ALIAS, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.type_alias.name = name;
    d->as.type_alias.target = target;
    return d;
}

static Decl *parse_const_decl(Parser *p, bool is_pub, Attrs attrs, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Sabit adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    TypeNode *type = NULL;
    if (match(p, TOK_COLON)) {
        type = parse_type(p);
    }
    expect(p, TOK_EQ, "const bildiriminde '=' bekleniyordu");
    Expr *val = parse_expr(p);
    expect_stmt_end(p);

    Decl *d = ast_decl_alloc(DECL_CONST, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.const_decl.name = name;
    d->as.const_decl.type = type;
    d->as.const_decl.value = val;
    return d;
}

static Decl *parse_global_decl(Parser *p, bool is_pub, Attrs attrs, bool is_mut, int line, int col) {
    if (p->cur.kind != TOK_IDENT) {
        error_cur(p, "Global degisken adi bekleniyordu");
        return NULL;
    }
    char *name = p_tok_str(&p->cur);
    advance_tok(p);

    TypeNode *type = NULL;
    if (match(p, TOK_COLON)) {
        type = parse_type(p);
    }

    Expr *init = NULL;
    if (match(p, TOK_EQ)) {
        init = parse_expr(p);
    }
    expect_stmt_end(p);

    Decl *d = ast_decl_alloc(DECL_GLOBAL, line, col);
    d->is_pub = is_pub;
    d->attrs = attrs;
    d->as.global_decl.is_mut = is_mut;
    d->as.global_decl.name = name;
    d->as.global_decl.type = type;
    d->as.global_decl.init = init;
    return d;
}

static Decl *parse_import_decl(Parser *p, int line, int col) {
    char **parts = NULL;
    size_t count = 0;
    size_t cap = 0;

    for (;;) {
        if (p->cur.kind != TOK_IDENT) {
            error_cur(p, "import yolunda modul adi bekleniyordu");
            break;
        }
        if (count == cap) {
            cap = cap == 0 ? 4 : cap * 2;
            parts = (char **)p_xrealloc(parts, cap * sizeof(char *));
        }
        parts[count++] = p_tok_str(&p->cur);
        advance_tok(p);

        if (!match(p, TOK_DOT)) {
            break;
        }
    }
    expect_stmt_end(p);

    Decl *d = ast_decl_alloc(DECL_IMPORT, line, col);
    d->as.import_decl.parts = parts;
    d->as.import_decl.part_count = count;
    return d;
}

static Decl *parse_decl(Parser *p) {
    int line = p->cur.line;
    int col = p->cur.col;

    Attrs attrs = parse_attrs(p);
    bool is_pub = match(p, TOK_PUB);

    if (match(p, TOK_EXTERN)) {
        char *abi = NULL;
        if (p->cur.kind == TOK_STRING) {
            size_t slen = 0;
            abi = decode_string_token(&p->cur, &slen);
            advance_tok(p);
        }
        if (match(p, TOK_FN)) {
            return parse_fn_decl(p, is_pub, attrs, true, abi, line, col);
        }
        free(abi);
        free(attrs.section_name);
        error_cur(p, "extern sonrasinda 'fn' bekleniyordu");
        return NULL;
    }

    if (match(p, TOK_FN)) {
        return parse_fn_decl(p, is_pub, attrs, false, NULL, line, col);
    }
    if (match(p, TOK_STRUCT)) {
        return parse_struct_decl(p, is_pub, attrs, false, line, col);
    }
    if (match(p, TOK_UNION)) {
        return parse_struct_decl(p, is_pub, attrs, true, line, col);
    }
    if (match(p, TOK_ENUM)) {
        return parse_enum_decl(p, is_pub, attrs, line, col);
    }
    if (match(p, TOK_TYPE)) {
        return parse_type_alias_decl(p, is_pub, attrs, line, col);
    }
    if (match(p, TOK_CONST)) {
        return parse_const_decl(p, is_pub, attrs, line, col);
    }
    if (match(p, TOK_LET)) {
        bool is_mut = match(p, TOK_MUT);
        return parse_global_decl(p, is_pub, attrs, is_mut, line, col);
    }
    if (match(p, TOK_MUT)) {
        return parse_global_decl(p, is_pub, attrs, true, line, col);
    }
    if (match(p, TOK_IMPORT)) {
        free(attrs.section_name);
        return parse_import_decl(p, line, col);
    }

    free(attrs.section_name);
    error_cur(p, "Ust duzey bildirim bekleniyordu (fn, struct, enum, const, let, mut, import)");
    advance_tok(p);
    return NULL;
}

/* =========================================================================
 * Genel Arayuz
 * ========================================================================= */

void parser_init(Parser *p, Lexer *lex) {
    p->lex = lex;
    p->has_peek = false;
    p->had_error = false;
    p->panic_mode = false;
    p->allow_struct_lit = true;
    p->cur = lexer_next(lex);
    if (p->cur.kind == TOK_ERROR) {
        p->had_error = true;
        p->panic_mode = true;
        fprintf(stderr, "Hata [%d:%d]: Gecersiz token '%.*s'\n",
                p->cur.line, p->cur.col, (int)p->cur.length, p->cur.start);
    }
    (void)peek_tok; /* kullanilmayan uyariyi onle (gerekirse ileri bakis icin hazir) */
}

Program parser_parse_program(Parser *p) {
    Program prog;
    prog.decls = NULL;
    prog.count = 0;
    size_t cap = 0;

    skip_separators(p);
    while (p->cur.kind != TOK_EOF) {
        Decl *d = parse_decl(p);
        if (d) {
            if (prog.count == cap) {
                cap = cap == 0 ? 8 : cap * 2;
                prog.decls = (Decl **)p_xrealloc(prog.decls, cap * sizeof(Decl *));
            }
            prog.decls[prog.count++] = d;
        }
        if (p->panic_mode) {
            synchronize_stmt(p);
        }
        skip_separators(p);
    }

    return prog;
}
