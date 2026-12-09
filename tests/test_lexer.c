#include "lexer.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void assert_tok_str(const Token *t, TokenKind kind, const char *expected) {
    assert(t->kind == kind);
    size_t elen = strlen(expected);
    assert(t->length == elen);
    assert(memcmp(t->start, expected, elen) == 0);
}

static void test_roca_program(void) {
    const char *src =
        "// Baslangic yorumu\n"
        "\n"
        "\n"
        "/* Cok satirli\n"
        "   yorum blogu */\n"
        "@packed\n"
        "struct Kayit {\n"
        "    id: u32,\n"
        "    deger: i64\n"
        "}\n"
        "\n"
        "\n"
        "fn topla(mut a: i64, b: i64) -> i64 {\n"
        "    let hex_v = 0xDEAD_BEEF\n"
        "    let bin_v = 0b1010_0101\n"
        "    let dec_v = 1_000_000\n"
        "    let oran = 3.14\n"
        "    let mesaj = \"merhaba\\n\\\"roca\\\"\"\n"
        "    let ch1 = 'a'\n"
        "    let ch2 = '\\n'\n"
        "    let ch3 = '\\0'\n"
        "    for i in 0..10 {\n"
        "        a += i\n"
        "    }\n"
        "    asm volatile (\"nop\")\n"
        "    return a + b\n"
        "}\n";

    size_t count = 0;
    Token *toks = lexer_tokenize_all(src, strlen(src), &count);
    assert(toks != NULL);

    size_t i = 0;

    /* @packed */
    assert(toks[i++].kind == TOK_AT);
    assert_tok_str(&toks[i++], TOK_IDENT, "packed");
    assert(toks[i++].kind == TOK_NEWLINE);

    /* struct Kayit { */
    assert(toks[i++].kind == TOK_STRUCT);
    assert_tok_str(&toks[i++], TOK_IDENT, "Kayit");
    assert(toks[i++].kind == TOK_LBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* id: u32, */
    assert_tok_str(&toks[i++], TOK_IDENT, "id");
    assert(toks[i++].kind == TOK_COLON);
    assert_tok_str(&toks[i++], TOK_IDENT, "u32");
    assert(toks[i++].kind == TOK_COMMA);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* deger: i64 */
    assert_tok_str(&toks[i++], TOK_IDENT, "deger");
    assert(toks[i++].kind == TOK_COLON);
    assert_tok_str(&toks[i++], TOK_IDENT, "i64");
    assert(toks[i++].kind == TOK_NEWLINE);

    /* } (ardisik bos satirlar tek TOK_NEWLINE olmali) */
    assert(toks[i++].kind == TOK_RBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* fn topla(mut a: i64, b: i64) -> i64 { */
    assert(toks[i++].kind == TOK_FN);
    assert_tok_str(&toks[i++], TOK_IDENT, "topla");
    assert(toks[i++].kind == TOK_LPAREN);
    assert(toks[i++].kind == TOK_MUT);
    assert_tok_str(&toks[i++], TOK_IDENT, "a");
    assert(toks[i++].kind == TOK_COLON);
    assert_tok_str(&toks[i++], TOK_IDENT, "i64");
    assert(toks[i++].kind == TOK_COMMA);
    assert_tok_str(&toks[i++], TOK_IDENT, "b");
    assert(toks[i++].kind == TOK_COLON);
    assert_tok_str(&toks[i++], TOK_IDENT, "i64");
    assert(toks[i++].kind == TOK_RPAREN);
    assert(toks[i++].kind == TOK_ARROW);
    assert_tok_str(&toks[i++], TOK_IDENT, "i64");
    assert(toks[i++].kind == TOK_LBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let hex_v = 0xDEAD_BEEF */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "hex_v");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_INT);
    assert(toks[i].int_val == 0xDEADBEEFULL);
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let bin_v = 0b1010_0101 */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "bin_v");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_INT);
    assert(toks[i].int_val == 0xA5ULL);
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let dec_v = 1_000_000 */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "dec_v");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_INT);
    assert(toks[i].int_val == 1000000ULL);
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let oran = 3.14 */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "oran");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_FLOAT);
    assert(fabs(toks[i].float_val - 3.14) < 1e-9);
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let mesaj = "merhaba\n\"roca\"" */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "mesaj");
    assert(toks[i++].kind == TOK_EQ);
    assert_tok_str(&toks[i++], TOK_STRING, "\"merhaba\\n\\\"roca\\\"\"");
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let ch1 = 'a' */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "ch1");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_CHAR);
    assert(toks[i].int_val == 'a');
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let ch2 = '\n' */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "ch2");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_CHAR);
    assert(toks[i].int_val == '\n');
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* let ch3 = '\0' */
    assert(toks[i++].kind == TOK_LET);
    assert_tok_str(&toks[i++], TOK_IDENT, "ch3");
    assert(toks[i++].kind == TOK_EQ);
    assert(toks[i].kind == TOK_CHAR);
    assert(toks[i].int_val == '\0');
    i++;
    assert(toks[i++].kind == TOK_NEWLINE);

    /* for i in 0..10 { */
    assert(toks[i++].kind == TOK_FOR);
    assert_tok_str(&toks[i++], TOK_IDENT, "i");
    assert(toks[i++].kind == TOK_IN);
    assert(toks[i].kind == TOK_INT && toks[i].int_val == 0);
    i++;
    assert(toks[i++].kind == TOK_DOTDOT);
    assert(toks[i].kind == TOK_INT && toks[i].int_val == 10);
    i++;
    assert(toks[i++].kind == TOK_LBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* a += i */
    assert_tok_str(&toks[i++], TOK_IDENT, "a");
    assert(toks[i++].kind == TOK_PLUS_EQ);
    assert_tok_str(&toks[i++], TOK_IDENT, "i");
    assert(toks[i++].kind == TOK_NEWLINE);

    /* } */
    assert(toks[i++].kind == TOK_RBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* asm volatile ("nop") */
    assert(toks[i++].kind == TOK_ASM);
    assert(toks[i++].kind == TOK_VOLATILE);
    assert(toks[i++].kind == TOK_LPAREN);
    assert_tok_str(&toks[i++], TOK_STRING, "\"nop\"");
    assert(toks[i++].kind == TOK_RPAREN);
    assert(toks[i++].kind == TOK_NEWLINE);

    /* return a + b */
    assert(toks[i++].kind == TOK_RETURN);
    assert_tok_str(&toks[i++], TOK_IDENT, "a");
    assert(toks[i++].kind == TOK_PLUS);
    assert_tok_str(&toks[i++], TOK_IDENT, "b");
    assert(toks[i++].kind == TOK_NEWLINE);

    /* } */
    assert(toks[i++].kind == TOK_RBRACE);
    assert(toks[i++].kind == TOK_NEWLINE);
    assert(toks[i++].kind == TOK_EOF);
    assert(i == count);

    free(toks);
}

static void test_all_operators_and_keywords(void) {
    const char *src =
        "const enum type if elif else while break continue match defer extern import pub "
        "and or not true false null as sizeof alignof "
        "+ - * / % & | ^ ~ << >> = == != < <= > >= += -= *= /= &= |= ^= -> => . .. ..= , : :: ; ( ) { } [ ]";

    TokenKind expected[] = {
        TOK_CONST, TOK_ENUM, TOK_TYPE, TOK_IF, TOK_ELIF, TOK_ELSE, TOK_WHILE, TOK_BREAK, TOK_CONTINUE,
        TOK_MATCH, TOK_DEFER, TOK_EXTERN, TOK_IMPORT, TOK_PUB,
        TOK_AND, TOK_OR, TOK_NOT, TOK_TRUE, TOK_FALSE, TOK_NULL, TOK_AS, TOK_SIZEOF, TOK_ALIGNOF,
        TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_PERCENT, TOK_AMP, TOK_PIPE, TOK_CARET, TOK_TILDE,
        TOK_SHL, TOK_SHR, TOK_EQ, TOK_EQEQ, TOK_NEQ, TOK_LT, TOK_LE, TOK_GT, TOK_GE,
        TOK_PLUS_EQ, TOK_MINUS_EQ, TOK_STAR_EQ, TOK_SLASH_EQ, TOK_AMP_EQ, TOK_PIPE_EQ, TOK_CARET_EQ,
        TOK_ARROW, TOK_FAT_ARROW, TOK_DOT, TOK_DOTDOT, TOK_DOTDOT_EQ,
        TOK_COMMA, TOK_COLON, TOK_COLONCOLON, TOK_SEMI,
        TOK_LPAREN, TOK_RPAREN, TOK_LBRACE, TOK_RBRACE, TOK_LBRACKET, TOK_RBRACKET,
        TOK_EOF
    };

    size_t count = 0;
    Token *toks = lexer_tokenize_all(src, strlen(src), &count);
    assert(toks != NULL);

    size_t expected_count = sizeof(expected) / sizeof(expected[0]);
    assert(count == expected_count);
    for (size_t i = 0; i < count; i++) {
        assert(toks[i].kind == expected[i]);
        assert(token_kind_name(toks[i].kind) != NULL);
    }

    free(toks);
}

static void test_errors(void) {
    const char *bad_cases[] = {
        "0x",
        "0b",
        "\"unterminated",
        "''",
        "/* unterminated comment"
    };

    for (size_t i = 0; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        size_t count = 0;
        Token *toks = lexer_tokenize_all(bad_cases[i], strlen(bad_cases[i]), &count);
        assert(toks != NULL);
        assert(count >= 2);
        assert(toks[0].kind == TOK_ERROR);
        free(toks);
    }
}

int main(void) {
    test_roca_program();
    test_all_operators_and_keywords();
    test_errors();
    printf("Tum lexer testleri basariyla gecti!\n");
    return 0;
}
