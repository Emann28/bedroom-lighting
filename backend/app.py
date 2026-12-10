"""Server: MQTT link to the two nodes, decision engine, Garmin data and web API.

    APP_TOKEN=... MQTT_HOST=localhost uvicorn app:app --host 0.0.0.0 --port 8000

MQTT topics (all JSON):
  bedroom/sensor/state   sensor node -> server, every 1 s  (radar, posture class, BLE phones)
  bedroom/sensor/frame   sensor node -> server, every 2 s  (thermal frame for the dashboard)
  bedroom/lamp/state     lighting node -> server, every 2 s (lux, phase, lamp %, angle, BLE phones)
  bedroom/<node>/online  "1"/"0", retained. "0" is the last will of the node.
  bedroom/lamp/set       server -> lamp, retained: {"bed","wake","fade","radarOn"}
  bedroom/lamp/cmd       server -> lamp: {"level":0-100} or {"auto":1}
  bedroom/lamp/sleep     server -> lamp, retained: {"mode":"auto|winddown|off|nightlight","until":epoch,"engine":0|1}
                         engine 0 = sleep automation is off. The lamp uses its own schedule.
"""
import asyncio
import json
import os
import secrets
import time as clock
from contextlib import asynccontextmanager
from datetime import datetime, time

import paho.mqtt.client as mqtt
from fastapi import Depends, FastAPI, Header, HTTPException
from fastapi.staticfiles import StaticFiles

from db import DB
from engine import Engine, PhoneLocator, calibration_threshold, next_wake
import garmin_optimiser as garmin

APP_TOKEN = os.getenv("APP_TOKEN", "")
if len(APP_TOKEN) < 24:
    raise SystemExit("Set APP_TOKEN to a long random string, e.g.  python -c \"import secrets;print(secrets.token_urlsafe(32))\"")

TICK_S = 1                        # engine interval (s)
FRESH_S = 20                      # ignore BLE lists older than this (s)
db = DB(os.getenv("DB_PATH", "bedroom.db"))
engine = Engine()
phone = PhoneLocator(threshold=db.get("phone_threshold", 0.0), phone_addr=os.getenv("PHONE_ADDR", ""))
latest = {}                       # "sensor"/"lamp" -> (received_at, dict)
online = {}                       # node -> bool
calib = {"spot": None, "until": 0, "bed": [], "desk": [], "result": db.get("phone_calibration")}
garmin_state = {"rec": None, "error": None, "at": None}
published = {}                    # topic -> last payload (publish changes only)
frame = {"t": 0, "temps": None, "zone": None}   # latest thermal frame
SAMPLE_S = 30                     # interval of the stored samples (s)
last_sample = 0.0
was_manual = None                 # last manual-mode state (to log changes)
NODE_NAMES = {"sensor": "Bed sensor board", "lamp": "Lamp board"}
FEATURES = {"automation": ("automation", True), "nightLight": ("night_light", True),
            "radar": ("radar_on", True), "camera": ("camera_on", True),
            "phone": ("phone_on", True)}          # app name -> (setting key, default)


def features():
    f = {name: db.get(key, default) for name, (key, default) in FEATURES.items()}
    f["garmin"] = db.get("bed_source", "manual") == "garmin"
    # Automatic brightness off in the app = manual mode. Only the dial moves the servo.
    # The sensor node stops. The server does not use or keep people, posture or phone data.
    f["manual"] = (fresh("lamp") or {}).get("auto") is False
    return f


# Fields that the server discards when a feature is off. The server does not show, store
# or use them. Only the light control continues.
LIGHT_KEYS = ("lux", "target")        # discarded in manual mode
RADAR_KEYS = ("people", "radarN", "bedAgo", "x", "y", "pk", "tg")
CAMERA_KEYS = ("ir", "irS", "p")              # used only for sleep automation
PHONE_KEYS = ("ble",)                         # used only for sleep automation


def private(data, f):
    if not data:
        return data
    drop = (() if f["radar"] and not f["manual"] else RADAR_KEYS) + \
           (() if f["automation"] and f["camera"] and not f["manual"] else CAMERA_KEYS) + \
           (() if f["automation"] and f["phone"] and not f["manual"] else PHONE_KEYS) + \
           (LIGHT_KEYS if f["manual"] else ())
    return {k: v for k, v in data.items() if k not in drop}


def log(kind, detail):
    db.event(datetime.now().isoformat(timespec="seconds"), kind, detail)

# ------------------------------------------------------------------ MQTT
mq = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="bedroom-backend")
if os.getenv("MQTT_USER"):
    mq.username_pw_set(os.getenv("MQTT_USER"), os.getenv("MQTT_PASS"))


