// Copy this file to secrets.h in the same folder, then fill it in.
// Git does not track secrets.h (see .gitignore).
#pragma once
const char* WIFI_SSID = "your-wifi-name";        // 2.4 GHz network
const char* WIFI_PASS = "your-wifi-password";
const char* MQTT_URI  = "mqtt://192.168.1.20:1883";   // server IP address on the home network
const char* MQTT_PASS = "the-sensor-password-you-made-with-mosquitto_passwd";
