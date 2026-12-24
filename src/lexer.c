#include "lexer.h"
#include <stdlib.h>
#include <string.h>

static bool is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_hex_digit(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool is_bin_digit(char c) {
    return c == '0' || c == '1';
}

static bool is_alnum(char c) {
    return is_alpha(c) || is_digit(c);
}

static char peek_at(const Lexer *lex, size_t offset) {
    if (lex->pos + offset >= lex->len) return '\0';
    return lex->src[lex->pos + offset];
}

static char advance(Lexer *lex) {
    char c = lex->src[lex->pos++];
    if (c == '\n') {
        lex->line++;
        lex->col = 1;
    } else {
        lex->col++;
    }
    return c;
}

static Token make_token(TokenKind kind, const char *start, size_t length, int line, int col) {
    Token tok;
    tok.kind = kind;
    tok.start = start;
    tok.length = length;
    tok.line = line;
    tok.col = col;
    tok.int_val = 0;
    tok.float_val = 0.0;
    return tok;
}

void lexer_init(Lexer *lex, const char *src, size_t len) {
    lex->src = src;
    lex->len = len;
    lex->pos = 0;
    lex->line = 1;
    lex->col = 1;
    lex->prev_was_newline = true;
}

typedef struct {
    const char *word;
    size_t      len;
    TokenKind   kind;
} KeywordEntry;

static const KeywordEntry KEYWORDS[] = {
    { "fn",       2, TOK_FN },
    { "let",      3, TOK_LET },
    { "mut",      3, TOK_MUT },
    { "const",    5, TOK_CONST },
    { "static",   6, TOK_STATIC },
    { "struct",   6, TOK_STRUCT },
    { "union",    5, TOK_UNION },
    { "enum",     4, TOK_ENUM },
    { "type",     4, TOK_TYPE },
    { "if",       2, TOK_IF },
    { "elif",     4, TOK_ELIF },
    { "else",     4, TOK_ELSE },
    { "for",      3, TOK_FOR },
    { "in",       2, TOK_IN },
    { "while",    5, TOK_WHILE },
    { "break",    5, TOK_BREAK },
    { "continue", 8, TOK_CONTINUE },
    { "match",    5, TOK_MATCH },
    { "return",   6, TOK_RETURN },
    { "defer",    5, TOK_DEFER },
    { "asm",      3, TOK_ASM },
    { "extern",   6, TOK_EXTERN },
    { "import",   6, TOK_IMPORT },
    { "pub",      3, TOK_PUB },
    { "and",      3, TOK_AND },
    { "or",       2, TOK_OR },
    { "not",      3, TOK_NOT },
    { "true",     4, TOK_TRUE },
    { "false",    5, TOK_FALSE },
    { "null",     4, TOK_NULL },
    { "as",       2, TOK_AS },
    { "sizeof",   6, TOK_SIZEOF },
    { "alignof",  7, TOK_ALIGNOF },
    { "volatile", 8, TOK_VOLATILE }
};

static TokenKind lookup_keyword(const char *start, size_t len) {
    size_t count = sizeof(KEYWORDS) / sizeof(KEYWORDS[0]);
    for (size_t i = 0; i < count; i++) {
        if (KEYWORDS[i].len == len && memcmp(start, KEYWORDS[i].word, len) == 0) {
            return KEYWORDS[i].kind;
        }
    }
    return TOK_IDENT;
}

static Token lex_ident_or_keyword(Lexer *lex) {
    const char *start = lex->src + lex->pos;
    int line = lex->line;
    int col = lex->col;

    while (lex->pos < lex->len && is_alnum(peek_at(lex, 0))) {
        advance(lex);
    }

    size_t length = (size_t)((lex->src + lex->pos) - start);
    TokenKind kind = lookup_keyword(start, length);
    lex->prev_was_newline = false;
    return make_token(kind, start, length, line, col);
}

static Token lex_number(Lexer *lex) {
    const char *start = lex->src + lex->pos;
    int line = lex->line;
    int col = lex->col;

    if (peek_at(lex, 0) == '0' && (peek_at(lex, 1) == 'x' || peek_at(lex, 1) == 'X')) {
        advance(lex); /* '0' */
        advance(lex); /* 'x' */
        uint64_t val = 0;
        bool has_digits = false;
        while (lex->pos < lex->len) {
            char c = peek_at(lex, 0);
            if (c == '_') {
                advance(lex);
                continue;
            }
            if (!is_hex_digit(c)) break;
            has_digits = true;
            uint64_t d;
            if (c >= '0' && c <= '9') d = (uint64_t)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (uint64_t)(c - 'a' + 10);
            else d = (uint64_t)(c - 'A' + 10);
            val = (val << 4) | d;
            advance(lex);
        }
        size_t length = (size_t)((lex->src + lex->pos) - start);
        lex->prev_was_newline = false;
        if (!has_digits) {
            return make_token(TOK_ERROR, start, length, line, col);
        }
        Token tok = make_token(TOK_INT, start, length, line, col);
        tok.int_val = val;
        return tok;
    }

    if (peek_at(lex, 0) == '0' && (peek_at(lex, 1) == 'b' || peek_at(lex, 1) == 'B')) {
        advance(lex); /* '0' */
        advance(lex); /* 'b' */
        uint64_t val = 0;
        bool has_digits = false;
        while (lex->pos < lex->len) {
            char c = peek_at(lex, 0);
            if (c == '_') {
                advance(lex);
                continue;
            }
            if (!is_bin_digit(c)) break;
            has_digits = true;
            val = (val << 1) | (uint64_t)(c - '0');
            advance(lex);
        }
        size_t length = (size_t)((lex->src + lex->pos) - start);
        lex->prev_was_newline = false;
        if (!has_digits) {
            return make_token(TOK_ERROR, start, length, line, col);
        }
        Token tok = make_token(TOK_INT, start, length, line, col);
        tok.int_val = val;
        return tok;
    }

    /* Ondalik tam sayi veya float */
    bool is_float = false;
    uint64_t int_val = 0;

    while (lex->pos < lex->len) {
        char c = peek_at(lex, 0);
        if (c == '_') {
            advance(lex);
            continue;
        }
        if (!is_digit(c)) break;
        int_val = int_val * 10 + (uint64_t)(c - '0');
        advance(lex);
    }

    /* '0..10' gibi aralik operatorunu bolmemek icin '.' sonrasi rakam kontrolu */
    if (peek_at(lex, 0) == '.' && is_digit(peek_at(lex, 1))) {
        is_float = true;
        advance(lex); /* '.' */
        while (lex->pos < lex->len) {
            char c = peek_at(lex, 0);
            if (c == '_') {
                advance(lex);
                continue;
            }
            if (!is_digit(c)) break;
            advance(lex);
        }
    }

    if (peek_at(lex, 0) == 'e' || peek_at(lex, 0) == 'E') {
        char next1 = peek_at(lex, 1);
        char next2 = peek_at(lex, 2);
        if (is_digit(next1) || ((next1 == '+' || next1 == '-') && is_digit(next2))) {
            is_float = true;
            advance(lex); /* 'e' */
            if (peek_at(lex, 0) == '+' || peek_at(lex, 0) == '-') {
                advance(lex);
            }
            while (lex->pos < lex->len) {
                char c = peek_at(lex, 0);
                if (c == '_') {
                    advance(lex);
                    continue;
                }
                if (!is_digit(c)) break;
                advance(lex);
            }
        }
    }

    size_t length = (size_t)((lex->src + lex->pos) - start);
    lex->prev_was_newline = false;

    if (!is_float) {
        Token tok = make_token(TOK_INT, start, length, line, col);
        tok.int_val = int_val;
        return tok;
    }

    /* '_' karakterlerini temizleyerek strtod ile float cevir */
    char buf[128];
    size_t bi = 0;
    for (size_t i = 0; i < length && bi + 1 < sizeof(buf); i++) {
        if (start[i] != '_') {
            buf[bi++] = start[i];
        }
    }
    buf[bi] = '\0';

    Token tok = make_token(TOK_FLOAT, start, length, line, col);
    tok.float_val = strtod(buf, NULL);
    return tok;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_escape(Lexer *lex, uint64_t *out_ch) {
    if (lex->pos >= lex->len) return false;
    char esc = advance(lex);
    switch (esc) {
        case 'n':  *out_ch = '\n'; return true;
        case 'r':  *out_ch = '\r'; return true;
        case 't':  *out_ch = '\t'; return true;
        case '\\': *out_ch = '\\'; return true;
        case '"':  *out_ch = '"';  return true;
        case '\'': *out_ch = '\''; return true;
        case '0':  *out_ch = '\0'; return true;
        case 'x': {
            int h1 = hex_val(peek_at(lex, 0));
            int h2 = hex_val(peek_at(lex, 1));
            if (h1 < 0 || h2 < 0) return false;
            advance(lex);
            advance(lex);
            *out_ch = (uint64_t)((h1 << 4) | h2);
            return true;
        }
        default:
            return false;
    }
}

static Token lex_string(Lexer *lex) {
    const char *start = lex->src + lex->pos;
    int line = lex->line;
    int col = lex->col;

    advance(lex); /* acilis '"' */
    bool ok = true;

    while (lex->pos < lex->len) {
        char c = peek_at(lex, 0);
        if (c == '"') {
            advance(lex);
            size_t length = (size_t)((lex->src + lex->pos) - start);
            lex->prev_was_newline = false;
            return make_token(ok ? TOK_STRING : TOK_ERROR, start, length, line, col);
        }
        if (c == '\n') {
            break;
        }
        if (c == '\\') {
            advance(lex);
            uint64_t dummy = 0;
            if (!parse_escape(lex, &dummy)) {
                ok = false;
            }
        } else {
            advance(lex);
        }
    }

    size_t length = (size_t)((lex->src + lex->pos) - start);
    lex->prev_was_newline = false;
    return make_token(TOK_ERROR, start, length, line, col);
}

static Token lex_char(Lexer *lex) {
    const char *start = lex->src + lex->pos;
    int line = lex->line;
    int col = lex->col;

    advance(lex); /* acilis '\'' */
    if (lex->pos >= lex->len || peek_at(lex, 0) == '\'' || peek_at(lex, 0) == '\n') {
        if (peek_at(lex, 0) == '\'') advance(lex);
        size_t length = (size_t)((lex->src + lex->pos) - start);
        lex->prev_was_newline = false;
        return make_token(TOK_ERROR, start, length, line, col);
    }

    uint64_t ch_val = 0;
    bool ok = true;
    if (peek_at(lex, 0) == '\\') {
        advance(lex);
        if (!parse_escape(lex, &ch_val)) {
            ok = false;
        }
    } else {
        ch_val = (unsigned char)advance(lex);
    }

    if (peek_at(lex, 0) != '\'') {
        while (lex->pos < lex->len && peek_at(lex, 0) != '\'' && peek_at(lex, 0) != '\n') {
            advance(lex);
        }
        if (peek_at(lex, 0) == '\'') advance(lex);
        size_t length = (size_t)((lex->src + lex->pos) - start);
        lex->prev_was_newline = false;
        return make_token(TOK_ERROR, start, length, line, col);
    }

    advance(lex); /* kapanis '\'' */
    size_t length = (size_t)((lex->src + lex->pos) - start);
    lex->prev_was_newline = false;
    if (!ok) {
        return make_token(TOK_ERROR, start, length, line, col);
    }
    Token tok = make_token(TOK_CHAR, start, length, line, col);
    tok.int_val = ch_val;
    return tok;
}

Token lexer_next(Lexer *lex) {
    for (;;) {
        /* Bosluk ve yorumlari atla (satir sonu haric) */
        while (lex->pos < lex->len) {
            char c = peek_at(lex, 0);
            if (c == ' ' || c == '\t' || c == '\r') {
                advance(lex);
                continue;
            }
            if (c == '/' && peek_at(lex, 1) == '/') {
                advance(lex);
                advance(lex);
                while (lex->pos < lex->len && peek_at(lex, 0) != '\n') {
                    advance(lex);
                }
                continue;
            }
            if (c == '/' && peek_at(lex, 1) == '*') {
                const char *cstart = lex->src + lex->pos;
                int cline = lex->line;
                int ccol = lex->col;
                advance(lex);
                advance(lex);
                bool closed = false;
                while (lex->pos < lex->len) {
                    if (peek_at(lex, 0) == '*' && peek_at(lex, 1) == '/') {
                        advance(lex);
                        advance(lex);
                        closed = true;
                        break;
                    }
                    advance(lex);
                }
                if (!closed) {
                    size_t clen = (size_t)((lex->src + lex->pos) - cstart);
                    lex->prev_was_newline = false;
                    return make_token(TOK_ERROR, cstart, clen, cline, ccol);
                }
                continue;
            }
            break;
        }

        if (lex->pos >= lex->len) {
            return make_token(TOK_EOF, lex->src + lex->pos, 0, lex->line, lex->col);
        }

        if (peek_at(lex, 0) == '\n') {
            const char *nl_start = lex->src + lex->pos;
            int nl_line = lex->line;
            int nl_col = lex->col;
            advance(lex);
            if (!lex->prev_was_newline) {
                lex->prev_was_newline = true;
                return make_token(TOK_NEWLINE, nl_start, 1, nl_line, nl_col);
            }
            continue;
        }

        break;
    }

    char c = peek_at(lex, 0);

    if (is_alpha(c)) {
        return lex_ident_or_keyword(lex);
    }
    if (is_digit(c)) {
        return lex_number(lex);
    }
    if (c == '"') {
        return lex_string(lex);
    }
    if (c == '\'') {
        return lex_char(lex);
    }

    const char *start = lex->src + lex->pos;
    int line = lex->line;
    int col = lex->col;
    advance(lex);
    lex->prev_was_newline = false;

    switch (c) {
        case '@': return make_token(TOK_AT, start, 1, line, col);
        case '%': return make_token(TOK_PERCENT, start, 1, line, col);
        case '~': return make_token(TOK_TILDE, start, 1, line, col);
        case ',': return make_token(TOK_COMMA, start, 1, line, col);
        case ';': return make_token(TOK_SEMI, start, 1, line, col);
        case '(': return make_token(TOK_LPAREN, start, 1, line, col);
        case ')': return make_token(TOK_RPAREN, start, 1, line, col);
        case '{': return make_token(TOK_LBRACE, start, 1, line, col);
        case '}': return make_token(TOK_RBRACE, start, 1, line, col);
        case '[': return make_token(TOK_LBRACKET, start, 1, line, col);
        case ']': return make_token(TOK_RBRACKET, start, 1, line, col);

        case '+':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_PLUS_EQ, start, 2, line, col);
            }
            return make_token(TOK_PLUS, start, 1, line, col);

        case '-':
            if (peek_at(lex, 0) == '>') {
                advance(lex);
                return make_token(TOK_ARROW, start, 2, line, col);
            }
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_MINUS_EQ, start, 2, line, col);
            }
            return make_token(TOK_MINUS, start, 1, line, col);

        case '*':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_STAR_EQ, start, 2, line, col);
            }
            return make_token(TOK_STAR, start, 1, line, col);

        case '/':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_SLASH_EQ, start, 2, line, col);
            }
            return make_token(TOK_SLASH, start, 1, line, col);

        case '&':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_AMP_EQ, start, 2, line, col);
            }
            return make_token(TOK_AMP, start, 1, line, col);

        case '|':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_PIPE_EQ, start, 2, line, col);
            }
            return make_token(TOK_PIPE, start, 1, line, col);

        case '^':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_CARET_EQ, start, 2, line, col);
            }
            return make_token(TOK_CARET, start, 1, line, col);

        case '<':
            if (peek_at(lex, 0) == '<') {
                advance(lex);
                return make_token(TOK_SHL, start, 2, line, col);
            }
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_LE, start, 2, line, col);
            }
            return make_token(TOK_LT, start, 1, line, col);

        case '>':
            if (peek_at(lex, 0) == '>') {
                advance(lex);
                return make_token(TOK_SHR, start, 2, line, col);
            }
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_GE, start, 2, line, col);
            }
            return make_token(TOK_GT, start, 1, line, col);

        case '=':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_EQEQ, start, 2, line, col);
            }
            if (peek_at(lex, 0) == '>') {
                advance(lex);
                return make_token(TOK_FAT_ARROW, start, 2, line, col);
            }
            return make_token(TOK_EQ, start, 1, line, col);

        case '!':
            if (peek_at(lex, 0) == '=') {
                advance(lex);
                return make_token(TOK_NEQ, start, 2, line, col);
            }
            return make_token(TOK_ERROR, start, 1, line, col);

        case '.':
            if (peek_at(lex, 0) == '.') {
                advance(lex);
                if (peek_at(lex, 0) == '=') {
                    advance(lex);
                    return make_token(TOK_DOTDOT_EQ, start, 3, line, col);
                }
                return make_token(TOK_DOTDOT, start, 2, line, col);
            }
            return make_token(TOK_DOT, start, 1, line, col);

        case ':':
            if (peek_at(lex, 0) == ':') {
                advance(lex);
                return make_token(TOK_COLONCOLON, start, 2, line, col);
            }
            return make_token(TOK_COLON, start, 1, line, col);

        default:
            return make_token(TOK_ERROR, start, 1, line, col);
    }
}

