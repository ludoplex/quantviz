/* stats.h - parameter-weighted quant composition per layer, per role and per model. */
#ifndef QV_STATS_H
#define QV_STATS_H
#include "quantviz/gguf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QV_MAX_SHARE 16

typedef struct {
  int type;
  double params, bytes;
  int n_tensors;
} qv_share;

typedef struct {
  int layer; /* -1 = tensors outside blk.N */
  qv_share share[QV_MAX_SHARE];
  int n_share; /* sorted by bits per weight */
  double params, bytes;
  double mean_bpw;   /* bytes*8/params: the number a model card quotes */
  double median_bpw; /* bpw of the parameter at the 50th percentile */
  double mode_bpw;   /* bpw holding the most parameters */
  int n_tensors;
} qv_row;

typedef struct {
  qv_row *layers;
  int n_layers; /* index = layer number */
  qv_row other; /* outside blk.N */
  qv_row total;
  char **roles;
  int n_roles;       /* name with "blk.N." removed, e.g. ffn_down_exps.weight */
  int *cell;         /* n_layers x n_roles: tensor index or -1 */
  int missing_types; /* tensors whose type size is unknown */
} qv_stats;

/* filter: substring that names must contain ("" = all). include_tables: count
 * lookup tables (token_embd*, *engram*); they are excluded otherwise. */
void qv_stats_compute(const qv_model *m, const char *filter, int include_tables, qv_stats *s);
void qv_stats_free(qv_stats *s);
int qv_is_table(const char *name);
const char *qv_role_of(const char *name); /* pointer into name */

#ifdef __cplusplus
}
#endif

#endif
