#include "alarms.h"
#include "holidays.h"
#include <time.h>
#include <Preferences.h>

namespace alarms {
namespace {

Alarm      s_a[kMax];
int        s_n = 0;
struct Snapshot {
  uint32_t revision;
  uint8_t count;
  bool dirty;
  Alarm list[kMax];
};
Snapshot committed{};
struct LegacyAlarm {
  uint8_t hour, min, mask;
  bool on;
  char label[10];
};

void restore() {
  s_n = committed.count;
  memcpy(s_a, committed.list, sizeof(s_a));
}

bool persist(uint32_t revision, bool dirty) {
  Snapshot next{};
  next.revision = revision;
  next.count = s_n;
  next.dirty = dirty;
  memcpy(next.list, s_a, s_n * sizeof(Alarm));
  Preferences prefs;
  bool ok = prefs.begin("alm", false) &&
            prefs.putBytes("snapshot", &next, sizeof(next)) == sizeof(next);
  prefs.end();
  if (ok) committed = next;
  else Serial.printf("[alm] NVS write failed\n");
  restore();
  return ok;
}

}  // namespace

void setAlarm(Alarm& a, uint8_t h, uint8_t m, uint8_t mask, bool on, const char* label) {
  a.hour = h;
  a.min  = m;
  a.mask = mask;
  a.on   = on;
  strncpy(a.label, label, sizeof(a.label) - 1);
  a.label[sizeof(a.label) - 1] = 0;
}

void begin() {
  Preferences prefs;
  committed = {};
  if (!prefs.begin("alm", false)) {
    restore();
    return;
  }
  if (prefs.isKey("snapshot")) {
    if (prefs.getBytes("snapshot", &committed, sizeof(committed)) != sizeof(committed)
        || committed.count > kMax) {
      committed = {};
      Serial.printf("[alm] invalid snapshot\n");
    }
  } else {
    int count = prefs.getInt("n", -1);
    LegacyAlarm old[kMax]{};
    if (count == -1) {
      committed.count = 1;
      setAlarm(committed.list[0], 7, 30, 31, true, "起床");
    } else if (count > 0 && count <= kMax &&
               prefs.getBytes("list", old, count * sizeof(LegacyAlarm)) == count * sizeof(LegacyAlarm)) {
      committed.count = count;
      for (int i = 0; i < count; ++i) {
        old[i].label[9] = 0;
        setAlarm(committed.list[i], old[i].hour, old[i].min, old[i].mask, old[i].on, old[i].label);
      }
    }
  }
  prefs.end();
  restore();
}

uint32_t revision() { return committed.revision; }
bool dirty() { return committed.dirty; }

int    count()   { return s_n; }
Alarm* at(int i) { return (i >= 0 && i < s_n) ? &s_a[i] : nullptr; }

int add() {
  if (s_n >= kMax) return -1;
  Alarm& a = s_a[s_n];
  setAlarm(a, 7, 0, 0x7F, true, "");
  s_n++;
  a.id = 0;
  return save() ? s_n - 1 : -1;
}

void removeAt(int i) {
  if (i < 0 || i >= s_n) return;
  for (int k = i; k < s_n - 1; k++) s_a[k] = s_a[k + 1];
  s_n--;
  save();
}

bool replaceAll(const Alarm* list, int n, uint32_t rev) {
  if (n < 0 || n > kMax || rev < revision()) return false;
  if (!dirty() && rev == revision() && rev != 0) return true;
  s_n = n;
  for (int i = 0; i < n; ++i) s_a[i] = list[i];
  return persist(rev, false);
}

bool anyOn() {
  for (int i = 0; i < s_n; i++) if (s_a[i].on) return true;
  return false;
}

bool save() {
  return persist(revision(), true);
}

const char* repeatText(uint8_t mask, char* buf, int n) {
  if (mask == 0)                   snprintf(buf, n, "一次");
  else if (mask == 0x1F)           snprintf(buf, n, "工作日");
  else if (mask == 0x60)           snprintf(buf, n, "周末");
  else if (mask == 0x7F)           snprintf(buf, n, "每天");
  else                             snprintf(buf, n, "自定义");
  return buf;
}

bool next(int nowHour, int nowMin, int year, int mon, int day, int wday, Alarm& out) {
  int now = nowHour * 60 + nowMin;
  int best = 100000;
  bool have = false;
  for (int i = 0; i < s_n; i++) {
    Alarm& a = s_a[i];
    if (!a.on) continue;
    int t = a.hour * 60 + a.min;
    int bestDelta = -1;
    for (int d = 0; d < 16; d++) {
      int wd = (wday + d) % 7;              // 0 = Sunday
      int bit = (wd + 6) % 7;               // mask bit 0 = Monday
      if (a.mask != 0 && a.mask != 0x1F && !(a.mask & (1 << bit))) continue;

      struct tm cd = {};
      cd.tm_year = year - 1900; cd.tm_mon = mon - 1; cd.tm_mday = day + d; cd.tm_hour = 12;
      mktime(&cd);
      // 工作日模式：跳过周末与法定节假日，但调休上班日照常响
      if (a.mask == 0x1F && !holidays::isWorkday(cd.tm_year + 1900, cd.tm_mon + 1, cd.tm_mday))
        continue;

      int delta = d * 1440 + t - now;
      if (delta <= 0) continue;
      bestDelta = delta;
      break;
    }
    if (bestDelta < 0) continue;
    if (bestDelta < best) { best = bestDelta; out = a; have = true; }
  }
  return have;
}

}  // namespace alarms
