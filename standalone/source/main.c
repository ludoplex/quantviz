/* quantviz - the standalone program: a window around quantviz::view.
 *
 * One Cosmopolitan APE. Window, input and GL come from cosmo-sokol (runtime
 * dispatch over its Linux/X11, Windows and macOS backends).
 */
#define SOKOL_GLCORE
#define SOKOL_NO_ENTRY
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"

/* the NK_INCLUDE_* set comes from quantviz::view */
#define NK_IMPLEMENTATION
#include "nuklear.h"
#define SOKOL_NUKLEAR_IMPL
#include <cosmo.h>
#include <stdio.h>
#include <stdlib.h>

#include "cli.h"
#include "libc/dce.h"
#include "libc/nt/dll.h"
#include "libc/nt/thunk/msabi.h"
#include "quantviz/report.h"
#include "quantviz/view.h"
#include "util/sokol_nuklear.h"
#include "win32_tweaks.h"
#include "win_exceptions.h"

extern void glReadPixels(int x, int y, int w, int h, unsigned fmt, unsigned type, void *px);

static struct {
  qv_view *view;
  cli_opts o;
  int frame;
  float ui_scale;
  sg_pass_action pass;
} app;

/* glReadPixels from cosmo-sokol's shim is the Linux one (libGL via cosmo_dlopen),
 * which is never loaded on Windows. There, take it from opengl32.dll the way
 * sokol_gfx does: GL 1.1 entry points are plain DLL exports, so GetProcAddress
 * (wglGetProcAddress returns NULL for them), called with the Microsoft ABI. */
typedef void __msabi (*nt_glReadPixels_f)(int, int, int, int, unsigned, unsigned, void *);
static int read_pixels(int w, int h, void *px) {
  if (IsWindows()) {
    static nt_glReadPixels_f f;
    if (!f) {
      int64_t dll = LoadLibraryA("opengl32.dll");
      if (dll) f = (nt_glReadPixels_f)GetProcAddress(dll, "glReadPixels");
    }
    if (!f) return -1;
    f(0, 0, w, h, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, px);
    return 0;
  }
  if (IsLinux()) {
    glReadPixels(0, 0, w, h, 0x1908, 0x1401, px);
    return 0;
  }
  return -1; /* macOS backend is a stub */
}

static void save_shot(const char *path) {
  int w = sapp_width(), h = sapp_height();
  unsigned char *px = malloc((size_t)w * h * 4);
  if (!px || read_pixels(w, h, px)) {
    fprintf(stderr, "quantviz: --shot: cannot read the framebuffer on this platform\n");
    free(px);
    return;
  }
  FILE *f = fopen(path, "wb");
  if (f) {
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; y--)
      for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f);
    fclose(f);
    fprintf(stderr, "quantviz: wrote %s (%dx%d)\n", path, w, h);
  }
  free(px);
}

static void init(void) {
  sg_setup(&(sg_desc){.environment = sglue_environment(), .logger.func = slog_func});
  snk_setup(&(snk_desc_t){.dpi_scale = sapp_dpi_scale() * app.ui_scale,
                          .max_vertices = 65535,
                          .logger.func = slog_func});
  app.pass = (sg_pass_action){
      .colors[0] = {.load_action = SG_LOADACTION_CLEAR, .clear_value = {0.08f, 0.08f, 0.09f, 1}}};
}

static void frame(void) {
  struct nk_context *ctx = snk_new_frame();
  float k = sapp_dpi_scale() * app.ui_scale;
  struct nk_rect all = nk_rect(0, 0, sapp_widthf() / k, sapp_heightf() / k);
  nk_window_set_bounds(ctx, "quantviz", all);
  if (nk_begin(ctx, "quantviz", all, NK_WINDOW_NO_SCROLLBAR)) qv_view_draw(app.view, ctx);
  nk_end(ctx);
  sg_begin_pass(&(sg_pass){.action = app.pass, .swapchain = sglue_swapchain()});
  snk_render(sapp_width(), sapp_height());
  sg_end_pass();
  sg_commit();
  if (app.o.shot && ++app.frame == 6) {
    save_shot(app.o.shot);
    sapp_request_quit();
  }
}

static void cleanup(void) {
  snk_shutdown();
  sg_shutdown();
}

static void event(const sapp_event *ev) {
  static int dbg = -1;
  if (dbg < 0) dbg = getenv("QUANTVIZ_DEBUG_INPUT") != 0; /* log clicks to stderr */
  if (dbg && (ev->type == SAPP_EVENTTYPE_MOUSE_DOWN || ev->type == SAPP_EVENTTYPE_MOUSE_UP))
    fprintf(stderr, "INPUT frame=%llu %s btn=%d at %.0f,%.0f tab=%d\n",
            (unsigned long long)ev->frame_count,
            ev->type == SAPP_EVENTTYPE_MOUSE_DOWN ? "down" : "up", ev->mouse_button, ev->mouse_x,
            ev->mouse_y, qv_view_tab(app.view));
  snk_handle_event(ev);
  /* sokol_nuklear has no mapping for Home and End; queue them where it queues the other keys */
  if (ev->key_code == SAPP_KEYCODE_HOME || ev->key_code == SAPP_KEYCODE_END) {
    enum nk_keys key = ev->key_code == SAPP_KEYCODE_HOME ? NK_KEY_TEXT_START : NK_KEY_TEXT_END;
    if (ev->type == SAPP_EVENTTYPE_KEY_DOWN) _snuklear.keys_down[key] = true;
    if (ev->type == SAPP_EVENTTYPE_KEY_UP) _snuklear.keys_up[key] = true;
  }
}

static float env_float(const char *name, float fallback) {
  const char *s = getenv(name);
  return s && atof(s) > 0 ? (float)atof(s) : fallback;
}

int main(int argc, char *argv[]) {
  win_exceptions_init();
  ShowCrashReports();
  if (!(app.view = qv_view_new())) return 1;
  qv_model *m = qv_view_model(app.view);
  if (cli_parse(argc, argv, m, &app.o)) return 2;
  if (app.o.selftest) return win_exceptions_selftest(stdout) || qv_selftest(stdout);
  if (app.o.dump) {
    qv_report(stdout, m, app.o.filter, app.o.tensor, app.o.block, app.o.group);
    return 0;
  }
  app.ui_scale = env_float("QUANTVIZ_SCALE", 1);
  qv_view_set_filter(app.view, app.o.filter);
  qv_view_set_tables(app.view, app.o.include_tables);
  qv_view_set_tab(app.view, app.o.tab);
  qv_view_set_scale(app.view, env_float("QUANTVIZ_SCALE_MUL", 1));
  if (m->n_tensors) qv_view_select(app.view, app.o.tensor, app.o.block, app.o.group);
  if (IsWindows() && !app.o.shot) win32_tweaks_hide_console();
  sapp_run(&(sapp_desc){
      .init_cb = init,
      .frame_cb = frame,
      .cleanup_cb = cleanup,
      .event_cb = event,
      .width = app.o.width,
      .height = app.o.height,
      .window_title = "quantviz",
      .icon.sokol_default = true,
      .logger.func = slog_func,
  });
  qv_view_free(app.view);
  return 0;
}
