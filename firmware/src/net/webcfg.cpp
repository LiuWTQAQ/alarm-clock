#include "webcfg.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <TJpg_Decoder.h>
#include "secrets.h"
#ifndef WEB_PASSWORD
#define WEB_PASSWORD ""
#endif
#include "settings.h"
#include "weather.h"
#include "net_time.h"
#include "../ui/ui.h"

namespace webcfg {
namespace {

WebServer server(80);
bool      s_started = false;
File      s_upload;
bool      s_uploadOk = false;

const char* kTemporary = "/upload.tmp";
constexpr size_t kMaxBytes = 512 * 1024;

bool allowed() {
  String origin = server.header("Origin");
  if (origin.length() && origin != "http://" + server.hostHeader()) return false;
  return server.authenticate("admin", WEB_PASSWORD);
}

bool authorize() {
  if (allowed()) return true;
  server.requestAuthentication(DIGEST_AUTH, "alarm-clock");
  return false;
}

String escapeHtml(String value) {
  value.replace("&", "&amp;");
  value.replace("<", "&lt;");
  value.replace(">", "&gt;");
  value.replace("\"", "&quot;");
  return value;
}

const char* HEAD = R"HTML(<!doctype html><html lang="zh"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>智能闹钟设置</title>
<style>
body{font-family:-apple-system,system-ui,"Microsoft YaHei",sans-serif;background:#0e1116;color:#e6e9ef;margin:0;padding:22px}
h1{font-size:19px;font-weight:600;margin:0 0 18px}
.card{background:#171c24;border-radius:14px;padding:18px;margin-bottom:14px}
label{font-size:13px;color:#8b96a5}
select,input[type=file],input[type=text],input[type=password]{width:100%;box-sizing:border-box;padding:11px;margin-top:8px;border-radius:10px;border:1px solid #273140;background:#0f1319;color:#fff;font-size:15px}
button{margin-top:14px;width:100%;padding:12px;border:0;border-radius:10px;background:#2f81f7;color:#fff;font-size:16px}
img{width:100%;border-radius:10px;margin-top:12px;background:#000}
.note{font-size:12px;color:#7d8797;margin-top:10px;line-height:1.6}
</style></head><body><h1>智能闹钟 · 设置</h1>
<form class="card" method="POST" action="/wifi"><label>Wi-Fi 名称（SSID）</label>
<input name="ssid" type="text" maxlength="32" value=")HTML";

const char* MIDW = R"HTML(">
<label style="display:block;margin-top:12px">Wi-Fi 密码</label>
<input name="pass" type="password" maxlength="64" placeholder="留空则保持原密码">
<button>保存并重连</button>
<div class="note">保存后设备会断开当前网络并连接新网络，约 5–10 秒；<br>如果连不上，用串口监视器可以看到重试日志。</div>
</form>
<form class="card" method="POST" action="/save"><label>天气城市</label><select name="city">)HTML";

const char* MID = R"HTML(</select><button>保存城市</button>
<div class="note">保存后立即按新城市拉取天气，约 3–5 秒。</div></form>
<form class="card" method="POST" action="/upload" enctype="multipart/form-data">
<label>背景图（JPEG，建议 320×240 或按比例）</label>
<input type="file" name="f" accept="image/jpeg">
<button>上传并应用</button>
<div class="note">图片会按等比缩放铺满屏幕，并自动压暗一半以保证文字可读。上传后立即生效。</div>
<img src="/bg.jpg" alt="当前背景" onerror="this.style.display='none'">
<button formaction="/bg/clear" formmethod="post" formenctype="application/x-www-form-urlencoded" style="background:#30363d">恢复默认背景</button></form>
</body></html>)HTML";

String page() {
  String p;
  p.reserve(4096);
  p += HEAD;
  p += escapeHtml(net_time::ssid());
  p += MIDW;
  for (int i = 0; i < settings::cityCount(); i++) {
    p += "<option value=\"";
    p += i;
    p += "\"";
    if (i == settings::cityIndex()) p += " selected";
    p += ">";
    p += settings::cityAt(i).name;
    p += "</option>";
  }
  p += MID;
  return p;
}

void handleRoot() {
  if (!authorize()) return;
  server.send(200, "text/html; charset=utf-8", page());
}

void handleSave() {
  if (!authorize()) return;
  int i = server.arg("city").toInt();
  settings::setCityIndex(i);
  ui::setCity(settings::cityName());
  weather::restart();
  Serial.printf("[cfg] city -> %s (%.3f, %.3f)\n",
                settings::cityName(), settings::lat(), settings::lon());
  server.sendHeader("Location", "/", true);
  server.send(302, "text/plain", "");
}

void handleWifi() {
  if (!authorize()) return;
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  ssid.trim();
  if (!ssid.length()) {
    server.send(400, "text/html; charset=utf-8",
                "<meta charset=utf-8><p>SSID 不能为空</p><p><a href=\"/\">返回</a></p>");
    return;
  }
  if (!pass.length()) pass = String(net_time::pass());
  if (!net_time::setCredentials(ssid.c_str(), pass.c_str())) {
    server.send(400, "text/plain", "Invalid Wi-Fi settings");
    return;
  }
  server.send(200, "text/html; charset=utf-8",
              "<meta charset=utf-8><meta name=viewport content='width=device-width'>"
              "<body style='font-family:sans-serif;background:#0e1116;color:#e6e9ef;padding:24px'>"
              "<h3>已保存</h3><p>正在连接 <b>" + escapeHtml(ssid) + "</b>，约 5–10 秒。</p>"
              "<p>屏幕顶部会显示新网络名；若 30 秒后仍显示旧名或离线，请重新连接旧网络后改回。</p>"
              "</body>");
}

void handleUpload() {
  HTTPUpload& up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    s_uploadOk = false;
    if (!allowed()) return;
    s_upload = LittleFS.open(kTemporary, "w");
    s_uploadOk = (bool)s_upload;
  } else if (up.status == UPLOAD_FILE_WRITE && s_uploadOk) {
    s_uploadOk = up.totalSize + up.currentSize <= kMaxBytes &&
                 s_upload.write(up.buf, up.currentSize) == up.currentSize;
  } else if (up.status == UPLOAD_FILE_END || up.status == UPLOAD_FILE_ABORTED) {
    if (s_upload) s_upload.close();
    if (up.status == UPLOAD_FILE_ABORTED) s_uploadOk = false;
  }
}

void finishUpload() {
  if (!authorize()) return;
  uint16_t width = 0, height = 0;
  bool valid = s_uploadOk;
  s_uploadOk = false;
  if (valid) {
    File file = LittleFS.open(kTemporary, "r");
    valid = file && file.size() >= 4 && file.size() <= kMaxBytes &&
            file.seek(file.size() - 2) && file.read() == 0xff && file.read() == 0xd9;
    file.close();
  }
  if (!valid || TJpgDec.getFsJpgSize(&width, &height, kTemporary, LittleFS) != JDR_OK ||
      !width || !height || width > 2560 || height > 1920 ||
      !LittleFS.rename(kTemporary, "/bg.jpg")) {
    LittleFS.remove(kTemporary);
    server.send(400, "text/plain", "Upload a JPEG up to 512 KiB and 2560 x 1920");
    return;
  }
  ui::setBackground();
  server.sendHeader("Location", "/", true);
  server.send(303, "text/plain", "");
}

void handleBg() {
  if (!authorize()) return;
  File f = LittleFS.open("/bg.jpg", "r");
  if (!f) { server.send(404, "text/plain", "no background"); return; }
  server.streamFile(f, "image/jpeg");
  f.close();
}

}  // namespace

void begin() {
  if (!strlen(WEB_PASSWORD)) return;
  const char* headers[] = {"Origin"};
  server.collectHeaders(headers, 1);
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/wifi", HTTP_POST, handleWifi);
  server.on("/upload", HTTP_POST, finishUpload, handleUpload);
  server.on("/bg/clear", HTTP_POST, []() {
    if (!authorize()) return;
    ui::clearBackground();
    server.sendHeader("Location", "/", true);
    server.send(302, "text/plain", "");
  });
  server.on("/bg.jpg", handleBg);
  server.begin();
  MDNS.begin("alarm");
  s_started = true;
  Serial.printf("[cfg] http://%s/  http://alarm.local/\n",
                WiFi.localIP().toString().c_str());
}

void loop() { server.handleClient(); }

bool started() { return s_started; }

}  // namespace webcfg
