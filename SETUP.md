# Bedroom lighting & sleep system: setup and calibration

Hardware: **two ESP32-S3 boards**, one at the bed (sensors) and one at the lamp. A third
board is only needed if phone calibration (6b) reports the bed and desk too close to tell
apart and you can't move the lamp node nearer the charger.

## 1. Files

```
firmware/Sensor_Node/   ESP32-S3 at the bed: thermal camera, posture model, radar, BLE
   Sensor_Node.ino        sensor node sketch
   ir_model.h             posture classifier in C (made by tools/export_model.py)
   ir_features.h          the 9 thermal features, in C
   bedroom_net.h          Wi-Fi, MQTT and BLE phone tracking (same file in both folders)
firmware/Lamp_Node/     ESP32-S3 at the dimmer: VEML7700, servo, solenoid, BLE
   Lamp_Node.ino          lighting node sketch
   light_schedule.h       daily light schedule and lamp controller
   bedroom_net.h          same file as above
backend/                server: FastAPI, MQTT, decision engine, Garmin
   app.py  engine.py  garmin_optimiser.py  db.py  test_*.py
frontend/               index.html: phone app (dial, schedule, feature switches)
                        dashboard.html: all data and changes, with history
                        manifest, service worker, icon
tools/
   Sleep_Detection.py     record thermal frames, train and evaluate the posture model
   export_model.py        sleep_classifier.pkl -> ir_model.h
   export_data.py         bedroom.db -> CSV files (no phone addresses)
tests/
   firmware_sim/          both sketches on a computer with simulated hardware (sh run.sh)
   model_parity/          checks that the ESP32 model gives the same results as scikit-learn
docker-compose.yml, Dockerfile, mosquitto/, .env.example
```

## 2. Architecture

```
 Sensor_Node (bed)            Lamp_Node (desk/charger side)
  MLX90640 -> posture model     VEML7700 -> lux control + sunset
  LD2450   -> people, bed zone  servo    -> dimmer, angle-0 push sequence
  BLE      -> phone RSSI (EMA)  BLE      -> phone RSSI (EMA)
        \  MQTT over Wi-Fi  /
         \                 /
          Mosquitto broker  <->  backend (FastAPI)
                                   engine.py   lights-off decision (3 gates)
                                   garmin_optimiser.py  bedtime from HRV/RHR/BB/debt
                                   SQLite: settings, garmin_days, events
                                        |
                                  phone app (HTTPS via Tailscale)
```

The lighting node does its own lux control and sunset fade. The server only sends
`auto` / `winddown` / `off` / `nightlight`. If the server or the broker stops, the lighting node
uses its own schedule and switches off at bedtime.

### MQTT topics (JSON)

| Topic | From → to | Contents |
|---|---|---|
| `bedroom/sensor/state` | sensor → server, lamp, every 1 s | `people`, `radarN`, `bedAgo` (s since radar saw someone in the bed zone), `x`,`y`,`pk` (peak speed cm/s), `ir`,`irS` (raw/smoothed class), `p` (probabilities), `tg` (all radar targets `[x,y,speed]`), `ble`, `wifi`, `heap`, `up` |
| `bedroom/sensor/frame` | sensor → server, every 2 s | `{"t":[768 temperatures],"zone":[bed box]}`, the image the model sees, for the dashboard |
| `bedroom/lamp/state` | lamp → server, every 2 s | `lux`, `target`, `phase`, `lamp` %, `angle`, `pwr`, `mode`, `auto`, `manual`, `bed`, `wake`, `ble`, … |
| `bedroom/<node>/online` | node → server, retained | `1`; broker sends `0` (last will) if the node drops |
| `bedroom/lamp/sleep` | server → lamp, retained | `{"mode":"auto|winddown|off|nightlight","until":<epoch>,"engine":0|1}`; `engine` 0 = sleep automation switched off, lamp runs on its own |
| `bedroom/lamp/set` | server → lamp, retained | `{"bed","wake","fade","radarOn"}` |
| `bedroom/lamp/cmd` | server → lamp | `{"level":0-100}` or `{"auto":1}` |

