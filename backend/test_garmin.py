"""python -m unittest test_garmin   (no Garmin account or extra packages needed)"""
import os
import tempfile
import unittest
from datetime import date, time
from db import DB
from garmin_optimiser import parse_day, recommend, refresh

TODAY = "2026-12-05"
RAW = {  # shape of python-garminconnect responses (trimmed)
    "hrv": {"hrvSummary": {"lastNightAvg": 38, "weeklyAvg": 46, "baseline": {"balancedLow": 41}}},
    "sleep": {"dailySleepDTO": {"sleepTimeSeconds": 6 * 3600, "deepSleepSeconds": 3600,
                                "lightSleepSeconds": 3 * 3600, "remSleepSeconds": 5400,
                                "awakeSleepSeconds": 900, "sleepNeed": {"actual": 480}},
              "restingHeartRate": 57},
    "summary": {"restingHeartRate": 58, "lastSevenDaysAvgRestingHeartRate": 54,
                "bodyBatteryAtWakeTime": 55, "bodyBatteryMostRecentValue": 18},
}


def day(d, **kw):
    base = {"date": d, "hrv_last_night": 46, "hrv_weekly_avg": 46, "hrv_balanced_low": 41, "rhr": 54,
            "rhr_7d": 54, "bb_wake": 80, "bb_latest": 50, "deep_s": 5400, "light_s": 14400,
            "rem_s": 6300, "awake_s": 600, "sleep_s": 8 * 3600, "sleep_need_s": 8 * 3600, "fetched_at": ""}
    base.update(kw)
    return base


class OptimiserTests(unittest.TestCase):
    def test_parse(self):
        d = parse_day(TODAY, RAW)
        self.assertEqual((d["hrv_last_night"], d["rhr"], d["rhr_7d"], d["bb_latest"]), (38, 58, 54, 18))
        self.assertEqual(d["sleep_need_s"], 480 * 60)
        self.assertIsNone(parse_day(TODAY, {"hrv": None, "sleep": None, "summary": None})["rhr"])

    def test_normal_night_is_cycle_aligned(self):
        r = recommend([day(TODAY)], time(7, 0), time(22, 0), today=TODAY)
        self.assertEqual(r["shiftMin"], 0)
        # lamp fades up from 07:00 = onset + 6 x 90 min; lights-out = onset - 15 min latency
        self.assertEqual(r["bedtime"], "21:45")
        self.assertEqual(r["alignedCycles"], 6)
        self.assertEqual(r["cycles"], 6.0)

    def test_one_trigger_shifts_30(self):
        r = recommend([day(TODAY, rhr=59)], time(7, 0), time(22, 45), today=TODAY)
        self.assertEqual(r["shiftMin"], 30)
        self.assertEqual(r["bedtime"], "22:45")            # aligned 23:15 (5 cycles) - 30 min
        self.assertEqual(r["windDownStart"], "21:15")      # 60 + 30 min of dimming
        self.assertIn("resting HR", r["summary"])

    def test_many_triggers_shift_45(self):
        d = parse_day(TODAY, RAW)
        r = recommend([d], time(7, 0), time(22, 45), today=TODAY)
        self.assertEqual(r["shiftMin"], 45)
        self.assertEqual(len(r["triggers"]), 4)             # HRV, RHR, Body Battery, debt (120 min)
        self.assertEqual(r["sleepDebtMin"], 120)
        self.assertEqual(r["lastNight"]["cycles"], 4.0)

    def test_stale_data_ignored_but_debt_counts(self):
        days = [day("2026-12-04", sleep_s=6 * 3600), day("2026-12-03", sleep_s=7 * 3600)]
        r = recommend(days, time(7, 0), time(22, 45), today=TODAY)
        self.assertIsNone(r["metrics"])
        self.assertEqual(r["sleepDebtMin"], 180)
        self.assertEqual(r["shiftMin"], 30)

    def test_missing_weekly_averages_are_worked_out(self):
        raw = {"hrv": {"hrvSummary": {"lastNightAvg": 40, "weeklyAvg": None, "baseline": {"balancedLow": 35}}},
               "sleep": None, "summary": {"restingHeartRate": 55, "lastSevenDaysAvgRestingHeartRate": None}}
        hrv = iter([40, 50, 60, 70, 80, 90, 100, 110, 120, 130] * 3)
        class Fake:
            def fetch_day(self, d):
                day = parse_day(d, raw)
                day["hrv_last_night"] = next(hrv)
                return day
        with tempfile.TemporaryDirectory() as tmp:
            db = DB(os.path.join(tmp, "t.db"))
            refresh(db, Fake(), today=date(2026, 12, 5), days=10)
            rows = list(reversed(db.garmin_days(10)))           # oldest first: hrv 130, 120, ... 40
            self.assertIsNone(rows[0]["hrv_weekly_avg"])        # 1 night: not enough
            self.assertIsNone(rows[1]["hrv_weekly_avg"])        # 2 nights
            self.assertEqual(rows[2]["hrv_weekly_avg"], 120.0)  # mean of 130, 120, 110
            self.assertEqual(rows[9]["hrv_weekly_avg"], 70.0)   # mean of last 7: 100..40
            self.assertEqual(rows[9]["rhr_7d"], 55.0)
            self.assertEqual(rows[9]["hrv_balanced_low"], 35)   # Garmin's own values untouched

    def test_refresh_stores_month_then_only_today(self):
        calls = []
        class Fake:
            def fetch_day(self, d):
                calls.append(d)
                return parse_day(d, RAW)
        with tempfile.TemporaryDirectory() as tmp:
            db = DB(os.path.join(tmp, "t.db"))
            refresh(db, Fake(), today=date(2026, 12, 5))
            self.assertEqual(len(db.garmin_days(60)), 30)
            self.assertEqual(db.garmin_days(1)[0]["date"], TODAY)
            calls.clear()
            refresh(db, Fake(), today=date(2026, 12, 5))
            self.assertEqual(calls, [TODAY])                  # later runs: just today
            db.set("bed", "22:30")
            self.assertEqual(db.get("bed"), "22:30")


if __name__ == "__main__":
    unittest.main()
