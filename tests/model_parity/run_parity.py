"""Check the ESP32 model gives the same answers as scikit-learn on every frame.

    python run_parity.py path/to/thermal_sleep_dataset.csv path/to/sleep_classifier.pkl

Export ir_model.h from the SAME pkl first (tools/export_model.py). Needs numpy, pandas,
scikit-learn, joblib and g++.
"""
import os, subprocess, sys, tempfile
import joblib, pandas as pd

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
from features_batch import features_batch
csv_path, pkl_path = sys.argv[1], sys.argv[2]
df = pd.read_csv(csv_path, header=None)                      # exactly as Sleep_Detection.py reads it
proba = joblib.load(pkl_path).predict_proba(features_batch(df.iloc[:, 1:].values)).astype("float32")
with tempfile.TemporaryDirectory() as tmp:
    proba.tofile(os.path.join(tmp, "p.bin"))
    exe = os.path.join(tmp, "parity")
    subprocess.run(["g++", "-O2", "-o", exe, os.path.join(here, "parity.cpp")], check=True)
    sys.exit(subprocess.run([exe, csv_path, os.path.join(tmp, "p.bin")]).returncode)
