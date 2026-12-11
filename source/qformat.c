/* qformat.c - ggml quant decoding, bit layouts and codebook snapping.
 *
 * Decoders follow llama.cpp ggml/src/ggml-quants.c @ 8642541b line for line
 * (dequantize_row_*), restructured to keep the per-group fields (grid index,
 * sign bits, scale) that the visualiser shows.
 */
#include "quantviz/qformat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ggml_quant_tables.h"

static const qv_type_info TYPES[] = {
    {0, "F32", 1, 4, 0},
    {1, "F16", 1, 2, 0},
    {2, "Q4_0", 32, 18, 0},
    {3, "Q4_1", 32, 20, 0},
    {6, "Q5_0", 32, 22, 0},
    {7, "Q5_1", 32, 24, 0},
    {8, "Q8_0", 32, 34, 0},
    {9, "Q8_1", 32, 36, 0},
    {10, "Q2_K", 256, 84, 0},
    {11, "Q3_K", 256, 110, 0},
    {12, "Q4_K", 256, 144, 0},
    {13, "Q5_K", 256, 176, 0},
    {14, "Q6_K", 256, 210, 0},
    {15, "Q8_K", 256, 292, 0},
    {16, "IQ2_XXS", 256, 66, QV_GRID_IQ2XXS},
    {17, "IQ2_XS", 256, 74, QV_GRID_IQ2XS},
    {18, "IQ3_XXS", 256, 98, 0},
    {19, "IQ1_S", 256, 50, QV_GRID_IQ1S},
    {20, "IQ4_NL", 32, 18, QV_GRID_IQ4NL},
    {21, "IQ3_S", 256, 110, 0},
    {22, "IQ2_S", 256, 82, QV_GRID_IQ2S},
    {23, "IQ4_XS", 256, 136, QV_GRID_IQ4NL},
    {24, "I8", 1, 1, 0},
    {25, "I16", 1, 2, 0},
    {26, "I32", 1, 4, 0},
    {27, "I64", 1, 8, 0},
    {28, "F64", 1, 8, 0},
    {29, "IQ1_M", 256, 56, QV_GRID_IQ1S},
    {30, "BF16", 1, 2, 0},
    {34, "TQ1_0", 256, 54, 0},
    {35, "TQ2_0", 256, 66, 0},
    {39, "MXFP4", 32, 17, 0},
    {40, "NVFP4", 64, 36, 0},
    {41, "Q1_0", 128, 18, 0},
    {42, "Q2_0", 64, 18, 0},
};

const qv_type_info *qv_type(int id) {
  for (size_t i = 0; i < sizeof TYPES / sizeof *TYPES; i++)
    if (TYPES[i].id == id) return &TYPES[i];
  return NULL;
}
const char *qv_type_name(int id) {
  static char buf[8][16];
  static int k;
  const qv_type_info *t = qv_type(id);
  if (t) return t->name;
  k = (k + 1) & 7;
  snprintf(buf[k], sizeof buf[k], "type#%d", id);
  return buf[k];
}
int qv_type_by_name(const char *s) {
  if (*s >= '0' && *s <= '9') {
    char *end;
    long id = strtol(s, &end, 10);
    return !*end && id < 1000 && qv_type((int)id) ? (int)id : -1;
  }
  for (size_t i = 0; i < sizeof TYPES / sizeof *TYPES; i++)
    if (!strcasecmp(TYPES[i].name, s)) return TYPES[i].id;
  return -1;
}

