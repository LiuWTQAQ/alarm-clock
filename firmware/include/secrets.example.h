#pragma once
// copy to include/secrets.h (already in .gitignore) and fill in
#define WIFI_SSID "your-2.4g-ssid"
#define WIFI_PASS "your-password"

// ---- MQTT（填写有受信 TLS 证书的 broker 域名；留空则关闭远程控制）----
#define MQTT_HOST ""
#define MQTT_PORT 8883
#define MQTT_USER "alarm"
#define MQTT_PASS "change-me"

// Local configuration user: admin. Empty disables the web interface.
#define WEB_PASSWORD ""
