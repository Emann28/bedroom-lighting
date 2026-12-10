import os
import sys
import csv
import time
import joblib
import serial
import numpy as np
import pandas as pd
import matplotlib.pyplot as plt
from collections import deque
from sklearn.ensemble import RandomForestClassifier

# --- CONFIGURATION ---
SERIAL_PORT = '/dev/cu.usbmodem5C4D0261501'
BAUD_RATE = 921600
def arg(name, default):                     # example: --data dataset_v2_train.csv
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default

DATA_FILE = arg('--data', 'thermal_sleep_dataset.csv')
MODEL_FILE = arg('--model', 'sleep_classifier.pkl')
FRAMES_PER_CAPTURE = int(arg('--frames', 100))   # frames in each recording
START_DELAY_S = 10   # time to get into position before the recording starts

LABELS = {0: 'AWAKE (Sitting)', 1: 'SLEEPING (Lying)', 2: 'EMPTY BED'}

def extract_features(grid):
    """Get 9 features from a 32x24 frame. Room temperature does not change them."""
    ambient = np.percentile(grid, 20)
    norm = np.maximum(0, grid - ambient)
    
    mask = (norm > 2.5).astype(float)
    total_mass = np.sum(norm) + 1e-6
    
    rows, cols = np.indices((32, 24))
    y_centroid = np.sum(rows * norm) / total_mass
    x_centroid = np.sum(cols * norm) / total_mass
    
    y_spread = np.sqrt(np.sum(((rows - y_centroid) ** 2) * norm) / total_mass)
    x_spread = np.sqrt(np.sum(((cols - x_centroid) ** 2) * norm) / total_mass)
    aspect_ratio = y_spread / (x_spread + 1e-6)
    
    # Rows 0-14 are the upper frame; rows 15-31 are at bed level
    top_heat = np.sum(norm[:15, :])
    bottom_heat = np.sum(norm[15:, :]) + 1e-6
    top_bottom_ratio = top_heat / bottom_heat
    top_half_max = np.max(norm[:15, :])
    
    warm_pixel_count = np.sum(mask)
    max_delta = np.max(norm)
    
    return [
        y_centroid, x_centroid,
        y_spread, x_spread, aspect_ratio,
        top_bottom_ratio, top_half_max,
        warm_pixel_count, max_delta
    ]

def train_classifier():
    if not os.path.exists(DATA_FILE):
        print("No dataset found yet! Press 0, 1, or 2 to record samples first.")
        return None
    df = pd.read_csv(DATA_FILE, header=None)
    if df[0].nunique() < 2:
        print("Need at least 2 different classes recorded (e.g., 0 and 1) before training.")
        return None
    
    y = df.iloc[:, 0].values
    X_raw = df.iloc[:, 1:].values
    X_feat = np.array([extract_features(row.reshape((32, 24))) for row in X_raw])
    
    # balanced class weights: the data has more "lying" frames than the other classes
    clf = RandomForestClassifier(n_estimators=100, random_state=42, class_weight='balanced')
    clf.fit(X_feat, y)
    joblib.dump(clf, MODEL_FILE)
    print(f"Model trained on {len(y)} frames across classes {df[0].unique().tolist()} and saved!")
    print("Now run: python export_model.py sleep_classifier.pkl ../firmware/Sensor_Node/ir_model.h  and re-upload the Sensor_Node")
    return clf

def evaluate(test_file):
    # Confusion matrix of MODEL_FILE on a held-out test set (no board necessary)
    from sklearn.metrics import confusion_matrix, classification_report
    clf = joblib.load(MODEL_FILE)
    df = pd.read_csv(test_file, header=None)
    y = df.iloc[:, 0].values
    X = np.array([extract_features(row.reshape((32, 24))) for row in df.iloc[:, 1:].values])
    pred = clf.predict(X)
    order = [1, 0, 2]   # lying, sitting, empty
    names = [LABELS[k] for k in order]
    print(f"Model {MODEL_FILE} on {test_file} ({len(y)} frames). Rows = truth, columns = predicted:")
    print(pd.DataFrame(confusion_matrix(y, pred, labels=order), index=names, columns=names))
    print(classification_report(y, pred, labels=order, target_names=names, digits=3))