/* ---- fp16 ---------------------------------------------------------------- */
float qv_f16_to_f32(uint16_t h) {
  uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023, u;
  if (e == 0) {
    if (!m)
      u = s;
    else {
      float f = ldexpf((float)m, -24);
      memcpy(&u, &f, 4);
      u |= s;
    }
  } else if (e == 31)
    u = s | 0x7f800000 | (m << 13);
  else
    u = s | ((e + 112) << 23) | (m << 13);
  float f;
  memcpy(&f, &u, 4);
  return f;
}
uint16_t qv_f32_to_f16(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  uint32_t s = (u >> 16) & 0x8000;
  int e = (int)((u >> 23) & 255) - 112;
  uint32_t m = u & 0x7fffff;
  if (e <= 0) return (uint16_t)s;
  if (e >= 31) return (uint16_t)(s | 0x7c00);
  return (uint16_t)(s | (e << 10) | ((m + 0x1000) >> 13));
}
static inline float h2f(const uint8_t *p) { return qv_f16_to_f32((uint16_t)(p[0] | p[1] << 8)); }
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---- grids --------------------------------------------------------------- */
static const qv_grid_info GRIDS[QV_GRID_COUNT] = {
    {QV_GRID_NONE, "none", 0, 0, 0, ""},
    {QV_GRID_IQ2XXS, "iq2xxs_grid", 256, 8, 7, "{8, 25, 43}"},
    {QV_GRID_IQ2XS, "iq2xs_grid", 512, 8, 7, "{8, 25, 43}"},
    {QV_GRID_IQ2S, "iq2s_grid", 1024, 8, 8, "{8, 25, 43}"},
    {QV_GRID_IQ1S, "iq1s_grid", 2048, 8, 0, "{-1, 0, +1} + delta +/-0.125"},
    {QV_GRID_IQ4NL, "kvalues_iq4nl", 16, 1, 0, "16 non-uniform levels"},
};
const qv_grid_info *qv_grid(int kind) {
  return kind > 0 && kind < QV_GRID_COUNT ? &GRIDS[kind] : NULL;
}
int qv_grid_coord(int kind, int i, int j) {
  const qv_grid_info *gi = qv_grid(kind);
  if (!gi || i < 0 || i >= gi->n || j < 0 || j > 7) return 0;
  switch (kind) {
    case QV_GRID_IQ2XXS:
      return (int)((iq2xxs_grid[i] >> (8 * j)) & 0xff);
    case QV_GRID_IQ2XS:
      return (int)((iq2xs_grid[i] >> (8 * j)) & 0xff);
    case QV_GRID_IQ2S:
      return (int)((iq2s_grid[i] >> (8 * j)) & 0xff);
    case QV_GRID_IQ1S:
      return (int)(int8_t)((iq1s_grid[i] >> (8 * j)) & 0xff);
    case QV_GRID_IQ4NL:
      return kvalues_iq4nl[i];
  }
  return 0;
}

/* ---- decode -------------------------------------------------------------- */
static void group_from_grid(qv_group *g, int kind, int idx, uint8_t neg, float scale, float delta) {
  g->grid_index = idx;
  g->neg = neg;
  g->scale = scale;
  g->delta = delta;
  for (int j = 0; j < 8; j++) {
    g->coord[j] = (float)qv_grid_coord(kind, idx, j);
    float v = scale * (g->coord[j] + delta);
    g->w[j] = (neg >> j & 1) ? -v : v;
  }
}

static void finish(qv_block *b) {
  for (int k = 0; k < b->n_groups; k++) memcpy(b->w + 8 * k, b->g[k].w, sizeof b->g[k].w);
}

static void plain_groups(qv_block *b, int n) { /* groups for non-grid types */
  b->n_groups = n / 8 > QV_MAX_GROUPS ? QV_MAX_GROUPS : n / 8;
  for (int k = 0; k < b->n_groups; k++) {
    qv_group *g = &b->g[k];
    g->grid_index = -1;
    g->stored_signs = -1;
    g->sub = -1;
    memcpy(g->w, b->w + 8 * k, sizeof g->w);
  }
}

/* after plain_groups: group k covers weights 8k..8k+7, sub-block = 8k / span */
static void groups_to_subs(qv_block *b, int span) {
  for (int k = 0; k < b->n_groups; k++) {
    qv_group *g = &b->g[k];
    g->sub = 8 * k / span;
    g->scale = b->sub_scale[g->sub];
  }
}

static void get_scale_min_k4(int j, const uint8_t *q, uint8_t *d, uint8_t *m) {
  if (j < 4) {
    *d = q[j] & 63;
    *m = q[j + 4] & 63;
  } else {
    *d = (q[j + 4] & 0xF) | ((q[j - 4] >> 6) << 4);
    *m = (q[j + 4] >> 4) | ((q[j - 0] >> 6) << 4);
  }
}

