// bedroom_net.h: MQTT and BLE code for both nodes.
// Sensor_Node and Lamp_Node have the same copy of this file. If you change one copy,
// copy it to the other folder.
//
//  - MQTT client: esp-mqtt from the ESP32 Arduino core (no library to install).
//    It runs in its own task and connects again automatically.
//  - BLE phone tracker: finds phones and smooths each RSSI with an exponential
//    moving average (EMA). It runs in its own task.
//
// Wi-Fi and BLE use the same 2.4 GHz radio. Obey these two rules:
//   1. Keep the BLE scan window at 30 ms in each 100 ms. A longer window stops Wi-Fi.
//   2. Do not call WiFi.setSleep(false). With BLE on, Wi-Fi modem sleep is necessary.
#pragma once
#include <WiFi.h>
#include "mqtt_client.h"
#include "esp_crt_bundle.h"
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ============================== MQTT ==============================
struct MqttMsg { char topic[40]; char data[700]; };

static esp_mqtt_client_handle_t mqttClient = nullptr;
static QueueHandle_t mqttInbox = nullptr;
static volatile bool mqttUp = false;
static const char* const* mqttSubs = nullptr;
static int mqttSubCount = 0;
static char mqttOnlineTopic[40];

// This runs in the MQTT task. It only puts messages in a queue. loop() processes them.
static void mqttEvent(void*, esp_event_base_t, int32_t id, void* data) {
  esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
  if (id == MQTT_EVENT_CONNECTED) {
    mqttUp = true;
    esp_mqtt_client_publish(mqttClient, mqttOnlineTopic, "1", 1, 1, 1);
    for (int i = 0; i < mqttSubCount; i++) esp_mqtt_client_subscribe(mqttClient, mqttSubs[i], 1);
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    mqttUp = false;
  } else if (id == MQTT_EVENT_DATA && mqttInbox) {
    MqttMsg m;
    if (e->data_len != e->total_data_len) return;                    // ignore split messages
    if (e->topic_len >= (int)sizeof(m.topic) || e->data_len >= (int)sizeof(m.data)) return;
    memcpy(m.topic, e->topic, e->topic_len); m.topic[e->topic_len] = 0;
    memcpy(m.data, e->data, e->data_len);    m.data[e->data_len] = 0;
    xQueueSend(mqttInbox, &m, 0);                                    // if the queue is full, drop the message
  }
}

// uri: "mqtt://192.168.1.20:1883" on the home network, or "mqtts://host:8883" with TLS.
static void mqttStart(const char* uri, const char* user, const char* pass, const char* clientId,
                      const char* onlineTopic, const char* const* subs, int subCount) {
  strlcpy(mqttOnlineTopic, onlineTopic, sizeof(mqttOnlineTopic));
  mqttSubs = subs; mqttSubCount = subCount;
  mqttInbox = xQueueCreate(6, sizeof(MqttMsg));
  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.uri = uri;
  if (strncmp(uri, "mqtts", 5) == 0) cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.credentials.username = user;
  cfg.credentials.authentication.password = pass;
  cfg.credentials.client_id = clientId;
  cfg.session.last_will.topic = mqttOnlineTopic;   // the broker sends "0" if the node disconnects
  cfg.session.last_will.msg = "0";
  cfg.session.last_will.msg_len = 1;
  cfg.session.last_will.qos = 1;
  cfg.session.last_will.retain = 1;
  cfg.session.keepalive = 15;
  cfg.buffer.out_size = 6144;                    // space for the 4.5 KB thermal frame
  mqttClient = esp_mqtt_client_init(&cfg);
  esp_mqtt_client_register_event(mqttClient, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, mqttEvent, nullptr);
  esp_mqtt_client_start(mqttClient);
}

static bool mqttPublish(const char* topic, const char* payload, bool retain = false) {
  if (!mqttUp) return false;
  return esp_mqtt_client_publish(mqttClient, topic, payload, 0, retain ? 1 : 0, retain ? 1 : 0) >= 0;
}

static bool mqttReceive(MqttMsg& m) { return mqttInbox && xQueueReceive(mqttInbox, &m, 0) == pdTRUE; }

// Simple readers for the flat JSON from the server.
// Limit: no nested objects and no escaped quotes. For nested JSON, use ArduinoJson.
static bool jsonNum(const char* js, const char* key, double& out) {
  char pat[24]; snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char* p = strstr(js, pat);
  if (!p) return false;
  p += strlen(pat);
  char* end; double v = strtod(p, &end);
  if (end == p) return false;
  out = v; return true;
}
static bool jsonStr(const char* js, const char* key, char* out, size_t n) {
  char pat[24]; snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char* p = strstr(js, pat);
  if (!p) return false;
  p += strlen(pat);
  size_t i = 0;
  while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
  out[i] = 0;
  return *p == '"';
}

// ============================== BLE phones ==============================
const float    RSSI_EMA_ALPHA  = 0.3f;    // EMA weight of each new advert (0..1, higher = faster)
const uint32_t PHONE_FORGET_MS = 15000;   // remove an address after this time without adverts
const int      MAX_PHONES      = 16;

struct Phone { char addr[18]; char kind[28]; float ema; uint32_t lastMs; bool used; };
static Phone phones[MAX_PHONES];
static portMUX_TYPE phoneMux = portMUX_INITIALIZER_UNLOCKED;