# Without the board:
#   python3 Sleep_Detection.py --data dataset_v2_train.csv --train
#   python3 Sleep_Detection.py --model sleep_classifier.pkl --eval dataset_v2_test.csv
if '--train' in sys.argv:
    train_classifier()
    sys.exit()
if '--eval' in sys.argv:
    evaluate(arg('--eval', None))
    sys.exit()

# State for recording and live classification
state = {
    'recording_label': None,
    'frames_left': 0,
    'start_at': 0.0,
    'buffer': [],
    'clf': joblib.load(MODEL_FILE) if os.path.exists(MODEL_FILE) else None,
    'pred_history': deque(maxlen=8)
}

def on_key(event):
    if event.key in ['0', '1', '2']:
        lbl = int(event.key)
        state['recording_label'] = lbl
        state['frames_left'] = FRAMES_PER_CAPTURE
        state['buffer'] = []
        state['start_at'] = time.time() + START_DELAY_S
        print(f"Get into position: recording starts in {START_DELAY_S} s. Recording {FRAMES_PER_CAPTURE} frames for class {lbl}: {LABELS[lbl]}...")
    elif event.key == 't':
        state['clf'] = train_classifier()

# Connect to ESP32-S3
ser = serial.Serial(SERIAL_PORT, BAUD_RATE, timeout=1)
ser.flushInput()

plt.ion()
fig, ax = plt.subplots(figsize=(6, 8))
fig.canvas.mpl_connect('key_press_event', on_key)

data = np.zeros((32, 24))
img = ax.imshow(data, cmap='inferno', vmin=20, vmax=32, interpolation='bilinear')
cbar = plt.colorbar(img, ax=ax)
cbar.set_label('Temperature (°C)')
ax.axis('off')

print("Controls (click plot window first): [0] Record Sitting | [1] Record Lying | [2] Record Empty | [t] Train")

try:
    while plt.fignum_exists(fig.number):
        line = ser.readline().decode('utf-8', errors='ignore').strip()
        if not line:
            continue

        parts = line.split(',')
        if len(parts) == 768:
            try:
                temps = np.rot90(np.array([float(x) for x in parts]).reshape((24, 32)))
                img.set_data(temps)
                img.set_clim(vmin=np.min(temps), vmax=np.max(temps))
                
                # 1. Handle data recording if active
                if state['frames_left'] > 0 and time.time() < state['start_at']:
                    ax.set_title(f"Get into position: {state['start_at'] - time.time():.0f} s", color='orange')
                elif state['frames_left'] > 0:
                    state['buffer'].append([state['recording_label']] + temps.flatten().tolist())
                    state['frames_left'] -= 1
                    ax.set_title(f"RECORDING {LABELS[state['recording_label']]} ({state['frames_left']} left)", color='red')
                    
                    if state['frames_left'] == 0:
                        with open(DATA_FILE, mode='a', newline='') as f:
                            csv.writer(f).writerows(state['buffer'])
                        print(f"Saved {FRAMES_PER_CAPTURE} frames to {DATA_FILE}!")
                
                # 2. Handle live ML prediction if model is trained
                elif state['clf'] is not None:
                    feats = extract_features(temps)
                    probs = state['clf'].predict_proba([feats])[0]
                    pred_idx = np.argmax(probs)
                    pred_class = state['clf'].classes_[pred_idx]
                    confidence = probs[pred_idx] * 100
                    
                    state['pred_history'].append(pred_class)
                    smoothed_class = max(set(state['pred_history']), key=state['pred_history'].count)
                    
                    color = 'green' if smoothed_class == 0 else ('blue' if smoothed_class == 1 else 'gray')
                    ax.set_title(f"Status: {LABELS[smoothed_class]} ({confidence:.0f}%)", color=color, fontweight='bold')
                else:
                    ax.set_title("Press 0 (Sit), 1 (Lie), 2 (Empty), then T to Train")

                fig.canvas.draw_idle()
                fig.canvas.flush_events()
            except ValueError:
                pass
except KeyboardInterrupt:
    pass
finally:
    ser.close()
    print("Disconnected.")