// MQTT 客户端：设备 ⇄ 云端（alarm/{dev}/cmd 下行，state/event/ack/online 上行）
#include "mqttc.h"

#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "trust.h"
#include <time.h>
#include <atomic>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "config.h"
#include "pins.h"
#include "secrets.h"
#include "settings.h"
#include "ui/ui.h"
#include "net/net_time.h"
#include "net/weather.h"
#include "core/alarms.h"

namespace {
WiFiClientSecure s_net;
PubSubClient s_mq;
uint32_t     s_lastTry = 0;      // 上次重连尝试
uint32_t     s_backoff = 3000;   // 退避
uint32_t     s_lastState = 0;

bool         s_light = false;
bool         s_acOn = false;
int          s_acTemp = 26;
struct Command { char json[2048]; };
struct Packet {
  char topic[48];
  char json[1536];
  size_t len;
  uint32_t connection;
  bool changeWifi;
};

QueueHandle_t s_commands = nullptr;
QueueHandle_t s_acks = nullptr;
QueueHandle_t s_state = nullptr;
std::atomic<uint32_t> s_connection{0};
std::atomic<bool> s_wifiAckAttempted{false};
bool s_wifiPending = false;
char s_pendingSsid[33];
char s_pendingPass[65];
const uint32_t kStateEveryMs = 20000;

bool sendAck(const char* id, bool ok, const char* err, bool changeWifi = false) {
  Packet packet{};
  JsonDocument doc;
  doc["id"] = id ? id : "";
  doc["ok"] = ok;
  if (!ok) doc["err"] = err ? err : "error";
  snprintf(packet.topic, sizeof(packet.topic), "alarm/%s/ack", DEV_ID);
  packet.len = serializeJson(doc, packet.json, sizeof(packet.json));
  packet.changeWifi = changeWifi;
  if (xQueueSend(s_acks, &packet, 0) == pdPASS) return true;
  Serial.println("[mqtt] ack queue full");
  return false;
}
}  // namespace

