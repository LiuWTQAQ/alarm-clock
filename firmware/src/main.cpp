// alarm-clock: composition root (init order + scheduling only)
#include <Arduino.h>
#include <LittleFS.h>
#include <string.h>
#include "config.h"
#include "ui/ui.h"
#include "net/net_time.h"
#include "net/weather.h"
#include "net/webcfg.h"
#include "net/mqttc.h"
#include "settings.h"
#include "core/alarms.h"
#include "holidays.h"

void setup() {
  Serial.begin(115200);
  delay(300);
  LittleFS.begin(true);     // 先挂载，UI 开机要读背景图
  settings::begin();
  alarms::begin();
  Serial.printf("\n=== alarm-clock ===  city=%s\n", settings::cityName());
  Serial.printf("[boot] psram total %u B, free %u B\n", ESP.getPsramSize(), ESP.getFreePsram());

  ui::begin();              // screen first, so we have feedback even without Wi-Fi
  ui::setCity(settings::cityName());

  net_time::begin();        // Wi-Fi + SNTP
  mqttc::begin();           // 云端控制（未配置时自动跳过）
  weather::begin();         // first fetch ~2 s after boot
}

static void debugKeys() {
  if (!Serial.available()) return;
  char c = Serial.read();
  switch (c) {
  case 'w': ui::tap(80, 120);  break;   // home -> weather detail
  case 'a': ui::tap(240, 120); break;   // home -> alarm list
  case 'c': ui::tap(80, 185);  break;   // home -> smart home
  case 'e': ui::tap(40, 50);   break;   // list -> edit first alarm
  case 'b': ui::back();        break;   // back to home
  case 's': ui::tap(240, 187); break;   // home -> settings
  case 't': ui::tap(160, 54);  break;   // toggle 12/24 h
  case 'l': ui::tap(160, 104); break;   // toggle language
  case 'x': ui::tap(160, 137); break;   // toggle C / F
  case 'W': ui::tap(160, 50); break;
  case 'm':
    Serial.printf("[mem] free %u B (%.1f KB), min %u B, largest block %u B\n",
                  ESP.getFreeHeap(), ESP.getFreeHeap() / 1024.0,
                  ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
    Serial.printf("[mem] psram total %u B, free %u B\n", ESP.getPsramSize(), ESP.getFreePsram());
    break;
  case 'H': {
    const int t[5][3] = {{2026,10,26},{2026,10,1},{2026,9,20},{2026,10,10},{2026,5,4}};
    for (auto& d : t)
      Serial.printf("[cal] %04d-%02d-%02d workday=%d holiday=%d makeup=%d\n",
                    d[0], d[1], d[2], holidays::isWorkday(d[0], d[1], d[2]),
                    holidays::isHoliday(d[0], d[1], d[2]),
                    holidays::isMakeupWorkday(d[0], d[1], d[2]));
    break;
  }   // home clock -> world clock
  case 'C': settings::setCityIndex(5); ui::setCity(settings::cityName()); weather::restart(); break;  // 成都
  case 'p': ui::debugDumpClock(); break;  // dump clock sprite
  case 'q': ui::debugDumpScreen(); break; // dump 320x100 strip
  case 'f': ui::debugDumpFull();   break; // dump the whole frame
  default: break;
  }
}

void loop() {
  static time_t lastTick = 0;
  const time_t now = time(nullptr);
  struct tm local;
  if (now != lastTick && net_time::localTime(local)) {
    lastTick = now;
    ui::tick(local);
  }

  net_time::loop();
  mqttc::loop();
  debugKeys();
  weather::loop();
  if (net_time::connected() && !webcfg::started()) webcfg::begin();
  if (webcfg::started()) webcfg::loop();
  ui::loop();

  // Wi-Fi state -> header + bottom line
  bool up = net_time::connected();
  int  rssi = net_time::rssi();
  ui::setWifi(up, rssi, net_time::ssid());

  // city may change from the cloud; keep the card in sync
  static char lastCity[24] = "";
  if (strcmp(lastCity, settings::cityName())) {
    strncpy(lastCity, settings::cityName(), sizeof(lastCity) - 1);
    ui::setCity(lastCity);
    Serial.printf("[ui] city %s\n", lastCity);
  }

  // A refresh can change the forecast even when today's temperature is unchanged.
  static unsigned long lastWeatherUpdate = 0;
  static const char* lastCondition = nullptr;
  static int lastAqi = -999;
  const unsigned long weatherUpdate = weather::lastUpdate();
  const char* condition = weather::cond();
  if (weatherUpdate != lastWeatherUpdate || condition != lastCondition) {
    lastWeatherUpdate = weatherUpdate;
    lastCondition = condition;
    ui::setWeather(weather::tempC(), condition);
  }
  if (weather::aqi() != lastAqi) {
    lastAqi = weather::aqi();
    ui::setAqi(lastAqi, weather::aqiText());
  }
}
