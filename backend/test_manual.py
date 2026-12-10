"""Manual mode (automatic brightness off in the app): the server pauses sensing and keeps nothing about people."""
import os
import tempfile

import pytest

pytest.importorskip("paho.mqtt.client")
pytest.importorskip("fastapi")
os.environ.setdefault("APP_TOKEN", "x" * 30)
os.environ["DB_PATH"] = tempfile.mktemp(suffix=".db")
import app  # noqa: E402

SENSOR = {"people": 2, "radarN": 2, "tg": [[1, 2, 0]], "ir": 1, "irS": 1, "p": [0, .9, .1],
          "ble": [["aa", -60, "Apple"]], "wifi": -50}


@pytest.mark.parametrize("auto", [True, False])
def test_manual_mode_pauses_sensing(monkeypatch, auto):
    sent = []
    monkeypatch.setattr(app.mq, "publish", lambda topic, body, qos=0, retain=False: sent.append((topic, body)))
    now = app.clock.time()
    app.latest["sensor"] = (now, SENSOR)
    app.latest["lamp"] = (now, {"auto": auto, "lux": 40, "ble": []})
    app.frame.update(t=now, temps=[20.0] * 768, zone=[0, 1, 0, 1])
    app.published.clear()
    app.last_sample = 0
    app.tick()
    st = app.state()
    manual = not auto
    assert ("bedroom/sensor/cmd", '{"sense":%d,"radar":1,"camera":1,"phone":1}' % (0 if manual else 1)) in sent
    assert ("people" in st["sensor"]["data"]) is auto
    assert (app.get_frame()["temps"] is None) is manual
    sample = app.db.samples(0)[-1]
    assert sample["lux"] == (None if manual else 40) and (sample["people"] is None) is manual


def test_manual_mode_hides_light_and_garmin(monkeypatch):
    monkeypatch.setattr(app.mq, "publish", lambda *a, **k: None)
    now = app.clock.time()
    app.latest["lamp"] = (now, {"auto": False, "lux": None, "target": 25, "manual": 30})
    app.garmin_state["rec"] = {"bedtime": "21:45"}
    st = app.state()
    assert "lux" not in st["lamp"]["data"] and "target" not in st["lamp"]["data"]
    assert st["garmin"] == {} and app.garmin_days() == []


def test_camera_and_phone_switches(monkeypatch):
    sent = []
    monkeypatch.setattr(app.mq, "publish", lambda topic, body, qos=0, retain=False: sent.append((topic, body)))
    now = app.clock.time()
    app.latest["sensor"] = (now, SENSOR)
    app.latest["lamp"] = (now, {"auto": True, "lux": 40, "ble": [["aa", -70, "Apple"]]})
    app.frame.update(t=now, temps=[20.0] * 768, zone=[0, 1, 0, 1])
    app.db.set("camera_on", False)
    app.db.set("phone_on", False)
    try:
        app.published.clear()
        app.tick()
        st = app.state()
        assert ("bedroom/sensor/cmd", '{"sense":1,"radar":1,"camera":0,"phone":0}') in sent
        assert "irS" not in st["sensor"]["data"] and "ble" not in st["sensor"]["data"]
        assert "people" in st["sensor"]["data"]               # radar still reported
        assert app.get_frame()["temps"] is None and st["phone"] == {}
        assert st["engine"]["gates"]["cameraOff"] and st["engine"]["gates"]["phoneOff"]
    finally:
        app.db.set("camera_on", True)
        app.db.set("phone_on", True)
