/* selftest.c - fixed-vector checks that also run inside the shipped binary, on any OS. */
#include <string.h>

#include "quantviz/qformat.h"
#include "quantviz/report.h"

int qv_selftest(FILE *out) {
  int bad = 0;
  qv_bit bits[2048];
  int ids[] = {16, 17, 22, 19, 29, 20, 8, 12, 13, 14};
  for (size_t k = 0; k < sizeof ids / sizeof *ids; k++) {
    const qv_type_info *ti = qv_type(ids[k]);
    int n = qv_block_layout(ids[k], bits, 2048), pad = 0, grp_bits[QV_MAX_GROUPS] = {0};
    for (int i = 0; i < n; i++) {
      if (bits[i].field == QV_F_PAD) pad++;
      if (bits[i].group >= 0) grp_bits[bits[i].group]++;
    }
    fprintf(out, "layout %-8s %4d bits, %d unassigned, bits per group:", ti->name, n, pad);
    for (int g = 0; g < 4; g++) fprintf(out, " %d", grp_bits[g]);
    fprintf(out, "\n");
    if (n != ti->bytes * 8 || pad) bad++;
  }
  /* a known IQ2_XXS block: every group must re-snap to its own index at distance 0 */
  uint8_t blk[66] = {0x00, 0x3c}; /* d = 1.0 */
  for (int ib = 0; ib < 8; ib++) {
    for (int l = 0; l < 4; l++) blk[2 + 8 * ib + l] = (uint8_t)(37 * ib + 11 * l + 5);
    uint32_t aux = ((uint32_t)(ib * 2) << 28) | ((uint32_t)(0x2a5u * (ib + 1)) & 0x0fffffff);
    memcpy(blk + 6 + 8 * ib, &aux, 4);
  }
  qv_block b;
  qv_decode_block(16, blk, &b);
  for (int g = 0; g < 32; g++) {
    qv_cand c = {-1, 0, 0, 0};
    qv_snap8(QV_GRID_IQ2XXS, b.g[g].w, b.g[g].scale, &c, 1);
    if (c.index != b.g[g].grid_index || c.dist2 > 1e-6f || c.neg != b.g[g].neg) {
      fprintf(out, "snap mismatch g%d: idx %d vs %d, dist %g\n", g, c.index, b.g[g].grid_index,
              c.dist2);
      bad++;
    }
  }
  fprintf(out, "iq2_xxs decode/snap round trip: %s\n", bad ? "FAIL" : "ok");
  fprintf(out, "selftest: %s\n", bad ? "FAIL" : "PASS");
  return bad;
}
