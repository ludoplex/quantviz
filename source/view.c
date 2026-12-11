/* view.c - see view.h. Six tabs over one model: composition per layer, layer x role
 * matrix, tensor list, the i-quant codebooks in 8-D, the bit layout of a block, and how
 * a group of 8 weights snaps to a codebook point.
 *
 * Uses Nuklear only; the host compiles NK_IMPLEMENTATION.
 */
#include "quantviz/view.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nuklear.h"
#include "quantviz/open.h"
#include "quantviz/qformat.h"
#include "quantviz/report.h"
#include "quantviz/stats.h"

const char *const qv_tab_name[QV_TAB_COUNT]
    = {"layers", "matrix", "tensors", "grid", "bits", "snap"};

/* ---- state ----------------------------------------------------------------- */
struct qv_view {
  qv_model m;
  qv_stats st;
  int stats_dirty;
  char filter[128];
  int filter_len;
  nk_bool tables;
  int tab;
  int sel; /* tensor index, -1 none */
  long long block;
  char block_txt[32];
  int block_len;
  int group;
  qv_block blk;
  int blk_ok;
  int blk_tensor;
  long long blk_block;
  /* grid view */
  int grid_kind;
  float proj[QV_GRID_COUNT][2048][2];
  float basis[QV_GRID_COUNT][2][8], mean[QV_GRID_COUNT][8];
  float pmin[QV_GRID_COUNT][2], pmax[QV_GRID_COUNT][2];
  int pca_done[QV_GRID_COUNT];
  unsigned usage[2048];
  int usage_tensor;
  int usage_kind;
  long usage_groups, usage_blocks;
  /* snap view */
  float scale_mul;
  int snap_target;
  /* open bar */
  char path[1024];
  int path_len;
  char off[32];
  int off_len;
  char typ[16];
  int typ_len;
  char msg[512];
};

/* The view and font being drawn: set on entry to every public function. */
static qv_view *V;
#define G (*V)
static const struct nk_user_font *FONT;

/* ---- small drawing helpers ---------------------------------------------------- */
static struct nk_color type_color(int t) {
  switch (t) {
    case 19:
      return nk_rgb(130, 35, 35); /* IQ1_S */
    case 29:
      return nk_rgb(205, 60, 55); /* IQ1_M */
    case 16:
      return nk_rgb(235, 125, 40); /* IQ2_XXS */
    case 17:
      return nk_rgb(245, 180, 50); /* IQ2_XS */
    case 22:
      return nk_rgb(235, 220, 85); /* IQ2_S */
    case 10:
      return nk_rgb(200, 150, 100); /* Q2_K */
    case 18:
      return nk_rgb(160, 210, 80); /* IQ3_XXS */
    case 21:
      return nk_rgb(100, 190, 90); /* IQ3_S */
    case 11:
      return nk_rgb(110, 170, 120); /* Q3_K */
    case 20:
      return nk_rgb(50, 185, 170); /* IQ4_NL */
    case 23:
      return nk_rgb(60, 165, 205); /* IQ4_XS */
    case 2:
    case 3:
      return nk_rgb(70, 150, 195);
    case 12:
      return nk_rgb(80, 130, 225); /* Q4_K */
    case 6:
    case 7:
    case 13:
      return nk_rgb(115, 110, 235); /* Q5 */
    case 14:
      return nk_rgb(155, 100, 225); /* Q6_K */
    case 8:
    case 9:
      return nk_rgb(195, 100, 200); /* Q8 */
    case 1:
      return nk_rgb(165, 165, 165);
    case 30:
      return nk_rgb(200, 200, 200);
    case 0:
      return nk_rgb(245, 245, 245);
  }
  return nk_rgb(80 + (t * 53) % 150, 80 + (t * 97) % 150, 80 + (t * 31) % 150);
}

static struct nk_color field_color(int f) {
  static const struct nk_color c[QV_F_COUNT]
      = {{60, 60, 60, 255},   {230, 70, 70, 255},  {200, 120, 160, 255}, {70, 140, 235, 255},
         {40, 90, 180, 255},  {80, 200, 110, 255}, {240, 190, 50, 255},  {190, 90, 220, 255},
         {80, 180, 200, 255}, {40, 120, 140, 255}};
  return c[f];
}

static struct nk_color heat(float t) { /* 0..1 -> dark blue .. yellow */
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  float r, g, b;
  if (t < 0.5f) {
    float u = t * 2;
    r = 35 + u * 25;
    g = 45 + u * 105;
    b = 110 + u * 90;
  } else {
    float u = (t - 0.5f) * 2;
    r = 60 + u * 190;
    g = 150 + u * 75;
    b = 200 - u * 140;
  }
  return nk_rgb((int)r, (int)g, (int)b);
}

static struct nk_color dim(struct nk_color c, float k) {
  return nk_rgba((int)(c.r * k), (int)(c.g * k), (int)(c.b * k), c.a);
}

static float text_w(const char *s) {
  return FONT->width(FONT->userdata, FONT->height, s, (int)strlen(s));
}

static void text_at(struct nk_command_buffer *cv, float x, float y, struct nk_color fg,
                    const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  nk_draw_text(cv, nk_rect(x, y, text_w(buf) + 2, FONT->height + 2), buf, (int)strlen(buf), FONT,
               nk_rgba(0, 0, 0, 0), fg);
}

static struct nk_rect take(struct nk_context *ctx, float h) {
  struct nk_rect r;
  nk_layout_row_dynamic(ctx, h, 1);
  nk_widget(&r, ctx);
  return r;
}

/* nk_tooltip() draws one line; split on '\n' into a sized tooltip panel */
static void tooltip_lines(struct nk_context *ctx, const char *buf) {
  float w = 0;
  int n = 0;
  for (const char *p = buf; *p;) {
    const char *e = strchr(p, '\n');
    int len = e ? (int)(e - p) : (int)strlen(p);
    float lw = FONT->width(FONT->userdata, FONT->height, p, len);
    if (lw > w) w = lw;
    n++;
    p += len + (e ? 1 : 0);
  }
  if (!nk_tooltip_begin(ctx, w + 16)) return;
  for (const char *p = buf; *p;) {
    const char *e = strchr(p, '\n');
    int len = e ? (int)(e - p) : (int)strlen(p);
    nk_layout_row_dynamic(ctx, FONT->height + 3, 1);
    nk_text(ctx, p, len, NK_TEXT_LEFT);
    p += len + (e ? 1 : 0);
  }
  nk_tooltip_end(ctx);
}

static void tooltipf(struct nk_context *ctx, const char *fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  tooltip_lines(ctx, buf);
}

static void human(double v, char *o, size_t n) {
  if (v >= 1e9)
    snprintf(o, n, "%.2fB", v / 1e9);
  else if (v >= 1e6)
    snprintf(o, n, "%.2fM", v / 1e6);
  else if (v >= 1e3)
    snprintf(o, n, "%.1fK", v / 1e3);
  else
    snprintf(o, n, "%.0f", v);
}

/* ---- model-derived state ------------------------------------------------------ */
static const qv_tensor *cur(void) {
  return G.sel >= 0 && G.sel < G.m.n_tensors ? &G.m.tensors[G.sel] : NULL;
}

static long long n_blocks(const qv_tensor *t) {
  const qv_type_info *ti = qv_type(t->type);
  return ti ? (long long)(t->n_elem / ti->blk) : 0;
}
static long long present_blocks(const qv_tensor *t) {
  const qv_type_info *ti = qv_type(t->type);
  if (!ti) return 0;
  const qv_file *f = &G.m.files[t->file];
  if (t->abs_offset >= f->size) return 0;
  unsigned long long avail = f->size - t->abs_offset;
  if (avail > t->n_bytes) avail = t->n_bytes;
  return (long long)(avail / ti->bytes);
}

static void restat(void) {
  if (!G.stats_dirty) return;
  qv_stats_free(&G.st);
  qv_stats_compute(&G.m, G.filter, G.tables, &G.st);
  G.stats_dirty = 0;
}

static void load_block(void) {
  const qv_tensor *t = cur();
  if (!t) {
    G.blk_ok = 0;
    return;
  }
  if (G.blk_tensor == G.sel && G.blk_block == G.block) return;
  G.blk_tensor = G.sel;
  G.blk_block = G.block;
  G.blk_ok = 0;
  const qv_type_info *ti = qv_type(t->type);
  if (!ti || ti->bytes > 512) return;
  uint8_t buf[512];
  if (qv_tensor_read(&G.m, t, (uint64_t)G.block * ti->bytes, buf, ti->bytes) != ti->bytes) return;
  G.blk_ok = qv_decode_block(t->type, buf, &G.blk) == 0;
  if (G.group >= G.blk.n_groups) G.group = G.blk.n_groups ? G.blk.n_groups - 1 : 0;
}

static void select_tensor(int i) {
  if (i == G.sel) return;
  G.sel = i;
  G.block = 0;
  G.group = 0;
  G.blk_tensor = -1;
  snprintf(G.block_txt, sizeof G.block_txt, "0");
  G.block_len = 1;
  const qv_tensor *t = cur();
  const qv_type_info *ti = t ? qv_type(t->type) : NULL;
  if (ti && ti->grid) G.grid_kind = ti->grid;
}