def on_connect(client, userdata, flags, reason_code, properties):
    client.subscribe([("bedroom/+/state", 0), ("bedroom/+/online", 0), ("bedroom/sensor/frame", 0)])
    published.clear()             # send the settings again after a reconnect


def on_message(client, userdata, msg):
    node, kind = msg.topic.split("/")[1:3]
    if node not in NODE_NAMES:
        return
    if kind == "online":
        set_online(node, msg.payload == b"1")
        return
    try:
        data = json.loads(msg.payload)
    except ValueError:
        return                    # ignore bad messages; do not stop the MQTT thread
    if not isinstance(data, dict):
        return
    if kind == "frame":
        t = data.get("t")
        f = features()
        if not f["automation"] or not f["camera"] or f["manual"]:
            frame.update(temps=None)            # camera off or manual mode: do not keep the frame
        elif isinstance(t, list) and len(t) == 768 and all(isinstance(v, (int, float)) for v in t):
            frame.update(t=clock.time(), temps=t, zone=data.get("zone"))
    elif kind == "state":
        set_online(node, True)
        latest[node] = (clock.time(), data)


def set_online(node, up):
    if online.get(node) != up:
        online[node] = up
        log("NODE", f"{NODE_NAMES[node]} {'connected' if up else 'went offline'}")


mq.on_connect, mq.on_message = on_connect, on_message


def publish(topic, payload, retain=False, force=False):
    body = json.dumps(payload, separators=(",", ":"))
    if force or published.get(topic) != body:
        mq.publish(topic, body, qos=1, retain=retain)
        published[topic] = body


# ------------------------------------------------------------------ schedule
def parse_hhmm(s):
    try:
        return time.fromisoformat(s)
    except (TypeError, ValueError):
        raise HTTPException(400, f"bad time {s!r}, use HH:MM")


def schedule():
    bed, wake, source = db.get("bed", "22:00"), db.get("wake", "07:00"), db.get("bed_source", "manual")
    rec = garmin_state["rec"]
    eff_bed, fade = (rec["bedtime"], rec["fadeMin"]) if source == "garmin" and rec else (bed, 60)
    return {"bed": bed, "wake": wake, "source": source, "effectiveBed": eff_bed, "fade": fade}


def push_settings():
    s = schedule()
    f = features()
    publish("bedroom/lamp/set", {"bed": s["effectiveBed"], "wake": s["wake"], "fade": s["fade"],
                                 "radarOn": 1 if f["radar"] else 0, "bleOn": 1 if f["phone"] else 0}, retain=True)


def fresh(node):
    t, d = latest.get(node, (0, None))
    return d if d is not None and clock.time() - t <= FRESH_S else None


def sleep_now_active(now):
    until = db.get("sleep_until")
    return bool(until) and now.timestamp() < until