## 3. Pins, memory and radio: conflicts checked

| Board | Part | Pins | Notes |
|---|---|---|---|
| Sensor | MLX90640 | SDA 8, SCL 9, 3V3 | I2C at 400 kHz |
| Sensor | LD2450 | TX→GPIO 18, RX→GPIO 17, 5V | UART1 (`Serial2`) at 256000 baud |
| Lamp | VEML7700 | SDA 8, SCL 9, 3V3 | I2C |
| Lamp | Servo signal | GPIO 4 | power from its own 5 V supply, grounds joined |
| Lamp | Push solenoid | GPIO 5 | through a logic-level MOSFET, with a flyback diode; own 6 V supply |
| Both | USB serial | GPIO 43/44 | board USB socket (USB CDC On Boot: **Disabled**) |

Pins to keep free on the ESP32-S3 (8 MB octal PSRAM): 0, 3, 45, 46
(boot strapping), 19/20 (native USB), 26–32 (flash), **33–37 (octal PSRAM)**. No conflicts
with the pins above.

Radio and memory rules:
- Wi-Fi and BLE use the same 2.4 GHz radio. The BLE scan uses 30 % of the radio time, in its
  own task. A longer scan stops Wi-Fi.
- With BLE on, Wi-Fi modem sleep is necessary. Do not add `WiFi.setSleep(false)`: the board
  stops at start-up.
- Wi-Fi, BLE and the model are larger than the default app size. Use **Partition Scheme →
  "Huge APP (3MB No OTA)"** on both boards. The model uses approx. 160 KB of flash.
- The radar cannot always see a person who lies still. The sensor node counts a person as
  present if the camera sees them in bed.

## 4. Server

Any always-on machine at home: a Raspberry Pi 4/5, a mini PC, a NAS with Docker.

1. Install Docker, copy this folder over, then:
   ```bash
   cp .env.example .env
   python3 -c "import secrets;print(secrets.token_urlsafe(32))"   # paste as APP_TOKEN in .env
   ```
2. Create the MQTT users (one per device, plus the server). Use your own passwords:
   ```bash
   docker compose run --rm mosquitto mosquitto_passwd -c -b /mosquitto/config/passwd backend <pw1>
   docker compose run --rm mosquitto mosquitto_passwd -b /mosquitto/config/passwd sensor <pw2>
   docker compose run --rm mosquitto mosquitto_passwd -b /mosquitto/config/passwd lamp <pw3>
   ```
   Put `backend` / `<pw1>` in `.env` as `MQTT_USER` / `MQTT_PASS`.
