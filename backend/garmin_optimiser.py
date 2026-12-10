"""Garmin data -> bedtime for tonight.

GarminConnectSource gets the data from Garmin Connect with python-garminconnect.
The optimiser reads only the database, so a different data source can also save
the same dict with db.save_garmin_day().

    python garmin_optimiser.py login         # one time: email, password, MFA code -> saves tokens
    python garmin_optimiser.py dump [DATE]   # show the raw Garmin JSON (to check field names)
    python garmin_optimiser.py today         # fetch, save and show the bedtime for tonight
"""
import json
import os
import sys
from datetime import date, datetime, time, timedelta

CYCLE_MIN = 90          # one sleep cycle
LATENCY_MIN = 15        # time to fall asleep after lights-out
DEFAULT_NEED_S = 8 * 3600


# ----------------------------------------------------------------- adapter (polling)
class GarminConnectSource:
    """Field names are from the Garmin Connect JSON (python-garminconnect).
    A missing value becomes None, and the optimiser skips that check."""

    def __init__(self, tokenstore=None):
        self.tokenstore = os.path.expanduser(tokenstore or os.getenv("GARMIN_TOKENS", "~/.garminconnect"))
        self.client = None

    def login(self, interactive=False):
        from garminconnect import Garmin
        if interactive:
            from getpass import getpass
            self.client = Garmin(input("Garmin email: "), getpass("Garmin password: "),
                                 prompt_mfa=lambda: input("MFA code: "))
        else:
            self.client = Garmin()          # uses the saved tokens and refreshes them
        self.client.login(self.tokenstore)
        return self.client

    def raw(self, d):
        c = self.client or self.login()
        return {"hrv": c.get_hrv_data(d), "sleep": c.get_sleep_data(d), "summary": c.get_user_summary(d)}

    def fetch_day(self, d: str) -> dict:
        return parse_day(d, self.raw(d))


def parse_day(d, raw) -> dict:
    hrv = (raw.get("hrv") or {}).get("hrvSummary") or {}
    sleep = raw.get("sleep") or {}
    dto = sleep.get("dailySleepDTO") or {}
    summ = raw.get("summary") or {}
    need = dto.get("sleepNeed")
    need_min = (need.get("actual") or need.get("baseline")) if isinstance(need, dict) else None
    return {
        "date": d,
        "hrv_last_night": hrv.get("lastNightAvg"),
        "hrv_weekly_avg": hrv.get("weeklyAvg"),
        "hrv_balanced_low": (hrv.get("baseline") or {}).get("balancedLow"),
        "rhr": summ.get("restingHeartRate") or sleep.get("restingHeartRate"),
        "rhr_7d": summ.get("lastSevenDaysAvgRestingHeartRate"),
        "bb_wake": summ.get("bodyBatteryAtWakeTime"),
        "bb_latest": summ.get("bodyBatteryMostRecentValue"),
        "deep_s": dto.get("deepSleepSeconds"),
        "light_s": dto.get("lightSleepSeconds"),
        "rem_s": dto.get("remSleepSeconds"),
        "awake_s": dto.get("awakeSleepSeconds"),
        "sleep_s": dto.get("sleepTimeSeconds"),
        "sleep_need_s": need_min * 60 if need_min else None,
        "fetched_at": datetime.now().isoformat(timespec="seconds"),
    }


# ----------------------------------------------------------------- optimiser
def _mins(t: time):
    return t.hour * 60 + t.minute


def _hhmm(m):
    m %= 1440
    return f"{m // 60:02d}:{m % 60:02d}"


