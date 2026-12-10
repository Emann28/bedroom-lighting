#!/bin/sh
# Runs both ESP32 sketches on a computer with simulated hardware (no boards necessary).
# Needs g++ (macOS: xcode-select --install). Usage:  sh run.sh
set -e
cd "$(dirname "$0")"
mkdir -p build
build() { g++ -std=gnu++17 -Wall -Wno-unused-function -Wno-format-truncation -I. -I../../firmware/Lamp_Node -o "build/$1" "$1.cpp"; }
for t in sensor_frames sensor_radar_targets sensor_radar_raw sensor_bed_empty sensor_radar_off sensor_camera_phone_off sensor_manual lamp_night_messages lamp_evening_fade lamp_toilet_trip lamp_automation_switch; do
  build $t
done
echo "== Sensor board: real thermal frames from the dataset -> on-board model -> MQTT message"; ./build/sensor_frames
echo; echo "== Sensor board: radar targets in the published state";                   ./build/sensor_radar_targets
echo; echo "== Sensor board: decoding raw LD2450 values";                              ./build/sensor_radar_raw
echo; echo "== Sensor board: radar overrules the camera when you are seen out of bed"; ./build/sensor_bed_empty
echo; echo "== Sensor board: radar off or unpowered -> camera alone";                 ./build/sensor_radar_off
echo; echo "== Sensor board: camera and phone switches";                           ./build/sensor_camera_phone_off
echo; echo "== Sensor board: manual mode pauses all sensing";                         ./build/sensor_manual
echo; echo "== Lamp board: a night of server messages (off, manual, wind-down, lost server)"; ./build/lamp_night_messages
echo; echo "== Lamp board: evening through bedtime, with and without the server";      ./build/lamp_evening_fade | tail -1; ./build/lamp_evening_fade noserver | tail -1
echo; echo "== Lamp board: 3am toilet trip (angle-0 push sequence, night light)";      ./build/lamp_toilet_trip
echo; echo "== Lamp board: sleep automation switch";                                   ./build/lamp_automation_switch
