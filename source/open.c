/* open.c - see open.h. */
#include "quantviz/open.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "quantviz/qformat.h"
#include "quantviz/zip.h"

#define MAX_SHARDS 512
#define MAX_ENTRIES 64

static int has_gguf_magic(const char *path) {
  char magic[4] = "";
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(magic, 1, sizeof magic, f);
  fclose(f);
  return n == sizeof magic && !memcmp(magic, "GGUF", 4);
}

static int open_shards(qv_model *m, const char *path, char *msg, size_t n) {
  char *shard[MAX_SHARDS];
  int count = qv_split_siblings(path, shard, MAX_SHARDS), rc = 0;
  for (int i = 0; i < count; i++) {
    if (!rc) rc = qv_model_add_gguf(m, shard[i], 0, 0, NULL, msg, n);
    free(shard[i]);
  }
  return rc;
}

static int open_entry(qv_model *m, const char *path, const char *want, char *msg, size_t n) {
  qv_zip_entry *e = calloc(MAX_ENTRIES, sizeof *e);
  if (!e) return snprintf(msg, n, "out of memory"), -1;
  int count = qv_zip_find_gguf(path, e, MAX_ENTRIES, msg, n), pick = -1, rc = -1;
  if (count < 0) goto done;
  for (int i = 0; i < count; i++)
    if (want ? !strcmp(e[i].name, want) : pick < 0 || e[i].size > e[pick].size) pick = i;
  if (pick < 0) {
    snprintf(msg, n, "%s: no %s inside", path, want ? want : ".gguf file");
    goto done;
  }
  if (e[pick].method) {
    snprintf(msg, n, "%s: %s is compressed; llamafile stores weights uncompressed", path,
             e[pick].name);
    goto done;
  }
  char label[1400];
  snprintf(label, sizeof label, "%.1100s@%s", path, e[pick].name);
  rc = qv_model_add_gguf(m, path, e[pick].offset, e[pick].size, label, msg, n);
  if (!rc && !want && count > 1) {
    int k = snprintf(msg, n, "opened %s; also inside:", e[pick].name);
    for (int i = 0; i < count && k > 0 && (size_t)k < n; i++)
      if (i != pick) k += snprintf(msg + k, n - (size_t)k, " %s", e[i].name);
    if (k > 0 && (size_t)k < n) snprintf(msg + k, n - (size_t)k, " (use FILE@NAME)");
  }
done:
  free(e);
  return rc;
}

int qv_open_gguf(qv_model *m, const char *spec, uint64_t at, int split, char *msg, size_t n) {
  if (n) msg[0] = 0;
  if (at) return qv_model_add_gguf(m, spec, at, 0, NULL, msg, n);
  if (!access(spec, F_OK)) {
    if (!has_gguf_magic(spec) && access(spec, R_OK) == 0) return open_entry(m, spec, NULL, msg, n);
    return split ? open_shards(m, spec, msg, n) : qv_model_add_gguf(m, spec, 0, 0, NULL, msg, n);
  }
  int missing = errno;
  const char *sep = strrchr(spec, '@');
  if (sep && sep != spec && sep[1]) {
    char path[1024];
    if ((size_t)(sep - spec) < sizeof path) {
      snprintf(path, sizeof path, "%.*s", (int)(sep - spec), spec);
      if (!access(path, R_OK)) return open_entry(m, path, sep + 1, msg, n);
    }
  }
  snprintf(msg, n, "%s: %s", spec, strerror(missing));
  return -1;
}

/* Parse a number that ends at `stop` (decimal or 0x..). */
static int number(const char *s, const char *stop, uint64_t *out) {
  char *end;
  if (s == stop || *s < '0' || *s > '9') return -1;
  errno = 0;
  *out = strtoull(s, &end, 0);
  return errno || end != stop ? -1 : 0;
}

int qv_parse_raw_spec(const char *spec, qv_raw_spec *o, char *err, size_t el) {
  /* FILE ends at the first ':' that is followed by a number and a known type, so
   * a drive letter or a ':' in the file name does not end it. */
  const char *unknown = NULL;
  size_t unknown_len = 0;
  for (const char *c = strchr(spec, ':'); c; c = strchr(c + 1, ':')) {
    const char *c2 = strchr(c + 1, ':');
    memset(o, 0, sizeof *o);
    if (!c2 || c == spec || number(c + 1, c2, &o->offset)) continue;
    const char *c3 = strchr(c2 + 1, ':');
    size_t len = c3 ? (size_t)(c3 - c2 - 1) : strlen(c2 + 1);
    char type[32];
    if (len < sizeof type) {
      snprintf(type, sizeof type, "%.*s", (int)len, c2 + 1);
      o->type = qv_type_by_name(type);
    } else {
      o->type = -1;
    }
    if (o->type < 0) {
      if (!unknown) unknown = c2 + 1, unknown_len = len;
      continue;
    }
    if ((size_t)(c - spec) >= sizeof o->path) break;
    snprintf(o->path, sizeof o->path, "%.*s", (int)(c - spec), spec);
    const char *c4 = c3 ? strchr(c3 + 1, ':') : NULL;
    if (c3 && number(c3 + 1, c4 ? c4 : c3 + strlen(c3), &o->n_elem)) {
      snprintf(err, el, "--raw %s: N is not a number", spec);
      return -1;
    }
    if (c4 && c4[1])
      snprintf(o->name, sizeof o->name, "%s", c4 + 1);
    else
      snprintf(o->name, sizeof o->name, "raw %s @%.*s", qv_type_name(o->type), (int)(c2 - c - 1),
               c + 1);
    return 0;
  }
  if (unknown)
    snprintf(err, el, "--raw %s: unknown ggml type '%.*s'", spec, (int)unknown_len, unknown);
  else
    snprintf(err, el, "--raw %s: expected FILE:OFFSET:TYPE[:N[:NAME]]", spec);
  return -1;
}

int qv_open(qv_model *m, const char *path, const char *offset, const char *type, char *msg,
            size_t n) {
  uint64_t at = 0;
  if (n) msg[0] = 0;
  if (offset && *offset && number(offset, offset + strlen(offset), &at)) {
    snprintf(msg, n, "offset '%s' is not a number", offset);
    return -1;
  }
  if (!type || !*type) return qv_open_gguf(m, path, at, 1, msg, n);
  int t = qv_type_by_name(type);
  if (t < 0) {
    snprintf(msg, n, "unknown ggml type '%s'", type);
    return -1;
  }
  char name[96];
  snprintf(name, sizeof name, "raw %s @%llu", qv_type_name(t), (unsigned long long)at);
  return qv_model_add_raw(m, path, at, t, 0, name, msg, n);
}
