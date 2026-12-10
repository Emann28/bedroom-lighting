#pragma once
typedef const char* esp_event_base_t;
typedef int esp_mqtt_event_id_t;
#define ESP_EVENT_ANY_ID -1
enum { MQTT_EVENT_CONNECTED=1, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_DATA };
struct esp_mqtt_event_t { const char* topic; int topic_len; const char* data; int data_len; int total_data_len; };
typedef esp_mqtt_event_t* esp_mqtt_event_handle_t;
struct esp_mqtt_client_config_t {
  struct { struct { const char* uri; } address; struct { int (*crt_bundle_attach)(void*); } verification; } broker;
  struct { const char* username; const char* client_id; struct { const char* password; } authentication; } credentials;
  struct { struct { const char* topic; const char* msg; int msg_len; int qos; int retain; } last_will; int keepalive; } session;
  struct { int size; int out_size; } buffer;
};
typedef void* esp_mqtt_client_handle_t;
inline esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t*){return (void*)1;}
typedef void (*esp_event_handler_t)(void*, esp_event_base_t, int32_t, void*);
inline int esp_mqtt_client_register_event(esp_mqtt_client_handle_t, esp_mqtt_event_id_t, esp_event_handler_t, void*){return 0;}
inline int esp_mqtt_client_start(esp_mqtt_client_handle_t){return 0;}
extern std::vector<std::pair<std::string,std::string>> g_pub;
inline int esp_mqtt_client_publish(esp_mqtt_client_handle_t, const char* t, const char* d, int, int, int){g_pub.push_back({t,d});return 1;}
inline int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t, const char*, int){return 1;}
