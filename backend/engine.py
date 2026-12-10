"""Lights-off decision engine and phone locator. This file has no I/O, so unit tests can run it.

The lights go OFF only when all three gates are true:
  1. time:    between bedtime and wake time, or the user pressed "Sleep now"
  2. posture: the bed is occupied and the camera classifies LYING, for POSTURE_S
  3. phone:   the phone is away from the bed (or not seen), for PHONE_S
Lying down before bedtime gives WIND_DOWN (dim), not OFF.
Getting up when the lights are off gives NIGHT_LIGHT. After RETURN_S of lying down
again, the lights go off again.
"""
from dataclasses import dataclass, field
from datetime import datetime, time, timedelta

SIT, LYING, EMPTY = 0, 1, 2          # camera classes (same as Sleep_Detection.py)

POSTURE_S = 240       # lying in bed for this time (4 min) before the posture gate passes
PHONE_S = 60          # phone away from the bed for this time before the phone gate passes
BED_HOLD_S = 600      # "in bed" stays true for 10 min after the radar last saw the user
OVERRIDE_S = 1800    # after a manual change, no automatic dim or off for 30 min
LEAVE_S = 120         # WIND_DOWN -> AWAKE when not lying for this time
EARLY_BED_MIN = 180   # lying down in the 3 h before bedtime gives WIND_DOWN
GET_UP_S = 2          # up for this time -> night light (see step())
RETURN_S = 60         # NIGHT_LIGHT -> LIGHTS_OFF after lying down again for this time
MOVE_CM_S = 15        # radar speed (cm/s) that counts as movement
MOTION_WINDOW_S = 5   # movement must be in the last 5 s
NAP_END_S = 600       # outside the bedtime window: LIGHTS_OFF -> AWAKE when the bed is empty this long
STALE_S = 30          # sensor data older than this is unknown, and no gate passes
UNSEEN_S = 60         # no phone signal for this time = "unseen" (counts as away)
HYST_DB = 3.0         # hysteresis (dB) around the calibrated phone threshold


def in_window(now: datetime, bed: time, wake: time) -> bool:
    """True between bedtime and wake time, also when the window crosses midnight."""
    t = now.time()
    return bed <= t < wake if bed < wake else (t >= bed or t < wake)


def next_wake(now: datetime, wake: time) -> datetime:
    w = now.replace(hour=wake.hour, minute=wake.minute, second=0, microsecond=0)
    return w if w > now else w + timedelta(days=1)


@dataclass
class PhoneLocator:
    """Find the phone zone from two BLE nodes: the sensor node at the bed and the
    lighting node near the phone charger.

    Each node reports [[address, ema_rssi, kind], ...]. iPhones change their BLE address
    approx. every 15 min. Both nodes hear the same address at the same time, so the
    comparison does not need a known address.
    Limit: it uses the strongest phone in the room. If it finds the phone of a different
    person, set phone_addr (fixed Android address or a beacon app).
    """
    threshold: float = 0.0          # if bed_rssi - desk_rssi is more than this, the phone is at the bed
    phone_addr: str = ""            # optional fixed address
    zone: str = "unknown"           # bed | away | unseen | unknown
    detail: dict = field(default_factory=dict)
    _last_seen: float = 0.0

    def diff(self, bed_list, desk_list):
        """bed - desk RSSI for the phone, or None. No signal at one node = -100 dBm."""
        bed = {a.lower(): r for a, r, *_ in bed_list or []}
        desk = {a.lower(): r for a, r, *_ in desk_list or []}
        addrs = [self.phone_addr.lower()] if self.phone_addr else set(bed) | set(desk)
        addrs = [a for a in addrs if a in bed or a in desk]
        if not addrs:
            return None, None, None, None
        a = max(addrs, key=lambda x: max(bed.get(x, -100), desk.get(x, -100)))
        b, d = bed.get(a, -100.0), desk.get(a, -100.0)
        return a, b, d, b - d

    def update(self, now_s: float, bed_list, desk_list) -> str:
        a, b, d, diff = self.diff(bed_list, desk_list)
        if diff is None:
            if now_s - self._last_seen > UNSEEN_S:
                self.zone = "unseen"
            self.detail = {"addr": None}
            return self.zone
        self._last_seen = now_s
        if diff > self.threshold + HYST_DB:
            self.zone = "bed"
        elif diff < self.threshold - HYST_DB:
            self.zone = "away"
        elif self.zone in ("unknown", "unseen"):
            self.zone = "bed" if diff >= self.threshold else "away"
        self.detail = {"addr": a, "bed": round(b, 1), "desk": round(d, 1), "diff": round(diff, 1)}
        return self.zone


