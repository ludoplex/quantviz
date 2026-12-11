// Draws the view the way a host application would: a plain nk_context, no window system.
#include <doctest/doctest.h>
#define NK_IMPLEMENTATION
#include <nuklear.h>
#include <quantviz/qformat.h>
#include <quantviz/view.h>

#include <string>

#include "fixtures.h"

using namespace fixtures;

namespace {
  float glyphs(nk_handle, float height, const char*, int len) { return height * 0.5f * len; }

  void fontQuery(nk_handle, float height, nk_user_font_glyph* g, nk_rune, nk_rune) {
    *g = nk_user_font_glyph{};
    g->width = height * 0.5f;
    g->height = height;
    g->xadvance = g->width;
  }

  class Host {
  public:
    Host() {
      font_.height = 13;
      font_.width = glyphs;
      font_.query = fontQuery;
      nk_init_default(&ctx, &font_);
      nk_buffer_init_default(&commands_);
      nk_buffer_init_default(&vertices_);
      nk_buffer_init_default(&elements_);
    }
    ~Host() {
      nk_buffer_free(&commands_);
      nk_buffer_free(&vertices_);
      nk_buffer_free(&elements_);
      nk_free(&ctx);
    }

    void input(int x, int y, bool down) {
      nk_input_begin(&ctx);
      nk_input_motion(&ctx, x, y);
      nk_input_button(&ctx, NK_BUTTON_LEFT, x, y, down);
      nk_input_end(&ctx);
    }

    // Returns the number of vertices one frame needs.
    std::size_t frame(qv_view* v) {
      struct nk_rect all = nk_rect(0, 0, 1600, 1000);
      if (nk_begin(&ctx, "host", all, NK_WINDOW_NO_SCROLLBAR)) qv_view_draw(v, &ctx);
      nk_end(&ctx);
      static const nk_draw_vertex_layout_element layout[]
          = {{NK_VERTEX_POSITION, NK_FORMAT_FLOAT, 0},
             {NK_VERTEX_TEXCOORD, NK_FORMAT_FLOAT, 8},
             {NK_VERTEX_COLOR, NK_FORMAT_R8G8B8A8, 16},
             {NK_VERTEX_LAYOUT_END}};
      nk_convert_config c{};
      c.vertex_layout = layout;
      c.vertex_size = 20;
      c.vertex_alignment = 4;
      c.circle_segment_count = c.curve_segment_count = c.arc_segment_count = 22;
      c.global_alpha = 1;
      c.shape_AA = c.line_AA = NK_ANTI_ALIASING_ON;
      nk_buffer_clear(&commands_);
      nk_buffer_clear(&vertices_);
      nk_buffer_clear(&elements_);
      CHECK(nk_convert(&ctx, &commands_, &vertices_, &elements_, &c) == NK_CONVERT_SUCCESS);
      nk_clear(&ctx);
      return vertices_.needed / c.vertex_size;
    }

    nk_context ctx{};

  private:
    nk_user_font font_{};
    nk_buffer commands_{}, vertices_{}, elements_{};
  };
}  // namespace

TEST_CASE("every tab draws in a bare Nuklear context") {
  File f("view.llamafile", zip({{"model.gguf", smallModel()}}, "MZ"));
  qv_view* v = qv_view_new();
  REQUIRE(v);
  Host host;
  for (int tab = 0; tab < QV_TAB_COUNT; tab++) {  // nothing open yet
    qv_view_set_tab(v, tab);
    host.frame(v);
  }

  char msg[512];
  REQUIRE(qv_view_open(v, f.path(), "", "", msg, sizeof msg) == 0);
  for (int tab = 0; tab < QV_TAB_COUNT; tab++) {
    CAPTURE(qv_tab_name[tab]);
    qv_view_set_tab(v, tab);
    host.frame(v);
    std::size_t n = host.frame(v);
    CHECK(n > 500);
    CHECK(n < 65536);  // hosts commonly draw with 16-bit indices
  }

  // an unsupported open reports and keeps the model
  CHECK(qv_view_open(v, "does-not-exist.gguf", "", "", msg, sizeof msg) == -1);
  CHECK(qv_view_model(v)->n_tensors == 5);
  qv_view_free(v);
}

