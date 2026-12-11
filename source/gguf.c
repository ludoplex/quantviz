/* gguf.c - GGUF v2/v3 header reader. See gguf.h. */
#include "quantviz/gguf.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "quantviz/qformat.h"

/* Everything below the magic is untrusted: counts, lengths, dims and offsets
 * come from whoever wrote the file. Sizes are checked for overflow and against
 * the bytes actually left in the file before anything is allocated. */
#define MUL_OK(a, b, out) (!__builtin_mul_overflow((a), (b), (out)))
#define ADD_OK(a, b, out) (!__builtin_add_overflow((a), (b), (out)))

enum {
  GT_U8,
  GT_I8,
  GT_U16,
  GT_I16,
  GT_U32,
  GT_I32,
  GT_F32,
  GT_BOOL,
  GT_STR,
  GT_ARR,
  GT_U64,
  GT_I64,
  GT_F64
};

typedef struct { /* buffered sequential reader over pread */
  int fd;
  uint64_t pos, end;
  uint8_t buf[1 << 16];
  size_t blen, bpos;
  uint64_t bstart;
  int eof;
} rd_t;

static int rd_fill(rd_t *r) {
  r->bstart = r->pos;
  r->bpos = 0;
  size_t want = sizeof r->buf;
  if (r->pos >= r->end)
    want = 0;
  else if (want > r->end - r->pos)
    want = (size_t)(r->end - r->pos);
  ssize_t n = want ? pread(r->fd, r->buf, want, (off_t)r->pos) : 0;
  if (n <= 0) {
    r->blen = 0;
    r->eof = 1;
    return -1;
  }
  r->blen = (size_t)n;
  return 0;
}
static int rd_bytes(rd_t *r, void *dst, size_t n) {
  uint8_t *d = dst;
  while (n) {
    if (r->bpos >= r->blen && rd_fill(r)) return -1;
    size_t k = r->blen - r->bpos;
    if (k > n) k = n;
    memcpy(d, r->buf + r->bpos, k);
    r->bpos += k;
    r->pos += k;
    d += k;
    n -= k;
  }
  return 0;
}
static int rd_skip(rd_t *r, uint64_t n) {
  if (n <= r->blen - r->bpos) {
    r->bpos += n;
    r->pos += n;
    return 0;
  }
  if (!ADD_OK(r->pos, n, &r->pos)) {
    r->eof = 1;
    return -1;
  }
  r->blen = r->bpos = 0; /* refill lazily at the new position */
  return 0;
}
#define RD(r, v) rd_bytes((r), &(v), sizeof(v))

static char *rd_str(rd_t *r, char *dst, size_t cap) { /* dst may be NULL: malloc */
  uint64_t n;
  if (RD(r, n)) return NULL;
  if (n > (1u << 24)) {
    r->eof = 1;
    return NULL;
  }
  char *s = dst ? dst : malloc(n + 1);
  if (!s) {
    r->eof = 1;
    return NULL;
  }
  size_t keep = dst ? (n < cap - 1 ? n : cap - 1) : n;
  if (rd_bytes(r, s, keep)) {
    if (!dst) free(s);
    return NULL;
  }
  if (n > keep) rd_skip(r, n - keep);
  s[keep] = 0;
  return s;
}

static const int scalar_size[] = {1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};

static void fmt_scalar(int t, const void *p, char *o, size_t n) {
  switch (t) {
    case GT_U8:
      snprintf(o, n, "%u", *(const uint8_t *)p);
      break;
    case GT_I8:
      snprintf(o, n, "%d", *(const int8_t *)p);
      break;
    case GT_U16:
      snprintf(o, n, "%u", *(const uint16_t *)p);
      break;
    case GT_I16:
      snprintf(o, n, "%d", *(const int16_t *)p);
      break;
    case GT_U32:
      snprintf(o, n, "%u", *(const uint32_t *)p);
      break;
    case GT_I32:
      snprintf(o, n, "%d", *(const int32_t *)p);
      break;
    case GT_F32:
      snprintf(o, n, "%g", *(const float *)p);
      break;
    case GT_BOOL:
      snprintf(o, n, "%s", *(const uint8_t *)p ? "true" : "false");
      break;
    case GT_U64:
      snprintf(o, n, "%llu", (unsigned long long)*(const uint64_t *)p);
      break;
    case GT_I64:
      snprintf(o, n, "%lld", (long long)*(const int64_t *)p);
      break;
    case GT_F64:
      snprintf(o, n, "%g", *(const double *)p);
      break;
    default:
      snprintf(o, n, "?");
  }
}

