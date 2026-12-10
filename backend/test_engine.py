"""python -m unittest test_engine   (no extra packages needed)"""
import unittest
from datetime import datetime, time, timedelta
from engine import Engine, PhoneLocator, calibration_threshold, in_window, LYING, SIT, EMPTY

BED, WAKE = time(22, 0), time(7, 0)
IN_BED = {"bedAgo": 5, "irS": LYING, "radarN": 1}
SITTING = {"bedAgo": 5, "irS": SIT, "radarN": 1}
NOBODY = {"bedAgo": -1, "irS": EMPTY, "radarN": 0}
GETTING_UP = {"bedAgo": 1, "irS": SIT, "pk": 40, "radarN": 1}        # sat up, radar sees movement
WALKING = {"bedAgo": 5, "irS": EMPTY, "pk": 60, "radarN": 1}         # out of bed, crossing the room
DUVET_MISREAD = {"bedAgo": 30, "irS": EMPTY, "pk": 0, "radarN": 0}   # asleep, but the camera reads empty


def run(eng, start, minutes, sensor, phone="away", sleep_now=False, step_s=5):
    t = start
    for _ in range(int(minutes * 60 / step_s)):
        eng.step(t, BED, WAKE, sleep_now, sensor, 2, phone)
        t += timedelta(seconds=step_s)
    return t


