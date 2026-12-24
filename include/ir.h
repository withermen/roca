#ifndef ROCA_IR_H
#define ROCA_IR_H

#include "ast.h"
#include "sema.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum {
    IR_I8 = 0,
    IR_I16,
    IR_I32,
    IR_I64,
    IR_U8,
    IR_U16,
    IR_U32,
    IR_U64,
    IR_F32,
    IR_F64,
    IR_BOOL,
    IR_PTR,
    IR_VOID
} IRType;

typedef enum {
    OP_NONE = 0,
    OP_TEMP,
    OP_LOCAL,
    OP_GLOBAL,
    OP_IMM_INT,
    OP_IMM_FLOAT,
    OP_IMM_STR,
    OP_LABEL
} IROpKind;

typedef struct {
    IROpKind kind;
    IRType   type;
    union {
        int      temp_id;
        int      local_id;
        char    *global_name;
        int64_t  imm_int;
        double   imm_float;
        struct {
            char  *data;
            size_t len;
        } imm_str;
        int      label_id;
    } as;
} IROperand;

typedef enum {
    IR_NOP = 0,
    IR_MOV,
    IR_ADD,
    IR_SUB,
    IR_MUL,
    IR_DIV,
    IR_MOD,
    IR_AND,
    IR_OR,
    IR_XOR,
    IR_SHL,
    IR_SHR,
    IR_NEG,
    IR_NOT,
    IR_BITNOT,
    IR_CMP_EQ,
    IR_CMP_NE,
    IR_CMP_LT,
    IR_CMP_LE,
    IR_CMP_GT,
    IR_CMP_GE,
    IR_LOAD,
    IR_STORE,
    IR_ADDR_OF,
    IR_GEP,
    IR_CAST,
    IR_LABEL,
    IR_JMP,
    IR_JZ,
    IR_JNZ,
    IR_CALL,
    IR_CALL_INDIRECT,
    IR_RET,
    IR_ASM
} IROp;

typedef struct {
    IROp       op;
    IRType     type;
    IROperand  dst;
    IROperand  src1;
    IROperand  src2;
    char      *call_name;
    IROperand *args;
    size_t     arg_count;
    char      *asm_text;
    int        line;
    bool       is_volatile;
    bool       dead;
} IRInstr;

typedef struct {
    char   *name;
    size_t  size;
    size_t  align;
    bool    is_const;
    char   *section;
    int64_t init_int;
    bool    has_init;
    IRType  type;
} IRGlobal;

typedef struct {
    char    *name;
    IRType   return_type;
    size_t   param_count;
    size_t   local_count;
    size_t   local_cap;
    size_t  *local_sizes;
    size_t  *local_offsets;
    IRType  *local_types;
    IRInstr *instrs;
    size_t   instr_count;
    size_t   instr_cap;
    int      next_temp_id;
    int      next_label_id;
    bool     is_extern;
    bool     is_inline;
    bool     is_export;
} IRFunc;

typedef struct {
    IRFunc   *funcs;
    size_t    func_count;
    size_t    func_cap;
    IRGlobal *globals;
    size_t    global_count;
    size_t    global_cap;
} IRModule;

IRModule *ir_build(Program *prog, SemaContext *sema);
void      ir_dump(const IRModule *mod, FILE *out);
void      ir_free(IRModule *mod);

#endif /* ROCA_IR_H */