/* Read one value; fills out (may be NULL). Returns -1 on a malformed file. */
static int rd_value_d(rd_t *r, uint32_t t, char *out, size_t on, uint64_t *u64, int depth);
static int rd_value(rd_t *r, uint32_t t, char *out, size_t on, uint64_t *u64) {
  return rd_value_d(r, t, out, on, u64, 0);
}
static int rd_value_d(rd_t *r, uint32_t t, char *out, size_t on, uint64_t *u64, int depth) {
  if (t == GT_STR) {
    char tmp[160];
    if (!rd_str(r, tmp, sizeof tmp)) return -1;
    if (out) snprintf(out, on, "%s", tmp);
    return 0;
  }
  if (t == GT_ARR) {
    uint32_t at;
    uint64_t n;
    if (RD(r, at) || RD(r, n)) return -1;
    if (depth >= 8) return -1; /* arrays of arrays: bound the recursion */
    if (out)
      snprintf(out, on, "[%llu x %s]", (unsigned long long)n,
               at == GT_STR ? "str"
               : at < 13    ? "num"
                            : "?");
    if (at == GT_STR) {
      for (uint64_t i = 0; i < n; i++) {
        uint64_t l;
        if (RD(r, l) || rd_skip(r, l)) return -1;
      }
    } else if (at < 13 && at != GT_ARR) {
      uint64_t sz;
      if (!MUL_OK(n, (uint64_t)scalar_size[at], &sz) || rd_skip(r, sz)) return -1;
    } else {
      for (uint64_t i = 0; i < n; i++)
        if (rd_value_d(r, at, NULL, 0, NULL, depth + 1)) return -1;
    }
    return r->eof ? -1 : 0;
  }
  if (t > GT_F64) return -1;
  uint8_t v[8] = {0};
  if (rd_bytes(r, v, scalar_size[t])) return -1;
  if (out) fmt_scalar(t, v, out, on);
  if (u64) {
    uint64_t x = 0;
    memcpy(&x, v, scalar_size[t]);
    *u64 = x;
  }
  return 0;
}

static int layer_of(const char *name) {
  const char *p = strstr(name, "blk.");
  if (!p) return -1;
  p += 4;
  if (*p < '0' || *p > '9') return -1;
  int n = 0; /* capped: the statistics allocate a row per layer */
  for (; *p >= '0' && *p <= '9'; p++)
    if ((n = n * 10 + (*p - '0')) >= QV_MAX_LAYERS) return -1;
  return n;
}

static int add_file(qv_model *m, const char *path, uint64_t base, uint64_t len, const char *label,
                    char *err, size_t el) {
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    snprintf(err, el, "%s: %s", path, strerror(errno));
    return -1;
  }
  struct stat st;
  if (fstat(fd, &st)) {
    snprintf(err, el, "%s: %s", path, strerror(errno));
    close(fd);
    return -1;
  }
  qv_file *nf = realloc(m->files, (m->n_files + 1) * sizeof *m->files);
  if (!nf) {
    snprintf(err, el, "out of memory");
    close(fd);
    return -1;
  }
  m->files = nf;
  qv_file *f = &m->files[m->n_files];
  memset(f, 0, sizeof *f);
  f->path = strdup(label ? label : path);
  f->fd = fd;
  f->size = (uint64_t)st.st_size;
  f->base = base;
  if (len && base <= f->size && len < f->size - base) f->size = base + len;
  f->alignment = 32;
  return m->n_files++;
}

