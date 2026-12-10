"""SQLite storage (standard library only). One file: bedroom.db.

shortcut: SQLite, single user. Move to PostgreSQL only if several homes/users share one server.
"""
import json
import sqlite3
import threading

SCHEMA = """
CREATE TABLE IF NOT EXISTS settings (      -- app settings, all as text
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS garmin_days (   -- one row per wake-up date
  date             TEXT PRIMARY KEY,       -- YYYY-MM-DD (the morning the night ended)
  hrv_last_night   REAL,                   -- ms, hrvSummary.lastNightAvg
  hrv_weekly_avg   REAL,                   -- ms, hrvSummary.weeklyAvg (7-day)
  hrv_balanced_low REAL,                   -- ms, hrvSummary.baseline.balancedLow
  rhr              REAL,                   -- bpm
  rhr_7d           REAL,                   -- bpm, 7-day average
  bb_wake          REAL,                   -- Body Battery at wake
  bb_latest        REAL,                   -- most recent Body Battery when fetched
  deep_s INTEGER, light_s INTEGER, rem_s INTEGER, awake_s INTEGER,
  sleep_s          INTEGER,                -- total sleep
  sleep_need_s     INTEGER,                -- Garmin's sleep need, if the watch reports it
  fetched_at       TEXT
);
CREATE TABLE IF NOT EXISTS samples (      -- one snapshot every 30 s (60 days kept: the week of data for analysis)
  ts   INTEGER PRIMARY KEY,                -- epoch seconds
  data TEXT NOT NULL                       -- JSON: lux, target, lamp, people, irS, pLie, state, bed, desk...
);
CREATE TABLE IF NOT EXISTS events (        -- decision engine transitions, for "why did it do that?"
  id     INTEGER PRIMARY KEY AUTOINCREMENT,
  ts     TEXT NOT NULL,
  kind   TEXT NOT NULL,
  detail TEXT
);
"""

KEEP_DAYS = 60      # approx. 3000 rows each day; 60 days is a few MB

GARMIN_COLS = ["date", "hrv_last_night", "hrv_weekly_avg", "hrv_balanced_low", "rhr", "rhr_7d",
               "bb_wake", "bb_latest", "deep_s", "light_s", "rem_s", "awake_s", "sleep_s",
               "sleep_need_s", "fetched_at"]


class DB:
    def __init__(self, path="bedroom.db"):
        self.con = sqlite3.connect(path, check_same_thread=False)
        self.con.row_factory = sqlite3.Row
        self.lock = threading.Lock()          # the MQTT thread and the web requests use one connection
        with self.lock, self.con:
            self.con.executescript(SCHEMA)

    def get(self, key, default=None):
        with self.lock:
            r = self.con.execute("SELECT value FROM settings WHERE key=?", (key,)).fetchone()
        return json.loads(r[0]) if r else default

    def set(self, key, value):
        with self.lock, self.con:
            self.con.execute("INSERT OR REPLACE INTO settings VALUES (?,?)", (key, json.dumps(value)))

    def save_garmin_day(self, day: dict):
        """Save one day of Garmin data (from any data source)."""
        vals = [day.get(c) for c in GARMIN_COLS]
        with self.lock, self.con:
            self.con.execute(f"INSERT OR REPLACE INTO garmin_days VALUES ({','.join('?' * len(vals))})", vals)

    def garmin_days(self, n=7):
        """Newest first."""
        with self.lock:
            rows = self.con.execute("SELECT * FROM garmin_days ORDER BY date DESC LIMIT ?", (n,)).fetchall()
        return [dict(r) for r in rows]

    def event(self, ts, kind, detail=""):
        with self.lock, self.con:
            self.con.execute("INSERT INTO events (ts, kind, detail) VALUES (?,?,?)", (ts, kind, detail))
            self.con.execute("DELETE FROM events WHERE id <= (SELECT MAX(id) FROM events) - 500")

    def add_sample(self, ts, data: dict):
        with self.lock, self.con:
            self.con.execute("INSERT OR REPLACE INTO samples VALUES (?,?)", (int(ts), json.dumps(data)))
            self.con.execute("DELETE FROM samples WHERE ts < ?", (int(ts) - KEEP_DAYS * 86400,))

    def samples(self, since_ts):
        with self.lock:
            rows = self.con.execute("SELECT ts, data FROM samples WHERE ts >= ? ORDER BY ts", (int(since_ts),))
            return [dict(json.loads(d), t=ts) for ts, d in rows]

    def events(self, n=20):
        with self.lock:
            return [dict(r) for r in self.con.execute(
                "SELECT ts, kind, detail FROM events ORDER BY id DESC LIMIT ?", (n,))]
