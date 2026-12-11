/* report.c - see report.h. */
#include "quantviz/report.h"

#include <stdlib.h>
#include <string.h>

#include "quantviz/qformat.h"
#include "quantviz/stats.h"

int qv_find_tensor(const qv_model *m, const char *name) {
  for (int i = 0; i < m->n_tensors; i++)
    if (!strcmp(m->tensors[i].name, name)) return i;
  for (int i = 0; i < m->n_tensors; i++)
    if (strstr(m->tensors[i].name, name)) return i;
  return -1;
}

static void print_row(FILE *out, const char *label, const qv_row *r) {
  if (!r->n_tensors) return;
  fprintf(out, "%-6s %9.3fB %9.2fGB  mean %.4f  median %.4f  mode %.4f  |", label, r->params / 1e9,
          r->bytes / 1e9, r->mean_bpw, r->median_bpw, r->mode_bpw);
  for (int i = 0; i < r->n_share; i++)
    fprintf(out, " %s %.2f%%", qv_type_name(r->share[i].type),
            100 * r->share[i].params / r->params);
  fprintf(out, "\n");
}

static void report_block(FILE *out, const qv_model *m, const qv_tensor *t, long blk, int grp) {
  const qv_type_info *ti = qv_type(t->type);
  if (!ti) return;
  uint8_t buf[512];
  if (qv_tensor_read(m, t, (uint64_t)blk * ti->bytes, buf, ti->bytes) != ti->bytes) {
    fprintf(out, "\nblock %ld of %s: data not in the file (truncated copy?)\n", blk, t->name);
    return;
  }
  qv_block b;
  if (qv_decode_block(t->type, buf, &b)) {
    fprintf(out, "\n%s: no decoder for %s\n", t->name, ti->name);
    return;
  }
  fprintf(out, "\n%s  %s  block %ld  (%d weights in %d bytes, %.4f bpw)  file offset %llu\n",
          t->name, ti->name, blk, ti->blk, ti->bytes, qv_bpw(ti),
          (unsigned long long)(t->abs_offset + (uint64_t)blk * ti->bytes));
  fprintf(out, "bytes:");
  for (int i = 0; i < ti->bytes; i++) fprintf(out, "%s%02x", i % 32 ? " " : "\n  ", buf[i]);
  fprintf(out, "\nd = %g, sub-scales:", b.d);
  for (int i = 0; i < b.n_sub; i++) fprintf(out, " %d", b.sub_q[i]);
  fprintf(out, "\n");
  for (int k = 0; k < b.n_groups; k++) {
    const qv_group *g = &b.g[k];
    fprintf(out, " g%02d", k);
    if (g->grid_index >= 0) fprintf(out, " idx %4d", g->grid_index);
    if (g->stored_signs >= 0) fprintf(out, " signs %02x neg %02x", g->stored_signs, g->neg);
    if (g->delta) fprintf(out, " delta %+.3f", g->delta);
    fprintf(out, " scale %.6g w:", g->scale);
    for (int j = 0; j < 8; j++) fprintf(out, " %+.5f", g->w[j]);
    fprintf(out, "\n");
  }
  int kind = ti->grid;
  if (kind && qv_grid(kind)->dim == 8 && grp >= 0 && grp < b.n_groups) {
    qv_cand c[5];
    int n = qv_snap8(kind, b.g[grp].w, b.g[grp].scale, c, 5);
    fprintf(out, "re-snap of g%02d at its own scale (should return idx %d at distance 0):\n", grp,
            b.g[grp].grid_index);
    for (int i = 0; i < n; i++)
      fprintf(out, "   #%d idx %4d dist2 %.4f delta %+.3f\n", i + 1, c[i].index, c[i].dist2,
              c[i].delta);
  }
}

void qv_report(FILE *out, const qv_model *m, const char *filter, const char *tensor, long block,
               int group) {
  if (!filter) filter = "";
  fprintf(out, "files: %d   tensors: %d   arch: %s   layers: %d\n", m->n_files, m->n_tensors,
          m->arch[0] ? m->arch : "?", m->n_layers);
  for (int i = 0; i < m->n_files; i++) {
    const qv_file *f = &m->files[i];
    fprintf(out, "  [%d] %s  v%u  %llu tensors  data@%llu  at %llu, %llu bytes\n", i, f->path,
            f->version, (unsigned long long)f->n_tensors, (unsigned long long)f->data_start,
            (unsigned long long)f->base, (unsigned long long)(f->size - f->base));
  }
  for (int pass = 0; pass < 2; pass++) {
    qv_stats s;
    qv_stats_compute(m, filter, pass, &s);
    fprintf(out, "\n== %s (filter '%s') ==\n",
            pass ? "including lookup tables" : "excluding lookup tables", filter);
    if (!pass) {
      for (int i = 0; i < s.n_layers; i++) {
        char l[16];
        snprintf(l, sizeof l, "L%d", i);
        print_row(out, l, &s.layers[i]);
      }
      print_row(out, "other", &s.other);
    }
    print_row(out, "TOTAL", &s.total);
    qv_stats_free(&s);
  }
  int ti = tensor ? qv_find_tensor(m, tensor) : -1;
  if (ti < 0)
    for (int i = 0; i < m->n_tensors && ti < 0; i++)
      if (m->tensors[i].present && qv_type(m->tensors[i].type) && qv_type(m->tensors[i].type)->grid)
        ti = i;
  if (ti >= 0) report_block(out, m, &m->tensors[ti], block, group);
}
