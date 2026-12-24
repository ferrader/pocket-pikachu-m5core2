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

bool loopFailing = false;   // évite de répéter le message d'erreur chaque seconde

bool inRange(const m5::rtc_datetime_t& dt) { return dt.date.year >= 2024 && dt.date.year < 2100; }

// Écriture vers le RTC (BM8563 via M5.Rtc) avec compte rendu sur la console série.
// M5.Rtc.setDateTime() renvoie false si le RTC est absent ou si l'écriture I2C échoue.
// Écrire les secondes (registre 0x02) efface aussi le bit VL.
void writeRtc(const m5::rtc_datetime_t& dt, const char* what) {
  if (!M5.Rtc.setDateTime(dt))
    Serial.printf("[rtc] ERREUR ecriture I2C (%s) %04d-%02d-%02d %02d:%02d\n", what, (int)dt.date.year,
                  (int)dt.date.month, (int)dt.date.date, (int)dt.time.hours, (int)dt.time.minutes);
}

// Lecture en cours de fonctionnement (1 fois par seconde). Jamais d'écriture ici : en cas
// d'échec, l'heure continue d'avancer avec millis() jusqu'à la prochaine lecture réussie.
// M5.Rtc.getDateTime() renvoie false si la lecture I2C échoue ou si un registre n'est pas un
// BCD valide. Le bit VL n'est pas relu ici (lecture I2C supplémentaire chaque seconde) : il
// n'est contrôlé qu'au démarrage, dans begin().
void readRtc() {
  m5::rtc_datetime_t dt;
  if (M5.Rtc.isEnabled() && M5.Rtc.getDateTime(&dt) && inRange(dt)) {
    cachedEpoch = toEpoch(dt);
    cachedAt = millis();
    if (loopFailing) Serial.println("[rtc] lecture de nouveau correcte");
    loopFailing = false;
    return;
  }
  if (!loopFailing) Serial.println("[rtc] lecture echouee, heure estimee via millis()");
  loopFailing = true;
  invalid = true;
  cachedEpoch += (millis() - cachedAt) / 1000;
  cachedAt += ((millis() - cachedAt) / 1000) * 1000;
}
}  // namespace

// Démarrage.
// 1. Détection : M5.begin() a fait un premier essai (M5.Rtc.begin() sur le bus I2C interne) ;
//    jusqu'à 4 essais de plus espacés de 50 ms (5 au total). Un essai réussi ici refait ce que
//    M5.begin() fait après une détection (cfg.disable_rtc_irq, vrai par défaut : IRQ coupées).
// 2. Jusqu'à 5 lectures espacées de 50 ms. La valeur par défaut (2026-01-01 12:00) n'est écrite
//    que si le RTC est réellement invalide : bit VL levé (registre 0x02 bit 7 de la BM8563 :
//    tension trop basse, oscillateur arrêté, heure perdue), 5 dates hors plage, ou 5 échecs.
void begin() {
  for (int i = 1; i < 5 && !M5.Rtc.isEnabled(); ++i) {
    delay(50);
    if (M5.Rtc.begin(&M5.In_I2C, M5.getBoard())) {
      M5.Rtc.disableIRQ();
      Serial.printf("[rtc] BM8563 detectee a l'essai %d\n", i + 1);
    }
  }
  if (!M5.Rtc.isEnabled()) Serial.println("[rtc] BM8563 absente (5 essais I2C sans reponse)");

  m5::rtc_datetime_t dt;
  bool ok = false, vl = false, outOfRange = false;
  for (int i = 0; i < 5 && M5.Rtc.isEnabled(); ++i) {
    if (i) delay(50);
    const bool got = M5.Rtc.getDateTime(&dt);
    // getVoltLow() : false aussi si la lecture I2C échoue (le drapeau n'est alors pas vu).
    if (M5.Rtc.getVoltLow()) { vl = true; break; }        // VL levé : inutile d'insister
    if (got && inRange(dt)) { ok = true; break; }
    if (got) outOfRange = true;                            // relu : peut être un parasite
  }
  if (ok) {
    cachedEpoch = toEpoch(dt);
    cachedAt = millis();
    Serial.printf("[rtc] heure lue : %04d-%02d-%02d %02d:%02d:%02d\n", (int)dt.date.year,
                  (int)dt.date.month, (int)dt.date.date, (int)dt.time.hours, (int)dt.time.minutes,
                  (int)dt.time.seconds);
    return;
  }
  invalid = true;
  if (vl) Serial.println("[rtc] bit VL leve : tension basse / oscillateur arrete, heure perdue (pile ?)");
  else if (outOfRange) Serial.printf("[rtc] date hors plage (annee %d)\n", (int)dt.date.year);
  else if (!M5.Rtc.isEnabled()) Serial.println("[rtc] RTC absent du bus I2C");
  else Serial.println("[rtc] 5 lectures I2C echouees");
  Serial.println("[rtc] ecriture de l'heure par defaut 2026-01-01 12:00");
  m5::rtc_datetime_t def;   // valeur par défaut : 2026-01-01 12:00 (jeudi)
  def.date.year = 2026; def.date.month = 1; def.date.date = 1; def.date.weekDay = 4;
  def.time.hours = 12; def.time.minutes = 0; def.time.seconds = 0;
  writeRtc(def, "defaut");
  cachedEpoch = toEpoch(def);
  cachedAt = millis();
}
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
  writeRtc(dt, "reglage");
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
  writeRtc(dt, "reglage");
  invalid = false;
  cachedEpoch = (uint32_t)e;
  cachedAt = millis();
}
}  // namespace rtc