static void pca(int kind) {
  if (G.pca_done[kind]) return;
  const qv_grid_info *gi = qv_grid(kind);
  int n = gi->n, d = gi->dim;
  float(*p)[2] = G.proj[kind];
  if (d == 1) {
    for (int i = 0; i < n; i++) {
      p[i][0] = (float)qv_grid_coord(kind, i, 0);
      p[i][1] = 0;
    }
  } else {
    double mean[8] = {0}, cov[8][8] = {{0}};
    for (int i = 0; i < n; i++)
      for (int j = 0; j < 8; j++) mean[j] += qv_grid_coord(kind, i, j) / (double)n;
    for (int i = 0; i < n; i++)
      for (int a = 0; a < 8; a++)
        for (int b = 0; b < 8; b++)
          cov[a][b]
              += (qv_grid_coord(kind, i, a) - mean[a]) * (qv_grid_coord(kind, i, b) - mean[b]) / n;
    double v[2][8];
    for (int e = 0; e < 2; e++) {
      for (int j = 0; j < 8; j++) v[e][j] = 1.0 + 0.1 * j * (e ? -1 : 1);
      double lam = 0;
      for (int it = 0; it < 300; it++) {
        double w[8] = {0}, nrm = 0;
        for (int a = 0; a < 8; a++)
          for (int b = 0; b < 8; b++) w[a] += cov[a][b] * v[e][b];
        for (int a = 0; a < 8; a++) nrm += w[a] * w[a];
        nrm = sqrt(nrm);
        if (nrm == 0) break;
        for (int a = 0; a < 8; a++) v[e][a] = w[a] / nrm;
        lam = nrm;
      }
      for (int a = 0; a < 8; a++)
        for (int b = 0; b < 8; b++) cov[a][b] -= lam * v[e][a] * v[e][b];
    }
    for (int j = 0; j < 8; j++) {
      G.mean[kind][j] = (float)mean[j];
      G.basis[kind][0][j] = (float)v[0][j];
      G.basis[kind][1][j] = (float)v[1][j];
    }
    for (int i = 0; i < n; i++)
      for (int e = 0; e < 2; e++) {
        double s = 0;
        for (int j = 0; j < 8; j++) s += v[e][j] * (qv_grid_coord(kind, i, j) - mean[j]);
        p[i][e] = (float)s;
      }
  }
  G.pmin[kind][0] = G.pmin[kind][1] = 1e30f;
  G.pmax[kind][0] = G.pmax[kind][1] = -1e30f;
  for (int i = 0; i < n; i++)
    for (int e = 0; e < 2; e++) {
      if (p[i][e] < G.pmin[kind][e]) G.pmin[kind][e] = p[i][e];
      if (p[i][e] > G.pmax[kind][e]) G.pmax[kind][e] = p[i][e];
    }
  G.pca_done[kind] = 1;
}

static void project(int kind, const float v[8], float out[2]) {
  for (int e = 0; e < 2; e++) {
    float s = 0;
    for (int j = 0; j < 8; j++) s += G.basis[kind][e][j] * (v[j] - G.mean[kind][j]);
    out[e] = s;
  }
}

static void compute_usage(void) {
  const qv_tensor *t = cur();
  const qv_type_info *ti = t ? qv_type(t->type) : NULL;
  int kind = ti ? ti->grid : 0;
  if (G.usage_tensor == G.sel && G.usage_kind == kind) return;
  G.usage_tensor = G.sel;
  G.usage_kind = kind;
  G.usage_groups = G.usage_blocks = 0;
  memset(G.usage, 0, sizeof G.usage);
  if (!kind) return;
  long long nb = present_blocks(t);
  if (nb <= 0) return;
  long long want = nb < 4096 ? nb : 4096;
  uint8_t buf[512];
  qv_block b;
  for (long long k = 0; k < want; k++) {
    long long bi = want == nb ? k : k * (nb / want);
    if (qv_tensor_read(&G.m, t, (uint64_t)bi * ti->bytes, buf, ti->bytes) != ti->bytes) continue;
    if (qv_decode_block(t->type, buf, &b)) continue;
    G.usage_blocks++;
    if (kind == QV_GRID_IQ4NL) {
      for (int g = 0; g < b.n_groups; g++)
        for (int j = 0; j < 8; j++)
          for (int q = 0; q < 16; q++)
            if (qv_grid_coord(kind, q, 0) == (int)b.g[g].coord[j]) {
              G.usage[q]++;
              G.usage_groups++;
              break;
            }
    } else {
      for (int g = 0; g < b.n_groups; g++) {
        G.usage[b.g[g].grid_index]++;
        G.usage_groups++;
      }
    }
  }
}

static int first_on_codebook(void) {
  for (int i = 0; i < G.m.n_tensors; i++) {
    const qv_type_info *ti = qv_type(G.m.tensors[i].type);
    if (ti && ti->grid && present_blocks(&G.m.tensors[i]) > 0) return i;
  }
  return G.m.n_tensors ? 0 : -1;
}

/* ---- header --------------------------------------------------------------------- */
static void draw_header(struct nk_context *ctx) {
  nk_layout_row(ctx, NK_DYNAMIC, 26, 6, (float[]){0.05f, 0.47f, 0.08f, 0.10f, 0.08f, 0.22f});
  nk_label(ctx, "Open:", NK_TEXT_LEFT);
  nk_edit_string(ctx, NK_EDIT_FIELD, G.path, &G.path_len, sizeof G.path - 1, nk_filter_default);
  G.path[G.path_len] = 0;
  nk_label(ctx, "offset, type", NK_TEXT_RIGHT);
  nk_edit_string(ctx, NK_EDIT_FIELD, G.off, &G.off_len, sizeof G.off - 1, nk_filter_default);
  G.off[G.off_len] = 0;
  nk_edit_string(ctx, NK_EDIT_FIELD, G.typ, &G.typ_len, sizeof G.typ - 1, nk_filter_default);
  G.typ[G.typ_len] = 0;
  if (nk_button_label(ctx, "Open (blank type = GGUF / llamafile)") && G.path_len) {
    char note[512];
    if (qv_open(&G.m, G.path, G.off, G.typ, note, sizeof note))
      snprintf(G.msg, sizeof G.msg, "open failed: %.400s", note);
    else {
      if (note[0])
        snprintf(G.msg, sizeof G.msg, "%.500s", note);
      else
        snprintf(G.msg, sizeof G.msg, "opened %.400s", G.path);
      G.stats_dirty = 1;
      if (G.sel < 0) select_tensor(first_on_codebook());
    }
  }
  restat();
  const qv_row *T = &G.st.total;
  char p[32], line[1024];
  human(T->params, p, sizeof p);
  snprintf(line, sizeof line,
           "%d files, %d tensors, arch %s, %d layers | counted: %s params, %.2f GB | bits/weight: "
           "mean %.4f  median %.4f  mode %.4f%s%s",
           G.m.n_files, G.m.n_tensors, G.m.arch[0] ? G.m.arch : "?", G.m.n_layers, p,
           T->bytes / 1e9, T->mean_bpw, T->median_bpw, T->mode_bpw, G.msg[0] ? "  |  " : "", G.msg);
  nk_layout_row_dynamic(ctx, 20, 1);
  nk_label(ctx, line, NK_TEXT_LEFT);

  nk_layout_row(ctx, NK_DYNAMIC, 26, 4, (float[]){0.05f, 0.25f, 0.25f, 0.45f});
  nk_label(ctx, "Filter:", NK_TEXT_LEFT);
  int before = G.filter_len;
  char old[128];
  memcpy(old, G.filter, sizeof old);
  nk_edit_string(ctx, NK_EDIT_FIELD, G.filter, &G.filter_len, sizeof G.filter - 1,
                 nk_filter_default);
  G.filter[G.filter_len] = 0;
  if (before != G.filter_len || strcmp(old, G.filter)) G.stats_dirty = 1;
  nk_bool tb = G.tables;
  nk_checkbox_label(ctx, "count lookup tables (token_embd, engram)", &G.tables);
  if (tb != G.tables) G.stats_dirty = 1;
  const qv_tensor *t = cur();
  if (t) {
    const qv_type_info *ti = qv_type(t->type);
    nk_labelf(ctx, NK_TEXT_LEFT, "selected: %s  [%s]  block %lld  group %d", t->name,
              qv_type_name(t->type), G.block, G.group);
    (void)ti;
  } else
    nk_label(ctx, "selected: none (pick one in Tensors or Matrix)", NK_TEXT_LEFT);

  static const char *const labels[QV_TAB_COUNT]
      = {"Layers: composition", "Matrix: layer x role", "Tensors",
         "Grid: 8-D codebook",  "Bits: block layout",   "Snap: group -> grid point"};
  nk_layout_row_dynamic(ctx, 28, QV_TAB_COUNT);
  for (int i = 0; i < QV_TAB_COUNT; i++)
    if (nk_select_label(ctx, labels[i], NK_TEXT_CENTERED, G.tab == i)) G.tab = i;
}