def recommend(days, wake: time, user_bed: time, ramp_min=0, fade_min=60, today=None):
    """days: newest first (from db.garmin_days). Returns tonight's plan.

    Lights-out is placed so that sleep onset + whole 90-min cycles ends exactly when the
    morning fade-in STARTS: the light comes up at a cycle boundary (light sleep), not in
    the middle of a late-night REM block.
    ramp_min: how long BEFORE wake time the fade-in starts. 0 because the lamp's sunrise
    starts at your wake time (light_schedule.h); change both together if you move it.
    """
    today = today or date.today().isoformat()
    last = days[0] if days and days[0]["date"] == today else None

    # 1) lights-out at a full sleep cycle, nearest to the chosen bedtime (a tie gives the later time)
    user_before_wake = (_mins(wake) - _mins(user_bed)) % 1440
    best = min(range(3, 8), key=lambda n: (abs(ramp_min + n * CYCLE_MIN + LATENCY_MIN - user_before_wake), n))
    aligned_before_wake = ramp_min + best * CYCLE_MIN + LATENCY_MIN

    # 2) tiredness triggers
    triggers, tips = [], []
    if last:
        hl, hw, low = last["hrv_last_night"], last["hrv_weekly_avg"], last["hrv_balanced_low"]
        if hl and ((low and hl < low) or (hw and hl < 0.9 * hw)):
            ref = f"your balanced range starts at {low:.0f}" if low and hl < low else f"7-day avg {hw:.0f}"
            triggers.append(f"HRV {hl:.0f} ms is suppressed ({ref})")
            tips.append("Keep tonight low-key: no hard training or alcohol late, and eat earlier.")
        r, r7 = last["rhr"], last["rhr_7d"]
        if r and r7 and r >= r7 + 3:
            triggers.append(f"resting HR {r:.0f} bpm is {r - r7:.0f} above your 7-day {r7:.0f}")
            tips.append("Elevated RHR often means stress, illness or alcohol: hydrate and wind down early.")
        bb = last["bb_latest"]
        if bb is not None and bb < 20:
            triggers.append(f"Body Battery is down to {bb:.0f}")
            tips.append("Battery is nearly flat: stop screens when the dimming starts.")
    debt = 0
    for d in days:
        if d["sleep_s"]:
            debt += max(0, (d["sleep_need_s"] or DEFAULT_NEED_S) - d["sleep_s"]) / 60
    if debt > 60:
        triggers.append(f"sleep debt is {debt:.0f} min over the last {len(days)} night{'s' * (len(days) != 1)}")
        tips.append("An earlier night is the fastest way to pay the debt back.")

    shift = 0 if not triggers else (30 if len(triggers) == 1 else 45)
    lights_out = _mins(wake) - aligned_before_wake - shift
    fade = fade_min + shift                            # the fade also starts earlier
    cycles = (aligned_before_wake + shift - ramp_min - LATENCY_MIN) / CYCLE_MIN

    if triggers:
        summary = (f"Bedtime moved {shift} min earlier to {_hhmm(lights_out)} because "
                   + "; ".join(triggers) + f". Dimming starts {_hhmm(lights_out - fade)}.")
    else:
        summary = (f"Recovery looks normal. Lights out {_hhmm(lights_out)} gives {best} full cycles "
                   f"before the lamp starts fading up at {_hhmm(_mins(wake) - ramp_min)}.")
        tips.append("Keep your usual routine.")
    if shift:
        summary += (" The extra time isn't a whole cycle, but tired nights usually mean falling "
                    "asleep faster, which pulls you back towards the cycle boundary.")

    night = None
    if last and last["sleep_s"]:
        night = {k: round((last[k + "_s"] or 0) / 60) for k in ("deep", "light", "rem", "awake")}
        night["total"] = round(last["sleep_s"] / 60)
        night["cycles"] = round(last["sleep_s"] / 60 / CYCLE_MIN, 1)

    return {"bedtime": _hhmm(lights_out), "windDownStart": _hhmm(lights_out - fade), "fadeMin": fade,
            "shiftMin": shift, "cycles": round(cycles, 2), "alignedCycles": best,
            "triggers": triggers, "tips": tips, "summary": summary, "sleepDebtMin": round(debt),
            "lastNight": night, "metrics": last, "dataDate": days[0]["date"] if days else None}


def refresh(db, source, today=None, days=30):
    """Store the last `days` days for the trend charts. Only today (still changing) and
    days not stored yet are fetched, so after the first run this is one day per call."""
    today = today or date.today()
    have = {r["date"] for r in db.garmin_days(days + 1)}
    for i in range(days):
        d = (today - timedelta(days=i)).isoformat()
        if i == 0 or d not in have:
            db.save_garmin_day(source.fetch_day(d))
    fill_weekly_averages(db)


def fill_weekly_averages(db):
    """Garmin leaves the 7-day HRV / resting-HR averages null until it has enough history
    (or on some watches never fills them). Work them out from the stored nights instead:
    mean of that day and the 6 before, when at least 3 of those days have a value."""
    rows = list(reversed(db.garmin_days(90)))                # oldest first
    for i, r in enumerate(rows):
        changed = False
        for day_key, avg_key in (("hrv_last_night", "hrv_weekly_avg"), ("rhr", "rhr_7d")):
            if r[avg_key] is None:
                vals = [x[day_key] for x in rows[max(0, i - 6):i + 1] if x[day_key] is not None]
                if len(vals) >= 3:
                    r[avg_key] = round(sum(vals) / len(vals), 1)
                    changed = True
        if changed:
            db.save_garmin_day(r)


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "today"
    src = GarminConnectSource()
    if cmd == "login":
        src.login(interactive=True)
        print("Logged in. Tokens saved to", src.tokenstore)
    elif cmd == "dump":
        print(json.dumps(src.raw(sys.argv[2] if len(sys.argv) > 2 else date.today().isoformat()),
                         indent=2, default=str))
    else:
        from db import DB
        db = DB(os.getenv("DB_PATH", "bedroom.db"))
        refresh(db, src)
        wake = time.fromisoformat(db.get("wake", "07:00"))
        bed = time.fromisoformat(db.get("bed", "22:00"))
        print(json.dumps(recommend(db.garmin_days(7), wake, bed), indent=2))
