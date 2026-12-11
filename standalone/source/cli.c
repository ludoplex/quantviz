/* cli.c - see cli.h. */
#include "cli.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quantviz/open.h"
#include "quantviz/view.h"

static void usage(FILE *f) {
  fprintf(f,
          "quantviz - what an LLM's quantization actually is, layer by layer and bit by bit\n\n"
          "usage: quantviz [options] MODEL [MODEL ...]\n"
          "  MODEL.gguf            GGUF file; a -00001-of-0000N name loads every shard present\n"
          "  MODEL.llamafile       the GGUF inside a llamafile (or any zip that stores one)\n"
          "  MODEL.llamafile@NAME  the entry NAME of that archive\n"
          "  --at OFFSET           the next GGUF starts OFFSET bytes into its file\n"
          "  --no-split            do not expand split shards\n"
          "  --raw FILE:OFFSET:TYPE[:N[:NAME]]\n"
          "                        headerless tensor data: N weights of ggml TYPE (name or id)\n"
          "                        at byte OFFSET (0x.. allowed); N omitted = to end of file\n"
          "  --tensor NAME --block N --group G   initial selection\n"
          "  --tab layers|matrix|tensors|grid|bits|snap\n"
          "  --filter TEXT         only tensors whose name contains TEXT\n"
          "  --tables              count lookup tables (token_embd, engram) in the statistics\n"
          "  --size WxH            window size (default 1600x1000)\n"
          "  --dump                print the report to stdout instead of opening the window\n"
          "  --shot FILE.ppm       open the window, render, save it as PPM and exit\n"
          "  --selftest            check decoders and layouts against fixed vectors\n");
}

static int fail(const char *msg) {
  fprintf(stderr, "quantviz: %s\n", msg);
  return 2;
}

static int add_raw(qv_model *m, const char *spec, char *msg, size_t n) {
  qv_raw_spec r;
  return qv_parse_raw_spec(spec, &r, msg, n)
         || qv_model_add_raw(m, r.path, r.offset, r.type, r.n_elem, r.name, msg, n);
}

static int tab_by_name(const char *s) {
  int k = 0;
  while (k < QV_TAB_COUNT && strcmp(qv_tab_name[k], s)) k++;
  return k;
}

int cli_parse(int argc, char **argv, qv_model *m, cli_opts *o) {
  memset(o, 0, sizeof *o);
  o->width = 1600;
  o->height = 1000;
  uint64_t at = 0;
  int split = 1, inputs = 0;
  char msg[2048];
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    /* options without a value */
    if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
      usage(stdout);
      exit(0);
    } else if (!strcmp(a, "--no-split")) {
      split = 0;
      continue;
    } else if (!strcmp(a, "--tables")) {
      o->include_tables = 1;
      continue;
    } else if (!strcmp(a, "--dump")) {
      o->dump = 1;
      continue;
    } else if (!strcmp(a, "--selftest")) {
      o->selftest = 1;
      continue;
    } else if (a[0] != '-' || !a[1]) {
      if (qv_open_gguf(m, a, at, split, msg, sizeof msg)) return fail(msg);
      if (msg[0]) fprintf(stderr, "quantviz: %s\n", msg);
      at = 0;
      inputs++;
      continue;
    }
    /* options with one */
    static const char *const valued[] = {"--at",     "--raw",  "--tensor", "--block", "--group",
                                         "--filter", "--shot", "--size",   "--tab"};
    size_t k = 0;
    while (k < sizeof valued / sizeof *valued && strcmp(valued[k], a)) k++;
    if (k == sizeof valued / sizeof *valued) {
      fprintf(stderr, "quantviz: unknown option %s\n", a);
      usage(stderr);
      return 2;
    }
    if (++i == argc) {
      snprintf(msg, sizeof msg, "%s needs a value", a);
      return fail(msg);
    }
    char *v = argv[i];
    if (!strcmp(a, "--at")) {
      at = strtoull(v, NULL, 0);
    } else if (!strcmp(a, "--raw")) {
      if (add_raw(m, v, msg, sizeof msg)) return fail(msg);
      inputs++;
    } else if (!strcmp(a, "--tensor")) {
      o->tensor = v;
    } else if (!strcmp(a, "--block")) {
      o->block = atol(v);
    } else if (!strcmp(a, "--group")) {
      o->group = atoi(v);
    } else if (!strcmp(a, "--filter")) {
      o->filter = v;
    } else if (!strcmp(a, "--shot")) {
      o->shot = v;
    } else if (!strcmp(a, "--size")) {
      if (sscanf(v, "%dx%d", &o->width, &o->height) != 2) return fail("--size needs WxH");
    } else if ((o->tab = tab_by_name(v)) == QV_TAB_COUNT) {
      snprintf(msg, sizeof msg, "unknown tab '%s'", v);
      return fail(msg);
    }
  }
  if (!inputs && o->dump) {
    usage(stderr);
    return 2;
  }
  return 0;
}
