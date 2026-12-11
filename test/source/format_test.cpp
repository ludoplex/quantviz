#include <doctest/doctest.h>
#include <quantviz/open.h>
#include <quantviz/qformat.h>
#include <quantviz/report.h>
#include <quantviz/stats.h>

#include <cmath>
#include <string>

#include "fixtures.h"

using namespace fixtures;

TEST_CASE("the checks shipped in the binary pass") {
  std::FILE* out = std::tmpfile();
  REQUIRE(out);
  CHECK(qv_selftest(out) == 0);
  std::fclose(out);
}

TEST_CASE("type names and ids") {
  CHECK(qv_type_by_name("iq2_xxs") == 16);
  CHECK(qv_type_by_name("16") == 16);
  CHECK(qv_type_by_name("16x") == -1);
  CHECK(qv_type_by_name("99999999999999") == -1);
  CHECK(qv_bpw(qv_type(16)) == doctest::Approx(2.0625));
  CHECK(qv_type(1000) == nullptr);
}

TEST_CASE("statistics are weighted by parameters and leave lookup tables out") {
  File f("stats.gguf", smallModel());
  qv_model m{};
  char msg[256];
  REQUIRE(qv_open_gguf(&m, f.path(), 0, 1, msg, sizeof msg) == 0);

  qv_stats s;
  qv_stats_compute(&m, "", 0, &s);
  CHECK(s.n_layers == 2);
  CHECK(s.n_roles == 2);
  CHECK(s.total.params == 1280);
  // (3 * 66 + 210 + 144) bytes * 8 / 1280 weights
  CHECK(s.total.mean_bpw == doctest::Approx(3.45));
  CHECK(s.total.median_bpw == doctest::Approx(2.0625));
  CHECK(s.total.mode_bpw == doctest::Approx(2.0625));
  qv_stats_free(&s);

  qv_stats_compute(&m, "", 1, &s);
  CHECK(s.total.params == 1312);
  qv_stats_free(&s);

  qv_stats_compute(&m, "attn_q", 0, &s);
  CHECK(s.total.n_tensors == 2);
  qv_stats_free(&s);
  qv_model_free(&m);
}

TEST_CASE("snapping reports when there is nothing to snap to") {
  const float x[8] = {1, -1, 1, 1, 1, 1, 1, 1}, zeros[8] = {};
  const float bad[8] = {1, NAN, 1, 1, 1, 1, 1, 1};
  qv_cand c[8];
  CHECK(qv_snap8(QV_GRID_IQ2XXS, x, 0.05f, c, 8) == 8);
  for (int kind : {QV_GRID_IQ2XXS, QV_GRID_IQ2XS, QV_GRID_IQ2S, QV_GRID_IQ1S}) {
    for (float scale : {0.0f, -1.0f, INFINITY, -INFINITY, NAN})
      CHECK(qv_snap8(kind, x, scale, c, 8) == 0);
    CHECK(qv_snap8(kind, zeros, 0, c, 8) == 0);
    CHECK(qv_snap8(kind, bad, 1, c, 8) == 0);
  }
  CHECK(qv_snap8(QV_GRID_IQ4NL, x, 1, c, 8) == 0);
}

TEST_CASE("codebook lookups outside the table return 0") {
  for (int kind = -1; kind <= QV_GRID_COUNT; kind++)
    for (int i : {-1, 2048, 1 << 30}) CHECK(qv_grid_coord(kind, i, 0) == 0);
  CHECK(qv_grid_coord(QV_GRID_IQ2XXS, 0, 8) == 0);
  CHECK(qv_grid_coord(QV_GRID_IQ2XXS, 0, 0) == 8);
}
