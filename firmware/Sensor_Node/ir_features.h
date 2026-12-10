// ir_features.h: frame rotation and the 9 features from tools/Sleep_Detection.py, in C.
// This file has no Arduino calls, so the tests compare it with Python on a PC.
// It uses double, because the Python model used float64 features.
#pragma once
#include <math.h>
#include <stdlib.h>

#define IR_ROWS 32   // after rotation (same as the Python 32 x 24 grid)
#define IR_COLS 24

// Rotate the MLX90640 frame (24 rows x 32 columns) as np.rot90 does in Python.
// Round to 2 decimals, because the training data has 2 decimals.
static void irRotate(const float* frame, double* grid) {
  for (int i = 0; i < IR_ROWS; i++)
    for (int j = 0; j < IR_COLS; j++)
      grid[i * IR_COLS + j] = round((double)frame[j * 32 + (31 - i)] * 100.0) / 100.0;
}

static int cmpDouble(const void* a, const void* b) {
  double x = *(const double*)a, y = *(const double*)b;
  return (x > y) - (x < y);
}

// The 9 features, in the same order as extract_features() in Python.
// The output is float, because the scikit-learn trees compare float32 values.
static void irFeatures(const double* grid, float out[9]) {
  static double s[IR_ROWS * IR_COLS];
  const int n = IR_ROWS * IR_COLS;
  for (int i = 0; i < n; i++) s[i] = grid[i];
  qsort(s, n, sizeof(double), cmpDouble);
  double h = 0.2 * (n - 1);                              // np.percentile(..., 20), 'linear'
  int lo = (int)h; double t = h - lo;
  double ambient = s[lo] + (s[lo + 1] - s[lo]) * t;

  double mass = 0, sy = 0, sx = 0, top = 0, bottom = 0, topMax = 0, maxD = 0, warm = 0;
  for (int r = 0; r < IR_ROWS; r++)
    for (int c = 0; c < IR_COLS; c++) {
      double v = grid[r * IR_COLS + c] - ambient;
      if (v < 0) v = 0;
      mass += v; sy += r * v; sx += c * v;
      if (r < 15) { top += v; if (v > topMax) topMax = v; } else bottom += v;
      if (v > maxD) maxD = v;
      if (v > 2.5) warm += 1;
    }
  mass += 1e-6;
  double yc = sy / mass, xc = sx / mass, vy = 0, vx = 0;
  for (int r = 0; r < IR_ROWS; r++)
    for (int c = 0; c < IR_COLS; c++) {
      double v = grid[r * IR_COLS + c] - ambient;
      if (v < 0) v = 0;
      vy += (r - yc) * (r - yc) * v; vx += (c - xc) * (c - xc) * v;
    }
  double ys = sqrt(vy / mass), xs = sqrt(vx / mass);
  bottom += 1e-6;
  out[0] = (float)yc; out[1] = (float)xc; out[2] = (float)ys; out[3] = (float)xs;
  out[4] = (float)(ys / (xs + 1e-6)); out[5] = (float)(top / bottom); out[6] = (float)topMax;
  out[7] = (float)warm; out[8] = (float)maxD;
}