int qv_decode_block(int type, const uint8_t *x, qv_block *b) {
  memset(b, 0, sizeof *b);
  const qv_type_info *ti = qv_type(type);
  if (!ti) return -1;
  b->type = type;
  b->n_weights = ti->blk;
  switch (type) {
    case 16: { /* IQ2_XXS: d | 8 x (4 grid bytes, 28 sign bits + 4-bit scale) */
      float d = b->d = h2f(x);
      b->n_groups = 32;
      b->n_sub = 8;
      for (int ib = 0; ib < 8; ib++) {
        const uint8_t *q = x + 2 + 8 * ib;
        uint32_t aux1 = rd32(q + 4);
        int s = (int)(aux1 >> 28);
        float db = d * (0.5f + s) * 0.25f;
        b->sub_q[ib] = s;
        b->sub_scale[ib] = db;
        for (int l = 0; l < 4; l++) {
          qv_group *g = &b->g[4 * ib + l];
          int s7 = (int)(aux1 >> (7 * l)) & 127;
          group_from_grid(g, QV_GRID_IQ2XXS, q[l], ksigns_iq2xs[s7], db, 0);
          g->stored_signs = s7;
          g->sub = ib;
        }
      }
      finish(b);
      return 0;
    }
    case 17: { /* IQ2_XS: d | 32 x u16 (9-bit index, 7 sign bits) | 8 x (2 nibble scales) */
      float d = b->d = h2f(x);
      b->n_groups = 32;
      b->n_sub = 16;
      for (int ib = 0; ib < 8; ib++) {
        uint8_t sc = x[66 + ib];
        for (int h = 0; h < 2; h++) {
          int s = h ? sc >> 4 : sc & 15;
          b->sub_q[2 * ib + h] = s;
          b->sub_scale[2 * ib + h] = d * (0.5f + s) * 0.25f;
        }
        for (int l = 0; l < 4; l++) {
          int gi = 4 * ib + l;
          uint16_t v = rd16(x + 2 + 2 * gi);
          qv_group *g = &b->g[gi];
          group_from_grid(g, QV_GRID_IQ2XS, v & 511, ksigns_iq2xs[v >> 9],
                          b->sub_scale[2 * ib + l / 2], 0);
          g->stored_signs = v >> 9;
          g->sub = 2 * ib + l / 2;
        }
      }
      finish(b);
      return 0;
    }
    case 22: { /* IQ2_S: d | 32 index bytes | 32 sign bytes | 8 qh | 8 scales */
      float d = b->d = h2f(x);
      b->n_groups = 32;
      b->n_sub = 16;
      for (int ib = 0; ib < 8; ib++) {
        uint8_t sc = x[74 + ib];
        for (int h = 0; h < 2; h++) {
          int s = h ? sc >> 4 : sc & 15;
          b->sub_q[2 * ib + h] = s;
          b->sub_scale[2 * ib + h] = d * (0.5f + s) * 0.25f;
        }
        for (int l = 0; l < 4; l++) {
          int gi = 4 * ib + l;
          int idx = x[2 + gi] | ((x[66 + ib] << (8 - 2 * l)) & 0x300);
          uint8_t sg = x[34 + gi];
          qv_group *g = &b->g[gi];
          group_from_grid(g, QV_GRID_IQ2S, idx, sg, b->sub_scale[2 * ib + l / 2], 0);
          g->stored_signs = sg;
          g->sub = 2 * ib + l / 2;
        }
      }
      finish(b);
      return 0;
    }
    case 19: { /* IQ1_S: d | 32 index bytes | 8 x u16 (4x3 high bits, 3-bit scale, delta sign) */
      float d = b->d = h2f(x);
      b->n_groups = 32;
      b->n_sub = 8;
      for (int ib = 0; ib < 8; ib++) {
        uint16_t qh = rd16(x + 34 + 2 * ib);
        int s = (qh >> 12) & 7;
        float dl = d * (2 * s + 1);
        float delta = qh & 0x8000 ? -IQ1S_DELTA : IQ1S_DELTA;
        b->sub_q[ib] = s;
        b->sub_scale[ib] = dl;
        for (int l = 0; l < 4; l++) {
          int gi = 4 * ib + l;
          int idx = x[2 + gi] | (((qh >> (3 * l)) & 7) << 8);
          qv_group *g = &b->g[gi];
          group_from_grid(g, QV_GRID_IQ1S, idx, 0, dl, delta);
          g->stored_signs = -1;
          g->sub = ib;
        }
      }
      finish(b);
      return 0;
    }
    case 29: { /* IQ1_M: 32 index bytes | 16 qh (3 high bits + delta per group) | 4 x u16 scales
                  (+fp16 d in top nibbles) */
      const uint8_t *sc8 = x + 48;
      uint16_t sc[4];
      for (int k = 0; k < 4; k++) sc[k] = rd16(sc8 + 2 * k);
      uint16_t du = (uint16_t)((sc[0] >> 12) | ((sc[1] >> 8) & 0x00f0) | ((sc[2] >> 4) & 0x0f00)
                               | (sc[3] & 0xf000));
      float d = b->d = qv_f16_to_f32(du);
      b->n_groups = 32;
      b->n_sub = 16;
      for (int ib = 0; ib < 8; ib++) {
        int s1 = (sc[ib / 2] >> (6 * (ib % 2) + 0)) & 7,
            s2 = (sc[ib / 2] >> (6 * (ib % 2) + 3)) & 7;
        b->sub_q[2 * ib] = s1;
        b->sub_scale[2 * ib] = d * (2 * s1 + 1);
        b->sub_q[2 * ib + 1] = s2;
        b->sub_scale[2 * ib + 1] = d * (2 * s2 + 1);
        const uint8_t *qs = x + 4 * ib, *qh = x + 32 + 2 * ib;
        int idx[4] = {qs[0] | ((qh[0] << 8) & 0x700), qs[1] | ((qh[0] << 4) & 0x700),
                      qs[2] | ((qh[1] << 8) & 0x700), qs[3] | ((qh[1] << 4) & 0x700)};
        float dlt[4]
            = {qh[0] & 0x08 ? -IQ1S_DELTA : IQ1S_DELTA, qh[0] & 0x80 ? -IQ1S_DELTA : IQ1S_DELTA,
               qh[1] & 0x08 ? -IQ1S_DELTA : IQ1S_DELTA, qh[1] & 0x80 ? -IQ1S_DELTA : IQ1S_DELTA};
        for (int l = 0; l < 4; l++) {
          qv_group *g = &b->g[4 * ib + l];
          group_from_grid(g, QV_GRID_IQ1S, idx[l], 0, b->sub_scale[2 * ib + l / 2], dlt[l]);
          g->stored_signs = -1;
          g->sub = 2 * ib + l / 2;
        }
      }
      finish(b);
      return 0;
    }
    case 20: { /* IQ4_NL: d | 16 bytes, nibble j -> weight j, high nibble -> j+16 */
      float d = b->d = h2f(x);
      b->n_groups = 4;
      b->n_sub = 1;
      b->sub_scale[0] = d;
      for (int j = 0; j < 16; j++) {
        b->w[j] = d * kvalues_iq4nl[x[2 + j] & 15];
        b->w[j + 16] = d * kvalues_iq4nl[x[2 + j] >> 4];
      }
      for (int k = 0; k < 4; k++) {
        qv_group *g = &b->g[k];
        g->grid_index = -1;
        g->stored_signs = -1;
        g->sub = 0;
        g->scale = d;
        for (int j = 0; j < 8; j++) {
          int w = 8 * k + j, q = w < 16 ? x[2 + w] & 15 : x[2 + w - 16] >> 4;
          g->coord[j] = (float)kvalues_iq4nl[q];
          g->w[j] = b->w[w];
        }
      }
      return 0;
    }
    case 8: { /* Q8_0 */
      float d = b->d = h2f(x);
      for (int j = 0; j < 32; j++) b->w[j] = d * (int8_t)x[2 + j];
      b->sub_scale[0] = d;
      plain_groups(b, 32);
      groups_to_subs(b, 32);
      b->n_sub = 0;
      return 0;
    }
    case 2: { /* Q4_0 */
      float d = b->d = h2f(x);
      for (int j = 0; j < 16; j++) {
        b->w[j] = d * ((x[2 + j] & 15) - 8);
        b->w[j + 16] = d * ((x[2 + j] >> 4) - 8);
      }
      plain_groups(b, 32);
      return 0;
    }
    case 12:
    case 13: { /* Q4_K, Q5_K */
      float d = b->d = h2f(x), mn = b->dmin = h2f(x + 2);
      const uint8_t *scales = x + 4, *qh = x + 16, *ql = type == 13 ? x + 48 : x + 16;
      float *y = b->w;
      int is = 0;
      uint8_t u1 = 1, u2 = 2;
      for (int j = 0; j < 256; j += 64) {
        uint8_t sc, m;
        get_scale_min_k4(is + 0, scales, &sc, &m);
        float d1 = d * sc, m1 = mn * m;
        b->sub_q[is] = sc;
        b->sub_mq[is] = m;
        b->sub_scale[is] = d1;
        b->sub_min[is] = m1;
        get_scale_min_k4(is + 1, scales, &sc, &m);
        float d2 = d * sc, m2 = mn * m;
        b->sub_q[is + 1] = sc;
        b->sub_mq[is + 1] = m;
        b->sub_scale[is + 1] = d2;
        b->sub_min[is + 1] = m2;
        for (int l = 0; l < 32; l++)
          *y++ = d1 * ((ql[l] & 15) + (type == 13 && (qh[l] & u1) ? 16 : 0)) - m1;
        for (int l = 0; l < 32; l++)
          *y++ = d2 * ((ql[l] >> 4) + (type == 13 && (qh[l] & u2) ? 16 : 0)) - m2;
        ql += 32;
        is += 2;
        u1 <<= 2;
        u2 <<= 2;
      }
      b->n_sub = 8;
      plain_groups(b, 256);
      groups_to_subs(b, 32);
      return 0;
    }
    case 14: { /* Q6_K: ql[128] qh[64] scales[16] d */
      const uint8_t *ql = x, *qh = x + 128;
      const int8_t *sc = (const int8_t *)(x + 192);
      float d = b->d = h2f(x + 208);
      float *y = b->w;
      /* the interleaved loop below works out to: weight w uses scale w / 16 */
      b->n_sub = 16;
      for (int i = 0; i < 16; i++) {
        b->sub_q[i] = sc[i];
        b->sub_scale[i] = d * sc[i];
      }
      for (int n = 0; n < 256; n += 128) {
        for (int l = 0; l < 32; l++) {
          int is = l / 16;
          int q1 = (int)((ql[l] & 15) | (((qh[l] >> 0) & 3) << 4)) - 32;
          int q2 = (int)((ql[l + 32] & 15) | (((qh[l] >> 2) & 3) << 4)) - 32;
          int q3 = (int)((ql[l] >> 4) | (((qh[l] >> 4) & 3) << 4)) - 32;
          int q4 = (int)((ql[l + 32] >> 4) | (((qh[l] >> 6) & 3) << 4)) - 32;
          y[l] = d * sc[is] * q1;
          y[l + 32] = d * sc[is + 2] * q2;
          y[l + 64] = d * sc[is + 4] * q3;
          y[l + 96] = d * sc[is + 6] * q4;
        }
        y += 128;
        ql += 64;
        qh += 32;
        sc += 8;
      }
      plain_groups(b, 256);
      groups_to_subs(b, 16);
      return 0;
    }
    case 0: {
      float f;
      memcpy(&f, x, 4);
      b->w[0] = f;
      b->n_groups = 0;
      return 0;
    }
    case 1:
      b->w[0] = h2f(x);
      b->n_groups = 0;
      return 0;
    case 30: {
      uint32_t u = (uint32_t)rd16(x) << 16;
      float f;
      memcpy(&f, &u, 4);
      b->w[0] = f;
      b->n_groups = 0;
      return 0;
    }
  }
  return -1;
}

