/* open.h - turn what a user names (a file, a llamafile, a byte range) into a model. */
#ifndef QV_OPEN_H
#define QV_OPEN_H
#include "quantviz/gguf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Add a model named by `spec`:
 *   model.gguf                a GGUF file; a -00001-of-0000N name adds every shard present
 *   model.llamafile           the GGUF stored inside a llamafile (or any zip archive)
 *   model.llamafile@x.gguf    the entry x.gguf of that archive, llamafile's own syntax
 * With `at` nonzero, the GGUF that starts at that byte offset instead. With
 * `split` 0, shards are not expanded.
 *
 * Returns 0 or -1. `msg` gets the reason for a failure; after a success it is
 * empty, or names the other GGUFs of an archive that held more than one (the
 * largest is opened). A failure leaves the model unchanged. */
int qv_open_gguf(qv_model *m, const char *spec, uint64_t at, int split, char *msg, size_t msglen);

typedef struct {
  char path[1024];
  uint64_t offset, n_elem; /* n_elem 0 = to the end of the file */
  int type;
  char name[512];
} qv_raw_spec;

/* Parse FILE:OFFSET:TYPE[:N[:NAME]]. FILE may contain ':' (C:\x.bin). */
int qv_parse_raw_spec(const char *spec, qv_raw_spec *out, char *err, size_t errlen);

/* What an "open" form needs: a GGUF when `type` is blank, else raw data of that type. */
int qv_open(qv_model *m, const char *path, const char *offset, const char *type, char *msg,
            size_t msglen);

#ifdef __cplusplus
}
#endif

#endif
