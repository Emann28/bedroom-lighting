"""Export the trained posture classifier (sleep_classifier.pkl) to ir_model.h
for the sensor node.

    python export_model.py sleep_classifier.pkl ../firmware/Sensor_Node/ir_model.h

Do this each time you train the model again. Then upload the sensor node again.
"""
import sys
import numpy as np


def floor_f32(t):
    """Largest float32 <= t. The firmware stores thresholds as float, and each
    comparison then gives the same result as scikit-learn."""
    f = np.float32(t)
    return f if float(f) <= t else np.nextafter(f, np.float32(-np.inf))


def export(clf, path):
    feats, thr, left, right, roots, leaves = [], [], [], [], [], []
    for est in clf.estimators_:
        t = est.tree_
        base = len(feats)
        roots.append(base)
        for i in range(t.node_count):
            if t.children_left[i] == -1:                 # leaf: left = index in irLeaf
                v = t.value[i][0]                        # one column for each class
                feats.append(-1); thr.append(0.0); left.append(len(leaves)); right.append(0)
                leaves.append(v / v.sum())
            else:
                feats.append(int(t.feature[i])); thr.append(float(floor_f32(t.threshold[i])))
                left.append(base + int(t.children_left[i])); right.append(base + int(t.children_right[i]))
    assert len(feats) < 65535 and len(leaves) < 65535, "model too big for uint16 indexes"
    assert list(clf.classes_) == [0, 1, 2], clf.classes_

    def arr(ctype, name, vals, fmt):
        body = ",".join(fmt(v) for v in vals)
        return f"static const {ctype} {name}[{len(vals)}] = {{{body}}};\n"

    with open(path, "w") as f:
        f.write("// ir_model.h: made by tools/export_model.py. Do not edit. Export the model again.\n")
        f.write(f"// {len(clf.estimators_)} trees, {len(feats)} nodes, {len(leaves)} leaves. Classes: 0 sitting, 1 lying, 2 empty.\n")
        f.write("#pragma once\n#include <stdint.h>\n")
        f.write(f"#define IR_N_TREES {len(roots)}\n")
        f.write(arr("uint16_t", "irRoot", roots, str))
        f.write(arr("int8_t", "irFeat", feats, str))
        f.write(arr("float", "irThr", thr, lambda v: repr(float(np.float32(v))) + "f"))
        f.write(arr("uint16_t", "irLeft", left, str))
        f.write(arr("uint16_t", "irRight", right, str))
        f.write(f"static const float irLeaf[{len(leaves)}][3] = {{" +
                ",".join("{%sf,%sf,%sf}" % tuple(repr(float(np.float32(x))) for x in l) for l in leaves) + "};\n")
        f.write("""
// Same as clf.predict_proba(): the mean of the leaf probabilities of all trees.
static int irPredict(const float x[9], float probs[3]) {
  probs[0] = probs[1] = probs[2] = 0;
  for (int t = 0; t < IR_N_TREES; t++) {
    int n = irRoot[t];
    while (irFeat[n] >= 0) n = (x[irFeat[n]] <= irThr[n]) ? irLeft[n] : irRight[n];
    for (int c = 0; c < 3; c++) probs[c] += irLeaf[irLeft[n]][c];
  }
  int best = 0;
  for (int c = 0; c < 3; c++) { probs[c] /= IR_N_TREES; if (probs[c] > probs[best]) best = c; }
  return best;
}
""")
    return len(feats), len(leaves)


if __name__ == "__main__":
    import joblib
    src = sys.argv[1] if len(sys.argv) > 1 else "sleep_classifier.pkl"
    dst = sys.argv[2] if len(sys.argv) > 2 else "ir_model.h"
    nodes, leaves = export(joblib.load(src), dst)   # load only pickle files that you made
    print(f"Wrote {dst}: {nodes} nodes, {leaves} leaves")
