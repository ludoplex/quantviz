/* view.h - the quantviz window contents as something any Nuklear program can draw.
 *
 * The view owns the open model and the selection. It never opens a window, loads a
 * font or touches a graphics API: the host passes its own nk_context, between its own
 * nk_begin() and nk_end().
 *
 *   qv_view *v = qv_view_new();
 *   qv_view_open(v, "model.llamafile", "", "", msg, sizeof msg);
 *   ...every frame...
 *   if (nk_begin(ctx, "model", bounds, flags)) qv_view_draw(v, ctx);
 *   nk_end(ctx);
 *
 * Link quantviz::view: it carries the NK_INCLUDE_* definitions, which change
 * Nuklear's struct layouts and so must be the same in the host and in the view.
 * Draw from one thread at a time.
 */
#ifndef QV_VIEW_H
#define QV_VIEW_H
#include "quantviz/gguf.h"

#ifdef __cplusplus
extern "C" {
#endif

struct nk_context;
typedef struct qv_view qv_view;

enum {
  QV_TAB_LAYERS,
  QV_TAB_MATRIX,
  QV_TAB_TENSORS,
  QV_TAB_GRID,
  QV_TAB_BITS,
  QV_TAB_SNAP,
  QV_TAB_COUNT
};
extern const char *const qv_tab_name[QV_TAB_COUNT]; /* "layers", "matrix", ... */

qv_view *qv_view_new(void); /* NULL when out of memory */
void qv_view_free(qv_view *v);

/* The view's model. After adding files to it directly, call qv_view_changed(). */
qv_model *qv_view_model(qv_view *v);
void qv_view_changed(qv_view *v);

/* qv_open() into this view, as its own Open button does. */
int qv_view_open(qv_view *v, const char *path, const char *offset, const char *type, char *msg,
                 size_t msglen);

void qv_view_set_tab(qv_view *v, int tab);
int qv_view_tab(const qv_view *v);
void qv_view_set_filter(qv_view *v, const char *substring);
void qv_view_set_tables(qv_view *v, int count_lookup_tables);
void qv_view_set_scale(qv_view *v, float multiplier); /* the snap tab's slider */
/* Select by name (NULL: the first tensor stored on a codebook), block and group. */
void qv_view_select(qv_view *v, const char *tensor, long long block, int group);

/* Fill the current Nuklear window. */
void qv_view_draw(qv_view *v, struct nk_context *ctx);

#ifdef __cplusplus
}
#endif

#endif