# ------------------------------------------------------------------ engine loop
def tick():
    now = datetime.now()
    s = schedule()
    f = features()
    bed_ble = (private(fresh("sensor"), f) or {}).get("ble", [])
    desk_ble = (private(fresh("lamp"), f) or {}).get("ble", [])
    sensing = f["automation"] and not f["manual"]
    global was_manual
    if was_manual is not None and f["manual"] != was_manual:
        log("APP", "Manual control: radar, camera and phone tracking paused" if f["manual"]
            else "Automatic brightness back on: sensing resumed")
    was_manual = f["manual"]
    publish("bedroom/sensor/cmd", {"sense": 0 if f["manual"] else 1, "radar": 1 if f["radar"] else 0,
                                   "camera": 1 if f["camera"] else 0, "phone": 1 if f["phone"] else 0}, retain=True)
    # phone tracking off: no scan, and the engine skips the phone gate ("off")
    zone = (phone.update(now.timestamp(), bed_ble, desk_ble) if f["phone"] else "off") if sensing else None

    if calib["spot"]:
        _, _, _, d = phone.diff(bed_ble, desk_ble)
        if d is not None:
            calib[calib["spot"]].append(d)
        if now.timestamp() >= calib["until"]:
            calib["spot"] = None
            if calib["bed"] and calib["desk"]:
                th, sep, warn = calibration_threshold(calib["bed"], calib["desk"])
                calib["result"] = {"threshold": th, "separation": round(sep, 1), "warning": warn,
                                   "at": now.isoformat(timespec="minutes")}
                db.set("phone_calibration", calib["result"])
                log("SETUP", f"Phone calibrated: bed and desk {sep:.0f} dB apart" + (f". {warn}" if warn else ""))
                if th is not None:
                    phone.threshold = th
                    db.set("phone_threshold", th)

    t_sensor, sensor = latest.get("sensor", (0, None))
    before = engine.state
    engine.night_light = f["nightLight"]
    if sensing:
        engine.step(now, time.fromisoformat(s["effectiveBed"]), time.fromisoformat(s["wake"]),
                    sleep_now_active(now), private(sensor, f), clock.time() - t_sensor, zone)
    else:
        engine.state, engine.gates = "AWAKE", {}
        engine.reason = "manual control: sensing is paused" if f["manual"] else "sleep automation is switched off"
    if engine.state != before:
        log(engine.state, engine.reason)
        if engine.state == "AWAKE":
            db.set("sleep_until", None)
    until = int(next_wake(now, time.fromisoformat(s["wake"])).timestamp())
    publish("bedroom/lamp/sleep", {"mode": engine.lamp_mode(), "until": until,
                                   "engine": 1 if f["automation"] else 0}, retain=True)
    push_settings()

    global last_sample
    if now.timestamp() - last_sample >= SAMPLE_S:
        last_sample = now.timestamp()
        sens, lamp = private(fresh("sensor"), f) or {}, private(fresh("lamp"), f) or {}
        p = sens.get("p") or [None, None, None]
        db.add_sample(now.timestamp(), {
            "lux": lamp.get("lux"), "target": lamp.get("target"), "lamp": lamp.get("lamp"),
            "phase": lamp.get("phase"), "people": sens.get("people"), "irS": sens.get("irS"),
            "pLie": p[1], "state": engine.state, "phone": zone,
            "bed": phone.detail.get("bed") if sensing and f["phone"] else None,
            "desk": phone.detail.get("desk") if sensing and f["phone"] else None})


async def engine_loop():
    while True:
        try:
            tick()
        except Exception as e:                 # keep the loop running; write the error to the log
            print("engine tick failed:", repr(e))
        await asyncio.sleep(TICK_S)


def garmin_refresh():
    old = (garmin_state["rec"] or {}).get("bedtime")
    try:
        garmin.refresh(db, source)
        garmin_state["error"] = None
    except Exception as e:                     # no tokens, Garmin not available, or library missing
        garmin_state["error"] = f"{type(e).__name__}: {e}"
    garmin_state["rec"] = garmin.recommend(db.garmin_days(7), time.fromisoformat(db.get("wake", "07:00")),
                                           time.fromisoformat(db.get("bed", "22:00")))
    garmin_state["at"] = datetime.now().isoformat(timespec="minutes")
    rec = garmin_state["rec"]
    if old and rec["bedtime"] != old:
        log("GARMIN", f"Tonight's suggested bedtime is now {rec['bedtime']}"
                      + (f", {rec['shiftMin']} min earlier because you look tired" if rec["shiftMin"] else ""))


source = garmin.GarminConnectSource()


async def garmin_loop():
    while True:
        f = features()
        if f["garmin"] and not f["manual"]:
            await asyncio.to_thread(garmin_refresh)
        await asyncio.sleep(3 * 3600)          # fetch every 3 h


@asynccontextmanager
async def lifespan(app):
    mq.connect_async(os.getenv("MQTT_HOST", "localhost"), int(os.getenv("MQTT_PORT", "1883")))
    mq.loop_start()
    tasks = [asyncio.create_task(engine_loop()), asyncio.create_task(garmin_loop())]
    yield
    for t in tasks:
        t.cancel()
    mq.loop_stop()


# ------------------------------------------------------------------ web API
app = FastAPI(lifespan=lifespan)


def auth(authorization: str = Header("")):
    if not secrets.compare_digest(authorization.encode(), f"Bearer {APP_TOKEN}".encode()):
        raise HTTPException(401, "bad token")


def node_view(name, f):
    t, d = latest.get(name, (0, None))
    return {"online": online.get(name, False), "age": round(clock.time() - t) if d else None, "data": private(d, f)}


@app.get("/api/state", dependencies=[Depends(auth)])
def state():
    f = features()
    return {"time": datetime.now().strftime("%H:%M"),
            "engine": {"state": engine.state, "reason": engine.reason, "gates": engine.gates},
            "phone": {"zone": phone.zone, **phone.detail, "threshold": phone.threshold}
                     if f["automation"] and f["phone"] and not f["manual"] else {},
            "sensor": node_view("sensor", f), "lamp": node_view("lamp", f),
            "schedule": schedule(), "sleepNow": sleep_now_active(datetime.now()),
            "features": f,
            "garmin": garmin_state if f["garmin"] and not f["manual"] else {}, "calibration": {k: calib[k] for k in ("spot", "until", "result")},
            "events": db.events(30)}


