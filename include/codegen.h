#ifndef ROCA_CODEGEN_H
#define ROCA_CODEGEN_H

#include "ir.h"
#include "roca.h"
#include <stdbool.h>

bool codegen_x64(const IRModule *mod, const CompilerOptions *opts, const char *asm_path);

#endif /* ROCA_CODEGEN_H */