/* ---- Layers tab -------------------------------------------------------------- */
static void stacked_bar(struct nk_command_buffer *cv, struct nk_rect r, const qv_row *row,
                        int by_bytes) {
  nk_fill_rect(cv, r, 0, nk_rgb(30, 30, 34));
  double tot = by_bytes ? row->bytes : row->params, x = r.x;
  if (tot <= 0) return;
  for (int i = 0; i < row->n_share; i++) {
    double v = by_bytes ? row->share[i].bytes : row->share[i].params;
    float w = (float)(r.w * v / tot);
    struct nk_rect seg = nk_rect((float)x, r.y, w, r.h);
    nk_fill_rect(cv, seg, 0, type_color(row->share[i].type));
    const char *nm = qv_type_name(row->share[i].type);
    if (w > text_w(nm) + 6 && r.h >= FONT->height)
      text_at(cv, (float)x + 3, r.y + (r.h - FONT->height) / 2 - 1, nk_rgb(10, 10, 10), "%s", nm);
    x += w;
  }
}

static void row_tooltip(struct nk_context *ctx, const char *label, const qv_row *r) {
  char buf[1024];
  int n = 0;
  n += snprintf(buf + n, sizeof buf - n, "%s: %d tensors, %.4g B params, %.3f GB\n", label,
                r->n_tensors, r->params / 1e9, r->bytes / 1e9);
  for (int i = 0; i < r->n_share && n < (int)sizeof buf - 80; i++)
    n += snprintf(buf + n, sizeof buf - n,
                  "  %-8s %6.3f bpw  %6.2f%% of params  %6.2f%% of bytes  (%d tensors)\n",
                  qv_type_name(r->share[i].type), r->share[i].bytes * 8 / r->share[i].params,
                  100 * r->share[i].params / r->params, 100 * r->share[i].bytes / r->bytes,
                  r->share[i].n_tensors);
  tooltip_lines(ctx, buf);
}

static void draw_histogram(struct nk_context *ctx, float h) {
  struct nk_rect r = take(ctx, h);
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  const qv_row *T = &G.st.total;
  nk_fill_rect(cv, r, 4, nk_rgb(24, 24, 28));
  float x0 = r.x + 50, x1 = r.x + r.w - 20, y0 = r.y + r.h - 34, y1 = r.y + 30 + 2 * FONT->height;
  double lo = log2(1.25), hi = log2(40.0);
#define XB(b) (x0 + (float)((log2(b) - lo) / (hi - lo)) * (x1 - x0))
  text_at(cv, r.x + 8, r.y + 6, nk_rgb(220, 220, 220),
          "Where the parameters actually are: share of counted parameters at each bits-per-weight "
          "value (log axis).  The quoted 'average' is the white line.");
  static const double ticks[] = {1.5, 1.75, 2, 2.5, 3, 4, 5, 6, 8, 16, 32};
  for (size_t i = 0; i < sizeof ticks / sizeof *ticks; i++) {
    float x = XB(ticks[i]);
    nk_stroke_line(cv, x, y0, x, y0 + 4, 1, nk_rgb(120, 120, 120));
    text_at(cv, x - 8, y0 + 6, nk_rgb(150, 150, 150), "%g", ticks[i]);
  }
  nk_stroke_line(cv, x0, y0, x1, y0, 1, nk_rgb(120, 120, 120));
  double maxp = 0;
  for (int i = 0; i < T->n_share; i++)
    if (T->share[i].params > maxp) maxp = T->share[i].params;
  for (int i = 0; i < T->n_share; i++) {
    const qv_share *s = &T->share[i];
    double b = s->bytes * 8 / s->params;
    float x = XB(b), hh = (float)((y0 - y1) * s->params / (maxp ? maxp : 1));
    struct nk_rect bar = nk_rect(x - 9, y0 - hh, 18, hh);
    nk_fill_rect(cv, bar, 0, type_color(s->type));
    text_at(cv, x - 12, y0 - hh - 2 * FONT->height - 4, nk_rgb(230, 230, 230), "%s",
            qv_type_name(s->type));
    text_at(cv, x - 12, y0 - hh - FONT->height - 2, nk_rgb(180, 180, 180), "%.2f%%",
            100 * s->params / T->params);
    if (nk_input_is_mouse_hovering_rect(&ctx->input, bar))
      tooltipf(ctx, "%s: %.4f bpw, %.4g B params (%.2f%%), %.3f GB (%.2f%% of bytes), %d tensors",
               qv_type_name(s->type), b, s->params / 1e9, 100 * s->params / T->params,
               s->bytes / 1e9, 100 * s->bytes / T->bytes, s->n_tensors);
  }
  struct {
    double v;
    const char *nm;
    struct nk_color c;
  } mk[3] = {{T->mean_bpw, "mean", nk_rgb(255, 255, 255)},
             {T->median_bpw, "median", nk_rgb(90, 220, 120)},
             {T->mode_bpw, "mode", nk_rgb(255, 210, 60)}};
  for (int k = 0; k < 3; k++) {
    if (mk[k].v <= 0) continue;
    float x = XB(mk[k].v);
    for (float y = r.y + 24; y < y0; y += 8)
      nk_stroke_line(cv, x + (k - 1) * 2.5f, y + 2 * k, x + (k - 1) * 2.5f, y + 2 * k + 4,
                     k ? 1.5f : 2.5f, mk[k].c);
    char lab[48];
    snprintf(lab, sizeof lab, "%s %.4f", mk[k].nm, mk[k].v);
    float lx = x1 - 380 + k * 130;
    nk_stroke_line(cv, lx, r.y + 30, lx + 14, r.y + 30, 2, mk[k].c);
    text_at(cv, lx + 18, r.y + 24, mk[k].c, "%s", lab);
  }
#undef XB
}

static void draw_layers(struct nk_context *ctx, float body_h) {
  draw_histogram(ctx, 200);
  nk_layout_row(ctx, NK_DYNAMIC, 18, 3, (float[]){0.06f, 0.52f, 0.42f});
  nk_label(ctx, "layer", NK_TEXT_LEFT);
  nk_label(ctx, "upper bar: share of parameters   lower bar: share of bytes", NK_TEXT_LEFT);
  nk_label(ctx, "params    bytes      mean     median   mode   (bits/weight)", NK_TEXT_LEFT);
  nk_layout_row_dynamic(ctx, body_h - 240, 1);
  if (nk_group_begin(ctx, "layers", NK_WINDOW_BORDER)) {
    int n = G.st.n_layers + 2;
    for (int i = 0; i < n; i++) {
      const qv_row *r = i < G.st.n_layers    ? &G.st.layers[i]
                        : i == G.st.n_layers ? &G.st.other
                                             : &G.st.total;
      if (!r->n_tensors) continue;
      char label[32];
      if (i < G.st.n_layers)
        snprintf(label, sizeof label, "L%d", i);
      else
        snprintf(label, sizeof label, "%s", i == G.st.n_layers ? "other" : "TOTAL");
      nk_layout_row(ctx, NK_DYNAMIC, 24, 3, (float[]){0.06f, 0.52f, 0.42f});
      nk_label(ctx, label, NK_TEXT_LEFT);
      struct nk_rect br;
      nk_widget(&br, ctx);
      struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
      stacked_bar(cv, nk_rect(br.x, br.y + 1, br.w, 13), r, 0);
      stacked_bar(cv, nk_rect(br.x, br.y + 15, br.w, 7), r, 1);
      if (nk_input_is_mouse_hovering_rect(&ctx->input, br)) row_tooltip(ctx, label, r);
      char p[32];
      human(r->params, p, sizeof p);
      nk_labelf(ctx, NK_TEXT_LEFT, "%-9s %7.2f GB   %.4f   %.4f   %.4f", p, r->bytes / 1e9,
                r->mean_bpw, r->median_bpw, r->mode_bpw);
    }
    nk_group_end(ctx);
  }
}

