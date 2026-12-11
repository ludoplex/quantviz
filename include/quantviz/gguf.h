/* gguf.h - read GGUF headers (one file or a split set) and raw tensor slices.
 *
 * Only the header is parsed; tensor data is read on demand with pread(), so a
 * 250 GB model costs a few MB of RAM. Files may be truncated copies (header
 * only, or header plus the first tensors): data past EOF is reported as absent.
 */
#ifndef QV_GGUF_H
#define QV_GGUF_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QV_MAX_DIMS 4

typedef struct {
  char *name;
  int type; /* ggml_type id */
  int n_dims;
  uint64_t dims[QV_MAX_DIMS];
  uint64_t n_elem;
  uint64_t n_bytes;    /* from the type's block size */
  int file;            /* index into qv_model.files */
  uint64_t abs_offset; /* absolute byte offset of the data in that file */
  int layer;           /* blk.N -> N, else -1 */
  int present;         /* 1 if the whole tensor lies inside the file */
} qv_tensor;

typedef struct {
  char *path;
  int fd;
  uint64_t base;       /* where the GGUF starts inside the file */
  uint64_t size;       /* end of the GGUF in the file: EOF, or the end of its zip entry */
  uint64_t data_start; /* absolute offset of the tensor data section */
  uint32_t version;
  uint64_t n_kv, n_tensors;
  uint32_t alignment;
} qv_file;

typedef struct {
  char key[96];
  char val[160]; /* scalars and strings printed, arrays summarised */
} qv_kv;

typedef struct {
  qv_file *files;
  int n_files;
  qv_tensor *tensors;
  int n_tensors;
  qv_kv *kvs;
  int n_kvs;
  char arch[64];
  int n_layers; /* max blk index + 1 */
} qv_model;

#define QV_MAX_LAYERS 4096 /* blk.N with a larger N is counted as "other" */

/* Add the GGUF that starts at byte `base` of `path` (0 for a normal file) and is
 * `len` bytes long (0 = to the end of the file). `label` is the name to show, NULL
 * for the path. Returns 0, or -1 with a message in err and the model unchanged. */
int qv_model_add_gguf(qv_model *m, const char *path, uint64_t base, uint64_t len, const char *label,
                      char *err, size_t errlen);

/* Add a headerless tensor: `type` ggml id, `n_elem` weights starting at `offset`.
 * n_elem 0 means "to the end of the file, whole blocks". */
int qv_model_add_raw(qv_model *m, const char *path, uint64_t offset, int type, uint64_t n_elem,
                     const char *name, char *err, size_t errlen);

/* Expand foo-00001-of-00006.gguf into all six names when they exist. Returns
 * how many paths were written to out (caller frees each). */
int qv_split_siblings(const char *path, char **out, int max);

/* Read `len` bytes of tensor t starting `rel` bytes into its data. Returns
 * bytes read (short or 0 when the file is truncated). */
long qv_tensor_read(const qv_model *m, const qv_tensor *t, uint64_t rel, void *buf, size_t len);

void qv_model_free(qv_model *m);

#ifdef __cplusplus
}
#endif

#endif
