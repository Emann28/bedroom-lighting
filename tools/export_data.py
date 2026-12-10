"""Export the collected data to CSV files.

    python export_data.py ../data/bedroom.db ../dataset              # sensor samples and events
    python export_data.py ../data/bedroom.db ../dataset --with-garmin # also the Garmin data

Output files:
  samples.csv      one row every 30 s: room lux, target, lamp %, phase, people count,
                   posture class and probability, engine state, phone zone, bed/desk RSSI.
                   There are no phone (BLE) addresses. The server does not store them.
  events.csv       each decision and app action, with its reason.
  garmin_days.csv  only with --with-garmin: HRV, resting HR, Body Battery, sleep stages.
                   This is health data (special category under UK GDPR). Publish it only
                   if you agree to make it public.
Uses the standard library only.
"""
import csv
import json
import os
import sqlite3
import sys
from datetime import datetime

SAMPLE_COLS = ["time", "lux", "target", "lamp", "phase", "people", "irS", "pLie", "state", "phone", "bed", "desk"]


def export(db_path, out_dir, with_garmin=False):
    con = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)   # read-only: does not change the data
    os.makedirs(out_dir, exist_ok=True)
    counts = {}

    with open(os.path.join(out_dir, "samples.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(SAMPLE_COLS)
        n = 0
        for ts, data in con.execute("SELECT ts, data FROM samples ORDER BY ts"):
            d = json.loads(data)
            w.writerow([datetime.fromtimestamp(ts).isoformat(timespec="seconds")] + [d.get(c) for c in SAMPLE_COLS[1:]])
            n += 1
        counts["samples.csv"] = n

    with open(os.path.join(out_dir, "events.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["time", "kind", "detail"])
        rows = con.execute("SELECT ts, kind, detail FROM events ORDER BY id").fetchall()
        w.writerows(rows)
        counts["events.csv"] = len(rows)

    if with_garmin:
        cur = con.execute("SELECT * FROM garmin_days ORDER BY date")
        cols = [c[0] for c in cur.description]
        with open(os.path.join(out_dir, "garmin_days.csv"), "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(cols)
            rows = cur.fetchall()
            w.writerows(rows)
        counts["garmin_days.csv"] = len(rows)
    con.close()
    return counts


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 2:
        sys.exit(__doc__)
    for name, n in export(args[0], args[1], "--with-garmin" in sys.argv).items():
        print(f"{name}: {n} rows")