/* ---- Matrix tab --------------------------------------------------------------- */
static void draw_matrix(struct nk_context *ctx, float body_h) {
  const qv_stats *s = &G.st;
  /* legend */
  int seen[64] = {0}, ns = 0;
  for (int i = 0; i < s->total.n_share && ns < 64; i++) seen[ns++] = s->total.share[i].type;
  struct nk_rect lr = take(ctx, 22);
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  float x = lr.x;
  text_at(cv, x, lr.y + 3, nk_rgb(200, 200, 200),
          "rows: tensor role, columns: layer, colour: quant type, slashed: data not in this file "
          "copy (click a cell to select)   ");
  x += text_w(
      "rows: tensor role, columns: layer, colour: quant type, slashed: data not in this file copy "
      "(click a cell to select)   ");
  for (int i = 0; i < ns; i++) {
    nk_fill_rect(cv, nk_rect(x, lr.y + 4, 14, 14), 2, type_color(seen[i]));
    text_at(cv, x + 18, lr.y + 3, nk_rgb(220, 220, 220), "%s", qv_type_name(seen[i]));
    x += 30 + text_w(qv_type_name(seen[i]));
  }
  nk_layout_row_dynamic(ctx, body_h - 30, 1);
  if (!nk_group_begin(ctx, "matrix", NK_WINDOW_BORDER)) return;
  const float label_w = 300, cell_h = 20;
  struct nk_rect hr = take(ctx, 16);
  cv = nk_window_get_canvas(ctx);
  float cw = s->n_layers ? (hr.w - label_w) / s->n_layers : 0;
  for (int l = 0; l < s->n_layers; l++)
    if (l % 5 == 0 || cw > 26)
      text_at(cv, hr.x + label_w + l * cw + 2, hr.y, nk_rgb(160, 160, 160), "%d", l);
  for (int r = 0; r < s->n_roles; r++) {
    struct nk_rect rr = take(ctx, cell_h);
    cv = nk_window_get_canvas(ctx);
    text_at(cv, rr.x, rr.y + 3, nk_rgb(220, 220, 220), "%.44s", s->roles[r]);
    for (int l = 0; l < s->n_layers; l++) {
      int ti = s->cell[l * s->n_roles + r];
      struct nk_rect c = nk_rect(rr.x + label_w + l * cw, rr.y, cw - 1, cell_h - 1);
      if (ti < 0) {
        nk_fill_rect(cv, c, 0, nk_rgb(28, 28, 30));
        continue;
      }
      const qv_tensor *t = &G.m.tensors[ti];
      nk_fill_rect(cv, c, 0, type_color(t->type));
      if (present_blocks(t) == 0) /* one slash: header only, data not in this copy */
        nk_stroke_line(cv, c.x + 2, c.y + c.h - 2, c.x + c.w - 2, c.y + 2, 1.5f,
                       nk_rgba(0, 0, 0, 150));
      if (ti == G.sel) nk_stroke_rect(cv, c, 0, 2, nk_rgb(255, 255, 255));
      if (nk_input_is_mouse_hovering_rect(&ctx->input, c)) {
        const qv_type_info *tyi = qv_type(t->type);
        tooltipf(ctx, "%s\n%s  %.4f bpw  dims %llu x %llu x %llu\n%.4g B params, %.3f GB%s",
                 t->name, qv_type_name(t->type), tyi ? qv_bpw(tyi) : 0,
                 (unsigned long long)t->dims[0],
                 (unsigned long long)(t->n_dims > 1 ? t->dims[1] : 1),
                 (unsigned long long)(t->n_dims > 2 ? t->dims[2] : 1), t->n_elem / 1e9,
                 t->n_bytes / 1e9, t->present ? "" : "\n(data not in this copy of the file)");
        if (nk_input_is_mouse_pressed(&ctx->input, NK_BUTTON_LEFT)) select_tensor(ti);
      }
    }
  }
  nk_group_end(ctx);
}

/* ---- Tensors tab -------------------------------------------------------------- */
static void draw_tensors(struct nk_context *ctx, float body_h) {
  static const float cols[] = {0.40f, 0.08f, 0.20f, 0.09f, 0.08f, 0.15f};
  nk_layout_row(ctx, NK_DYNAMIC, 18, 6, cols);
  nk_label(ctx, "name", NK_TEXT_LEFT);
  nk_label(ctx, "type", NK_TEXT_LEFT);
  nk_label(ctx, "dims", NK_TEXT_LEFT);
  nk_label(ctx, "params", NK_TEXT_LEFT);
  nk_label(ctx, "bpw", NK_TEXT_LEFT);
  nk_label(ctx, "file / data", NK_TEXT_LEFT);
  nk_layout_row_dynamic(ctx, body_h - 24, 1);
  if (!nk_group_begin(ctx, "tensors", NK_WINDOW_BORDER)) return;
  for (int i = 0; i < G.m.n_tensors; i++) {
    const qv_tensor *t = &G.m.tensors[i];
    if (G.filter[0] && !strstr(t->name, G.filter)) continue;
    const qv_type_info *ti = qv_type(t->type);
    nk_layout_row(ctx, NK_DYNAMIC, 18, 6, cols);
    if (nk_select_label(ctx, t->name, NK_TEXT_LEFT, G.sel == i)) select_tensor(i);
    nk_label_colored(ctx, qv_type_name(t->type), NK_TEXT_LEFT, type_color(t->type));
    char d[96] = "";
    int n = 0;
    for (int k = 0; k < t->n_dims; k++)
      n += snprintf(d + n, sizeof d - n, "%s%llu", k ? " x " : "", (unsigned long long)t->dims[k]);
    nk_label(ctx, d, NK_TEXT_LEFT);
    char p[32];
    human((double)t->n_elem, p, sizeof p);
    nk_label(ctx, p, NK_TEXT_LEFT);
    nk_labelf(ctx, NK_TEXT_LEFT, "%.4f", ti ? qv_bpw(ti) : 0.0);
    nk_labelf(ctx, NK_TEXT_LEFT, "#%d %s", t->file, t->present ? "present" : "not in file");
  }
  nk_group_end(ctx);
}

/* ---- grid scatter (shared by Grid and Snap) ------------------------------------- */
typedef struct {
  int sel;
  const qv_cand *cand;
  int ncand;
  int has_in;
  float in[2];
} scatter_marks;

static void draw_scatter(struct nk_context *ctx, struct nk_rect r, int kind,
                         const scatter_marks *mk) {
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  nk_fill_rect(cv, r, 4, nk_rgb(18, 18, 22));
  const qv_grid_info *gi = qv_grid(kind);
  if (!gi) return;
  pca(kind);
  float(*p)[2] = G.proj[kind];
  float m = 18, ax = G.pmin[kind][0], bx = G.pmax[kind][0], ay = G.pmin[kind][1],
        by = G.pmax[kind][1];
  if (bx - ax < 1e-6f) {
    ax -= 1;
    bx += 1;
  }
  if (by - ay < 1e-6f) {
    ay -= 1;
    by += 1;
  }
#define PX(v) (r.x + m + ((v)-ax) / (bx - ax) * (r.w - 2 * m))
#define PY(v) (r.y + r.h - m - ((v)-ay) / (by - ay) * (r.h - 2 * m))
  unsigned umax = 0;
  int use = G.usage_kind == kind && G.usage_groups;
  unsigned umin = ~0u;
  if (use)
    for (int i = 0; i < gi->n; i++) {
      if (G.usage[i] > umax) umax = G.usage[i];
      if (G.usage[i] && G.usage[i] < umin) umin = G.usage[i];
    }
  float rad = gi->n > 1000 ? 2.0f : gi->n > 300 ? 3.0f : gi->dim == 1 ? 9.0f : 4.0f;
  int hover = -1;
  float hd = 1e9f;
  struct nk_vec2 mp = ctx->input.mouse.pos;
  for (int i = 0; i < gi->n; i++) {
    float x = PX(p[i][0]), y = PY(p[i][1]);
    struct nk_color c
        = use ? (G.usage[i] ? heat(umax > umin ? (float)(G.usage[i] - umin) / (umax - umin) : 1)
                            : nk_rgb(55, 55, 60))
              : nk_rgb(130, 160, 200);
    float rr = rad;
    if (gi->dim == 1 && use && umax) rr = 4 + 10 * sqrtf((float)G.usage[i] / umax);
    /* Nuklear's draw list uses 16-bit indices (sokol_nuklear binds UINT16), so one
     * frame must stay under 65535 vertices: a circle costs ~24, a square 4 */
    if (gi->n >= 1024)
      nk_fill_rect(cv, nk_rect(x - rr, y - rr, 2 * rr, 2 * rr), 0, c);
    else
      nk_fill_circle(cv, nk_rect(x - rr, y - rr, 2 * rr, 2 * rr), c);
    if (gi->dim == 1)
      text_at(cv, x - 8, y + 16, nk_rgb(200, 200, 200), "%d", qv_grid_coord(kind, i, 0));
    float dd = (mp.x - x) * (mp.x - x) + (mp.y - y) * (mp.y - y);
    if (dd < hd) {
      hd = dd;
      hover = i;
    }
  }
  if (mk) {
    for (int k = mk->ncand - 1; k >= 0; k--) {
      int i = mk->cand[k].index;
      float x = PX(p[i][0]), y = PY(p[i][1]), rr = rad + 5;
      nk_stroke_circle(cv, nk_rect(x - rr, y - rr, 2 * rr, 2 * rr), 2,
                       k ? nk_rgb(80, 220, 230) : nk_rgb(255, 255, 255));
      text_at(cv, x + rr, y - rr - 4, k ? nk_rgb(80, 220, 230) : nk_rgb(255, 255, 255), "#%d",
              k + 1);
    }
    if (mk->sel >= 0 && mk->sel < gi->n) {
      float x = PX(p[mk->sel][0]), y = PY(p[mk->sel][1]), rr = rad + 9;
      nk_stroke_circle(cv, nk_rect(x - rr, y - rr, 2 * rr, 2 * rr), 2.5f, nk_rgb(255, 120, 200));
    }
    if (mk->has_in) {
      float x = PX(mk->in[0]), y = PY(mk->in[1]);
      if (mk->ncand) {
        int i = mk->cand[0].index;
        nk_stroke_line(cv, x, y, PX(p[i][0]), PY(p[i][1]), 1.5f, nk_rgb(255, 80, 80));
      }
      nk_stroke_line(cv, x - 7, y - 7, x + 7, y + 7, 2.5f, nk_rgb(255, 70, 70));
      nk_stroke_line(cv, x - 7, y + 7, x + 7, y - 7, 2.5f, nk_rgb(255, 70, 70));
    }
  }
  if (hover >= 0 && hd < 64 && nk_input_is_mouse_hovering_rect(&ctx->input, r)) {
    char co[96] = "";
    int n = 0;
    for (int j = 0; j < gi->dim; j++)
      n += snprintf(co + n, sizeof co - n, "%s%d", j ? "," : "", qv_grid_coord(kind, hover, j));
    if (use)
      tooltipf(ctx, "%s point %d = (%s)\n%u uses in %ld sampled groups", gi->name, hover, co,
               G.usage[hover], G.usage_groups);
    else
      tooltipf(ctx, "%s point %d = (%s)", gi->name, hover, co);
  }
  text_at(cv, r.x + 8, r.y + 6, nk_rgb(170, 170, 170),
          gi->dim == 8 ? "%s: %d points in R^8, projected on their 2 principal axes"
                       : "%s: %d scalar levels",
          gi->name, gi->n);
#undef PX
#undef PY
}

