#ifndef ROCA_SAFETY_H
#define ROCA_SAFETY_H

#include "ast.h"
#include "sema.h"
#include <stdbool.h>

typedef struct {
    int  error_count;
    int  warning_count;
    bool had_error;
} SafetyReport;

/* Derleme zamani bellek ve tip guvenligi analizi (sifir runtime maliyeti).
 * Hata yoksa true, guvenlik hatasi tespit edilirse false doner. */
bool safety_analyze(const Program *prog, SemaContext *sema, SafetyReport *out_report);

#endif /* ROCA_SAFETY_H */
