/* report.h - the same facts as text, for terminals and scripts. */
#ifndef QV_REPORT_H
#define QV_REPORT_H
#include <stdio.h>

#include "quantviz/gguf.h"

#ifdef __cplusplus
extern "C" {
#endif

int qv_find_tensor(const qv_model *m, const char *name); /* exact, then substring; -1 if absent */
/* Composition per layer, then one block of `tensor` (NULL: the first on a codebook). */
void qv_report(FILE *out, const qv_model *m, const char *filter, const char *tensor, long block,
               int group);
/* Check the decoders and bit layouts against fixed vectors. Returns the number of failures. */
int qv_selftest(FILE *out);

#ifdef __cplusplus
}
#endif

#endif