/* permutation orbits: grid points grouped by their multiset of coordinates */
typedef struct {
  int cnt[4];
  int in_grid;
  double orbit;
} orbit_t;
static int orbit_cmp(const void *a, const void *b) {
  const orbit_t *x = a, *y = b;
  return y->in_grid - x->in_grid;
}

static void draw_orbits(struct nk_context *ctx, int kind, float h) {
  const qv_grid_info *gi = qv_grid(kind);
  if (!gi || gi->dim != 8) return;
  int alpha[4], na = 0;
  for (int i = 0; i < gi->n; i++)
    for (int j = 0; j < 8; j++) {
      int v = qv_grid_coord(kind, i, j), k = 0;
      while (k < na && alpha[k] != v) k++;
      if (k == na && na < 4) alpha[na++] = v;
    }
  for (int i = 1; i < na; i++)
    for (int j = i; j > 0 && alpha[j] < alpha[j - 1]; j--) {
      int t = alpha[j];
      alpha[j] = alpha[j - 1];
      alpha[j - 1] = t;
    }
  static orbit_t ob[512];
  int no = 0;
  for (int i = 0; i < gi->n; i++) {
    int c[4] = {0};
    for (int j = 0; j < 8; j++) {
      int v = qv_grid_coord(kind, i, j);
      for (int k = 0; k < na; k++)
        if (alpha[k] == v) c[k]++;
    }
    int k = 0;
    while (k < no && memcmp(ob[k].cnt, c, sizeof c)) k++;
    if (k == no && no < 512) {
      memcpy(ob[no].cnt, c, sizeof c);
      ob[no].in_grid = 0;
      no++;
    }
    if (k < no) ob[k].in_grid++;
  }
  static const double fact[9] = {1, 1, 2, 6, 24, 120, 720, 5040, 40320};
  for (int k = 0; k < no; k++) {
    double o = fact[8];
    for (int a = 0; a < na; a++) o /= fact[ob[k].cnt[a]];
    ob[k].orbit = o;
  }
  qsort(ob, no, sizeof *ob, orbit_cmp);
  double all = 1;
  for (int j = 0; j < 8; j++) all *= na;
  nk_layout_row_dynamic(ctx, 18, 1);
  char al[64] = "";
  int n = 0;
  for (int a = 0; a < na; a++)
    n += snprintf(al + n, sizeof al - n, "%s%d", a ? ", " : "", alpha[a]);
  nk_labelf(ctx, NK_TEXT_LEFT, "alphabet {%s}: %d^8 = %.0f possible vectors, %d kept (%.2f%%)", al,
            na, all, gi->n, 100.0 * gi->n / all);
  nk_labelf(ctx, NK_TEXT_LEFT,
            "%d permutation classes (count of each value); a class is 'closed' when every ordering "
            "is kept",
            no);
  nk_layout_row_dynamic(ctx, h - 40, 1);
  if (nk_group_begin(ctx, "orbits", NK_WINDOW_BORDER)) {
    nk_layout_row_dynamic(ctx, 16, 3);
    char hd[64] = "count of";
    n = 8;
    for (int a = 0; a < na; a++) n += snprintf(hd + n, sizeof hd - n, " %d", alpha[a]);
    nk_label(ctx, hd, NK_TEXT_LEFT);
    nk_label(ctx, "kept / orderings", NK_TEXT_LEFT);
    nk_label(ctx, "", NK_TEXT_LEFT);
    for (int k = 0; k < no; k++) {
      nk_layout_row_dynamic(ctx, 16, 3);
      char c[64] = "";
      int m2 = 0;
      for (int a = 0; a < na; a++) m2 += snprintf(c + m2, sizeof c - m2, "%3d ", ob[k].cnt[a]);
      nk_label(ctx, c, NK_TEXT_LEFT);
      nk_labelf(ctx, NK_TEXT_LEFT, "%4d / %-5.0f", ob[k].in_grid, ob[k].orbit);
      struct nk_rect br;
      nk_widget(&br, ctx);
      struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
      nk_fill_rect(cv, nk_rect(br.x, br.y + 3, br.w, br.h - 6), 0, nk_rgb(40, 40, 46));
      nk_fill_rect(
          cv, nk_rect(br.x, br.y + 3, (float)(br.w * ob[k].in_grid / ob[k].orbit), br.h - 6), 0,
          ob[k].in_grid == (int)ob[k].orbit ? nk_rgb(90, 200, 110) : nk_rgb(90, 140, 220));
    }
    nk_group_end(ctx);
  }
}

static void parallel_coords(struct nk_context *ctx, float h, int kind, const scatter_marks *mk,
                            const float *in8) {
  struct nk_rect r = take(ctx, h);
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  nk_fill_rect(cv, r, 4, nk_rgb(18, 18, 22));
  const qv_grid_info *gi = qv_grid(kind);
  if (!gi || gi->dim != 8) return;
  float lo = kind == QV_GRID_IQ1S ? -1.4f : -48, hi = kind == QV_GRID_IQ1S ? 1.4f : 48;
  float x0 = r.x + 40, x1 = r.x + r.w - 20;
#define AX(j) (x0 + (j) * (x1 - x0) / 7)
#define AY(v) (r.y + r.h - 14 - ((v)-lo) / (hi - lo) * (r.h - 28))
  for (int j = 0; j < 8; j++) {
    nk_stroke_line(cv, AX(j), r.y + 10, AX(j), r.y + r.h - 10, 1, nk_rgb(70, 70, 80));
    text_at(cv, AX(j) - 4, r.y + r.h - 13, nk_rgb(140, 140, 140), "%d", j);
  }
  nk_stroke_line(cv, x0, AY(0), x1, AY(0), 1, nk_rgb(90, 90, 90));
  text_at(cv, r.x + 4, AY(hi) - 2, nk_rgb(140, 140, 140), "%+g", hi);
  text_at(cv, r.x + 4, AY(lo) - 10, nk_rgb(140, 140, 140), "%+g", lo);
  text_at(cv, r.x + 50, r.y + 4, nk_rgb(170, 170, 170),
          "the same vectors coordinate by coordinate (signed, in grid units): red = this group's "
          "weights / scale");
  if (mk)
    for (int k = mk->ncand - 1; k >= 0; k--) {
      const qv_cand *c = &mk->cand[k];
      struct nk_color col = k ? nk_rgba(80, 220, 230, 160) : nk_rgb(255, 255, 255);
      for (int j = 0; j < 7; j++) {
        float a = qv_grid_coord(kind, c->index, j) + c->delta,
              b = qv_grid_coord(kind, c->index, j + 1) + c->delta;
        if (c->neg >> j & 1) a = -a;
        if (c->neg >> (j + 1) & 1) b = -b;
        nk_stroke_line(cv, AX(j), AY(a), AX(j + 1), AY(b), k ? 1.2f : 2.2f, col);
      }
    }
  if (in8)
    for (int j = 0; j < 7; j++)
      nk_stroke_line(cv, AX(j), AY(in8[j]), AX(j + 1), AY(in8[j + 1]), 2, nk_rgb(255, 70, 70));
#undef AX
#undef AY
}

/* ---- Grid tab ------------------------------------------------------------------- */
static void grid_selector(struct nk_context *ctx) {
  static const char *const nm[QV_GRID_COUNT]
      = {"", "IQ2_XXS 256", "IQ2_XS 512", "IQ2_S 1024", "IQ1_S/M 2048", "IQ4_NL 16"};
  nk_layout_row_dynamic(ctx, 24, QV_GRID_COUNT);
  nk_label(ctx, "codebook:", NK_TEXT_LEFT);
  for (int k = 1; k < QV_GRID_COUNT; k++)
    if (nk_option_label(ctx, nm[k], G.grid_kind == k)) G.grid_kind = k;
}

