#include "rtc_clock.h"
#include <M5Unified.h>
#include <time.h>

namespace rtc {
namespace {
uint32_t cachedEpoch = 0, cachedAt = 0;
bool invalid = false;

uint32_t toEpoch(const m5::rtc_datetime_t& dt) {
  struct tm t = {};
  t.tm_year = dt.date.year - 1900;
  t.tm_mon = dt.date.month - 1;
  t.tm_mday = dt.date.date;
  t.tm_hour = dt.time.hours;
  t.tm_min = dt.time.minutes;
  t.tm_sec = dt.time.seconds;
  return (uint32_t)mktime(&t);   // TZ non défini -> UTC = heure locale du RTC
}

void readRtc() {
  m5::rtc_datetime_t dt;
  if (M5.Rtc.isEnabled() && M5.Rtc.getDateTime(&dt) && dt.date.year >= 2024 && dt.date.year < 2100) {
    cachedEpoch = toEpoch(dt);
  } else {
    invalid = true;
    if (cachedEpoch == 0) {   // valeur par défaut : 2026-01-01 12:00
      m5::rtc_datetime_t def;
      def.date.year = 2026; def.date.month = 1; def.date.date = 1;
      def.time.hours = 12; def.time.minutes = 0; def.time.seconds = 0;
      if (M5.Rtc.isEnabled()) M5.Rtc.setDateTime(def);
      cachedEpoch = toEpoch(def);
    }
  }
  cachedAt = millis();
}
}  // namespace

void begin() { readRtc(); }
bool wasInvalid() { return invalid; }

void loop() {
  if (millis() - cachedAt >= 1000) readRtc();
}

uint32_t epoch() { return cachedEpoch + (millis() - cachedAt) / 1000; }
uint8_t hour() { return (epoch() / 3600) % 24; }
uint8_t minute() { return (epoch() / 60) % 60; }
uint32_t day() { return epoch() / 86400; }

void setTime(uint8_t h, uint8_t m) {
  time_t e = epoch();
  struct tm t;
  gmtime_r(&e, &t);
  m5::rtc_datetime_t dt;
  dt.date.year = t.tm_year + 1900;
  dt.date.month = t.tm_mon + 1;
  dt.date.date = t.tm_mday;
  dt.date.weekDay = t.tm_wday;
  dt.time.hours = h;
  dt.time.minutes = m;
  dt.time.seconds = 0;
  if (M5.Rtc.isEnabled()) M5.Rtc.setDateTime(dt);
  invalid = false;
  cachedEpoch = toEpoch(dt);
  cachedAt = millis();
}

uint8_t daysInMonth(uint16_t year, uint8_t month) {
  static const uint8_t D[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 31;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return (month == 2 && leap) ? 29 : D[month - 1];
}

// Même mécanisme que setTime() : m5::rtc_datetime_t -> RTC BM8563 (M5.Rtc), puis cache mis
// à jour avec toEpoch(). Le jour de la semaine est recalculé par gmtime_r() sur l'epoch.
void setDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t h, uint8_t m) {
  m5::rtc_datetime_t dt;
  dt.date.year = year;
  dt.date.month = month;
  dt.date.date = day;
  dt.date.weekDay = 0;
  dt.time.hours = h;
  dt.time.minutes = m;
  dt.time.seconds = 0;
  time_t e = toEpoch(dt);
  struct tm t;
  gmtime_r(&e, &t);
  dt.date.weekDay = t.tm_wday;
  if (M5.Rtc.isEnabled()) M5.Rtc.setDateTime(dt);
  invalid = false;
  cachedEpoch = (uint32_t)e;
  cachedAt = millis();
}
}  // namespace rtc
