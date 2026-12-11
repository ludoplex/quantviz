#include <doctest/doctest.h>
#include <quantviz/open.h>
#include <quantviz/qformat.h>
#include <quantviz/report.h>
#include <quantviz/stats.h>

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