namespace mqttc {

bool online() { return s_connection.load() != 0; }

static long weatherEpoch() {
  unsigned long ms = weather::lastUpdate();
  if (!ms) return 0;
  time_t now = time(nullptr);
  if (now < 1600000000) return 0;      // 还没对上时间
  long ago = (long)((millis() - ms) / 1000);
  return (long)now - ago;
}

static void publishState() {
  const uint32_t connection = s_connection.load();
  if (!connection) return;
  const bool timeValid = net_time::timeOk();
  JsonDocument d;
  d["ts"]   = timeValid ? (long)time(nullptr) : 0;
  d["time_valid"] = timeValid;
  d["rev"] = alarms::revision();
  d["dirty"] = alarms::dirty();
  d["fw"]   = FW_VERSION;
  d["clock"] = timeValid ? ui::clockText() : "--:--:--";

  JsonObject alarm = d["alarm"].to<JsonObject>();
  alarm["on"] = alarms::anyOn();
  alarm["n"]  = alarms::count();

  JsonArray arr = d["alarms"].to<JsonArray>();
  for (int i = 0; i < alarms::count(); i++) {
    alarms::Alarm* a = alarms::at(i);
    JsonObject o = arr.add<JsonObject>();
    o["id"] = a->id;
    o["h"] = a->hour; o["m"] = a->min; o["mask"] = a->mask;
    o["on"] = a->on;  o["label"] = a->label;
  }

  JsonObject light = d["light"].to<JsonObject>();
  light["on"] = s_light;

  JsonObject ac = d["ac"].to<JsonObject>();
  ac["on"] = s_acOn;
  ac["temp"] = s_acTemp;

  JsonObject env = d["env"].to<JsonObject>();
  env["t"] = ui::tempC();
  env["cond"] = ui::condText();
  env["aqi"] = ui::aqi();
  env["city"] = settings::cityName();
  env["ts"] = weatherEpoch();          // 最近一次成功抓取天气的时间（epoch 秒）

  JsonObject net = d["net"].to<JsonObject>();
  net["rssi"] = WiFi.RSSI();
  net["ssid"] = net_time::ssid();
  net["ip"]   = WiFi.localIP().toString();

  static Packet packet{};
  packet.connection = connection;
  snprintf(packet.topic, sizeof(packet.topic), "alarm/%s/state", DEV_ID);
  packet.len = serializeJson(d, packet.json, sizeof(packet.json));
  if (packet.len == sizeof(packet.json)) {
    s_lastState = millis();
    Serial.println("[mqtt] state payload too large");
    return;
  }
  xQueueOverwrite(s_state, &packet);
  s_lastState = millis();
}

static void handleCmd(const char* json) {
  JsonDocument d;
  if (deserializeJson(d, json)) return;
  const char* id = d["id"] | "";
  const char* op = d["op"] | "";
  bool changed = false;

  if (!strcmp(op, "light.set")) {
    s_light = d["on"] | false;
    digitalWrite(PIN_RELAY, s_light ? HIGH : LOW);
    Serial.printf("[mqtt] light -> %d\n", s_light);
    sendAck(id, true, nullptr);
    changed = true;
  } else if (!strcmp(op, "ac.set")) {
    if (d["on"].is<bool>())   s_acOn = d["on"].as<bool>();
    if (d["temp"].is<int>())  s_acTemp = d["temp"].as<int>();
    Serial.printf("[mqtt] ac -> %d / %d\n", s_acOn, s_acTemp);
    sendAck(id, true, nullptr);
    changed = true;
  } else if (!strcmp(op, "wifi.set")) {
    const char* ssid = d["ssid"] | "";
    const char* pass = d["pass"] | "";
    if (!*ssid || strlen(ssid) > 32 || strlen(pass) > 64) { sendAck(id, false, "bad_wifi"); return; }
    if (s_wifiPending) { sendAck(id, false, "busy"); return; }
    if (!sendAck(id, true, nullptr, true)) return;
    snprintf(s_pendingSsid, sizeof(s_pendingSsid), "%s", ssid);
    snprintf(s_pendingPass, sizeof(s_pendingPass), "%s", pass);
    s_wifiPending = true;
  } else if (!strcmp(op, "alarm.sync")) {
    if (!d["rev"].is<uint32_t>() || !d["alarms"].is<JsonArray>() ||
        d["alarms"].size() > alarms::kMax) {
      sendAck(id, false, "bad_schedule");
      return;
    }
    uint32_t rev = d["rev"];
    if (rev < alarms::revision() || (rev == alarms::revision() && alarms::dirty())) {
      sendAck(id, false, "stale_rev");
      return;
    }
    alarms::Alarm tmp[alarms::kMax]{};
    int n = 0;
    for (JsonVariant item : d["alarms"].as<JsonArray>()) {
      JsonObject o = item.as<JsonObject>();
      const char* label = o["label"] | "";
      if (!o["h"].is<uint8_t>() || o["h"].as<int>() >= 24 ||
          !o["m"].is<uint8_t>() || o["m"].as<int>() >= 60 ||
          !o["mask"].is<uint8_t>() || o["mask"].as<int>() > 127 ||
          !o["on"].is<bool>() || !o["id"].is<uint32_t>() || !o["id"].as<uint32_t>() ||
          strlen(label) >= sizeof(tmp[n].label)) {
        sendAck(id, false, "bad_alarm");
        return;
      }
      alarms::setAlarm(tmp[n], o["h"], o["m"], o["mask"], o["on"], label);
      tmp[n++].id = o["id"];
    }
    if (!alarms::replaceAll(tmp, n, rev)) {
      sendAck(id, false, "nvs_write");
      return;
    }
    sendAck(id, true, nullptr);
    ui::redraw();
    changed = true;
  } else if (!strcmp(op, "config.set")) {
    if (d["hour12"].is<bool>())     settings::setHour12(d["hour12"].as<bool>());
    if (d["fahrenheit"].is<bool>()) settings::setFahrenheit(d["fahrenheit"].as<bool>());
    if (d["lang"].is<const char*>()) settings::setLang(strcmp(d["lang"], "en") == 0 ? 1 : 0);
    if (d["city"].is<const char*>()) {
      int idx = settings::findCity(d["city"]);
      if (idx >= 0 && idx != settings::cityIndex()) {
        settings::setCityIndex(idx);
        Serial.printf("[mqtt] city -> %s\n", settings::cityName());
        weather::restart();
      }
    }
    sendAck(id, true, nullptr);
    ui::redraw();
    changed = true;
  } else {
    sendAck(id, false, "unknown_op");
    return;
  }
  if (changed) publishState();
}

static void onMessage(char*, byte* payload, unsigned int len) {
  static Command cmd;
  if (len >= sizeof(cmd.json)) {
    Serial.println("[mqtt] command payload too large");
    return;
  }
  memcpy(cmd.json, payload, len);
  cmd.json[len] = 0;
  if (xQueueSend(s_commands, &cmd, 0) != pdPASS) {
    Serial.println("[mqtt] command queue full");
  }
}

static bool connect() {
  char online[48];
  snprintf(online, sizeof(online), "alarm/%s/online", DEV_ID);
  if (!s_mq.connect(DEV_ID, MQTT_USER, MQTT_PASS, online, 1, true,
                    "{\"online\":false}")) {
    Serial.printf("[mqtt] connect failed: %d\n", s_mq.state());
    return false;
  }
  char cmd[48];
  snprintf(cmd, sizeof(cmd), "alarm/%s/cmd", DEV_ID);
  if (!s_mq.subscribe(cmd, 1) || !s_mq.publish(online, "{\"online\":true}", true)) {
    s_mq.disconnect();
    return false;
  }
  s_backoff = 3000;
  Serial.printf("[mqtt] connected to %s\n", MQTT_HOST);
  return true;
}

static void sendPacket(const Packet& packet, bool retained) {
  if (!s_mq.connected() ||
      !s_mq.publish(packet.topic, (const uint8_t*)packet.json, packet.len, retained)) {
    Serial.printf("[mqtt] publish failed: %s\n", packet.topic);
  }
  if (packet.changeWifi) s_wifiAckAttempted.store(true);
}

static void worker(void*) {
  s_net.setCACert(kRootCA);
  s_net.setHandshakeTimeout(8);
  s_mq.setClient(s_net);
  s_mq.setServer(MQTT_HOST, MQTT_PORT);
  s_mq.setCallback(onMessage);
  if (!s_mq.setBufferSize(2176)) {
    Serial.println("[mqtt] could not allocate transport buffer");
    vTaskDelete(nullptr);
    return;
  }
  s_mq.setKeepAlive(30);

  uint32_t generation = 0;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED || !net_time::timeOk()) {
      if (s_net.connected()) s_net.stop();
    } else if (!s_mq.connected() && millis() - s_lastTry >= s_backoff) {
      s_lastTry = millis();
      if (connect()) {
        s_connection.store(++generation);
      } else {
        s_backoff = s_backoff < 30000 ? s_backoff * 2 : 60000;
      }
    }

