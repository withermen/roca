#ifndef ROCA_PARSER_H
#define ROCA_PARSER_H

#include "lexer.h"
#include "ast.h"
#include <stdbool.h>

typedef struct {
    Lexer *lex;
    Token  cur;
    Token  peek;
    bool   has_peek;
    bool   had_error;
    bool   panic_mode;
    bool   allow_struct_lit;
} Parser;

void    parser_init(Parser *p, Lexer *lex);
Program parser_parse_program(Parser *p);

#endif /* ROCA_PARSER_H */
