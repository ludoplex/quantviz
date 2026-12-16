# quantviz

A single-file viewer for what an LLM's quantization actually is: which quant
types each layer is stored in, how much of the model sits at each bits-per-weight
value, the fixed 8-D codebooks that i-quants snap to, and the exact bits of one
block: where the scale, grid index and signs live.

It opens GGUF files, and the model inside a [llamafile](https://github.com/mozilla-ai/llamafile)
without extracting it, so you can look at a model before running it or while it
runs.

It is one Actually Portable Executable (`quantviz.com`) built with cosmocc: the
same file holds x86-64 and aarch64 code and starts on Linux and Windows. The GUI
is cosmo-sokol (sokol_app + sokol_gfx + Nuklear). The windowing and GL libraries
are opened at run time through `cosmo_dlopen`; nothing is linked against host
libraries. The same views are also a library, for
[use inside other programs](#inside-other-programs).

## Inputs

```
quantviz [options] MODEL [MODEL ...]
```

| option | meaning |
|---|---|
| `MODEL.gguf` | a GGUF file; a `-00001-of-0000N` name loads every shard present |
| `MODEL.llamafile` | the GGUF stored inside a llamafile, or in any zip archive. If there are several (a vision model's `mmproj`, say), the largest is opened and the others are named |
| `MODEL.llamafile@NAME.gguf` | that entry of the archive, in llamafile's own syntax |
| `--at OFFSET` | the next GGUF starts OFFSET bytes into its file (a GGUF embedded in something else) |
| `--no-split` | do not expand split shards |
| `--raw FILE:OFFSET:TYPE[:N[:NAME]]` | headerless tensor data: N weights of ggml TYPE (name or id) at byte OFFSET (`0x..` allowed); N omitted = to end of file |
| `--tensor NAME --block N --group G` | initial selection |
| `--tab layers\|matrix\|tensors\|grid\|bits\|snap` | initial tab |
| `--filter TEXT` | only tensors whose name contains TEXT |
| `--tables` | count lookup tables (`token_embd`, Engram tables) in the statistics |
| `--size WxH` | window size (default 1600x1000) |
| `--dump` | print the report to stdout instead of opening a window |
| `--shot FILE.ppm` | open the window, render, save a PPM and exit |
| `--selftest` | check the decoders and bit layouts against fixed vectors |

Files may be truncated (for example header-only copies of a 250 GB split
model). Statistics come from the headers; the block views work on whatever
data is present, and the matrix marks tensors whose data is absent with a slash.

Environment: `QUANTVIZ_SCALE` (UI scale), `QUANTVIZ_SCALE_MUL` (initial value of
the snap tab's scale slider), `QUANTVIZ_DEBUG_INPUT=1` (log every mouse press and
release to stderr with the frame number, for chasing lost clicks).

## Views

- **Layers**: a parameter-weighted histogram of bits per weight on a log axis,
  with the mean, median and mode marked. Below, one row per layer: the upper bar
  is the share of parameters in each quant type, the lower bar the share of bytes.
  By default, lookup tables (token embeddings, Engram tables) are left out of
  the counts, because a 768M-row IQ4_NL table moves the "average" without
  touching any matmul. `--tables` or the checkbox puts them back.
- **Matrix**: tensor role × layer, coloured by type. Click a cell to select it.
- **Tensors**: the full list.
- **Grid**: the codebook of the chosen i-quant (IQ2_XXS 256 points, IQ2_XS 512,
  IQ2_S 1024, IQ1_S/M 2048, IQ4_NL 16 levels) projected on its two principal
  axes, coloured by how often the selected tensor uses each point. Next to it:
  the same vectors as parallel coordinates, and the permutation-class table.
  For each multiset of coordinate values it shows how many of its orderings the
  grid keeps; a class is "closed" when all of them are kept.
- **Bits**: every bit of one block, LSB first, coloured by field (super-scale,
  grid index, signs, sub-block scale, delta; for K-quants, super-min, packed
  6-bit scale/min pairs, low and high quant bits). The selected group's own bits are
  outlined white and its sub-block scale yellow. Hover over a bit for its
  meaning; click it to select its group. Below the grid, the decode is written
  out as a formula with the resulting weights.
- **Snap**: one group of 8 weights against the grid. It shows the weights
  divided by the scale, the nearest points with squared distances, the distance
  to the nearest Voronoi wall, and the sign-parity rule. The scale slider shows
  how far the scale must move before the group lands in another cell. For tensors
  that are not on a grid (Q5_K, Q8_0, F16…), pick a target codebook. The best
  scale is then searched for each 32-weight sub-block.

## Supported types

All ggml type ids are recognised, so the statistics and bpw values cover every
type. Block decode, bit layout and snap are implemented for IQ2_XXS, IQ2_XS,
IQ2_S, IQ1_S, IQ1_M, IQ4_NL, Q8_0, Q4_K, Q5_K and Q6_K. Decodes were checked
bit-exact (max |diff| 0) against llama.cpp's gguf-py `dequantize` on IQ1_M,
IQ2_XXS, IQ2_XS, IQ4_NL, Q5_K and Q6_K tensors.

## Build

The program needs cosmocc 5.0.0 and cmake. The toolchain file fetches cosmocc to
`.cosmocc/5.0.0` with `scripts/download-cosmocc.sh` and checks the sha256 in
`cosmocc.mk`; set `COSMOCC` to use another copy of cosmocc 5.0.0:

```bash
cmake -S standalone -B build/standalone -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/cosmocc.cmake
cmake --build build/standalone
./build/standalone/quantviz.com --selftest
```

The post-build step puts this README and the third-party licences into the
binary's zip section (readable at `/zip/` from inside it).

The library and its tests need only a C11 and C++17 compiler on a POSIX system:

```bash
cmake -S test -B build/test
cmake --build build/test
ctest --test-dir build/test
```

`cmake --build build/test --target fix-format` formats the sources. It needs
`clang-format==14.0.6`, `cmake_format==0.6.11` and `pyyaml` from pip.

## Checks

There is no hosted CI. One script runs every check on your own machines:

```bash
node test/check.mjs
```

It builds the program and its tests once, as portable executables, then runs
those same two files here, under Wine if it is installed, and over ssh on the
machines you list in `~/.config/quantviz/machines.json`. On Windows machines it
can also draw every tab and check the images. The format of the list and the
options are at the top of [test/check.mjs](test/check.mjs).

## Inside other programs

| target | what it is |
|---|---|
| `quantviz::quantviz` | C library: open a model (`open.h`), composition per layer (`stats.h`), decode a block, describe its bits, snap a group to a codebook (`qformat.h`), text report (`report.h`) |
| `quantviz::view` | the six tabs, drawn into a Nuklear context that you own (`view.h`) |

The view opens no window and calls no graphics API, so any Nuklear program can
hold it as a panel:

```cmake
CPMAddPackage("gh:ludoplex/quantviz#main")
target_link_libraries(my_app quantviz::view)
```

```c
qv_view *v = qv_view_new();
char msg[512];
qv_view_open(v, "model.llamafile", "", "", msg, sizeof msg);

/* every frame */
if (nk_begin(ctx, "model", bounds, NK_WINDOW_BORDER | NK_WINDOW_TITLE)) qv_view_draw(v, ctx);
nk_end(ctx);
```

`quantviz::view` exports the `NK_INCLUDE_*` definitions it was compiled with,
because they change Nuklear's struct layouts and have to match. If your program
has its own copy of Nuklear, set `QUANTVIZ_NUKLEAR_DIR` to it. A program with
another toolkit (Dear ImGui, for example) can use `quantviz::quantviz` and draw
the data itself.

## Third party

- `third_party/cosmo-sokol`: see `README.cosmo` there (origin, local fix).
- `third_party/ggml-tables`: codebook and sign tables from llama.cpp (MIT),
  see `README.cosmo` there.

## Known limits

- Nuklear's draw list uses 16-bit indices, so one frame must stay under 65535
  vertices. Codebooks of 1024 points or more are drawn as squares instead of
  circles to stay inside that budget.
- The macOS backend in cosmo-sokol is a stub; the binary runs on Linux (X11 +
  GL) and Windows.
- On Windows, an access violation that a system DLL or driver would have caught
  itself still ends the program. Other exceptions are left to Windows (see
  `standalone/source/win_exceptions.c`).
- The library uses `pread` and GCC/Clang overflow builtins, so it does not build
  with MSVC. `quantviz.com` is the Windows version.

Made from [CosmoCppStarter-with-GUI-APE](https://github.com/ludoplex/CosmoCppStarter-with-GUI-APE).