static void draw_grid(struct nk_context *ctx, float body_h) {
  if (!G.grid_kind) G.grid_kind = QV_GRID_IQ2XXS;
  grid_selector(ctx);
  compute_usage();
  load_block();
  const qv_grid_info *gi = qv_grid(G.grid_kind);
  scatter_marks mk = {-1, NULL, 0, 0, {0, 0}};
  qv_cand cand[1];
  float in8[8];
  int have = G.blk_ok && qv_type(G.blk.type) && qv_type(G.blk.type)->grid == G.grid_kind
             && G.group < G.blk.n_groups && gi->dim == 8;
  int finite = 0;
  if (have) {
    const qv_group *g = &G.blk.g[G.group];
    mk.sel = g->grid_index;
    cand[0] = (qv_cand){g->grid_index, 0, g->neg, g->delta};
    mk.cand = cand;
    mk.ncand = 1;
    /* an all-zero block stores scale 0: it has a point, but no weights / scale to plot */
    finite = 1;
    for (int j = 0; j < 8; j++) finite &= isfinite(in8[j] = g->w[j] / g->scale) != 0;
  }
  float h = body_h - 34;
  nk_layout_row_begin(ctx, NK_STATIC, h, 2);
  float sw = h < ctx->current->bounds.w * 0.58f ? h : ctx->current->bounds.w * 0.58f;
  nk_layout_row_push(ctx, sw);
  struct nk_rect r;
  nk_widget(&r, ctx);
  draw_scatter(ctx, r, G.grid_kind, &mk);
  {
    struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
    if (G.usage_kind == G.grid_kind && G.usage_groups) {
      unsigned mx = 0, mn = ~0u;
      int unused = 0;
      for (int i = 0; i < gi->n; i++) {
        if (G.usage[i] > mx) mx = G.usage[i];
        if (G.usage[i] < mn) mn = G.usage[i];
        if (!G.usage[i]) unused++;
      }
      text_at(cv, r.x + 8, r.y + r.h - 18, nk_rgb(170, 170, 170),
              "colour = use (blue %u .. yellow %u, grey unused: %d) over %ld groups in %ld blocks "
              "of %s",
              mn, mx, unused, G.usage_groups, G.usage_blocks, cur() ? cur()->name : "");
    } else
      text_at(cv, r.x + 8, r.y + r.h - 18, nk_rgb(170, 170, 170),
              "select a tensor of this codebook's type to colour points by use");
  }
  nk_layout_row_push(ctx, ctx->current->bounds.w - sw - 40);
  if (nk_group_begin(ctx, "gridinfo", 0)) {
    nk_layout_row_dynamic(ctx, 18, 1);
    nk_labelf(ctx, NK_TEXT_LEFT, "%s: %d points, coordinates %s", gi->name, gi->n, gi->alphabet);
    if (gi->dim == 8) {
      int ib = 0;
      while ((1 << ib) < gi->n) ib++;
      nk_labelf(ctx, NK_TEXT_LEFT, "a group of 8 weights stores: %d-bit point index + %s", ib,
                gi->sign_bits == 7   ? "7 sign bits (8th = parity of the 7)"
                : gi->sign_bits == 8 ? "8 sign bits"
                                     : "no signs (points are signed) + delta");
      nk_label(
          ctx,
          "weights = scale x point (x signs) : each group lands in one cell of this tessellation",
          NK_TEXT_LEFT);
      if (have) {
        const qv_group *g = &G.blk.g[G.group];
        char co[96] = "";
        int n = 0;
        for (int j = 0; j < 8; j++)
          n += snprintf(co + n, sizeof co - n, "%s%g", j ? "," : "", g->coord[j]);
        nk_labelf(ctx, NK_TEXT_LEFT, "selected: block %lld group %d -> point %d = (%s)", G.block,
                  G.group, g->grid_index, co);
      }
      parallel_coords(ctx, 200, G.grid_kind, have ? &mk : NULL, finite ? in8 : NULL);
      draw_orbits(ctx, G.grid_kind, h - 300);
    } else {
      nk_label(ctx,
               "IQ4_NL is a scalar codebook: each weight = d x one of these 16 levels, 32 weights "
               "share d.",
               NK_TEXT_LEFT);
      nk_label(ctx, "Levels are denser near 0, where most weights are.", NK_TEXT_LEFT);
    }
    nk_group_end(ctx);
  }
  nk_layout_row_end(ctx);
}

/* ---- block / group controls ------------------------------------------------------- */
static void block_controls(struct nk_context *ctx) {
  const qv_tensor *t = cur();
  long long nb = t ? n_blocks(t) : 0, pb = t ? present_blocks(t) : 0;
  nk_layout_row(ctx, NK_DYNAMIC, 26, 8,
                (float[]){0.06f, 0.10f, 0.04f, 0.04f, 0.06f, 0.18f, 0.06f, 0.46f});
  nk_label(ctx, "block", NK_TEXT_LEFT);
  nk_flags fl = nk_edit_string(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, G.block_txt, &G.block_len,
                               sizeof G.block_txt - 1, nk_filter_decimal);
  G.block_txt[G.block_len] = 0;
  long long nbk = G.block;
  if (fl & NK_EDIT_COMMITED || (fl & NK_EDIT_DEACTIVATED)) nbk = atoll(G.block_txt);
  if (nk_button_label(ctx, "-")) nbk--;
  if (nk_button_label(ctx, "+")) nbk++;
  if (nk_button_label(ctx, "random") && pb > 0)
    nbk = (long long)(((unsigned long long)rand() << 31 ^ (unsigned)rand())
                      % (unsigned long long)pb);
  if (nbk < 0) nbk = 0;
  if (nb && nbk >= nb) nbk = nb - 1;
  if (nbk != G.block) {
    G.block = nbk;
    snprintf(G.block_txt, sizeof G.block_txt, "%lld", nbk);
    G.block_len = (int)strlen(G.block_txt);
  }
  int ng = G.blk_ok ? G.blk.n_groups : 32;
  nk_property_int(ctx, "#group", 0, &G.group, ng ? ng - 1 : 0, 1, 0.2f);
  nk_label(ctx, "", NK_TEXT_LEFT);
  nk_labelf(ctx, NK_TEXT_LEFT, "of %lld blocks (%lld in this file copy); file offset %llu", nb, pb,
            t ? (unsigned long long)(t->abs_offset
                                     + (unsigned long long)G.block
                                           * (qv_type(t->type) ? qv_type(t->type)->bytes : 0))
              : 0ULL);
}