TEST_CASE("two views in one context stay independent") {
  File a("a.gguf", smallModel("first")), b("b.gguf", smallModel("second"));
  qv_view *x = qv_view_new(), *y = qv_view_new();
  char msg[512];
  REQUIRE(qv_view_open(x, a.path(), "", "", msg, sizeof msg) == 0);
  REQUIRE(qv_view_open(y, b.path(), "", "", msg, sizeof msg) == 0);
  qv_view_set_tab(x, QV_TAB_BITS);
  qv_view_set_tab(y, QV_TAB_SNAP);
  Host host;
  host.frame(x);
  host.frame(y);
  CHECK(std::string(qv_view_model(x)->arch) == "first");
  CHECK(std::string(qv_view_model(y)->arch) == "second");
  CHECK(qv_view_tab(x) == QV_TAB_BITS);
  CHECK(qv_view_tab(y) == QV_TAB_SNAP);
  qv_view_free(x);
  qv_view_free(y);
}

TEST_CASE("a click on a tab selects it") {
  File f("click.gguf", smallModel());
  qv_view* v = qv_view_new();
  char msg[512];
  REQUIRE(qv_view_open(v, f.path(), "", "", msg, sizeof msg) == 0);
  Host host;
  host.frame(v);
  for (bool down : {true, false}) {  // the last of six equal columns, fourth row
    host.input(1500, 105, down);
    host.frame(v);
  }
  CHECK(qv_view_tab(v) == QV_TAB_SNAP);
  qv_view_free(v);
}

TEST_CASE("out-of-range selections are clamped") {
  File f("clamp.gguf", smallModel());
  qv_view* v = qv_view_new();
  char msg[512];
  REQUIRE(qv_view_open(v, f.path(), "", "", msg, sizeof msg) == 0);
  Host host;
  qv_view_select(v, "blk.0.ffn_down", 1LL << 60, 1 << 30);
  for (int tab = 0; tab < QV_TAB_COUNT; tab++) {
    qv_view_set_tab(v, tab);
    host.frame(v);
  }
  qv_view_select(v, "blk.1.attn_q", -5, -5);
  for (int tab = 0; tab < QV_TAB_COUNT; tab++) {
    qv_view_set_tab(v, tab);
    host.frame(v);
  }
  qv_view_free(v);
}

TEST_CASE("every type draws, whether or not its blocks can be decoded") {
  for (int type = 0; type < 64; type++) {
    const qv_type_info* ti = qv_type(type);
    if (!ti) continue;
    CAPTURE(ti->name);
    Bytes data(static_cast<std::size_t>(ti->bytes) * 3, '\0');
    for (std::size_t i = 0; i < data.size(); i++) data[i] = static_cast<char>(i * 73 + type);
    File f("type.gguf", gguf({{"blk.0.x",
                               static_cast<std::uint32_t>(type),
                               {static_cast<std::uint64_t>(ti->blk) * 3},
                               data}}));
    qv_view* v = qv_view_new();
    char msg[512];
    REQUIRE(qv_view_open(v, f.path(), "", "", msg, sizeof msg) == 0);
    qv_view_select(v, "blk.0.x", 2, 31);
    Host host;
    for (int tab = 0; tab < QV_TAB_COUNT; tab++) {
      qv_view_set_tab(v, tab);
      CHECK(host.frame(v) < 65536);
    }
    qv_view_free(v);
  }
}

TEST_CASE("blocks whose scale is zero, negative, infinite or NaN still draw") {
  // the first two bytes of these blocks are the fp16 scale; an all-zero block is common in practice
  for (std::uint16_t scale : {0x0000, 0x8000, 0xbc00, 0x7c00, 0xfc00, 0x7e00}) {
    for (int type : {16, 17, 22, 19, 29, 20, 8}) {
      CAPTURE(scale);
      CAPTURE(type);
      const qv_type_info* ti = qv_type(type);
      Bytes data(static_cast<std::size_t>(ti->bytes), scale ? '\x5a' : '\0');
      std::memcpy(&data[0], &scale, sizeof scale);
      File f("scale.gguf", gguf({{"blk.0.x",
                                  static_cast<std::uint32_t>(type),
                                  {static_cast<std::uint64_t>(ti->blk)},
                                  data}}));
      qv_view* v = qv_view_new();
      char msg[512];
      REQUIRE(qv_view_open(v, f.path(), "", "", msg, sizeof msg) == 0);
      Host host;
      for (int tab = 0; tab < QV_TAB_COUNT; tab++) {
        qv_view_set_tab(v, tab);
        host.frame(v);
      }
      qv_view_free(v);
    }
  }
}
