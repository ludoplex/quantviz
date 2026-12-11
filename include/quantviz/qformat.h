/* qformat.h - ggml quant types: sizes, block decode, bit layout, codebooks, snapping. */
#ifndef QV_QFORMAT_H
#define QV_QFORMAT_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  int id;
  const char *name;
  int blk;   /* weights per block */
  int bytes; /* bytes per block */
  int grid;  /* qv_grid_kind used by this type, or QV_GRID_NONE */
} qv_type_info;

const qv_type_info *qv_type(int id);   /* NULL if unknown */
const char *qv_type_name(int id);      /* "type#N" for unknown ids */
int qv_type_by_name(const char *name); /* -1 if unknown; also accepts digits */
static inline double qv_bpw(const qv_type_info *t) { return 8.0 * t->bytes / t->blk; }

/* ---- codebooks ---------------------------------------------------------- */
enum {
  QV_GRID_NONE = 0,
  QV_GRID_IQ2XXS, /* 256 points, coords {8,25,43}, unsigned, signs stored apart */
  QV_GRID_IQ2XS,  /* 512 points */
  QV_GRID_IQ2S,   /* 1024 points */
  QV_GRID_IQ1S,   /* 2048 points, coords {-1,0,1}, signed, + shared delta */
  QV_GRID_IQ4NL,  /* 16 scalar levels (not a vector codebook) */
  QV_GRID_COUNT
};

typedef struct {
  int kind;
  const char *name;
  int n;                /* points */
  int dim;              /* 8, or 1 for IQ4_NL */
  int sign_bits;        /* stored sign bits per group (7 = parity-implied 8th), 0 = signed grid */
  const char *alphabet; /* coordinate values, for the label */
} qv_grid_info;

const qv_grid_info *qv_grid(int kind);
/* Coordinate j of point i (as stored: byte magnitudes for IQ2, -1/0/1 for IQ1). */
int qv_grid_coord(int kind, int i, int j);

/* ---- decoded view of one block ----------------------------------------- */
#define QV_MAX_GROUPS 32

typedef struct {
  int grid_index;   /* -1 when the type has no vector grid */
  uint8_t neg;      /* bit j set = weight j negative (sign-stored grids) */
  int stored_signs; /* the stored sign field (7 or 8 bits), -1 if none */
  float scale;      /* effective multiplier applied to the grid coordinates */
  float delta;      /* IQ1 shift added to each coordinate before scaling */
  int sub;          /* sub-block (scale owner) index */
  float coord[8];   /* grid coordinates as used (before sign) */
  float w[8];       /* decoded weights */
} qv_group;

typedef struct {
  int type;
  int n_weights; /* block size */
  float d;       /* super-block scale (fp16 decoded) */
  int n_groups;  /* groups of 8 */
  qv_group g[QV_MAX_GROUPS];
  float w[256];  /* all decoded weights */
  int n_sub;     /* sub-block scales */
  int sub_q[16]; /* stored sub-scale integers */
  float sub_scale[16];
  int sub_mq[16];    /* Q4_K/Q5_K: stored sub-block min integers */
  float sub_min[16]; /* Q4_K/Q5_K: dmin * sub_mq */
  float dmin;        /* Q4_K/Q5_K: fp16 super-min */
} qv_block;

/* Decode one block. Returns 0, or -1 if the type cannot be decoded. */
int qv_decode_block(int type, const uint8_t *src, qv_block *out);
/* Decode n weights (multiple of the block size) into floats. */
int qv_dequant(int type, const uint8_t *src, float *dst, long n);

/* ---- bit layout ---------------------------------------------------------- */
enum {
  QV_F_PAD = 0,
  QV_F_D,
  QV_F_DMIN,
  QV_F_GRIDLO,
  QV_F_GRIDHI,
  QV_F_SIGN,
  QV_F_SUBSCALE,
  QV_F_DELTA,
  QV_F_QUANT,
  QV_F_QHIGH,
  QV_F_COUNT
};
extern const char *const qv_field_name[QV_F_COUNT];

typedef struct {
  uint8_t field; /* QV_F_* */
  int8_t group;  /* owning group of 8 (-1 = none) */
  int8_t sub;    /* owning scale sub-block (-1 = none) */
} qv_bit;

/* Fill bits[0 .. bytes*8) for one block of `type`. Returns number of bits, or 0
 * when the layout is not described for that type. */
int qv_block_layout(int type, qv_bit *bits, int max_bits);

/* ---- snapping ------------------------------------------------------------ */
typedef struct {
  int index;
  float dist2;
  uint8_t neg;
  float delta;
} qv_cand;

/* Nearest grid points to x (8 weights) at multiplier `scale`. Applies the
 * grid's sign rule (parity-implied 8th sign for IQ2; signed points + delta for
 * IQ1). Writes up to k candidates sorted by squared distance in grid units and
 * returns how many. Returns 0 and writes nothing when there is no grid to snap to: a scale that is
 * not positive (an all-zero block stores 0) or a value that is not finite. */
int qv_snap8(int kind, const float x[8], float scale, qv_cand *out, int k);
/* Pick the sub-block multiplier that minimises snapping error of n groups. */
float qv_best_scale(int kind, const float *x, int n_groups);

uint16_t qv_f32_to_f16(float f);
float qv_f16_to_f32(uint16_t h);

#ifdef __cplusplus
}
#endif

#endif