3. `docker compose up -d --build`, then check `docker compose logs -f backend`.
4. **Access from anywhere:** install [Tailscale](https://tailscale.com) on the server and your
   phone, then on the server run `tailscale serve --bg 8000`. Open the
   `https://<server>.<tailnet>.ts.net` address it prints on your phone, paste the token
   once, then use **Share → Add to Home Screen**. HTTPS is what lets it install as an app.
   The dashboard is the same address with `/dashboard.html` (also linked at the bottom of
   the app). It works best on a laptop or tablet but fits a phone too.
   Port 1883 (MQTT) stays on your home network and is never exposed to the internet.

Tests (no hardware needed): `cd backend && python -m unittest test_engine test_garmin`, and
`sh tests/firmware_sim/run.sh` to run both sketches against stand-in hardware.

## 5. Firmware

Arduino IDE libraries: **Adafruit MLX90640**, **HLK-LD2450** (Marcel Ochsendorf),
**Adafruit VEML7700**, **ESP32Servo**. MQTT and BLE come with the ESP32 core.

Board settings for both: ESP32S3 Dev Module · USB CDC On Boot **Disabled** · Partition
Scheme **Huge APP (3MB No OTA)**.

1. In each sketch folder copy `secrets.example.h` to `secrets.h` and fill in `WIFI_SSID`,
   `WIFI_PASS`, `MQTT_URI` (your server's home IP,
   e.g. `mqtt://192.168.1.20:1883`) and that board's MQTT password.
2. Upload `Sensor_Node`. Its Serial Monitor runs at **921600** (it streams frames for
   `Sleep_Detection.py`, so the monitor looks like numbers; that's normal).
3. Upload `Lamp_Node` (Serial Monitor 115200; type any key to see the commands).
4. On the dashboard, **Boards** should say 2 of 2.

**Servo direction:** 0° must be the dimmer's off/minimum end, because 0° is also where the
push-button lines up for the solenoid (`PUSH_ANGLE`). If `m 100` turns the knob towards off,
mount the servo or its horn the other way round. Don't swap `SERVO_OFF_ANGLE`/`SERVO_FULL_ANGLE`.

The serial commands `z off`, `z winddown` and `z auto` simulate a sleep mode from the server.
Use `z off` to see the switch-off sequence: the servo goes to 0°, then the solenoid pushes
the button (`Solenoid: 150 ms press`). Use `k` to push the solenoid once.

## 6. Calibration

### 6a. Bed zone (radar), 5 min
Set `#define STREAM_FRAMES 0` in Sensor_Node.ino and upload. The Serial Monitor now shows
`target 0: x=.. y=..`. Lie at the left, right, head and foot of the bed and note x and y.
Put those (plus ~150 mm margin) into `BED_X_MIN/MAX`, `BED_Y_MIN/MAX`, set
`STREAM_FRAMES` back to 1 and upload again. On the dashboard, **The room from above** should
show your dot inside the bed box when you lie down.

### 6b. Phone put down (BLE), 3 min
Place the lamp node near where the phone charges overnight. That's the "desk" side; the
sensor node is the "bed" side. On the dashboard, **Setup → Phone calibration**:
1. Lie in bed holding the phone as if scrolling, screen on, and press **Phone in bed**. Wait 60 s.
2. Put the phone on its charger, screen on, and press **Phone on the charger**. Wait 60 s.

The dashboard shows how many dB apart the two spots are. **12 dB or more is solid; under 6 dB it
warns you** and you should move a node (lamp node closer to the charger, or sensor node
closer to the pillow). Then check it: the **Phone** figure should flip between "In bed" and
"Put down" within a few seconds as you move it.

How it works: each node smooths the phone's RSSI with an Exponential Moving Average
(`RSSI_EMA_ALPHA` = 0.3 in bedroom_net.h). The server compares bed minus desk against the
calibrated midpoint, with ±3 dB hysteresis so it doesn't flicker. iPhones change their BLE
address every ~15 min, but both nodes hear the same address at the same moment, so it keeps
working. If someone else's phone is in the room it may pick theirs (it takes the strongest).
If that happens, set `PHONE_ADDR` in `.env`; this works for Android phones with a fixed
address or a BLE beacon app.

### 6c. Sleep model
Record data with `tools/Sleep_Detection.py` (keys 0/1/2 to record a class, then `t` to train).
Record the same number of frames for each class. Include an empty bed **immediately after
you get up, when the mattress is still warm**, and lying under the duvet. Then:
```bash
python tools/export_model.py sleep_classifier.pkl firmware/Sensor_Node/ir_model.h
```
and upload the sensor node again.

### 6d. Timings (backend/engine.py, top of file)
`POSTURE_S` 240 s lying before posture counts · `PHONE_S` 60 s phone down · `BED_HOLD_S`
600 s radar memory · `OVERRIDE_S` 1800 s pause after you change the light yourself ·
`EARLY_BED_MIN` 180: lying down within 3 h before bedtime dims (wind-down), lying in on a
morning or afternoon doesn't.

Night light (getting up while the lights are off): `GET_UP_S` 2 s · `RETURN_S` 60 s lying back
down before it goes off again · `MOVE_CM_S` 15: radar speed that counts as getting up. "Got up"
needs the camera to stop seeing you lying **and** the radar to see movement, so rolling over or a
duvet confusing the camera can't switch it on. If the light is slow to come on or doesn't come on
when you sit up, lower `MOVE_CM_S` to 10. Brightness: `NIGHT_LIGHT_LEVEL` (0.15 = 15%) in
Lamp_Node.ino.

## 6e. Feature switches (in the app)

| Switch | Off means |
|---|---|
| Sleep automation | the server does not switch the light off; the lighting node fades and switches off at bedtime |
| Night light | getting up at night leaves the lights off |
| Radar | the lamp no longer turns off when the room is empty |
| Garmin bedtime | your own bedtime is used every night |

Every switch, dial change and decision is listed with its reason under **What changed** on
the dashboard. Readings are kept for 60 days (one every 30 s) in `bedroom.db`; the dashboard
graph shows the last 12 hours. Export them with `python tools/export_data.py data/bedroom.db dataset`.

## 7. Garmin

```bash
docker compose exec backend python garmin_optimiser.py login    # email, password, MFA code
docker compose exec backend python garmin_optimiser.py dump      # check what Garmin returns
docker compose restart backend
```
Tokens are saved in `./data/garminconnect` and refresh themselves. Data is fetched every
3 hours (the dashboard's **Sleep insights** shows it). The first fetch collects the last 30
days, after that only the newest day. Click **Sleep insights** (or any of its figures) for
30-night trend charts of HRV, resting heart rate, Body Battery, sleep stages and sleep debt. Turn on **Garmin bedtime** under
Features in the app to let it set tonight's lights-out.

Field names come from Garmin Connect's JSON. If a value stays "–", look for it in the `dump`
output and adjust `parse_day()` in garmin_optimiser.py; it is one dictionary.

How tonight's bedtime is chosen:
1. Lights-out = wake time − N×90 min cycles − 15 min to fall asleep, with N chosen to land
   nearest your own bedtime (07:00 wake, 22:00 bedtime → 21:45, six cycles). The lamp's
   sunrise starts at your wake time, so the light comes up at the end of a cycle (light
   sleep), not mid-REM. If you ever make the sunrise start before wake time, set `ramp_min`
   in garmin_optimiser.py to match.
2. Each trigger counts: HRV below your balanced range (or 10% under the 7-day average), RHR
   3+ bpm over the 7-day average, sleep debt over 60 min across 7 nights, evening Body
   Battery under 20. One trigger moves lights-out 30 min earlier; two or more move it 45 min
   earlier. The dimming starts earlier by the same amount, and the app says why.

## 7b. Publishing on GitHub without leaking anything

`.gitignore` keeps these out of the repo: `.env` (app token, MQTT password),
`firmware/*/secrets.h` (Wi-Fi and MQTT passwords), `mosquitto/passwd`, and `data/`
(the database with your sleep history and Garmin data, and your Garmin login tokens).
Only `secrets.example.h` and `.env.example`, with placeholder values, are published.

Before your first push, check nothing secret is staged:
```bash
git status --ignored          # secrets.h, .env, data/ should be listed as ignored
git grep -n "your-real-wifi-password"     # should find nothing
```
If a real password was ever committed, deleting the file isn't enough: it stays in the git
history. Change that password (Wi-Fi, MQTT) and start the repo again, or rewrite the history.

For the coursework data link: run `tools/export_data.py` and commit the CSVs (add
`--with-garmin` only if you're happy to publish your health data). The thermal dataset is
246 MB, over GitHub's 100 MB file limit: compress it, use Git LFS, or link it from cloud storage.

## 8. End-to-end check (one evening)

| Do this | Expect on the dashboard |
|---|---|
| Lie down before bedtime, phone in hand | after 4 min: "Winding down", lamp dims to ~10 lx |
| Sit up for 2+ min | back to "Awake" |
| At bedtime, keep scrolling | checklist: Bedtime ✓, Lying ✓, Phone ✗; lamp stays dim |
| Put the phone on the charger | after 1 min: "Lights off", servo 0°, solenoid push on the lamp |
| Turn the dial | light comes on, auto-off paused 30 min |
| At 3am, sit up and get out of bed | within ~4–6 s: "Night light", lamp at 15% |
| Go to the bathroom and come back | night light stays on the whole time |
| Lie back down, phone on the charger | 1 min later: "Lights off" again |
| Stay lying in bed after wake time | "Awake", normal sunrise (no wind-down in the morning) |
| Press "I'm awake" / wake time passes | "Awake", morning sunrise |
