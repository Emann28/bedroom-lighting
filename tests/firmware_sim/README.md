# Firmware simulations (design-stage emulation)

`Sensor_Node.ino` and `Lamp_Node.ino` compiled on a normal computer against small stand-in
versions of the ESP32 libraries (`Arduino.h`, `WiFi.h`, `mqtt_client.h`, the servo, the
sensors...). The real sketch code runs unchanged; only the hardware is pretend:

- the light sensor reads *ambient + what the lamp adds at the current servo angle*;
- the thermal camera returns real frames from the training dataset (`frames/`);
- MQTT messages are injected and published messages are captured;
- time runs as fast as the computer can go.

Run everything with `sh run.sh` (needs `g++`). Used during design to predict behaviour
before flashing: the evening fade never switches off while the server is connected, a 3am
trip gives a night light ~0.8 s after the command, every on/off parks the servo at 0° and
calls `triggerSolenoidPush()`, and the classifier agrees with scikit-learn on real frames.

`secrets.h` here is the example file, so the sketches compile without your passwords.