static int add_gguf(qv_model *m, const char *path, uint64_t base, uint64_t len, const char *label,
                    char *err, size_t el) {
  int fi = add_file(m, path, base, len, label, err, el);
  if (fi < 0) return -1;
  qv_file *f = &m->files[fi];
  rd_t *r = calloc(1, sizeof *r);
  if (!r) {
    snprintf(err, el, "out of memory");
    return -1;
  }
  r->fd = f->fd;
  r->pos = base;
  r->end = f->size;
  char magic[4];
  if (rd_bytes(r, magic, 4) || memcmp(magic, "GGUF", 4)) {
    snprintf(err, el, "%s: no GGUF magic at offset %llu (use --raw for headerless data)", path,
             (unsigned long long)base);
    free(r);
    return -1;
  }
  if (RD(r, f->version) || f->version < 2 || f->version > 3) {
    snprintf(err, el, "%s: unsupported GGUF version %u", path, f->version);
    free(r);
    return -1;
  }
  if (RD(r, f->n_tensors) || RD(r, f->n_kv)) {
    snprintf(err, el, "%s: truncated header", path);
    free(r);
    return -1;
  }
  /* a kv pair takes at least 12 bytes and a tensor info at least 24, so the
   * counts can never exceed what the rest of the file could hold */
  uint64_t left = f->size > r->pos ? f->size - r->pos : 0;
  if (f->n_kv > left / 12 || f->n_tensors > left / 24
      || f->n_tensors > (uint64_t)(INT32_MAX - m->n_tensors)) {
    snprintf(err, el,
             "%s: header claims %llu tensors and %llu kv pairs; the file is too small for that",
             path, (unsigned long long)f->n_tensors, (unsigned long long)f->n_kv);
    free(r);
    return -1;
  }
  for (uint64_t i = 0; i < f->n_kv; i++) {
    qv_kv kv;
    memset(&kv, 0, sizeof kv);
    uint32_t t;
    uint64_t u = 0;
    if (!rd_str(r, kv.key, sizeof kv.key) || RD(r, t)
        || rd_value(r, t, kv.val, sizeof kv.val, &u)) {
      snprintf(err, el, "%s: truncated metadata (kv %llu)", path, (unsigned long long)i);
      free(r);
      return -1;
    }
    if (!strcmp(kv.key, "general.alignment") && u && u <= (1u << 24)) f->alignment = (uint32_t)u;
    if (!strcmp(kv.key, "general.architecture") && !m->arch[0])
      snprintf(m->arch, sizeof m->arch, "%.63s", kv.val);
    if (m->n_kvs < 4096 && (fi == 0 || strncmp(kv.key, "split.", 6))) {
      qv_kv *nk = realloc(m->kvs, (m->n_kvs + 1) * sizeof *m->kvs);
      if (!nk) {
        snprintf(err, el, "out of memory");
        free(r);
        return -1;
      }
      m->kvs = nk;
      m->kvs[m->n_kvs++] = kv;
    }
  }
  int first = m->n_tensors;
  qv_tensor *nt
      = realloc(m->tensors, ((size_t)m->n_tensors + (size_t)f->n_tensors) * sizeof *m->tensors);
  if (!nt && f->n_tensors) {
    snprintf(err, el, "out of memory");
    free(r);
    return -1;
  }
  if (nt) m->tensors = nt;
  for (uint64_t i = 0; i < f->n_tensors; i++) {
    qv_tensor *t = &m->tensors[m->n_tensors];
    memset(t, 0, sizeof *t);
    uint32_t nd, ty;
    uint64_t off;
    if (!(t->name = rd_str(r, NULL, 0)) || RD(r, nd) || nd > QV_MAX_DIMS) {
      snprintf(err, el, "%s: truncated tensor info %llu", path, (unsigned long long)i);
      free(t->name);
      free(r);
      return -1;
    }
    t->n_dims = (int)nd;
    t->n_elem = 1;
    int bad = 0;
    for (uint32_t d = 0; d < nd; d++)
      bad |= RD(r, t->dims[d]) || !MUL_OK(t->n_elem, t->dims[d], &t->n_elem);
    bad |= RD(r, ty) || RD(r, off);
    if (bad) {
      snprintf(err, el, "%s: tensor %s: truncated or element count overflows", path, t->name);
      free(t->name);
      free(r);
      return -1;
    }
    t->type = (int)ty;
    t->file = fi;
    t->layer = layer_of(t->name);
    t->abs_offset = off; /* relative for now */
    const qv_type_info *ti = qv_type(t->type);
    if (!ti || !ti->blk || !MUL_OK(t->n_elem / ti->blk, (uint64_t)ti->bytes, &t->n_bytes))
      t->n_bytes = 0; /* unknown type or absurd size: listed, never read */
    m->n_tensors++;
  }
  uint64_t a = f->alignment;
  f->data_start = (r->pos + a - 1) / a * a; /* alignment counts from the GGUF start */
  if (base) f->data_start = base + ((r->pos - base) + a - 1) / a * a;
  for (int i = first; i < m->n_tensors; i++) {
    qv_tensor *t = &m->tensors[i];
    if (!ADD_OK(t->abs_offset, f->data_start, &t->abs_offset)) t->abs_offset = UINT64_MAX;
    t->present = t->abs_offset <= f->size && t->n_bytes <= f->size - t->abs_offset;
    if (t->layer + 1 > m->n_layers) m->n_layers = t->layer + 1;
  }
  free(r);
  return 0;
}

