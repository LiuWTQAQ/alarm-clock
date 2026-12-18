#include "net_time.h"
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <time.h>
#include <atomic>
#include "secrets.h"

namespace {

enum State { S_WIFI, S_TIME, S_OK };
State    s_state    = S_WIFI;
uint32_t s_lastTry  = 0;
uint32_t s_lastSync = 0;
uint32_t s_reconnectAt = 0;
bool s_reconnectPending = false;
uint32_t s_resumeWifiAt = 0;
bool s_wifiPaused = false;
std::atomic<int> s_reason{0};

char     s_ssid[33] = WIFI_SSID;
char     s_pass[65] = WIFI_PASS;

const char* kNtp[3] = {"ntp.aliyun.com", "ntp.tencent.com", "cn.pool.ntp.org"};
const char* kTz     = "CST-8";                 // Asia/Shanghai, no DST

void startSntp() {
  configTzTime(kTz, kNtp[0], kNtp[1], kNtp[2]);
}

void loadCreds() {
  Preferences p;
  if (!p.begin("wifi", true)) return;
  String ssid = p.getString("ssid", "");
  String pass = p.getString("pass", "");
  p.end();
  if (ssid.length() && ssid.length() < sizeof(s_ssid) && pass.length() < sizeof(s_pass)) {
    strncpy(s_ssid, ssid.c_str(), sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = 0;
    strncpy(s_pass, pass.c_str(), sizeof(s_pass) - 1);
    s_pass[sizeof(s_pass) - 1] = 0;
  }
}

}  // namespace

int net_time::disconnectReason() { return s_reason.load(); }

void net_time::begin() {
  // A warm reset can retain valid UTC even when SNTP is unreachable.
  setenv("TZ", kTz, 1);
  tzset();
  loadCreds();
  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
    s_reason.store(info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);                        // keeps SPI/TFT timing stable
  WiFi.begin(s_ssid, s_pass);
  s_lastTry = millis();
  Serial.printf("[net] connecting to %s\n", s_ssid);
}

const char* net_time::ssid() {
  // 注意：WiFi.SSID() 返回临时 String，不能直接返回 c_str()（悬垂指针）
  static char buf[33];
  if (WiFi.status() == WL_CONNECTED) {
    String s = WiFi.SSID();
    strncpy(buf, s.c_str(), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    return buf;
  }
  return s_ssid;
}

const char* net_time::pass() { return s_pass; }

bool net_time::setCredentials(const char* ssid, const char* pass) {
  if (!ssid || !*ssid || strlen(ssid) > 32 || !pass || strlen(pass) > 64) return false;
  Preferences p;
  if (!p.begin("wifi", false)) return false;
  p.putString("ssid", ssid);
  p.putString("pass", pass);
  bool saved = p.getString("ssid", "") == ssid && p.getString("pass", "") == pass;
  p.end();
  if (!saved) return false;
  strncpy(s_ssid, ssid, sizeof(s_ssid) - 1);
  s_ssid[sizeof(s_ssid) - 1] = 0;
  strncpy(s_pass, pass ? pass : "", sizeof(s_pass) - 1);
  s_pass[sizeof(s_pass) - 1] = 0;

  s_reconnectAt = millis() + 200;
  s_reconnectPending = true;
  s_state = S_WIFI;
  Serial.printf("[net] credentials -> %s, reconnecting\n", s_ssid);
  return true;
}

void net_time::pauseWifiForTest() {
  if (s_wifiPaused || !connected()) return;
  s_wifiPaused = true;
  s_resumeWifiAt = millis() + 12000;
  WiFi.mode(WIFI_OFF);
  Serial.println("[test] wifi paused");
}

void net_time::loop() {
  uint32_t now = millis();
  if (s_wifiPaused) {
    if (static_cast<int32_t>(now - s_resumeWifiAt) < 0) return;
    s_wifiPaused = false;
    WiFi.mode(WIFI_STA);
    WiFi.begin(s_ssid, s_pass);
    s_state = S_WIFI;
    s_lastTry = now;
    Serial.println("[test] wifi resumed");
  }
  if (s_reconnectPending) {
    if ((int32_t)(now - s_reconnectAt) < 0) return;
    WiFi.disconnect(false, false);
    WiFi.begin(s_ssid, s_pass);
    s_lastTry = now;
    s_reconnectPending = false;
  }

  switch (s_state) {
    case S_WIFI:
      if (WiFi.status() == WL_CONNECTED) {
        Serial.printf("[net] wifi ok  ip=%s  rssi=%d\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
        startSntp();
        s_lastSync = now;
        s_state = S_TIME;
      } else if (now - s_lastTry > (WiFi.status() == WL_IDLE_STATUS ? 60000UL : 20000UL)) {
        s_lastTry = now;
        Serial.println("[net] retry wifi");
        WiFi.reconnect();
      }
      break;

    case S_TIME:
      if (!connected()) { s_state = S_WIFI; break; }
      if (timeOk()) {
        s_state = S_OK;
        Serial.println("[net] time synced");
      } else if (now - s_lastSync > 20000) {
        Serial.println("[net] sntp retry");
        startSntp();
        s_lastSync = now;
      }
      break;

    case S_OK:
      if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[net] wifi lost");
        s_state = S_WIFI;
        s_lastTry = now;
      } else if (now - s_lastSync > 6UL * 3600UL * 1000UL) {
        startSntp();                           // resync every 6 h
        s_lastSync = now;
      }
      break;
  }
}

bool net_time::connected() { return WiFi.status() == WL_CONNECTED; }
bool net_time::timeOk() {
  struct tm t;
  return localTime(t);
}
int  net_time::rssi()      { return connected() ? WiFi.RSSI() : 0; }

bool net_time::localTime(struct tm& out) {
  const time_t now = time(nullptr);
  return localtime_r(&now, &out) && out.tm_year > 120;
}