/* ---- Bits tab ------------------------------------------------------------------- */
static void draw_bits(struct nk_context *ctx, float body_h) {
  const qv_tensor *t = cur();
  if (!t) {
    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label(ctx, "Select a tensor first (Tensors or Matrix tab).", NK_TEXT_LEFT);
    return;
  }
  block_controls(ctx);
  load_block();
  const qv_type_info *ti = qv_type(t->type);
  static qv_bit bits[4096];
  int nbits = ti ? qv_block_layout(t->type, bits, 4096) : 0;
  nk_layout_row_dynamic(ctx, 18, 1);
  if (!ti || !nbits) {
    nk_labelf(ctx, NK_TEXT_LEFT, "No bit layout described for %s.", qv_type_name(t->type));
    return;
  }
  if (!G.blk_ok) {
    nk_label(
        ctx,
        "This block's bytes are not in the file (truncated copy) - pick a block that is present.",
        NK_TEXT_LEFT);
    return;
  }
  uint8_t raw[512];
  qv_tensor_read(&G.m, t, (uint64_t)G.block * ti->bytes, raw, ti->bytes);
  /* per-group and per-block bit accounting */
  int fcount[QV_F_COUNT] = {0}, gown = 0;
  for (int i = 0; i < nbits; i++) {
    fcount[bits[i].field]++;
    if (bits[i].group == G.group) gown++;
  }
  nk_labelf(ctx, NK_TEXT_LEFT,
            "%s block: %d weights in %d bytes = %d bits -> %.4f bits/weight.  Bits shown LSB first "
            "so fields that cross a byte read left to right.",
            ti->name, ti->blk, ti->bytes, nbits, qv_bpw(ti));
  nk_labelf(ctx, NK_TEXT_LEFT,
            "Group %d owns %d bits (outlined white); its scale bits are outlined yellow; the rest "
            "is shared by the whole block.",
            G.group, gown);
  /* legend */
  struct nk_rect lr = take(ctx, 22);
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  float x = lr.x;
  for (int f = 0; f < QV_F_COUNT; f++) {
    if (!fcount[f]) continue;
    nk_fill_rect(cv, nk_rect(x, lr.y + 4, 14, 14), 2, field_color(f));
    char s[96];
    snprintf(s, sizeof s, "%s: %d", qv_field_name[f], fcount[f]);
    text_at(cv, x + 18, lr.y + 3, nk_rgb(220, 220, 220), "%s", s);
    x += 34 + text_w(s);
  }
  int per_row = ti->bytes > 128 ? 16 : 8;
  int rows = (ti->bytes + per_row - 1) / per_row;
  float avail = body_h - 160;
  float cell_h = avail / rows;
  if (cell_h > 26) cell_h = 26;
  if (cell_h < 9) cell_h = 9;
  int sub_sel = G.group < G.blk.n_groups ? G.blk.g[G.group].sub : -1;
  int hov = -1;
  for (int row = 0; row < rows; row++) {
    struct nk_rect rr = take(ctx, cell_h);
    cv = nk_window_get_canvas(ctx);
    text_at(cv, rr.x, rr.y + (cell_h - FONT->height) / 2, nk_rgb(150, 150, 150), "%3d",
            row * per_row);
    float cw = (rr.w - 40) / (per_row * 8);
    for (int bi = 0; bi < per_row * 8; bi++) {
      int byte = row * per_row + bi / 8, bit = bi % 8, gb = byte * 8 + bit;
      if (byte >= ti->bytes) break;
      int v = raw[byte] >> bit & 1;
      struct nk_rect c = nk_rect(rr.x + 40 + bi * cw + (bi / 8) * 0.0f, rr.y, cw - 1, cell_h - 1);
      struct nk_color col = field_color(bits[gb].field);
      nk_fill_rect(cv, c, 0, v ? col : dim(col, 0.32f));
      if (cw > 11 && cell_h > 12)
        text_at(cv, c.x + cw / 2 - 3, c.y + (cell_h - FONT->height) / 2 - 1,
                v ? nk_rgb(0, 0, 0) : nk_rgb(150, 150, 150), "%d", v);
      if (bits[gb].group == G.group)
        nk_stroke_rect(cv, c, 0, 2, nk_rgb(255, 255, 255));
      else if (bits[gb].group < 0 && bits[gb].sub >= 0 && bits[gb].sub == sub_sel
               && bits[gb].field == QV_F_SUBSCALE)
        nk_stroke_rect(cv, c, 0, 2, nk_rgb(255, 220, 0));
      if (bit == 0)
        nk_stroke_line(cv, c.x - 0.5f, c.y, c.x - 0.5f, c.y + c.h, 1, nk_rgb(10, 10, 10));
      if (nk_input_is_mouse_hovering_rect(&ctx->input, c)) {
        hov = gb;
        char own[64] = "";
        if (bits[gb].group >= 0)
          snprintf(own, sizeof own, "\nbelongs to group %d (weights %d-%d)", bits[gb].group,
                   8 * bits[gb].group, 8 * bits[gb].group + 7);
        else if (bits[gb].sub >= 0)
          snprintf(own, sizeof own, "\nshared by sub-block %d", bits[gb].sub);
        else
          snprintf(own, sizeof own, "\nshared by the whole block");
        tooltipf(ctx, "byte %d bit %d (block bit %d) = %d\n%s%s", byte, bit, gb, v,
                 qv_field_name[bits[gb].field], own);
        if (nk_input_is_mouse_pressed(&ctx->input, NK_BUTTON_LEFT) && bits[gb].group >= 0)
          G.group = bits[gb].group;
      }
    }
  }
  (void)hov;
  /* the decoded group */
  const qv_group *g = &G.blk.g[G.group < G.blk.n_groups ? G.group : 0];
  nk_layout_row_dynamic(ctx, 18, 1);
  nk_labelf(ctx, NK_TEXT_LEFT, "d = %.6g   sub-block scales (stored ints): ", G.blk.d);
  {
    char s[256] = "";
    int n = 0;
    for (int i = 0; i < G.blk.n_sub; i++) n += snprintf(s + n, sizeof s - n, "%d ", G.blk.sub_q[i]);
    if (!G.blk.n_sub) snprintf(s, sizeof s, "none (one scale for the whole block)");
    nk_label(ctx, s, NK_TEXT_LEFT);
  }
  switch (t->type) {
    case 16:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: point %d, 7 stored sign bits 0x%02x -> 8 signs 0x%02x (bit 7 = parity), "
                "scale d*(0.5+%d)*0.25 = %.6g",
                G.group, g->grid_index, g->stored_signs, g->neg, G.blk.sub_q[g->sub], g->scale);
      break;
    case 17:
    case 22:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: point %d, signs 0x%02x -> 0x%02x, scale d*(0.5+%d)*0.25 = %.6g (shared "
                "by 16 weights)",
                G.group, g->grid_index, g->stored_signs, g->neg, G.blk.sub_q[g->sub], g->scale);
      break;
    case 19:
    case 29:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: point %d (11 bits), delta %+.3f, scale d*(2*%d+1) = %.6g; weights = "
                "scale*(point + delta)",
                G.group, g->grid_index, g->delta, G.blk.sub_q[g->sub], g->scale);
      break;
    case 12:
    case 13:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: sub-block %d (32 weights), scale d*%d = %.6g, min dmin*%d = %.6g (dmin "
                "%.6g); weights = scale*q - min, q %s",
                G.group, g->sub, G.blk.sub_q[g->sub], G.blk.sub_scale[g->sub], G.blk.sub_mq[g->sub],
                G.blk.sub_min[g->sub], G.blk.dmin,
                t->type == 13 ? "5 bits (4 low + 1 high)" : "4 bits");
      break;
    case 14:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: sub-block %d (16 weights), scale d*%d = %.6g; weights = scale*(q - 32), "
                "q 6 bits (4 low + 2 high)",
                G.group, g->sub, G.blk.sub_q[g->sub], G.blk.sub_scale[g->sub]);
      break;
    case 8:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: weights = d * q, q a signed byte; one d per 32 weights", G.group);
      break;
    case 20:
      nk_labelf(ctx, NK_TEXT_LEFT,
                "group %d: weights = d * kvalues_iq4nl[nibble] (16 fixed non-uniform levels)",
                G.group);
      break;
    default:
      break;
  }
  char w[256] = "";
  int n = 0;
  for (int j = 0; j < 8; j++) n += snprintf(w + n, sizeof w - n, "%+.5f ", g->w[j]);
  nk_labelf(ctx, NK_TEXT_LEFT, "decoded weights of group %d: %s", G.group, w);
}

/* ---- Snap tab ------------------------------------------------------------------- */
static void bars8(struct nk_context *ctx, float h, const float *a, const float *b, const char *la,
                  const char *lb) {
  struct nk_rect r = take(ctx, h);
  struct nk_command_buffer *cv = nk_window_get_canvas(ctx);
  nk_fill_rect(cv, r, 4, nk_rgb(18, 18, 22));
  float mx = 1e-12f;
  for (int j = 0; j < 8; j++) {
    if (fabsf(a[j]) > mx) mx = fabsf(a[j]);
    if (b && fabsf(b[j]) > mx) mx = fabsf(b[j]);
  }
  float y0 = r.y + r.h / 2, cw = (r.w - 60) / 8;
  nk_stroke_line(cv, r.x + 50, y0, r.x + r.w - 10, y0, 1, nk_rgb(100, 100, 100));
  for (int j = 0; j < 8; j++) {
    float x = r.x + 50 + j * cw;
    float ha = a[j] / mx * (r.h / 2 - 22);
    nk_fill_rect(cv, nk_rect(x + 4, ha > 0 ? y0 - ha : y0, b ? cw / 2 - 6 : cw - 8, fabsf(ha)), 0,
                 nk_rgb(255, 90, 90));
    text_at(cv, x + 4, r.y + r.h - 16, nk_rgb(255, 140, 140), "%+.4g", a[j]);
    if (b) {
      float hb = b[j] / mx * (r.h / 2 - 22);
      nk_fill_rect(cv, nk_rect(x + cw / 2, hb > 0 ? y0 - hb : y0, cw / 2 - 6, fabsf(hb)), 0,
                   nk_rgb(240, 240, 240));
      text_at(cv, x + 4, r.y + 4, nk_rgb(230, 230, 230), "%+.4g", b[j]);
    }
  }
  text_at(cv, r.x + 4, y0 - 20, nk_rgb(255, 140, 140), "%s", la);
  if (lb) text_at(cv, r.x + 4, y0 + 6, nk_rgb(230, 230, 230), "%s", lb);
}

