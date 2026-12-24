#ifndef ROCA_LEXER_H
#define ROCA_LEXER_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    /* Ozel */
    TOK_EOF = 0,
    TOK_NEWLINE,
    TOK_ERROR,

    /* Degisken / Literal */
    TOK_IDENT,
    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,
    TOK_CHAR,

    /* Anahtar kelimeler */
    TOK_FN,
    TOK_LET,
    TOK_MUT,
    TOK_CONST,
    TOK_STATIC,
    TOK_STRUCT,
    TOK_UNION,
    TOK_ENUM,
    TOK_TYPE,
    TOK_IF,
    TOK_ELIF,
    TOK_ELSE,
    TOK_FOR,
    TOK_IN,
    TOK_WHILE,
    TOK_BREAK,
    TOK_CONTINUE,
    TOK_MATCH,
    TOK_RETURN,
    TOK_DEFER,
    TOK_ASM,
    TOK_EXTERN,
    TOK_IMPORT,
    TOK_PUB,
    TOK_AND,
    TOK_OR,
    TOK_NOT,
    TOK_TRUE,
    TOK_FALSE,
    TOK_NULL,
    TOK_AS,
    TOK_SIZEOF,
    TOK_ALIGNOF,
    TOK_VOLATILE,

    /* Dekorator */
    TOK_AT,

    /* Operatorler ve noktalama */
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_AMP,
    TOK_PIPE,
    TOK_CARET,
    TOK_TILDE,
    TOK_SHL,
    TOK_SHR,
    TOK_EQ,
    TOK_EQEQ,
    TOK_NEQ,
    TOK_LT,
    TOK_LE,
    TOK_GT,
    TOK_GE,
    TOK_PLUS_EQ,
    TOK_MINUS_EQ,
    TOK_STAR_EQ,
    TOK_SLASH_EQ,
    TOK_AMP_EQ,
    TOK_PIPE_EQ,
    TOK_CARET_EQ,
    TOK_ARROW,
    TOK_FAT_ARROW,
    TOK_DOT,
    TOK_DOTDOT,
    TOK_DOTDOT_EQ,
    TOK_COMMA,
    TOK_COLON,
    TOK_COLONCOLON,
    TOK_SEMI,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET
} TokenKind;

typedef struct {
    TokenKind   kind;
    const char *start;
    size_t      length;
    int         line;
    int         col;
    uint64_t    int_val;
    double      float_val;
} Token;

typedef struct {
    const char *src;
    size_t      len;
    size_t      pos;
    int         line;
    int         col;
    bool        prev_was_newline;
} Lexer;

void lexer_init(Lexer *lex, const char *src, size_t len);
Token lexer_next(Lexer *lex);
Token *lexer_tokenize_all(const char *src, size_t len, size_t *out_count);
const char *token_kind_name(TokenKind kind);

#endif /* ROCA_LEXER_H */
