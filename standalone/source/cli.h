/* cli.h - the command line. */
#ifndef CLI_H
#define CLI_H
#include "quantviz/gguf.h"

typedef struct {
  int dump, selftest;
  const char *shot; /* render, save the framebuffer as PPM, exit */
  int width, height;
  const char *tensor;
  long block;
  int group, tab;
  const char *filter;
  int include_tables;
} cli_opts;

/* Opens the named models into m. Returns 0, or 2 after printing the reason. */
int cli_parse(int argc, char **argv, qv_model *m, cli_opts *o);

#endif
