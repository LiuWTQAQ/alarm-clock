#include "weather.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "config.h"
#include "settings.h"
#include "trust.h"
#include "net_time.h"
#include <freertos/queue.h>
#include <freertos/task.h>

namespace weather {
namespace {

struct Entry { int code; const char* text; };
const Entry kMap[] = {
  {0, "晴"},    {1, "晴"},     {2, "多云"},  {3, "阴"},
  {45, "雾"},   {48, "雾"},
  {51, "小雨"}, {53, "小雨"},  {55, "小雨"},
  {56, "冻雨"}, {57, "冻雨"},
  {61, "小雨"}, {63, "中雨"},  {65, "大雨"},
  {66, "冻雨"}, {67, "冻雨"},
  {71, "小雪"}, {73, "中雪"},  {75, "大雪"}, {77, "小雪"},
  {80, "阵雨"}, {81, "阵雨"},  {82, "暴雨"},
  {85, "阵雪"}, {86, "阵雪"},
  {95, "雷雨"}, {96, "雷雨"},  {99, "雷雨"},
};

struct Weather {
  int temp = -99;
  int apparent = -99;
  int humidity = -1;
  int codes[3] = {-1, -1, -1};
  int highs[3] = {-999, -999, -999};
  int lows[3] = {-999, -999, -999};
  int code = -1;
  int aqi = -1;
  int pm25 = -1;
  int pm10 = -1;
};

struct Request {
  float lat;
  float lon;
  uint32_t generation;
};

struct Result {
  Weather data;
  uint32_t generation;
  bool forecastOk;
};

Weather s_weather;
QueueHandle_t s_requests = nullptr;
QueueHandle_t s_results = nullptr;
uint32_t s_generation = 0;
uint32_t s_next = 0;
unsigned long s_lastUpdate = 0;
bool s_pending = false;

const char* codeToText(int code) {
  for (const Entry& e : kMap)
    if (e.code == code) return e.text;
  return "多云";
}

bool httpGetJson(const char* url, JsonDocument& doc) {
  WiFiClientSecure client;
  client.setCACert(kRootCA);
  HTTPClient http;
  if (!http.begin(client, url)) { Serial.println("[wx] begin failed"); return false; }
  http.setTimeout(8000);
  int httpCode = http.GET();
  if (httpCode != 200) {
    Serial.printf("[wx] http %d\n", httpCode);
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();
  DeserializationError err = deserializeJson(doc, body);
  if (err) { Serial.printf("[wx] json %s\n", err.c_str()); return false; }
  return true;
}

bool fetchWeather(const Request& req, Weather& data) {
  char url[320];
  JsonDocument doc;

  // 首选云端代理：一次请求拿到天气 + 空气质量，云端按坐标缓存 30 分钟
  snprintf(url, sizeof(url), CLOUD_BASE "/api/weather?lat=%.4f&lon=%.4f",
           (double)req.lat, (double)req.lon);
  if (!httpGetJson(url, doc)) {
    // 云端不可用时退回直连，设备仍有互联网连接时可绕过代理
    Serial.println("[wx] cloud failed, direct");
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,apparent_temperature,relative_humidity_2m,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min"
             "&forecast_days=4&timezone=Asia%%2FShanghai",
             (double)req.lat, (double)req.lon);
    if (!httpGetJson(url, doc)) return false;
  }

  JsonObject cur = doc["current"];
  if (cur.isNull()) { Serial.println("[wx] no current block"); return false; }

  data.temp = (int)lroundf(cur["temperature_2m"] | -99.0f);
  data.apparent  = (int)lroundf(cur["apparent_temperature"] | -99.0f);
  data.humidity  = (int)(cur["relative_humidity_2m"] | -1);
  data.code = (int)(cur["weather_code"] | -1);

  JsonArray dcode = doc["daily"]["weather_code"];
  JsonArray dmax  = doc["daily"]["temperature_2m_max"];
  JsonArray dmin  = doc["daily"]["temperature_2m_min"];
  for (int i = 0; i < 3; i++) {
    int k = i + 1;                       // 0 is today, we want the next three
    if (k >= (int)dcode.size()) break;
    data.codes[i] = dcode[k] | -1;
    data.highs[i]  = (int)lroundf(dmax[k] | -999.0f);
    data.lows[i]  = (int)lroundf(dmin[k] | -999.0f);
  }

  // 云端把空气质量合并在同一个响应里；直连时没有 air 字段，回退到单独请求
  JsonObject air = doc["air"];
  if (!air.isNull()) {
    float a = air["udata.aqi"] | -1.0f;
    if (a >= 0) {
      data.aqi  = (int)lroundf(a);
      data.pm25 = (int)lroundf(air["pm2_5"] | -1.0f);
      data.pm10 = (int)lroundf(air["pm10"] | -1.0f);
    }
  }
  return true;
}

void fetchAqi(const Request& req, Weather& data) {
  char url[260];
  snprintf(url, sizeof(url),
           "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f"
           "&current=us_weather.aqi,pm2_5,pm10&timezone=Asia%%2FShanghai",
           (double)req.lat, (double)req.lon);
  JsonDocument doc;
  if (!httpGetJson(url, doc)) return;
  JsonObject air = doc["current"];
  float aqi = air["us_weather.aqi"] | -1.0f;
  if (aqi < 0) return;
  data.aqi = (int)lroundf(aqi);
  data.pm25 = (int)lroundf(air["pm2_5"] | -1.0f);
  data.pm10 = (int)lroundf(air["pm10"] | -1.0f);
}

void worker(void*) {
  Request request;
  for (;;) {
    if (xQueueReceive(s_requests, &request, portMAX_DELAY) != pdPASS) continue;
    Result result{};
    result.generation = request.generation;
    result.forecastOk = fetchWeather(request, result.data);
    if (result.data.aqi < 0 && WiFi.status() == WL_CONNECTED) fetchAqi(request, result.data);
    xQueueOverwrite(s_results, &result);
  }
}

}  // namespace

void begin() {
  s_requests = xQueueCreate(1, sizeof(Request));
  s_results = xQueueCreate(1, sizeof(Result));
  if (!s_requests || !s_results || xTaskCreate(worker, "weather", 8192, nullptr, 1, nullptr) != pdPASS) {
    if (s_requests) vQueueDelete(s_requests);
    if (s_results) vQueueDelete(s_results);
    s_requests = s_results = nullptr;
    Serial.println("[wx] worker unavailable");
    return;
  }
  s_next = millis() + 2000;
}

void restart() {
  ++s_generation;
  s_weather = Weather{};
  s_lastUpdate = 0;
  s_next = millis() + 500;
}

void loop() {
  if (!s_requests) return;
  Result result;
  if (xQueueReceive(s_results, &result, 0) == pdPASS) {
    s_pending = false;
    if (result.generation == s_generation) {
      if (result.forecastOk) {
        s_weather.temp = result.data.temp;
        s_weather.apparent = result.data.apparent;
        s_weather.humidity = result.data.humidity;
        s_weather.code = result.data.code;
        for (int i = 0; i < 3; ++i) {
          s_weather.codes[i] = result.data.codes[i];
          s_weather.highs[i] = result.data.highs[i];
          s_weather.lows[i] = result.data.lows[i];
        }
        s_lastUpdate = millis();
      }
      if (result.data.aqi >= 0) {
        s_weather.aqi = result.data.aqi;
        s_weather.pm25 = result.data.pm25;
        s_weather.pm10 = result.data.pm10;
      }
      s_next = millis() + (result.forecastOk ? WEATHER_REFRESH_MS : 60000UL);
    }
  }

  if (s_pending || !net_time::timeOk() || WiFi.status() != WL_CONNECTED || (int32_t)(millis() - s_next) < 0) return;
  Request request{settings::lat(), settings::lon(), s_generation};
  s_pending = xQueueSend(s_requests, &request, 0) == pdPASS;
}

unsigned long lastUpdate() { return s_lastUpdate; }
int tempC() { return s_weather.temp; }
int aqi() { return s_weather.aqi; }

const char* cond() {
  if (s_weather.code < 0) return "获取中";
  if (s_weather.code <= 3 && s_weather.pm10 > 300) return "沙尘";
  if (s_weather.code <= 3 && s_weather.pm25 > 75) return "霾";
  return codeToText(s_weather.code);
}

int apparentC() { return s_weather.apparent; }
int humidity() { return s_weather.humidity; }

const char* textForCode(int code) {
  for (const Entry& e : kMap)
    if (e.code == code) return e.text;
  return "--";
}

int         dayCode(int i) { return (i >= 0 && i < 3) ? s_weather.codes[i] : -1; }
int         dayMax(int i)  { return (i >= 0 && i < 3) ? s_weather.highs[i] : -999; }
int         dayMin(int i)  { return (i >= 0 && i < 3) ? s_weather.lows[i] : -999; }

const char* aqiText() {
  if (s_weather.aqi < 0)   return "";
  if (s_weather.aqi <= 50)  return "优";
  if (s_weather.aqi <= 100) return "良";
  if (s_weather.aqi <= 150) return "轻度";
  if (s_weather.aqi <= 200) return "中度";
  if (s_weather.aqi <= 300) return "重度";
  return "严重";
}

}  // namespace weather