class EngineTests(unittest.TestCase):
    def test_window_crosses_midnight(self):
        self.assertTrue(in_window(datetime(2026, 12, 5, 23, 30), BED, WAKE))
        self.assertTrue(in_window(datetime(2026, 12, 5, 6, 59), BED, WAKE))
        self.assertFalse(in_window(datetime(2026, 12, 5, 7, 0), BED, WAKE))
        self.assertFalse(in_window(datetime(2026, 12, 5, 21, 59), BED, WAKE))

    def test_early_bed_dims_then_turns_off_at_bedtime(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 21, 30), 3, IN_BED)
        self.assertEqual(e.state, "AWAKE")                      # 3 min < 4 min debounce
        t = run(e, t, 2, IN_BED)
        self.assertEqual(e.state, "WIND_DOWN")                  # lying 5 min, before bedtime
        t = run(e, t, 20, IN_BED)                               # still 21:55
        self.assertEqual(e.state, "WIND_DOWN")
        run(e, t, 6, IN_BED)                                    # passes 22:00
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_radar_switched_off_camera_alone_decides(self):
        e = Engine()                                            # radar off: the server discards the radar fields
        run(e, datetime(2026, 12, 5, 22, 10), 5, {"irS": LYING})
        self.assertTrue(e.gates["occupied"] and e.gates["posture"])
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_radar_unpowered_camera_alone_decides(self):
        e = Engine()                                            # board reports radarOk 0, bedAgo stays -1
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, {"irS": LYING, "bedAgo": -1, "radarN": 0, "radarOk": 0})
        self.assertEqual(e.state, "LIGHTS_OFF")
        run(e, t, 0.5, {"irS": SIT, "bedAgo": -1, "radarN": 0, "radarOk": 0})
        self.assertEqual(e.state, "NIGHT_LIGHT")                # got up: camera alone, no radar motion needed

    def test_camera_off_radar_alone_decides(self):
        e = Engine()                                            # camera off: posture withheld
        still = {"bedAgo": 0, "radarN": 1, "pk": 0, "radarOk": 1}
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, still)
        self.assertEqual(e.state, "LIGHTS_OFF")                # in the bed zone and not moving
        run(e, t, 0.5, {"bedAgo": 4, "radarN": 1, "pk": 40, "radarOk": 1})
        self.assertEqual(e.state, "NIGHT_LIGHT")               # radar sees you out of the bed zone

    def test_camera_off_moving_in_bed_is_not_lying(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 6, {"bedAgo": 0, "radarN": 1, "pk": 30, "radarOk": 1})
        self.assertTrue(e.gates["occupied"])
        self.assertFalse(e.gates["lying"])

    def test_camera_and_radar_off_never_turns_off(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 10, {"radarOk": 0, "bedAgo": -1, "irS": -1})
        self.assertTrue(e.gates["noBedSensor"])
        self.assertEqual(e.state, "AWAKE")

    def test_phone_off_skips_the_phone_check(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED, phone="off")
        self.assertTrue(e.gates["phone"])
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_scrolling_in_bed_never_turns_off(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 30, IN_BED, phone="bed")
        self.assertEqual(e.state, "AWAKE")                      # the lamp holds its own dim level
        self.assertTrue(e.gates["posture"])
        self.assertFalse(e.gates["phone"])

    def test_phone_put_down_needs_debounce(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED, phone="bed")
        t = run(e, t, 0.75, IN_BED, phone="away")
        self.assertEqual(e.state, "AWAKE")                      # 45 s < 60 s
        run(e, t, 0.5, IN_BED, phone="away")
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_sitting_up_resets_posture(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 22, 10), 3, IN_BED)
        t = run(e, t, 0.1, SITTING)
        run(e, t, 3, IN_BED)                                    # timer restarted: only 3 min lying
        self.assertEqual(e.state, "AWAKE")

    def test_stale_sensor_never_turns_off(self):
        e = Engine()
        t = datetime(2026, 12, 5, 23, 0)
        for i in range(200):
            e.step(t + timedelta(seconds=5 * i), BED, WAKE, False, IN_BED, 120, "away")
        self.assertEqual(e.state, "AWAKE")

    def test_toilet_trip_night_light_then_off(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        self.assertEqual(e.state, "LIGHTS_OFF")
        t = run(e, datetime(2026, 12, 6, 3, 0), 3 / 60, GETTING_UP, step_s=1)
        self.assertEqual(e.state, "NIGHT_LIGHT")                # on within ~3 s of sitting up
        self.assertEqual(e.lamp_mode(), "nightlight")
        t = run(e, t, 4, WALKING)                               # toilet and back
        t = run(e, t, 4, NOBODY)                                # (out of the room: still on)
        self.assertEqual(e.state, "NIGHT_LIGHT")
        t = run(e, t, 0.9, IN_BED)
        self.assertEqual(e.state, "NIGHT_LIGHT")                # 45 s lying: not yet
        run(e, t, 0.3, IN_BED)                                  # 60 s
        self.assertEqual(e.state, "LIGHTS_OFF")
        self.assertEqual(e.reason, "back in bed")

    def test_night_light_switched_off_in_app(self):
        e = Engine(night_light=False)
        run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        run(e, datetime(2026, 12, 6, 3, 0), 0.1, GETTING_UP, step_s=1)
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_no_night_light_from_duvet_misread_or_rolling_over(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        t = run(e, t, 10, DUVET_MISREAD)                        # camera says empty, radar: no movement
        t = run(e, t, 1, dict(IN_BED, pk=50, radarN=1))         # rolling over: movement, but lying
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_scrolling_after_toilet_keeps_night_light(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        t = run(e, datetime(2026, 12, 6, 3, 0), 0.1, GETTING_UP, step_s=1)
        run(e, t, 5, IN_BED, phone="bed")                       # back in bed, picked up the phone
        self.assertEqual(e.state, "NIGHT_LIGHT")

    def test_wake_time_ends_the_night(self):
        e = Engine()
        run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        run(e, datetime(2026, 12, 6, 6, 59), 2, IN_BED)
        self.assertEqual(e.state, "AWAKE")
        self.assertEqual(e.reason, "wake time reached")

    def test_lying_in_after_wake_time_is_not_wind_down(self):
        e = Engine()
        run(e, datetime(2026, 12, 6, 7, 30), 20, IN_BED)       # weekend lie-in
        self.assertEqual(e.state, "AWAKE")
        run(e, datetime(2026, 12, 6, 15, 0), 20, IN_BED)       # afternoon in bed: use Sleep now for a nap
        self.assertEqual(e.state, "AWAKE")

    def test_sleep_now_nap_ends_when_out_of_bed(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 15, 0), 5, IN_BED, sleep_now=True)
        self.assertEqual(e.state, "LIGHTS_OFF")
        run(e, t, 11, NOBODY, sleep_now=True)
        self.assertEqual(e.state, "AWAKE")

    def test_manual_override_pauses_auto_off(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 22, 10), 5, IN_BED)
        self.assertEqual(e.state, "LIGHTS_OFF")
        e.cancel("dial", now_s=t.timestamp())                   # reading in bed
        t = run(e, t, 29, IN_BED)
        self.assertEqual(e.state, "AWAKE")
        run(e, t, 2, IN_BED)                                    # hold over, conditions still true
        self.assertEqual(e.state, "LIGHTS_OFF")

    def test_wind_down_cancels_when_getting_up(self):
        e = Engine()
        t = run(e, datetime(2026, 12, 5, 20, 0), 5, IN_BED)
        self.assertEqual(e.state, "WIND_DOWN")
        run(e, t, 3, NOBODY)
        self.assertEqual(e.state, "AWAKE")


class PhoneTests(unittest.TestCase):
    def test_zone_with_hysteresis_and_rotating_address(self):
        p = PhoneLocator(threshold=0.0)
        self.assertEqual(p.update(0, [["AA:01", -50, "Apple"]], [["aa:01", -75, "Apple"]]), "bed")
        self.assertEqual(p.update(1, [["aa:01", -62, "Apple"]], [["aa:01", -60, "Apple"]]), "bed")   # inside hysteresis
        self.assertEqual(p.update(2, [["bb:02", -78, "Apple"]], [["bb:02", -52, "Apple"]]), "away")  # new address
        self.assertEqual(p.detail["addr"], "bb:02")

    def test_strongest_phone_wins_and_unseen(self):
        p = PhoneLocator()
        p.update(0, [["aa", -80, "x"], ["bb", -48, "x"]], [["aa", -60, "x"], ["bb", -70, "x"]])
        self.assertEqual(p.detail["addr"], "bb")
        self.assertEqual(p.update(30, [], []), "bed")            # not yet 60 s
        self.assertEqual(p.update(70, [], []), "unseen")

    def test_calibration(self):
        th, sep, warn = calibration_threshold([12, 14, 13] * 5, [-10, -8, -9] * 5)
        self.assertAlmostEqual(th, 2.0)
        self.assertIsNone(warn)
        self.assertIsNotNone(calibration_threshold([1] * 20, [0] * 20)[2])
        self.assertIsNone(calibration_threshold([1], [0])[0])


if __name__ == "__main__":
    unittest.main()