def calibration_threshold(bed_diffs, desk_diffs):
    """Midpoint between the "phone in bed" and "phone on the charger" samples.
    Returns (threshold, separation_db, warning or None)."""
    if len(bed_diffs) < 10 or len(desk_diffs) < 10:
        return None, 0.0, "Not enough samples: is the phone awake (screen on) and are both nodes online?"
    mb = sorted(bed_diffs)[len(bed_diffs) // 2]          # median: not affected by a single reflection
    md = sorted(desk_diffs)[len(desk_diffs) // 2]
    sep = mb - md
    warn = None
    if sep < 2 * HYST_DB:
        warn = (f"Only {sep:.1f} dB between bed and desk: too close to tell apart reliably. "
                "Move the lamp node nearer the charger, or the sensor node nearer your pillow.")
    return (mb + md) / 2, sep, warn


@dataclass
class Engine:
    state: str = "AWAKE"            # AWAKE | WIND_DOWN | LIGHTS_OFF | NIGHT_LIGHT
    reason: str = ""
    posture_since: float = None
    posture_lost_since: float = None
    phone_away_since: float = None
    empty_since: float = None
    hold_until: float = 0.0
    up_since: float = None
    last_motion: float = None
    night_light: bool = True        # app feature switch
    gates: dict = field(default_factory=dict)

    def cancel(self, why="app", now_s=None, hold_s=OVERRIDE_S):
        """Manual override (dial turned, or "I'm awake" pressed). To the camera, reading in
        bed looks the same as sleep. Thus, automatic dim and off stop for hold_s."""
        self.state, self.reason = "AWAKE", f"cancelled ({why})"
        self.posture_since = self.phone_away_since = None
        self.hold_until = (now_s if now_s is not None else datetime.now().timestamp()) + hold_s

    def step(self, now: datetime, bed: time, wake: time, sleep_now: bool,
             sensor: dict, sensor_age_s: float, phone_zone: str) -> str:
        t = now.timestamp()
        fresh = sensor is not None and sensor_age_s <= STALE_S
        # Radar off in the app, or no power (radarOk 0): the camera alone decides if the bed
        # is occupied (bed_ago 0 = "in bed now").
        radar_off = fresh and ("bedAgo" not in sensor or sensor.get("radarOk", 1) == 0)
        bed_ago = 0 if radar_off else (sensor.get("bedAgo", -1) if fresh else -1)
        # Camera off, or not working (irS -1): the radar alone decides. The radar cannot
        # tell sitting from lying, so "lying" = in the bed zone and not moving.
        cam_off = fresh and (sensor.get("irS") is None or sensor.get("irS") < 0)
        no_bed_sensor = radar_off and cam_off
        ir = sensor.get("irS", EMPTY) if fresh and not cam_off else EMPTY
        occupied = fresh and not no_bed_sensor and 0 <= bed_ago <= BED_HOLD_S and (cam_off or ir != EMPTY)
        lying_now = occupied and (sensor.get("pk", 0) < MOVE_CM_S if cam_off else ir == LYING)
        window = in_window(now, bed, wake)
        mins_to_bed = (bed.hour * 60 + bed.minute - now.hour * 60 - now.minute) % 1440

        # "since" timers start when a condition becomes true, and reset when it becomes false
        phone_off = phone_zone == "off"           # phone tracking is off: skip this gate
        away_now = phone_off or phone_zone in ("away", "unseen")
        self.posture_since = (self.posture_since or t) if lying_now else None
        self.posture_lost_since = None if lying_now else (self.posture_lost_since or t)
        self.phone_away_since = (self.phone_away_since or t) if away_now else None
        self.empty_since = None if occupied else (self.empty_since or t)
        # Up in the night = the camera does not see lying, AND the radar saw movement or a
        # person outside the bed zone. Both are necessary, so a duvet or a radar reflection
        # alone does not switch on the light.
        if fresh and (sensor.get("pk", 0) >= MOVE_CM_S or (sensor.get("radarN", 0) > 0 and bed_ago >= 2)):
            self.last_motion = t
        # No radar: the camera alone decides if the user is up
        moved = radar_off or (self.last_motion is not None and t - self.last_motion <= MOTION_WINDOW_S)
        if cam_off:                               # no camera: up = the radar sees a person outside the bed zone
            up_now = fresh and not radar_off and sensor.get("radarN", 0) > 0 and bed_ago >= GET_UP_S
        else:
            up_now = fresh and ir != LYING and moved
        self.up_since = (self.up_since or t) if up_now else None

        posture_ok = self.posture_since is not None and t - self.posture_since >= POSTURE_S
        phone_ok = phone_off or (self.phone_away_since is not None and t - self.phone_away_since >= PHONE_S)
        time_ok = window or sleep_now
        self.gates = {
            "time": time_ok, "window": window, "sleepNow": sleep_now,
            "occupied": occupied, "lying": lying_now, "posture": posture_ok,
            "postureFor": 0 if self.posture_since is None else int(t - self.posture_since),
            "phone": phone_ok, "phoneZone": phone_zone,
            "phoneFor": 0 if self.phone_away_since is None else int(t - self.phone_away_since),
            "sensorFresh": fresh, "holdFor": max(0, int(self.hold_until - t)), "up": self.up_since is not None,
            "radarOff": bool(radar_off), "cameraOff": bool(cam_off), "noBedSensor": bool(no_bed_sensor),
            "phoneOff": phone_off,
        }

        if self.state in ("LIGHTS_OFF", "NIGHT_LIGHT"):
            if not window and not sleep_now:
                self._go("AWAKE", "wake time reached")
            elif not window and self.empty_since and t - self.empty_since >= NAP_END_S:
                self._go("AWAKE", "out of bed (nap over)")
            elif self.state == "LIGHTS_OFF" and self.night_light and self.up_since and t - self.up_since >= GET_UP_S:
                self._go("NIGHT_LIGHT", "got up in the night")
            elif (self.state == "NIGHT_LIGHT" and self.posture_since and t - self.posture_since >= RETURN_S
                  and away_now):
                self._go("LIGHTS_OFF", "back in bed")
            return self.state

        if t < self.hold_until:
            return self.state
        if time_ok and posture_ok and phone_ok:
            self._go("LIGHTS_OFF", "in bed, lying still, phone put down" +
                     (" (sleep now)" if sleep_now and not window else ""))
        elif self.state == "AWAKE" and posture_ok and not window and mins_to_bed <= EARLY_BED_MIN:
            self._go("WIND_DOWN", "in bed before bedtime")
        elif self.state == "WIND_DOWN" and self.posture_lost_since and t - self.posture_lost_since >= LEAVE_S:
            self._go("AWAKE", "sat up / got up")
        return self.state

    def _go(self, state, reason):
        self.state, self.reason = state, reason

    def lamp_mode(self):
        return {"AWAKE": "auto", "WIND_DOWN": "winddown", "LIGHTS_OFF": "off", "NIGHT_LIGHT": "nightlight"}[self.state]