Token *lexer_tokenize_all(const char *src, size_t len, size_t *out_count) {
    Lexer lex;
    lexer_init(&lex, src, len);

    size_t cap = 64;
    size_t count = 0;
    Token *tokens = (Token *)malloc(cap * sizeof(Token));
    if (!tokens) {
        if (out_count) *out_count = 0;
        return NULL;
    }

    for (;;) {
        if (count >= cap) {
            cap *= 2;
            Token *grown = (Token *)realloc(tokens, cap * sizeof(Token));
            if (!grown) {
                free(tokens);
                if (out_count) *out_count = 0;
                return NULL;
            }
            tokens = grown;
        }
        Token tok = lexer_next(&lex);
        tokens[count++] = tok;
        if (tok.kind == TOK_EOF) {
            break;
        }
    }

    if (out_count) *out_count = count;
    return tokens;
}

const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TOK_EOF:       return "EOF";
        case TOK_NEWLINE:   return "NEWLINE";
        case TOK_ERROR:     return "ERROR";
        case TOK_IDENT:     return "IDENT";
        case TOK_INT:       return "INT";
        case TOK_FLOAT:     return "FLOAT";
        case TOK_STRING:    return "STRING";
        case TOK_CHAR:      return "CHAR";
        case TOK_FN:        return "FN";
        case TOK_LET:       return "LET";
        case TOK_MUT:       return "MUT";
        case TOK_CONST:     return "CONST";
        case TOK_STATIC:    return "STATIC";
        case TOK_STRUCT:    return "STRUCT";
        case TOK_UNION:     return "UNION";
        case TOK_ENUM:      return "ENUM";
        case TOK_TYPE:      return "TYPE";
        case TOK_IF:        return "IF";
        case TOK_ELIF:      return "ELIF";
        case TOK_ELSE:      return "ELSE";
        case TOK_FOR:       return "FOR";
        case TOK_IN:        return "IN";
        case TOK_WHILE:     return "WHILE";
        case TOK_BREAK:     return "BREAK";
        case TOK_CONTINUE:  return "CONTINUE";
        case TOK_MATCH:     return "MATCH";
        case TOK_RETURN:    return "RETURN";
        case TOK_DEFER:     return "DEFER";
        case TOK_ASM:       return "ASM";
        case TOK_EXTERN:    return "EXTERN";
        case TOK_IMPORT:    return "IMPORT";
        case TOK_PUB:       return "PUB";
        case TOK_AND:       return "AND";
        case TOK_OR:        return "OR";
        case TOK_NOT:       return "NOT";
        case TOK_TRUE:      return "TRUE";
        case TOK_FALSE:     return "FALSE";
        case TOK_NULL:      return "NULL";
        case TOK_AS:        return "AS";
        case TOK_SIZEOF:    return "SIZEOF";
        case TOK_ALIGNOF:   return "ALIGNOF";
        case TOK_VOLATILE:  return "VOLATILE";
        case TOK_AT:        return "AT";
        case TOK_PLUS:      return "PLUS";
        case TOK_MINUS:     return "MINUS";
        case TOK_STAR:      return "STAR";
        case TOK_SLASH:     return "SLASH";
        case TOK_PERCENT:   return "PERCENT";
        case TOK_AMP:       return "AMP";
        case TOK_PIPE:      return "PIPE";
        case TOK_CARET:     return "CARET";
        case TOK_TILDE:     return "TILDE";
        case TOK_SHL:       return "SHL";
        case TOK_SHR:       return "SHR";
        case TOK_EQ:        return "EQ";
        case TOK_EQEQ:      return "EQEQ";
        case TOK_NEQ:       return "NEQ";
        case TOK_LT:        return "LT";
        case TOK_LE:        return "LE";
        case TOK_GT:        return "GT";
        case TOK_GE:        return "GE";
        case TOK_PLUS_EQ:   return "PLUS_EQ";
        case TOK_MINUS_EQ:  return "MINUS_EQ";
        case TOK_STAR_EQ:   return "STAR_EQ";
        case TOK_SLASH_EQ:  return "SLASH_EQ";
        case TOK_AMP_EQ:    return "AMP_EQ";
        case TOK_PIPE_EQ:   return "PIPE_EQ";
        case TOK_CARET_EQ:  return "CARET_EQ";
        case TOK_ARROW:     return "ARROW";
        case TOK_FAT_ARROW: return "FAT_ARROW";
        case TOK_DOT:       return "DOT";
        case TOK_DOTDOT:    return "DOTDOT";
        case TOK_DOTDOT_EQ: return "DOTDOT_EQ";
        case TOK_COMMA:     return "COMMA";
        case TOK_COLON:     return "COLON";
        case TOK_COLONCOLON:return "COLONCOLON";
        case TOK_SEMI:      return "SEMI";
        case TOK_LPAREN:    return "LPAREN";
        case TOK_RPAREN:    return "RPAREN";
        case TOK_LBRACE:    return "LBRACE";
        case TOK_RBRACE:    return "RBRACE";
        case TOK_LBRACKET:  return "LBRACKET";
        case TOK_RBRACKET:  return "RBRACKET";
    }
    return "UNKNOWN";
}
