// Builds small GGUF files and zip archives in memory, so the tests need no model downloads.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace fixtures {

  using Bytes = std::string;

  template <typename T> void put(Bytes& out, T value) {
    char raw[sizeof(T)];
    std::memcpy(raw, &value, sizeof raw);
    out.append(raw, sizeof raw);
  }

  inline void putString(Bytes& out, const Bytes& s) {
    put<std::uint64_t>(out, s.size());
    out += s;
  }

  struct Tensor {
    Bytes name;
    std::uint32_t type;
    std::vector<std::uint64_t> dims;
    Bytes data;
  };

  inline Bytes gguf(const std::vector<Tensor>& tensors, const Bytes& arch = "test") {
    Bytes out = "GGUF";
    put<std::uint32_t>(out, 3);
    put<std::uint64_t>(out, tensors.size());
    put<std::uint64_t>(out, 1);
    putString(out, "general.architecture");
    put<std::uint32_t>(out, 8);
    putString(out, arch);
    Bytes data;
    for (const auto& t : tensors) {
      putString(out, t.name);
      put<std::uint32_t>(out, static_cast<std::uint32_t>(t.dims.size()));
      for (auto d : t.dims) put<std::uint64_t>(out, d);
      put<std::uint32_t>(out, t.type);
      put<std::uint64_t>(out, data.size());
      data += t.data;
      data.resize((data.size() + 31) / 32 * 32);
    }
    out.resize((out.size() + 31) / 32 * 32);
    return out + data;
  }

  // One 256-weight IQ2_XXS block with scale 1.0 and varied grid indices.
  inline Bytes iq2xxsBlock(int seed = 5) {
    Bytes b(66, '\0');
    b[1] = 0x3c;
    for (int ib = 0; ib < 8; ib++) {
      for (int l = 0; l < 4; l++) b[2 + 8 * ib + l] = static_cast<char>(37 * ib + 11 * l + seed);
      std::uint32_t aux
          = (static_cast<std::uint32_t>(ib * 2) << 28) | ((0x2a5u * (ib + 1)) & 0x0fffffffu);
      std::memcpy(&b[6 + 8 * ib], &aux, 4);
    }
    return b;
  }

  // A two-layer model that mixes a codebook type, a K-quant and a lookup table.
  inline Bytes smallModel(const Bytes& arch = "test") {
    return gguf({{"token_embd.weight", 0, {8, 4}, Bytes(128, '\0')},
                 {"blk.0.ffn_down.weight", 16, {256, 2}, iq2xxsBlock(5) + iq2xxsBlock(9)},
                 {"blk.0.attn_q.weight", 14, {256, 1}, Bytes(210, '\x21')},
                 {"blk.1.ffn_down.weight", 16, {256, 1}, iq2xxsBlock(7)},
                 {"blk.1.attn_q.weight", 12, {256, 1}, Bytes(144, '\x21')}},
                arch);
  }

  struct Entry {
    Bytes name, data;
    std::uint16_t method = 0;
  };

  // An archive with `prefix` in front, as a llamafile has its executable. With zip64, sizes and
  // offsets are moved to 64-bit extra fields the way archives over 4 GB store them.
  inline Bytes zip(const std::vector<Entry>& entries, const Bytes& prefix = "",
                   bool zip64 = false) {
    Bytes out = prefix, dir;
    for (const auto& e : entries) {
      std::uint64_t at = out.size(), size = e.data.size();
      std::uint32_t size32 = zip64 ? 0xffffffffu : static_cast<std::uint32_t>(size);
      put<std::uint32_t>(out, 0x04034b50);
      put<std::uint16_t>(out, 45);
      put<std::uint16_t>(out, 0);
      put<std::uint16_t>(out, e.method);
      put<std::uint32_t>(out, 0);
      put<std::uint32_t>(out, 0);
      put<std::uint32_t>(out, size32);
      put<std::uint32_t>(out, size32);
      put<std::uint16_t>(out, static_cast<std::uint16_t>(e.name.size()));
      put<std::uint16_t>(out, 7);  // the local extra field may differ from the central one
      out += e.name + Bytes("\xfe\xca\x03\x00xyz", 7) + e.data;

      Bytes extra;
      if (zip64) {
        put<std::uint16_t>(extra, 1);
        put<std::uint16_t>(extra, 24);
        put<std::uint64_t>(extra, size);
        put<std::uint64_t>(extra, size);
        put<std::uint64_t>(extra, at);
      }
      put<std::uint32_t>(dir, 0x02014b50);
      put<std::uint16_t>(dir, 45);
      put<std::uint16_t>(dir, 45);
      put<std::uint16_t>(dir, 0);
      put<std::uint16_t>(dir, e.method);
      put<std::uint32_t>(dir, 0);
      put<std::uint32_t>(dir, 0);
      put<std::uint32_t>(dir, size32);
      put<std::uint32_t>(dir, size32);
      put<std::uint16_t>(dir, static_cast<std::uint16_t>(e.name.size()));
      put<std::uint16_t>(dir, static_cast<std::uint16_t>(extra.size()));
      put<std::uint16_t>(dir, 0);
      put<std::uint16_t>(dir, 0);
      put<std::uint16_t>(dir, 0);
      put<std::uint32_t>(dir, 0);
      put<std::uint32_t>(dir, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(at));
      dir += e.name + extra;
    }
    std::uint64_t dirAt = out.size();
    out += dir;
    if (zip64) {
      std::uint64_t endAt = out.size();
      put<std::uint32_t>(out, 0x06064b50);
      put<std::uint64_t>(out, 44);
      put<std::uint16_t>(out, 45);
      put<std::uint16_t>(out, 45);
      put<std::uint32_t>(out, 0);
      put<std::uint32_t>(out, 0);
      put<std::uint64_t>(out, entries.size());
      put<std::uint64_t>(out, entries.size());
      put<std::uint64_t>(out, dir.size());
      put<std::uint64_t>(out, dirAt);
      put<std::uint32_t>(out, 0x07064b50);
      put<std::uint32_t>(out, 0);
      put<std::uint64_t>(out, endAt);
      put<std::uint32_t>(out, 1);
    }
    put<std::uint32_t>(out, 0x06054b50);
    put<std::uint32_t>(out, 0);
    put<std::uint16_t>(out, static_cast<std::uint16_t>(entries.size()));
    put<std::uint16_t>(out, static_cast<std::uint16_t>(entries.size()));
    put<std::uint32_t>(out, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(dir.size()));
    put<std::uint32_t>(out, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(dirAt));
    put<std::uint16_t>(out, 0);
    return out;
  }

  // A file in the working directory that is removed at the end of the test.
  class File {
  public:
    File(std::string name, const Bytes& content) : path_("quantviz_test_" + std::move(name)) {
      std::FILE* f = std::fopen(path_.c_str(), "wb");
      std::fwrite(content.data(), 1, content.size(), f);
      std::fclose(f);
    }
    ~File() { std::remove(path_.c_str()); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    const char* path() const { return path_.c_str(); }

  private:
    std::string path_;
  };

}  // namespace fixtures
