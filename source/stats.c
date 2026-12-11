/* stats.c - see stats.h. */
#include "quantviz/stats.h"

#include <stdlib.h>
#include <string.h>

#include "quantviz/qformat.h"

int qv_is_table(const char *name) {
  return strstr(name, "token_embd") || strstr(name, "engram") || strstr(name, "Engram");
}

const char *qv_role_of(const char *name) {
  const char *p = strstr(name, "blk.");
  if (!p) return name;
  p += 4;
  while (*p >= '0' && *p <= '9') p++;
  return *p == '.' ? p + 1 : p;
}

static void row_add(qv_row *r, int type, double params, double bytes) {
  r->params += params;
  r->bytes += bytes;
  r->n_tensors++;
  for (int i = 0; i < r->n_share; i++)
    if (r->share[i].type == type) {
      r->share[i].params += params;
      r->share[i].bytes += bytes;
      r->share[i].n_tensors++;
      return;
    }
  if (r->n_share < QV_MAX_SHARE) r->share[r->n_share++] = (qv_share){type, params, bytes, 1};
}

static double share_bpw(const qv_share *s) { return s->params ? s->bytes * 8 / s->params : 0; }

static void row_finish(qv_row *r) {
  /* sort shares by bpw so the stacked bar and the median read left to right */
  for (int i = 1; i < r->n_share; i++)
    for (int j = i; j > 0 && share_bpw(&r->share[j]) < share_bpw(&r->share[j - 1]); j--) {
      qv_share t = r->share[j];
      r->share[j] = r->share[j - 1];
      r->share[j - 1] = t;
    }
  r->mean_bpw = r->params ? r->bytes * 8 / r->params : 0;
  double acc = 0, best = -1;
  r->median_bpw = r->mode_bpw = 0;
  for (int i = 0; i < r->n_share; i++) {
    double b = share_bpw(&r->share[i]);
    if (acc < r->params / 2 && acc + r->share[i].params >= r->params / 2) r->median_bpw = b;
    acc += r->share[i].params;
    if (r->share[i].params > best) {
      best = r->share[i].params;
      r->mode_bpw = b;
    }
  }
}

void qv_stats_compute(const qv_model *m, const char *filter, int include_tables, qv_stats *s) {
  memset(s, 0, sizeof *s);
  s->n_layers = m->n_layers;
  s->layers = calloc(s->n_layers ? s->n_layers : 1, sizeof *s->layers);
  for (int i = 0; i < s->n_layers; i++) s->layers[i].layer = i;
  s->other.layer = -1;
  s->total.layer = -2;
  s->roles = calloc(m->n_tensors + 1, sizeof *s->roles);
  int *role_of = calloc(m->n_tensors + 1, sizeof *role_of);
  for (int i = 0; i < m->n_tensors; i++) {
    const qv_tensor *t = &m->tensors[i];
    role_of[i] = -1;
    if (filter && *filter && !strstr(t->name, filter)) continue;
    if (!include_tables && qv_is_table(t->name)) continue;
    const qv_type_info *ti = qv_type(t->type);
    if (!ti) {
      s->missing_types++;
      continue;
    }
    double p = (double)t->n_elem, b = (double)t->n_bytes;
    row_add(t->layer >= 0 ? &s->layers[t->layer] : &s->other, t->type, p, b);
    row_add(&s->total, t->type, p, b);
    if (t->layer >= 0) {
      const char *r = qv_role_of(t->name);
      int k = 0;
      while (k < s->n_roles && strcmp(s->roles[k], r)) k++;
      if (k == s->n_roles) s->roles[s->n_roles++] = strdup(r);
      role_of[i] = k;
    }
  }
  size_t cells = (size_t)s->n_layers * (size_t)s->n_roles;
  if (cells > INT32_MAX || !(s->cell = malloc(sizeof(int) * (cells ? cells : 1)))) {
    /* absurd names: keep the totals, drop the layer x role matrix */
    for (int i = 0; i < s->n_roles; i++) free(s->roles[i]);
    s->n_roles = 0;
    cells = 0;
    s->cell = malloc(sizeof(int));
  }
  for (size_t i = 0; i < cells; i++) s->cell[i] = -1;
  for (int i = 0; i < m->n_tensors; i++)
    if (cells && role_of[i] >= 0) s->cell[m->tensors[i].layer * s->n_roles + role_of[i]] = i;
  free(role_of);
  for (int i = 0; i < s->n_layers; i++) row_finish(&s->layers[i]);
  row_finish(&s->other);
  row_finish(&s->total);
}

void qv_stats_free(qv_stats *s) {
  for (int i = 0; i < s->n_roles; i++) free(s->roles[i]);
  free(s->roles);
  free(s->layers);
  free(s->cell);
  memset(s, 0, sizeof *s);
}