    static Packet packet;
    if (s_mq.connected() && uxQueueSpacesAvailable(s_commands) > 0) s_mq.loop();
    if (!s_mq.connected()) s_connection.store(0);
    while (xQueueReceive(s_acks, &packet, 0) == pdPASS) sendPacket(packet, false);
    if (xQueueReceive(s_state, &packet, 0) == pdPASS &&
        packet.connection == s_connection.load()) {
      sendPacket(packet, true);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void begin() {
  pinMode(PIN_RELAY, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);
  if (!strlen(MQTT_HOST)) return;

  s_commands = xQueueCreate(4, sizeof(Command));
  s_acks = xQueueCreate(4, sizeof(Packet));
  s_state = xQueueCreate(1, sizeof(Packet));
  if (!s_commands || !s_acks || !s_state ||
      xTaskCreate(worker, "mqtt", 10240, nullptr, 1, nullptr) != pdPASS) {
    if (s_commands) vQueueDelete(s_commands);
    if (s_acks) vQueueDelete(s_acks);
    if (s_state) vQueueDelete(s_state);
    s_commands = s_acks = s_state = nullptr;
    Serial.println("[mqtt] worker unavailable");
  }
}

void loop() {
  if (!s_commands) return;
  if (s_wifiPending && s_wifiAckAttempted.exchange(false)) {
    net_time::setCredentials(s_pendingSsid, s_pendingPass);
    s_pendingPass[0] = 0;
    s_wifiPending = false;

  }

  static Command cmd;
  if (uxQueueSpacesAvailable(s_acks) > 0 &&
      xQueueReceive(s_commands, &cmd, 0) == pdPASS) {
    handleCmd(cmd.json);
  }

  static uint32_t lastConnection = 0;
  static bool lastTimeValid = false;
  const uint32_t connection = s_connection.load();
  const bool timeValid = net_time::timeOk();
  if (connection && (connection != lastConnection || timeValid != lastTimeValid ||
                     millis() - s_lastState > kStateEveryMs)) {
    publishState();
  }
  lastConnection = connection;
  lastTimeValid = timeValid;
}

}  // namespace mqttc