int qv_dequant(int type, const uint8_t *src, float *dst, long n) {
  const qv_type_info *ti = qv_type(type);
  if (!ti) return -1;
  qv_block b;
  for (long i = 0; i < n; i += ti->blk, src += ti->bytes) {
    if (qv_decode_block(type, src, &b)) return -1;
    memcpy(dst + i, b.w, sizeof(float) * ti->blk);
  }
  return 0;
}

/* ---- layouts ------------------------------------------------------------- */
const char *const qv_field_name[QV_F_COUNT] = {
    "padding",
    "d (fp16 super-scale)",
    "dmin (fp16)",
    "grid index (low bits)",
    "grid index (high bits)",
    "sign bits",
    "sub-block scale",
    "delta sign",
    "quant value",
    "quant high bits",
};

static void setb(qv_bit *b, int from, int n, int field, int group, int sub) {
  for (int i = 0; i < n; i++) {
    b[from + i].field = (uint8_t)field;
    b[from + i].group = (int8_t)group;
    b[from + i].sub = (int8_t)sub;
  }
}

int qv_block_layout(int type, qv_bit *b, int max) {
  const qv_type_info *ti = qv_type(type);
  if (!ti || ti->bytes * 8 > max) return 0;
  int nb = ti->bytes * 8;
  setb(b, 0, nb, QV_F_PAD, -1, -1);
  switch (type) {
    case 16:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int ib = 0; ib < 8; ib++) {
        int base = 16 + 64 * ib;
        for (int l = 0; l < 4; l++) setb(b, base + 8 * l, 8, QV_F_GRIDLO, 4 * ib + l, ib);
        for (int l = 0; l < 4; l++) setb(b, base + 32 + 7 * l, 7, QV_F_SIGN, 4 * ib + l, ib);
        setb(b, base + 60, 4, QV_F_SUBSCALE, -1, ib);
      }
      return nb;
    case 17:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int g = 0; g < 32; g++) {
        int sub = 2 * (g / 4) + (g % 4) / 2;
        setb(b, 16 + 16 * g, 9, QV_F_GRIDLO, g, sub);
        setb(b, 16 + 16 * g + 9, 7, QV_F_SIGN, g, sub);
      }
      for (int ib = 0; ib < 8; ib++) {
        setb(b, 528 + 8 * ib, 4, QV_F_SUBSCALE, -1, 2 * ib);
        setb(b, 532 + 8 * ib, 4, QV_F_SUBSCALE, -1, 2 * ib + 1);
      }
      return nb;
    case 22:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int g = 0; g < 32; g++) {
        int sub = 2 * (g / 4) + (g % 4) / 2;
        setb(b, 16 + 8 * g, 8, QV_F_GRIDLO, g, sub);
        setb(b, 272 + 8 * g, 8, QV_F_SIGN, g, sub);
      }
      for (int ib = 0; ib < 8; ib++) {
        for (int l = 0; l < 4; l++)
          setb(b, 528 + 8 * ib + 2 * l, 2, QV_F_GRIDHI, 4 * ib + l, 2 * ib + l / 2);
        setb(b, 592 + 8 * ib, 4, QV_F_SUBSCALE, -1, 2 * ib);
        setb(b, 596 + 8 * ib, 4, QV_F_SUBSCALE, -1, 2 * ib + 1);
      }
      return nb;
    case 19:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int g = 0; g < 32; g++) setb(b, 16 + 8 * g, 8, QV_F_GRIDLO, g, g / 4);
      for (int ib = 0; ib < 8; ib++) {
        int base = 272 + 16 * ib;
        for (int l = 0; l < 4; l++) setb(b, base + 3 * l, 3, QV_F_GRIDHI, 4 * ib + l, ib);
        setb(b, base + 12, 3, QV_F_SUBSCALE, -1, ib);
        setb(b, base + 15, 1, QV_F_DELTA, -1, ib);
      }
      return nb;
    case 29:
      for (int g = 0; g < 32; g++) setb(b, 8 * g, 8, QV_F_GRIDLO, g, 2 * (g / 4) + (g % 4) / 2);
      for (int ib = 0; ib < 8; ib++)
        for (int h = 0; h < 2; h++) {
          int base = 256 + 16 * ib + 8 * h, g0 = 4 * ib + 2 * h;
          setb(b, base, 3, QV_F_GRIDHI, g0, 2 * ib + h);
          setb(b, base + 3, 1, QV_F_DELTA, g0, 2 * ib + h);
          setb(b, base + 4, 3, QV_F_GRIDHI, g0 + 1, 2 * ib + h);
          setb(b, base + 7, 1, QV_F_DELTA, g0 + 1, 2 * ib + h);
        }
      for (int k = 0; k < 4; k++) {
        int base = 384 + 16 * k;
        for (int h = 0; h < 2; h++) {
          int ib = 2 * k + h;
          setb(b, base + 6 * h, 3, QV_F_SUBSCALE, -1, 2 * ib);
          setb(b, base + 6 * h + 3, 3, QV_F_SUBSCALE, -1, 2 * ib + 1);
        }
        setb(b, base + 12, 4, QV_F_D, -1, -1);
      }
      return nb;
    case 20:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int j = 0; j < 16; j++) {
        setb(b, 16 + 8 * j, 4, QV_F_QUANT, j / 8, 0);
        setb(b, 20 + 8 * j, 4, QV_F_QUANT, (j + 16) / 8, 0);
      }
      return nb;
    case 8:
      setb(b, 0, 16, QV_F_D, -1, -1);
      for (int j = 0; j < 32; j++) setb(b, 16 + 8 * j, 8, QV_F_QUANT, j / 8, -1);
      return nb;
    case 12:
    case 13: {
      setb(b, 0, 16, QV_F_D, -1, -1);
      setb(b, 16, 16, QV_F_DMIN, -1, -1);
      /* 12 bytes of packed 6-bit scale/min pairs for 8 sub-blocks (get_scale_min_k4):
       *   j<4 : scale = byte j bits 0-5,  min = byte j+4 bits 0-5
       *   j>=4: scale = byte j+4 low nibble | byte j-4 bits 6-7 (high)
       *         min   = byte j+4 high nibble | byte j bits 6-7 (high)        */
      for (int j = 0; j < 4; j++) {
        setb(b, 32 + 8 * j, 6, QV_F_SUBSCALE, -1, j);
        setb(b, 32 + 8 * (j + 4), 6, QV_F_SUBSCALE, -1, j);
      }
      for (int j = 4; j < 8; j++) {
        setb(b, 32 + 8 * (j + 4), 4, QV_F_SUBSCALE, -1, j);
        setb(b, 32 + 8 * (j + 4) + 4, 4, QV_F_SUBSCALE, -1, j);
        setb(b, 32 + 8 * (j - 4) + 6, 2, QV_F_SUBSCALE, -1, j);
        setb(b, 32 + 8 * j + 6, 2, QV_F_SUBSCALE, -1, j);
      }
      int qs = type == 13 ? 48 : 16;
      if (type == 13)
        for (int l = 0; l < 32; l++)
          for (int c = 0; c < 4; c++) {
            setb(b, 128 + 8 * l + 2 * c, 1, QV_F_QHIGH, (64 * c + l) / 8, -1);
            setb(b, 128 + 8 * l + 2 * c + 1, 1, QV_F_QHIGH, (64 * c + 32 + l) / 8, -1);
          }
      for (int c = 0; c < 4; c++)
        for (int l = 0; l < 32; l++) {
          int byte = qs + 32 * c + l;
          setb(b, 8 * byte, 4, QV_F_QUANT, (64 * c + l) / 8, -1);
          setb(b, 8 * byte + 4, 4, QV_F_QUANT, (64 * c + 32 + l) / 8, -1);
        }
      return nb;
    }
    case 14:
      for (int n = 0; n < 2; n++)
        for (int l = 0; l < 32; l++) {
          int w0 = 128 * n;
          setb(b, 8 * (64 * n + l), 4, QV_F_QUANT, (w0 + l) / 8, (w0 + l) / 16);
          setb(b, 8 * (64 * n + l) + 4, 4, QV_F_QUANT, (w0 + 64 + l) / 8, (w0 + 64 + l) / 16);
          setb(b, 8 * (64 * n + 32 + l), 4, QV_F_QUANT, (w0 + 32 + l) / 8, (w0 + 32 + l) / 16);
          setb(b, 8 * (64 * n + 32 + l) + 4, 4, QV_F_QUANT, (w0 + 96 + l) / 8, (w0 + 96 + l) / 16);
          for (int k = 0; k < 4; k++)
            setb(b, 8 * (128 + 32 * n + l) + 2 * k, 2, QV_F_QHIGH, (w0 + 32 * k + l) / 8,
                 (w0 + 32 * k + l) / 16);
        }
      for (int k = 0; k < 16; k++) setb(b, 8 * (192 + k), 8, QV_F_SUBSCALE, -1, k);
      setb(b, 8 * 208, 16, QV_F_D, -1, -1);
      return nb;
  }
  return 0;
}

