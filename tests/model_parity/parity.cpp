// Runs the exported C model (ir_model.h + ir_features.h) on every frame of the dataset and
// compares it with scikit-learn's predict_proba (written by run_parity.py).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include "../../firmware/Sensor_Node/ir_features.h"
#include "../../firmware/Sensor_Node/ir_model.h"
int main(int argc, char** argv) {
  if (argc != 3) { fprintf(stderr, "usage: parity dataset.csv sklearn_proba.bin\n"); return 2; }
  FILE* f = fopen(argv[1], "r"); FILE* pf = fopen(argv[2], "rb");
  if (!f || !pf) { perror("open"); return 2; }
  static char line[20000]; double grid[768]; float x[9], p[3], sp[3]; long n = 0, diff = 0; float worst = 0;
  while (fgets(line, sizeof line, f)) {
    char* s = line; strtol(s, &s, 10);
    for (int i = 0; i < 768; i++) { s++; grid[i] = strtod(s, &s); }
    irFeatures(grid, x); int c = irPredict(x, p);
    if (fread(sp, 4, 3, pf) != 3) break;
    int sc = 0; for (int k = 1; k < 3; k++) if (sp[k] > sp[sc]) sc = k;
    if (c != sc) diff++;
    for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(p[k] - sp[k]));
    n++;
  }
  printf("frames %ld  class differences vs scikit-learn: %ld  largest probability gap: %.6f\n", n, diff, worst);
  return diff != 0;
}
