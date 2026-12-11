/* zip.h - find GGUF files stored inside a PKZIP archive.
 *
 * A .llamafile is an executable with its model appended as an uncompressed zip
 * entry, so the weights are at a plain byte offset in the file. These functions
 * only read the zip directory; nothing is extracted.
 */
#ifndef QV_ZIP_H
#define QV_ZIP_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  char name[256];
  uint64_t offset; /* absolute offset of the entry's data in the archive */
  uint64_t size;   /* bytes of data */
  int method;      /* 0 = stored; anything else cannot be read in place */
} qv_zip_entry;

/* List up to `max` entries whose name ends in .gguf. Returns how many were found
 * (0 when there are none), or -1 with a message in err when `path` cannot be
 * read or is not a valid zip archive. */
int qv_zip_find_gguf(const char *path, qv_zip_entry *out, int max, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
