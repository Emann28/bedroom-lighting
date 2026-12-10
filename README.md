# Circadian-Aware Bedroom Lighting
### Thermal–radar sensor fusion and Garmin biometrics for automatic, sleep-aware room lighting

## Project Description

Two ESP32-S3 boards retrofit a bedroom's existing ceiling lights. The lights dim through the
evening, switch off once you are lying in bed with your phone put down, give a night light if
you get up, and fade up as a sunrise in the morning.

- **Thermal posture classification on the ESP32:** a random forest reads a 32×24 thermal
  camera and labels each frame lying, sitting or empty (no visible-light camera).
- **Radar occupancy:** an HLK-LD2450 radar tracks people and a calibrated bed zone.
- **Phone-down detection:** Bluetooth signal strength at the bed and the desk.
- **Closed-loop dimming:** a VEML7700 light sensor, a servo on the wall dimmer and a push
  solenoid.
- **Garmin bedtime optimiser:** HRV, resting heart rate, Body Battery and sleep debt move
  lights-out earlier.
- **Local server:** MQTT broker, FastAPI backend and SQLite in Docker, with a phone app and a
  dashboard.

Demonstration video: *link to be added*

## Repository Layout

```
bedroom-lighting/
├── firmware/
│   ├── Sensor_Node/         # Thermal camera + radar + BLE board
│   │   ├── Sensor_Node.ino
│   │   ├── ir_features.h    # Turns a thermal frame into 9 features
│   │   └── ir_model.h       # Trained random forest, exported to C
│   └── Lamp_Node/           # Light sensor + servo + solenoid board
│       ├── Lamp_Node.ino
│       └── light_schedule.h # Target brightness for each time of day
├── backend/
│   ├── app.py               # REST API and MQTT handling
│   ├── engine.py            # Lights-off decision engine
│   ├── garmin_optimiser.py  # Bedtime from Garmin data
│   ├── db.py                # SQLite storage
│   └── test_*.py            # Unit tests
├── frontend/
│   ├── index.html           # Phone app (PWA)
│   └── dashboard.html       # Full dashboard
├── tools/
│   ├── Sleep_Detection.py   # Record thermal frames, train and evaluate the classifier
│   ├── export_model.py      # Export the classifier to ir_model.h
│   ├── export_data.py       # Export the database to CSV
│   ├── dataset_v2_train.csv # Thermal training set (700 frames per class)
│   ├── dataset_v2_test.csv  # Held-out thermal test set (700 frames)
│   └── sleep_classifier.pkl # Trained model
├── dataset/
│   └── deployment/          # 60 h of logged data: samples.csv (every 30 s), events.csv
├── cad/                     # 3D-printed parts: STEP and Fusion 360 files
├── tests/
│   ├── firmware_sim/        # Runs both sketches on a PC against stand-in hardware
│   └── model_parity/        # Checks the C model matches scikit-learn
├── mosquitto/
│   └── mosquitto.conf       # MQTT broker config
├── docker-compose.yml
├── Dockerfile
├── .env.example
└── SETUP.md                 # Full setup, wiring and calibration guide
```

## Prerequisites & Installation

### 1. Hardware
- 2 × ESP32-S3 development boards
- MLX90640 32×24 thermal camera
- HLK-LD2450 24 GHz radar
- VEML7700 ambient light sensor
- Standard servo, 6 V push solenoid, IRLZ44N MOSFET and flyback diode
- The 3D-printed parts in `cad/`

### 2. Server
Any always-on machine with Docker (a laptop, Raspberry Pi or mini PC).
```bash
cp .env.example .env
docker compose run --rm mosquitto mosquitto_passwd -c -b /mosquitto/config/passwd backend <password>
docker compose run --rm mosquitto mosquitto_passwd -b /mosquitto/config/passwd sensor <password>
docker compose run --rm mosquitto mosquitto_passwd -b /mosquitto/config/passwd lamp <password>
docker compose up -d --build
```

### 3. Firmware
- Arduino IDE libraries: **Adafruit MLX90640**, **HLK-LD2450**, **Adafruit VEML7700**,
  **ESP32Servo**.
- Board: **ESP32S3 Dev Module**, partition scheme **Huge APP (3MB No OTA)**.
- In each `firmware/*/` folder, copy `secrets.example.h` to `secrets.h`, fill it in, then
  upload.

## Configuration

**Server (`.env`)**

| Variable | Default | Description |
|---|---|---|
| `APP_TOKEN` | *(required)* | Token the app and dashboard use for the API |
| `MQTT_USER` | `backend` | Server's MQTT username |
| `MQTT_PASS` | *(required)* | Server's MQTT password |
| `PHONE_ADDR` | *(empty)* | Fixes the phone's Bluetooth address if auto-detection picks the wrong one |

Generate a token with `python3 -c "import secrets;print(secrets.token_urlsafe(32))"`.

**Boards (`secrets.h`)**

| Variable | Description |
|---|---|
| `WIFI_SSID`, `WIFI_PASS` | 2.4 GHz Wi-Fi network |
| `MQTT_URI` | Server address, e.g. `mqtt://192.168.1.20:1883` |
| `MQTT_PASS` | That board's MQTT password |

`.env`, `secrets.h`, `mosquitto/passwd` and `data/` are in `.gitignore` and never published.

## Usage Guide

### Step 1: Start the system
1. Start the server with `docker compose up -d`.
2. Power both boards. The dashboard should show **Boards: 2 of 2**.
3. Open `http://<server>:8000` on your phone and add it to the home screen.
4. Optional, for Garmin: `docker compose exec backend python garmin_optimiser.py login`.

### Step 2: Calibrate (once)
1. **Bed zone:** set `STREAM_FRAMES 0` in `Sensor_Node.ino`, read the radar's x and y at each
   edge of the bed, and enter them as `BED_X_MIN/MAX` and `BED_Y_MIN/MAX`.
2. **Phone:** on the dashboard, open **Setup → Phone calibration** and follow the two steps.

### Step 3: Retrain the posture model (optional)
```bash
cd tools
python3 Sleep_Detection.py --data dataset_v2_train.csv --train
python3 Sleep_Detection.py --model sleep_classifier.pkl --eval dataset_v2_test.csv
python3 export_model.py sleep_classifier.pkl ../firmware/Sensor_Node/ir_model.h
```

### Step 4: Run the tests (no hardware needed)
```bash
cd backend && python3 -m unittest
cd ../tests/firmware_sim && bash run.sh
```