static void draw_snap(struct nk_context *ctx, float body_h) {
  const qv_tensor *t = cur();
  if (!t) {
    nk_layout_row_dynamic(ctx, 20, 1);
    nk_label(ctx, "Select a tensor first (Tensors or Matrix tab).", NK_TEXT_LEFT);
    return;
  }
  block_controls(ctx);
  load_block();
  nk_layout_row_dynamic(ctx, 20, 1);
  if (!G.blk_ok || !G.blk.n_groups) {
    nk_label(ctx, "No decodable block here (truncated file copy or unsupported type).",
             NK_TEXT_LEFT);
    return;
  }
  const qv_type_info *ti = qv_type(t->type);
  int own = ti->grid && qv_grid(ti->grid)->dim == 8;
  if (!G.snap_target) G.snap_target = own ? ti->grid : QV_GRID_IQ2XXS;
  if (own) G.snap_target = ti->grid;
  int kind = G.snap_target;
  if (!own) {
    nk_layout_row_dynamic(ctx, 24, 5);
    nk_label(ctx, "snap these weights to:", NK_TEXT_LEFT);
    static const char *const nm[]
        = {"", "IQ2_XXS grid", "IQ2_XS grid", "IQ2_S grid", "IQ1_S/M grid"};
    for (int k = 1; k <= 4; k++)
      if (nk_option_label(ctx, nm[k], kind == k)) G.snap_target = kind = k;
  }
  nk_layout_row(ctx, NK_DYNAMIC, 24, 2, (float[]){0.3f, 0.7f});
  nk_labelf(ctx, NK_TEXT_LEFT, "scale multiplier %.3f (1 = the scale in the file)", G.scale_mul);
  nk_slider_float(ctx, 0.5f, &G.scale_mul, 2.0f, 0.005f);
  const qv_group *g = &G.blk.g[G.group];
  float x[8], scale;
  memcpy(x, g->w, sizeof x);
  if (own)
    scale = g->scale * G.scale_mul;
  else {
    int s0 = (G.group / 4) * 4, n4 = G.blk.n_groups - s0 < 4 ? G.blk.n_groups - s0 : 4;
    scale = qv_best_scale(kind, G.blk.w + 8 * s0, n4) * G.scale_mul;
  }
  qv_cand c[8];
  int nc = qv_snap8(kind, x, scale, c, 8);
  if (nc <= 0) {
    nk_layout_row_dynamic(ctx, 20, 1);
    nk_labelf(ctx, NK_TEXT_LEFT,
              "Nothing to snap: this group's scale is %g (a block of zeros stores scale 0). Pick "
              "another block.",
              scale);
    return;
  }
  float snapped[8], in8[8];
  for (int j = 0; j < 8; j++) {
    float v = scale * (qv_grid_coord(kind, c[0].index, j) + c[0].delta);
    snapped[j] = (c[0].neg >> j & 1) ? -v : v;
    in8[j] = x[j] / scale - (kind == QV_GRID_IQ1S ? c[0].delta : 0);
  }
  /* distance from x to the nearest Voronoi wall (perpendicular bisector to a rival point) */
  float wall = 1e30f;
  int wall_k = -1;
  for (int k = 1; k < nc; k++) {
    float d2 = 0;
    for (int j = 0; j < 8; j++) {
      float a = qv_grid_coord(kind, c[0].index, j) + c[0].delta,
            b = qv_grid_coord(kind, c[k].index, j) + c[k].delta;
      if (c[0].neg >> j & 1) a = -a;
      if (c[k].neg >> j & 1) b = -b;
      d2 += (a - b) * (a - b);
    }
    float wd = (c[k].dist2 - c[0].dist2) / (2 * sqrtf(d2 > 0 ? d2 : 1));
    if (wd < wall) {
      wall = wd;
      wall_k = k;
    }
  }
  nk_layout_row_dynamic(ctx, 18, 1);
  if (own)
    nk_labelf(ctx, NK_TEXT_LEFT,
              "block %lld group %d of %s, stored as point %d. Snapping its decoded weights again "
              "at scale %.6g gives point %d at squared distance %.4f (grid units).",
              G.block, G.group, t->name, g->grid_index, scale, c[0].index, c[0].dist2);
  else
    nk_labelf(ctx, NK_TEXT_LEFT,
              "block %lld group %d of %s (%s) snapped to %s at scale %.6g (best for its 32-weight "
              "sub-block x multiplier): point %d, squared distance %.4f",
              G.block, G.group, t->name, ti->name, qv_grid(kind)->name, scale, c[0].index,
              c[0].dist2);
  if (wall_k > 0)
    nk_labelf(ctx, NK_TEXT_LEFT,
              "nearest cell wall: %.4f grid units away (towards point %d). Move the slider until "
              "the red cross crosses it and the group snaps elsewhere.",
              wall, c[wall_k].index);
  float h = body_h - 120;
  nk_layout_row_begin(ctx, NK_STATIC, h, 2);
  float sw = h < ctx->current->bounds.w * 0.45f ? h : ctx->current->bounds.w * 0.45f;
  nk_layout_row_push(ctx, sw);
  struct nk_rect r;
  nk_widget(&r, ctx);
  scatter_marks mk = {own ? g->grid_index : -1, c, nc < 5 ? nc : 5, 1, {0, 0}};
  pca(kind);
  {
    float v[8];
    for (int j = 0; j < 8; j++) v[j] = kind == QV_GRID_IQ1S ? in8[j] : fabsf(in8[j]);
    project(kind, v, mk.in);
  }
  if (G.usage_kind != kind) compute_usage();
  draw_scatter(ctx, r, kind, &mk);
  nk_layout_row_push(ctx, ctx->current->bounds.w - sw - 40);
  if (nk_group_begin(ctx, "snapinfo", 0)) {
    bars8(ctx, 190, x, snapped, "weights", own ? "re-snapped" : "snapped");
    parallel_coords(ctx, 190, kind, &mk, in8);
    nk_layout_row_dynamic(ctx, 18, 1);
    nk_label(ctx,
             "nearest points to this group (rank, index, squared distance in grid units, "
             "coordinates, signs):",
             NK_TEXT_LEFT);
    for (int k = 0; k < nc; k++) {
      char co[96] = "";
      int n = 0;
      for (int j = 0; j < 8; j++)
        n += snprintf(co + n, sizeof co - n, "%s%d", j ? "," : "",
                      qv_grid_coord(kind, c[k].index, j));
      nk_labelf(ctx, NK_TEXT_LEFT, "#%d  point %4d  d2 %8.4f  (%s)%s  signs %02x%s", k + 1,
                c[k].index, c[k].dist2, co,
                kind == QV_GRID_IQ1S ? (c[k].delta > 0 ? " +0.125" : " -0.125") : "", c[k].neg,
                own && c[k].index == g->grid_index ? "   <- stored in file" : "");
    }
    if (kind != QV_GRID_IQ1S && qv_grid(kind)->sign_bits == 7)
      nk_label(ctx,
               "IQ2_XXS/XS keep 7 sign bits; the 8th is their parity. With an odd number of "
               "negatives, the smallest weight's sign is flipped.",
               NK_TEXT_LEFT);
    nk_group_end(ctx);
  }
  nk_layout_row_end(ctx);
}

/* ---- public ------------------------------------------------------------------------- */
static void set_block(long long b) {
  G.block = b < 0 ? 0 : b;
  snprintf(G.block_txt, sizeof G.block_txt, "%lld", G.block);
  G.block_len = (int)strlen(G.block_txt);
}

qv_view *qv_view_new(void) {
  qv_view *v = calloc(1, sizeof *v);
  if (!v) return NULL;
  v->sel = -1;
  v->blk_tensor = -1;
  v->usage_tensor = -2;
  v->scale_mul = 1.0f;
  v->stats_dirty = 1;
  V = v;
  set_block(0);
  return v;
}

void qv_view_free(qv_view *v) {
  if (!v) return;
  qv_stats_free(&v->st);
  qv_model_free(&v->m);
  if (V == v) V = NULL;
  free(v);
}

qv_model *qv_view_model(qv_view *v) { return &v->m; }
void qv_view_changed(qv_view *v) { v->stats_dirty = 1; }
void qv_view_set_tab(qv_view *v, int tab) {
  if (tab >= 0 && tab < QV_TAB_COUNT) v->tab = tab;
}
int qv_view_tab(const qv_view *v) { return v->tab; }
void qv_view_set_tables(qv_view *v, int on) {
  v->tables = on != 0;
  v->stats_dirty = 1;
}
void qv_view_set_scale(qv_view *v, float k) {
  if (k > 0) v->scale_mul = k;
}

void qv_view_set_filter(qv_view *v, const char *s) {
  snprintf(v->filter, sizeof v->filter, "%s", s ? s : "");
  v->filter_len = (int)strlen(v->filter);
  v->stats_dirty = 1;
}

void qv_view_select(qv_view *v, const char *tensor, long long block, int group) {
  V = v;
  int i = tensor ? qv_find_tensor(&v->m, tensor) : -1;
  if (i < 0) i = first_on_codebook();
  if (i >= 0) select_tensor(i);
  const qv_tensor *t = cur();
  long long nb = t ? n_blocks(t) : 0;
  set_block(block < nb ? block : nb - 1);
  v->group = group < 0 ? 0 : group;
}

int qv_view_open(qv_view *v, const char *path, const char *offset, const char *type, char *msg,
                 size_t n) {
  if (qv_open(&v->m, path, offset, type, msg, n)) return -1;
  v->stats_dirty = 1;
  if (v->sel < 0) qv_view_select(v, NULL, 0, 0);
  return 0;
}

void qv_view_draw(qv_view *v, struct nk_context *ctx) {
  V = v;
  FONT = ctx->style.font;
  float h = nk_window_get_content_region_size(ctx).y;
  draw_header(ctx);
  h -= 26 + 20 + 26 + 28 + 30; /* the header's four rows and their spacing */
  if (h < 320) h = 320;        /* below this the host's window scrolls or clips */
  switch (G.tab) {
    case QV_TAB_LAYERS:
      draw_layers(ctx, h);
      break;
    case QV_TAB_MATRIX:
      draw_matrix(ctx, h);
      break;
    case QV_TAB_TENSORS:
      draw_tensors(ctx, h);
      break;
    case QV_TAB_GRID:
      draw_grid(ctx, h);
      break;
    case QV_TAB_BITS:
      draw_bits(ctx, h);
      break;
    case QV_TAB_SNAP:
      draw_snap(ctx, h);
      break;
  }
}
