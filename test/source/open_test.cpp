#include <doctest/doctest.h>
#include <quantviz/open.h>
#include <quantviz/zip.h>

#include <string>

#include "fixtures.h"

using namespace fixtures;

namespace {
  struct Model {
    qv_model m{};
    char msg[1024] = "";
    ~Model() { qv_model_free(&m); }
    int open(const std::string& spec, std::uint64_t at = 0) {
      return qv_open_gguf(&m, spec.c_str(), at, 1, msg, sizeof msg);
    }
    std::string message() const { return msg; }
  };

  void checkSmallModel(const Model& f) {
    REQUIRE(f.m.n_tensors == 5);
    CHECK(f.m.n_layers == 2);
    const qv_tensor& t = f.m.tensors[1];
    CHECK(std::string(t.name) == "blk.0.ffn_down.weight");
    CHECK(t.present);
    char block[66];
    REQUIRE(qv_tensor_read(&f.m, &t, 66, block, sizeof block) == 66);
    CHECK(std::string(block, sizeof block) == iq2xxsBlock(9));
  }
}  // namespace

TEST_CASE("a plain GGUF opens") {
  File f("plain.gguf", smallModel());
  Model x;
  REQUIRE(x.open(f.path()) == 0);
  CHECK(x.message().empty());
  CHECK(std::string(x.m.arch) == "test");
  checkSmallModel(x);
}

TEST_CASE("a GGUF at a byte offset opens, aligned from its own start") {
  File f("offset.bin", Bytes(1001, 'x') + smallModel());
  Model x;
  REQUIRE(x.open(f.path(), 1001) == 0);
  checkSmallModel(x);
}

TEST_CASE("the model inside a llamafile opens in place") {
  for (bool zip64 : {false, true}) {
    CAPTURE(zip64);
    File f("one.llamafile", zip({{".args", "-m\nmodel.gguf\n"}, {"model.gguf", smallModel()}},
                                Bytes(777, 'M'), zip64));
    Model x;
    REQUIRE(x.open(f.path()) == 0);
    CHECK(x.message().empty());
    checkSmallModel(x);
    // reads stop at the entry, not at the end of the archive
    CHECK(x.m.files[0].size - x.m.files[0].base == smallModel().size());
  }
}

TEST_CASE("an archive with several models opens the largest and names the rest") {
  File f("two.llamafile", zip({{"mmproj.gguf", gguf({}, "clip")}, {"model.gguf", smallModel()}}));
  Model x;
  REQUIRE(x.open(f.path()) == 0);
  CHECK(std::string(x.m.arch) == "test");
  CHECK(x.message().find("mmproj.gguf") != std::string::npos);

  Model byName;
  REQUIRE(byName.open(std::string(f.path()) + "@mmproj.gguf") == 0);
  CHECK(std::string(byName.m.arch) == "clip");
  CHECK(byName.message().empty());

  Model missing;
  CHECK(missing.open(std::string(f.path()) + "@other.gguf") == -1);
  CHECK(missing.message().find("other.gguf") != std::string::npos);
}

TEST_CASE("a file whose own name contains @ is not split") {
  File f("a@b.gguf", smallModel());
  Model x;
  CHECK(x.open(f.path()) == 0);
}

TEST_CASE("archives that cannot be read in place are refused") {
  Model x;
  SUBCASE("compressed weights") {
    File f("deflated.llamafile", zip({{"model.gguf", smallModel(), 8}}));
    CHECK(x.open(f.path()) == -1);
    CHECK(x.message().find("compressed") != std::string::npos);
  }
  SUBCASE("no model") {
    File f("empty.zip", zip({{"readme.txt", "hello"}}));
    CHECK(x.open(f.path()) == -1);
  }
  SUBCASE("not an archive") {
    File f("text.txt", "just some text that is long enough to hold a record");
    CHECK(x.open(f.path()) == -1);
  }
  SUBCASE("an empty file") {
    File f("zero.gguf", "");
    CHECK(x.open(f.path()) == -1);
  }
  CHECK(x.m.n_files == 0);
}

TEST_CASE("no truncation or single corrupt byte of an archive crashes the reader") {
  for (bool zip64 : {false, true}) {
    const Bytes good = zip({{"a.gguf", gguf({}, "x")}, {"b.gguf", gguf({}, "y")}}, "MZ", zip64);
    for (std::size_t i = 0; i < good.size(); i++) {
      for (int change = 0; change < 3; change++) {
        Bytes bad = good;
        if (change == 0)
          bad.resize(i);
        else
          bad[i] = static_cast<char>(change == 1 ? 0xff : bad[i] ^ 0x80);
        File f("fuzz.zip", bad);
        Model x;
        x.open(f.path());
      }
    }
  }
}

TEST_CASE("no truncation or single corrupt byte of a GGUF crashes the reader") {
  const Bytes good = smallModel();
  for (std::size_t i = 0; i < good.size(); i++) {
    for (int change = 0; change < 3; change++) {
      Bytes bad = good;
      if (change == 0)
        bad.resize(i);
      else
        bad[i] = static_cast<char>(change == 1 ? 0xff : bad[i] ^ 0x80);
      File f("fuzz.gguf", bad);
      Model x;
      if (x.open(f.path()) != 0) {
        CHECK(x.m.n_tensors == 0);
        CHECK(x.m.n_files == 0);
      }
    }
  }
}

TEST_CASE("a failed open leaves the model that was already open unchanged") {
  File good("good.gguf", smallModel());
  Bytes cut = smallModel("other");
  cut.resize(200);  // inside the tensor list
  File bad("bad.gguf", cut);
  Model x;
  REQUIRE(x.open(good.path()) == 0);
  CHECK(x.open(bad.path()) == -1);
  CHECK(x.m.n_files == 1);
  checkSmallModel(x);
}

TEST_CASE("an absurd layer number is not taken as a layer count") {
  File f("layers.gguf", gguf({{"blk.2000000000.x", 0, {1}, Bytes(4, '\0')},
                              {"blk.99999999999999999999.x", 0, {1}, Bytes(4, '\0')}}));
  Model x;
  REQUIRE(x.open(f.path()) == 0);
  CHECK(x.m.n_layers == 0);
}

TEST_CASE("raw specs") {
  qv_raw_spec r;
  char err[2048];
  auto parse = [&](const char* s) { return qv_parse_raw_spec(s, &r, err, sizeof err); };

  REQUIRE(parse("w.bin:0x40:IQ2_XXS") == 0);
  CHECK(std::string(r.path) == "w.bin");
  CHECK(r.offset == 64);
  CHECK(r.type == 16);
  CHECK(r.n_elem == 0);

  REQUIRE(parse("w.bin:0:16:512:blk.0.ffn:x") == 0);
  CHECK(r.type == 16);
  CHECK(r.n_elem == 512);
  CHECK(std::string(r.name) == "blk.0.ffn:x");

  // a Windows drive letter is part of the file name
  REQUIRE(parse("C:\\models\\tensor.bin:0:IQ2_XXS") == 0);
  CHECK(std::string(r.path) == "C:\\models\\tensor.bin");

  CHECK(parse("w.bin") == -1);
  CHECK(parse("w.bin:0") == -1);
  CHECK(parse(":0:F16") == -1);
  CHECK(parse("w.bin:zero:F16") == -1);
  CHECK(parse("w.bin:0:F16:many") == -1);
  CHECK(parse("w.bin:0:NOPE") == -1);
  CHECK(std::string(err).find("NOPE") != std::string::npos);
}