/* ---- snapping ------------------------------------------------------------ */
static void push_cand(qv_cand *out, int *n, int k, qv_cand c) {
  if (*n == k && c.dist2 >= out[k - 1].dist2) return; /* worse than all kept */
  int i = *n < k ? (*n)++ : k - 1;
  out[i] = c;
  while (i > 0 && out[i].dist2 < out[i - 1].dist2) {
    qv_cand t = out[i];
    out[i] = out[i - 1];
    out[i - 1] = t;
    i--;
  }
}

int qv_snap8(int kind, const float x[8], float scale, qv_cand *out, int k) {
  const qv_grid_info *gi = qv_grid(kind);
  if (!gi || gi->dim != 8 || !isfinite(scale) || scale <= 0 || k <= 0) return 0;
  for (int j = 0; j < 8; j++)
    if (!isfinite(x[j] / scale)) return 0;
  int n = 0;
  if (kind == QV_GRID_IQ1S) {
    float v[8];
    for (int j = 0; j < 8; j++) v[j] = x[j] / scale;
    for (int i = 0; i < gi->n; i++)
      for (int s = 0; s < 2; s++) {
        float dl = s ? -IQ1S_DELTA : IQ1S_DELTA, d2 = 0;
        for (int j = 0; j < 8; j++) {
          float e = v[j] - (qv_grid_coord(kind, i, j) + dl);
          d2 += e * e;
        }
        qv_cand c = {i, d2, 0, dl};
        push_cand(out, &n, k, c);
      }
    return n;
  }
  /* sign-separated grids: magnitudes vs grid, signs stored apart */
  float v[8];
  uint8_t neg = 0;
  int imin = 0;
  for (int j = 0; j < 8; j++) {
    v[j] = fabsf(x[j]) / scale;
    if (x[j] < 0) neg |= (uint8_t)(1 << j);
    if (fabsf(x[j]) < fabsf(x[imin])) imin = j;
  }
  if (gi->sign_bits == 7 && (__builtin_popcount(neg) & 1)) {
    /* only 7 sign bits are stored and the 8th is their parity: llama.cpp flips
     * the smallest weight's sign, so it is matched as a negative magnitude */
    v[imin] = -v[imin];
    neg ^= (uint8_t)(1 << imin);
  }
  for (int i = 0; i < gi->n; i++) {
    float d2 = 0;
    for (int j = 0; j < 8; j++) {
      float e = v[j] - qv_grid_coord(kind, i, j);
      d2 += e * e;
    }
    qv_cand c = {i, d2, neg, 0};
    push_cand(out, &n, k, c);
  }
  return n;
}

float qv_best_scale(int kind, const float *x, int n_groups) {
  float amax = 0;
  for (int i = 0; i < 8 * n_groups; i++)
    if (fabsf(x[i]) > amax) amax = fabsf(x[i]);
  if (amax == 0) return 1;
  float gmax = kind == QV_GRID_IQ1S ? 1.125f : 43.f;
  float best = amax / gmax, best_err = INFINITY;
  for (int s = 0; s < 48; s++) {
    float scale = amax / gmax * (0.6f + 0.02f * s);
    float err = 0;
    for (int g = 0; g < n_groups; g++) {
      qv_cand c;
      if (qv_snap8(kind, x + 8 * g, scale, &c, 1)) err += c.dist2 * scale * scale;
    }
    if (err < best_err) {
      best_err = err;
      best = scale;
    }
  }
  return best;
}
