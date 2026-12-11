/* Build tool: pe_stack FILE BYTES sets SizeOfStackReserve in a Windows executable's header.
 *
 * Windows gives this much stack to every thread that is created without a size of its own, such as
 * the shader compiler threads of OpenGL drivers. Cosmopolitan's linker script fixes it at 64 KB;
 * NVIDIA's compiler overflows that. Microsoft's linker uses 1 MB. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PE_OFFSET_AT = 0x3c, OPTIONAL_HEADER = 24, PE32_PLUS = 0x20b, STACK_RESERVE = 72 };

static int fail(const char *path, const char *why) {
  fprintf(stderr, "pe_stack: %s: %s\n", path, why);
  return 1;
}

int main(int argc, char **argv) {
  uint64_t bytes = argc == 3 ? strtoull(argv[2], NULL, 0) : 0;
  if (!bytes || bytes % 4096) {
    fprintf(stderr, "usage: pe_stack FILE BYTES (a multiple of 4096)\n");
    return 2;
  }
  FILE *f = fopen(argv[1], "r+b");
  if (!f) return fail(argv[1], "cannot open");
  uint32_t pe = 0;
  uint16_t magic = 0;
  char mz[2] = {0}, sig[4] = {0};
  int ok = fread(mz, 2, 1, f) == 1 && !memcmp(mz, "MZ", 2) && !fseek(f, PE_OFFSET_AT, SEEK_SET)
           && fread(&pe, 4, 1, f) == 1 && !fseek(f, pe, SEEK_SET) && fread(sig, 4, 1, f) == 1
           && !memcmp(sig, "PE\0\0", 4) && !fseek(f, pe + OPTIONAL_HEADER, SEEK_SET)
           && fread(&magic, 2, 1, f) == 1 && magic == PE32_PLUS;
  if (!ok) {
    fclose(f);
    return fail(argv[1], "not a 64-bit Windows executable");
  }
  ok = !fseek(f, pe + OPTIONAL_HEADER + STACK_RESERVE, SEEK_SET) && fwrite(&bytes, 8, 1, f) == 1;
  if (fclose(f) || !ok) return fail(argv[1], "cannot write");
  return 0;
}