// ---- phone identification ----
static bool hasUuid16(BLEAdvertisedDevice& d, uint16_t uuid) {
  BLEUUID target(uuid);
  if (d.haveServiceUUID())
    for (int i = 0; i < d.getServiceUUIDCount(); i++)
      if (d.getServiceUUID(i).equals(target)) return true;
  if (d.haveServiceData())
    for (int i = 0; i < d.getServiceDataCount(); i++)
      if (d.getServiceDataUUID(i).equals(target)) return true;
  return false;
}

static const char* classifyPhone(BLEAdvertisedDevice& d) {
  if (d.haveName()) {
    String n = d.getName();
    n.toLowerCase();
    if (n.indexOf("iphone") >= 0) return "iPhone (name)";
    if (n.indexOf("galaxy") >= 0) return "Samsung (name)";
    if (n.indexOf("pixel")  >= 0) return "Pixel (name)";
    if (n.indexOf("phone")  >= 0) return "Phone (name)";
  }
  if (d.haveAppearance() && (d.getAppearance() >> 6) == 0x01) return "Phone (appearance)";
  if (d.haveManufacturerData()) {
    String m = d.getManufacturerData();
    if (m.length() >= 3) {
      uint16_t company = (uint8_t)m[0] | ((uint8_t)m[1] << 8);
      uint8_t  type    = (uint8_t)m[2];
      if (company == 0x004C) {  // Apple
        switch (type) {
          case 0x10: return "Apple (Nearby Info)";
          case 0x0C: return "Apple (Handoff)";
          case 0x0F: return "Apple (Nearby Action)";
          case 0x05: return "Apple (AirDrop)";
          case 0x0D:
          case 0x0E: return "Apple (Hotspot)";
          default:   return nullptr;  // AirPods, Macs, Find My...
        }
      }
      if (company == 0x0075) return "Samsung";
      if (company == 0x00E0) return "Google";
    }
  }
  if (hasUuid16(d, 0xFD5A)) return "Samsung (SmartThings Find)";
  if (hasUuid16(d, 0xFEF3)) return "Google (Nearby/Quick Share)";
  return nullptr;
}

class PhoneScanCb : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice d) override {          // runs in the BLE task: keep it short
    const char* kind = classifyPhone(d);
    if (!kind) return;
    String addr = d.getAddress().toString().c_str();
    int rssi = d.getRSSI();
    uint32_t now = millis();
    portENTER_CRITICAL(&phoneMux);
    int slot = -1;
    for (int i = 0; i < MAX_PHONES && slot < 0; i++)                      // 1) known address
      if (phones[i].used && strcmp(phones[i].addr, addr.c_str()) == 0) slot = i;
    if (slot >= 0) {
      phones[slot].ema = RSSI_EMA_ALPHA * rssi + (1 - RSSI_EMA_ALPHA) * phones[slot].ema;
    } else {
      for (int i = 0; i < MAX_PHONES && slot < 0; i++)                    // 2) free slot
        if (!phones[i].used) slot = i;
      if (slot < 0) {                                                     // 3) table full: use the oldest slot
        slot = 0;
        for (int i = 1; i < MAX_PHONES; i++) if (phones[i].lastMs < phones[slot].lastMs) slot = i;
      }
      strlcpy(phones[slot].addr, addr.c_str(), sizeof(phones[slot].addr));
      strlcpy(phones[slot].kind, kind, sizeof(phones[slot].kind));
      phones[slot].ema = rssi;
      phones[slot].used = true;
    }
    phones[slot].lastMs = now;
    portEXIT_CRITICAL(&phoneMux);
  }
};

static volatile bool blePaused = false;   // true = no scan (manual mode or tracking off)

static void bleTask(void*) {
  BLEScan* scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(new PhoneScanCb(), true);   // true = report each advert
  scan->setActiveScan(true);                                     // scan responses give the phone names
  scan->setInterval(100);
  scan->setWindow(30);                                           // 30 % of radio time; Wi-Fi uses the rest
  for (;;) {
    if (blePaused) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
    scan->start(3, false);
    scan->clearResults();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

static void bleStart() {
  BLEDevice::init("");
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 1, nullptr, 0);
}

// Phones heard in the last PHONE_FORGET_MS, strongest first:
// [["aa:bb:cc:dd:ee:ff",-61.2,"Apple (Nearby Info)"],...]
static void phonesJson(char* out, size_t n, int maxN = 4) {
  if (blePaused) {
    portENTER_CRITICAL(&phoneMux);
    for (auto& p : phones) p.used = false;
    portEXIT_CRITICAL(&phoneMux);
    strlcpy(out, "[]", n);
    return;
  }
  Phone copy[MAX_PHONES];
  portENTER_CRITICAL(&phoneMux);
  memcpy(copy, phones, sizeof(copy));
  portEXIT_CRITICAL(&phoneMux);
  uint32_t now = millis();
  size_t len = strlcpy(out, "[", n);
  for (int k = 0; k < maxN; k++) {
    int best = -1;
    for (int i = 0; i < MAX_PHONES; i++)
      if (copy[i].used && now - copy[i].lastMs < PHONE_FORGET_MS && (best < 0 || copy[i].ema > copy[best].ema)) best = i;
    if (best < 0) break;
    len += snprintf(out + len, len < n ? n - len : 0, "%s[\"%s\",%.1f,\"%s\"]",
                    k ? "," : "", copy[best].addr, copy[best].ema, copy[best].kind);
    copy[best].used = false;
  }
  if (len + 2 <= n) strlcat(out, "]", n);
  else strlcpy(out, "[]", n);                                   // send valid JSON only
}