@app.post("/api/light", dependencies=[Depends(auth)])
def light(body: dict):
    if body.get("auto"):
        publish("bedroom/lamp/cmd", {"auto": 1}, force=True)
        log("APP", "Automatic brightness switched on")
    else:
        level = body.get("level")
        if not isinstance(level, (int, float)) or not 0 <= level <= 100:
            raise HTTPException(400, "level must be 0-100")
        publish("bedroom/lamp/cmd", {"level": round(level)}, force=True)
        if not body.get("quiet"):                    # log only the last step of a dial turn
            log("APP", f"Light set to {round(level)}% by hand")
    engine.cancel("light changed in app")       # the user is awake
    db.set("sleep_until", None)
    return state()


@app.post("/api/schedule", dependencies=[Depends(auth)])
def set_schedule(body: dict):
    for key in ("bed", "wake"):
        if key in body:
            db.set(key, parse_hhmm(body[key]).strftime("%H:%M"))
    if "source" in body:
        if body["source"] not in ("manual", "garmin"):
            raise HTTPException(400, "source must be manual or garmin")
        db.set("bed_source", body["source"])
        log("APP", "Garmin bedtime switched " + ("on" if body["source"] == "garmin" else "off"))
    if "bed" in body or "wake" in body:
        log("APP", f"Schedule saved: bedtime {db.get('bed', '22:00')}, wake {db.get('wake', '07:00')}")
    garmin_state["rec"] = garmin.recommend(db.garmin_days(7), time.fromisoformat(db.get("wake", "07:00")),
                                           time.fromisoformat(db.get("bed", "22:00")))
    push_settings()
    return state()


@app.post("/api/sleep-now", dependencies=[Depends(auth)])
def sleep_now():
    now = datetime.now()
    db.set("sleep_until", next_wake(now, time.fromisoformat(db.get("wake", "07:00"))).timestamp())
    log("APP", "Sleep now pressed")
    return state()


@app.post("/api/awake", dependencies=[Depends(auth)])
def awake():
    engine.cancel("I'm awake")
    db.set("sleep_until", None)
    log("AWAKE", "I'm awake pressed")
    return state()


LABELS = {"automation": "Sleep automation", "nightLight": "Night light", "radar": "Radar",
          "camera": "Thermal camera", "phone": "Phone tracking"}


@app.post("/api/features", dependencies=[Depends(auth)])
def set_features(body: dict):
    for name, value in body.items():
        if name == "garmin":
            set_schedule({"source": "garmin" if value else "manual"})
        elif name in FEATURES and isinstance(value, bool):
            db.set(FEATURES[name][0], value)
            log("APP", f"{LABELS[name]} switched {'on' if value else 'off'}")
        else:
            raise HTTPException(400, f"unknown feature {name!r}")
    push_settings()
    return state()


@app.get("/api/history", dependencies=[Depends(auth)])
def history(hours: float = 12):
    return db.samples(clock.time() - min(max(hours, 0.1), 168) * 3600)


@app.get("/api/frame", dependencies=[Depends(auth)])
def get_frame():
    f = features()
    if f["manual"] or not f["camera"]:
        return {"age": None, "temps": None, "zone": None}
    return {"age": round(clock.time() - frame["t"]) if frame["temps"] else None,
            "temps": frame["temps"], "zone": frame["zone"]}


@app.post("/api/phone/calibrate", dependencies=[Depends(auth)])
def calibrate(body: dict):
    spot = body.get("spot")
    if spot not in ("bed", "desk"):
        raise HTTPException(400, "spot must be bed or desk")
    calib.update({"spot": spot, "until": clock.time() + 60, spot: []})
    return state()


@app.get("/api/garmin/days", dependencies=[Depends(auth)])
def garmin_days(n: int = 30):
    """Daily Garmin data for the trend charts, oldest first. None when Garmin is off."""
    f = features()
    if not f["garmin"] or f["manual"]:
        return []
    return list(reversed(db.garmin_days(max(1, min(n, 90)))))


@app.post("/api/garmin/refresh", dependencies=[Depends(auth)])
async def garmin_now():
    if not features()["manual"]:                # manual mode: do not fetch Garmin data
        await asyncio.to_thread(garmin_refresh)
    return state()


# The static app files need no token. Each /api call needs a token.
app.mount("/", StaticFiles(directory=os.path.join(os.path.dirname(__file__), "..", "frontend"), html=True))