/* Undo a partly added file, so a failed open leaves the model as it was. */
typedef struct {
  int files, tensors, kvs, layers;
  char arch[64];
} mark_t;
static mark_t mark(const qv_model *m) {
  mark_t k = {m->n_files, m->n_tensors, m->n_kvs, m->n_layers, ""};
  memcpy(k.arch, m->arch, sizeof k.arch);
  return k;
}
static int rollback(qv_model *m, const mark_t *k) {
  while (m->n_files > k->files) {
    m->n_files--;
    close(m->files[m->n_files].fd);
    free(m->files[m->n_files].path);
  }
  while (m->n_tensors > k->tensors) free(m->tensors[--m->n_tensors].name);
  m->n_kvs = k->kvs;
  m->n_layers = k->layers;
  memcpy(m->arch, k->arch, sizeof m->arch);
  return -1;
}

int qv_model_add_gguf(qv_model *m, const char *path, uint64_t base, uint64_t len, const char *label,
                      char *err, size_t el) {
  mark_t k = mark(m);
  return add_gguf(m, path, base, len, label, err, el) ? rollback(m, &k) : 0;
}

int qv_model_add_raw(qv_model *m, const char *path, uint64_t offset, int type, uint64_t n_elem,
                     const char *name, char *err, size_t el) {
  const qv_type_info *ti = qv_type(type);
  if (!ti) {
    snprintf(err, el, "unknown ggml type %d", type);
    return -1;
  }
  mark_t k = mark(m);
  int fi = add_file(m, path, offset, 0, NULL, err, el);
  if (fi < 0) return -1;
  qv_file *f = &m->files[fi];
  if (offset > f->size) {
    snprintf(err, el, "%s: offset past end of file", path);
    return rollback(m, &k);
  }
  if (!n_elem) n_elem = (f->size - offset) / ti->bytes * ti->blk;
  n_elem = n_elem / ti->blk * ti->blk;
  f->data_start = offset;
  uint64_t nb;
  if (!MUL_OK(n_elem / ti->blk, (uint64_t)ti->bytes, &nb)) {
    snprintf(err, el, "%s: N too large", path);
    return rollback(m, &k);
  }
  qv_tensor *nt = realloc(m->tensors, (m->n_tensors + 1) * sizeof *m->tensors);
  if (!nt) {
    snprintf(err, el, "out of memory");
    return rollback(m, &k);
  }
  m->tensors = nt;
  qv_tensor *t = &m->tensors[m->n_tensors++];
  memset(t, 0, sizeof *t);
  char nm[512];
  snprintf(nm, sizeof nm, "%s", name && *name ? name : "raw");
  t->name = strdup(nm);
  t->type = type;
  t->n_dims = 1;
  t->dims[0] = n_elem;
  t->n_elem = n_elem;
  t->n_bytes = nb;
  t->file = fi;
  t->abs_offset = offset;
  t->layer = layer_of(nm);
  t->present = t->n_bytes <= f->size - offset;
  if (t->layer + 1 > m->n_layers) m->n_layers = t->layer + 1;
  return 0;
}

int qv_split_siblings(const char *path, char **out, int max) {
  /* ...-00001-of-00006.gguf */
  const char *p = strstr(path, "-of-");
  int n = 0;
  if (p && p - path >= 6 && p[-6] == '-') {
    int total = atoi(p + 4);
    if (total > 1 && total < 10000) {
      size_t pre = (size_t)(p - path) - 5; /* up to and including the '-' */
      for (int i = 1; i <= total && n < max; i++) {
        char buf[4096];
        snprintf(buf, sizeof buf, "%.*s%05d-of-%05d%s", (int)pre, path, i, total, p + 9);
        if (access(buf, R_OK) == 0) out[n++] = strdup(buf);
      }
      if (n) return n;
    }
  }
  out[n++] = strdup(path);
  return n;
}

long qv_tensor_read(const qv_model *m, const qv_tensor *t, uint64_t rel, void *buf, size_t len) {
  const qv_file *f = &m->files[t->file];
  if (rel >= t->n_bytes) return 0;
  if (len > t->n_bytes - rel) len = t->n_bytes - rel;
  uint64_t at;
  if (!ADD_OK(t->abs_offset, rel, &at) || at >= f->size) return 0;
  if (len > f->size - at) len = f->size - at;
  ssize_t n = pread(f->fd, buf, len, (off_t)at);
  return n < 0 ? 0 : (long)n;
}

void qv_model_free(qv_model *m) {
  for (int i = 0; i < m->n_files; i++) {
    close(m->files[i].fd);
    free(m->files[i].path);
  }
  for (int i = 0; i < m->n_tensors; i++) free(m->tensors[i].name);
  free(m->files);
  free(m->tensors);
  free(m->kvs);
  memset(m, 0, sizeof *m);
}
