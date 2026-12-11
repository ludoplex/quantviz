/* zip.c - see zip.h. Written from PKWARE's APPNOTE; the checks match what
 * llamafile's own loader accepts (llamafile/llamafile.c, llamafile_open_zip). */
#include "quantviz/zip.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define EOCD_SIZE 22
#define EOCD64_SIZE 56
#define LOCATOR64_SIZE 20
#define CENTRAL_SIZE 46
#define LOCAL_SIZE 30
#define TAIL_MAX (65535 + EOCD_SIZE + LOCATOR64_SIZE) /* longest comment + both end records */
#define DIRECTORY_MAX (64u << 20)

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }
static uint64_t u64(const uint8_t *p) { return u32(p) | (uint64_t)u32(p + 4) << 32; }

static int read_at(int fd, void *dst, size_t n, uint64_t at) {
  uint8_t *d = dst;
  while (n) {
    ssize_t k = pread(fd, d, n, (off_t)at);
    if (k <= 0) return -1;
    d += k;
    at += (uint64_t)k;
    n -= (size_t)k;
  }
  return 0;
}

typedef struct {
  uint64_t offset, size;
} span;

/* Is [offset, offset + size) inside a file of `total` bytes? Cannot overflow. */
static int inside(uint64_t offset, uint64_t size, uint64_t total) {
  return size <= total && offset <= total - size;
}

/* Find the central directory from the end-of-archive record (zip64 or not). */
static int find_directory(int fd, uint64_t total, span *dir) {
  size_t n = total < TAIL_MAX ? (size_t)total : TAIL_MAX;
  uint8_t *tail = malloc(n ? n : 1);
  int rc = -1;
  if (!tail || n < EOCD_SIZE || read_at(fd, tail, n, total - n)) goto done;
  for (size_t i = n - EOCD_SIZE + 1; i-- > 0;) {
    if (u32(tail + i) != 0x06054b50) continue;
    dir->size = u32(tail + i + 12);
    dir->offset = u32(tail + i + 16);
    if (i >= LOCATOR64_SIZE && u32(tail + i - LOCATOR64_SIZE) == 0x07064b50) {
      uint8_t e[EOCD64_SIZE];
      uint64_t at = u64(tail + i - LOCATOR64_SIZE + 8);
      if (inside(at, sizeof e, total) && !read_at(fd, e, sizeof e, at) && u32(e) == 0x06064b50) {
        dir->size = u64(e + 40);
        dir->offset = u64(e + 48);
      }
    }
    if (dir->size >= CENTRAL_SIZE && dir->size <= DIRECTORY_MAX
        && inside(dir->offset, dir->size, total)) {
      rc = 0;
      break;
    }
  }
done:
  free(tail);
  return rc;
}

/* A zip64 extra field holds, in this order, only the values whose 32-bit slot is
 * saturated. Returns -1 when a saturated value has no 64-bit replacement. */
static int widen(const uint8_t *x, size_t n, uint64_t *plain, uint64_t *stored, uint64_t *local) {
  uint64_t *want[3] = {plain, stored, local};
  while (n >= 4) {
    size_t len = u16(x + 2);
    if (len > n - 4) break;
    if (u16(x) == 1) {
      const uint8_t *p = x + 4;
      for (int i = 0; i < 3; i++) {
        if (*want[i] != 0xffffffffu) continue;
        if (len < 8) return -1;
        *want[i] = u64(p);
        p += 8;
        len -= 8;
      }
      return 0;
    }
    x += 4 + len;
    n -= 4 + len;
  }
  return *plain == 0xffffffffu || *stored == 0xffffffffu || *local == 0xffffffffu ? -1 : 0;
}

int qv_zip_find_gguf(const char *path, qv_zip_entry *out, int max, char *err, size_t el) {
  int fd = open(path, O_RDONLY);
  struct stat st;
  if (fd < 0 || fstat(fd, &st)) {
    snprintf(err, el, "%s: %s", path, strerror(errno));
    if (fd >= 0) close(fd);
    return -1;
  }
  uint64_t total = (uint64_t)st.st_size;
  uint8_t *cd = NULL;
  span dir = {0, 0};
  int found = -1;
  if (find_directory(fd, total, &dir)) {
    snprintf(err, el, "%s: not a GGUF file, and not a llamafile or zip archive", path);
    goto done;
  }
  if (!(cd = malloc((size_t)dir.size)) || read_at(fd, cd, (size_t)dir.size, dir.offset)) {
    snprintf(err, el, "%s: cannot read the zip directory", path);
    goto done;
  }
  found = 0;
  for (size_t at = 0; dir.size - at >= CENTRAL_SIZE && found < max;) {
    const uint8_t *h = cd + at;
    if (u32(h) != 0x02014b50) break;
    size_t name = u16(h + 28), extra = u16(h + 30), comment = u16(h + 32);
    size_t whole = CENTRAL_SIZE + name + extra + comment;
    if (whole > dir.size - at) break;
    at += whole;
    const char *s = (const char *)h + CENTRAL_SIZE;
    if (name <= 5 || name >= sizeof out->name || strncasecmp(s + name - 5, ".gguf", 5)) continue;
    uint64_t stored = u32(h + 20), plain = u32(h + 24), local = u32(h + 42);
    uint8_t lh[LOCAL_SIZE];
    if (widen(h + CENTRAL_SIZE + name, extra, &plain, &stored, &local)
        || !inside(local, sizeof lh, total) || read_at(fd, lh, sizeof lh, local)
        || u32(lh) != 0x04034b50) {
      snprintf(err, el, "%s: damaged zip entry %.*s", path, (int)name, s);
      found = -1;
      break;
    }
    qv_zip_entry *e = &out[found];
    memset(e, 0, sizeof *e);
    memcpy(e->name, s, name);
    e->method = (int)u16(h + 10);
    e->size = stored;
    e->offset = local + LOCAL_SIZE + u16(lh + 26) + u16(lh + 28);
    if (!inside(e->offset, e->size, total)) {
      /* a truncated copy has no directory at its end, so this is damage */
      snprintf(err, el, "%s: zip entry %s runs past the end of the file", path, e->name);
      found = -1;
      break;
    }
    found++;
  }
done:
  free(cd);
  close(fd);
  return found;
}
