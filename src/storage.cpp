#include "storage.h"
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

namespace storage {
PetData d;
namespace {
Preferences prefs;
bool dirty = false;
uint32_t lastCommit = 0;
constexpr uint8_t VERSION = 1;
}

void begin() {
  prefs.begin("pokpik", false);
  if (prefs.getUChar("ver", 0) != VERSION) {
    d = PetData();
    return;   // rien de sauvegardé : initDone=false -> séquence de démarrage
  }
  d.initDone   = prefs.getBool("init", false);
  d.steps      = prefs.getInt("steps", 0);
  d.totalSteps = prefs.getInt("total", 0);
  d.watts      = prefs.getInt("watts", 50);
  d.friendship = prefs.getInt("friend", 0);
  d.stepsToConvert = prefs.getInt("s2w", 0);
  d.reach150   = prefs.getBool("r150", false);
  d.reach300   = prefs.getBool("r300", false);
  d.reach450   = prefs.getBool("r450", false);
  d.reachEnd   = prefs.getBool("rend", false);
  d.relOn      = prefs.getBool("relOn", true);
  // Volume : clé "vol" (0..4). Ancien réglage "snd" (ON/OFF) : ON -> 50 %, OFF -> 0 %.
  if (prefs.isKey("vol"))      d.vol = prefs.getUChar("vol", 2);
  else if (prefs.isKey("snd")) d.vol = prefs.getBool("snd", true) ? 2 : 0;
  else                         d.vol = 2;   // rien d'enregistré -> 50 %
  // Luminosité : clé "brl" (niveaux 25/50/75/100 %). Ancienne clé "bri" (0/33/67/100 %) :
  // convertie vers le niveau valide le plus proche, 25 % en priorité (0 et 33 % -> 25 %).
  if (prefs.isKey("brl"))      d.bright = prefs.getUChar("brl", 1);
  else if (prefs.isKey("bri")) { static const uint8_t OLD[4] = {0, 0, 2, 3};
                                 uint8_t o = prefs.getUChar("bri", 0); d.bright = o < 4 ? OLD[o] : 0; }
  else                         d.bright = 1;   // rien d'enregistré -> 50 %
  d.difficulty = prefs.getUChar("diff", 1);
  d.lastDay    = prefs.getUInt("lastDay", 0);
  d.initEpoch  = prefs.getUInt("initEp", 0);
  d.eatUntil   = prefs.getUInt("cEat", 0);
  d.brushUntil = prefs.getUInt("cBrush", 0);
  d.bathUntil  = prefs.getUInt("cBath", 0);
  d.sleepUntil = prefs.getUInt("cSleep", 0);
  d.throwUntil = prefs.getUInt("cThrow", 0);
  d.today150Until = prefs.getUInt("c150", 0);
  d.today300Until = prefs.getUInt("c300", 0);
  d.today450Until = prefs.getUInt("c450", 0);
  d.slot[0]    = prefs.getUChar("sl1", 0);
  d.slot[1]    = prefs.getUChar("sl2", 0);
  d.slot[2]    = prefs.getUChar("sl3", 0);
  d.win777Until = prefs.getUInt("c777", 0);
  d.alarmOn    = prefs.getBool("alOn", false);   // clés absentes -> valeurs par défaut
  d.alarmH     = prefs.getUChar("alH", 7);
  d.alarmM     = prefs.getUChar("alM", 0);
  // Volume de l'alarme : clé absente (anciens réglages) -> volume général (comportement inchangé).
  if (d.vol > 4) d.vol = 2;
  d.alarmVol   = prefs.isKey("alVol") ? prefs.getUChar("alVol", d.vol) : d.vol;
  d.timerMin   = prefs.getUShort("timerMin", 0);   // clé absente -> aucune durée
  d.tzOffset   = prefs.getChar("tz", TZ_OFFSET_DEFAULT_H);   // clé absente -> UTC+1
  d.limitless  = prefs.getBool("lim", false);   // clé absente -> désactivé
  d.eco        = prefs.getBool("eco", true);    // clé absente -> mode ÉCO activé
  d.darkTheme  = prefs.getBool("thm", true);    // clé absente -> thème Dark
  // Mode Wi-Fi : clé absente (anciens réglages) -> ancienne option booléenne "wfForce"
  // (vraie -> ON, fausse ou absente -> AUTO).
  if (prefs.isKey("wfMode")) d.wifiMode = prefs.getUChar("wfMode", WIFI_SET_AUTO);
  else d.wifiMode = prefs.getBool("wfForce", false) ? WIFI_SET_ON : WIFI_SET_AUTO;
  if (d.difficulty > 2) d.difficulty = 1;
  if (d.bright > 3) d.bright = 0;   // valeur invalide -> 25 %
  if (d.vol > 4) d.vol = 2;         // valeur invalide -> 50 %
  for (auto& v : d.slot) if (v > 7) v = 0;
  if (d.alarmH > 23) d.alarmH = 7;
  if (d.alarmM > 59) d.alarmM = 0;
  if (d.alarmVol > 4) d.alarmVol = d.vol;   // valeur invalide -> volume général
  if (d.timerMin > TIMER_MAX_MIN) d.timerMin = 0;   // valeur invalide -> aucune durée
  if (d.tzOffset < TZ_OFFSET_MIN_H || d.tzOffset > TZ_OFFSET_MAX_H)
    d.tzOffset = TZ_OFFSET_DEFAULT_H;              // valeur invalide -> UTC+1
  if (d.wifiMode >= WIFI_SET_COUNT) d.wifiMode = WIFI_SET_AUTO;   // valeur invalide -> AUTO
}

void saveNow() {
  prefs.putUChar("ver", VERSION);
  prefs.putBool("init", d.initDone);
  prefs.putInt("steps", d.steps);
  prefs.putInt("total", d.totalSteps);
  prefs.putInt("watts", d.watts);
  prefs.putInt("friend", d.friendship);
  prefs.putInt("s2w", d.stepsToConvert);
  prefs.putBool("r150", d.reach150);
  prefs.putBool("r300", d.reach300);
  prefs.putBool("r450", d.reach450);
  prefs.putBool("rend", d.reachEnd);
  prefs.putBool("relOn", d.relOn);
  prefs.putUChar("vol", d.vol);
  prefs.putUChar("brl", d.bright);
  prefs.putUChar("diff", d.difficulty);
  prefs.putUInt("lastDay", d.lastDay);
  prefs.putUInt("initEp", d.initEpoch);
  prefs.putUInt("cEat", d.eatUntil);
  prefs.putUInt("cBrush", d.brushUntil);
  prefs.putUInt("cBath", d.bathUntil);
  prefs.putUInt("cSleep", d.sleepUntil);
  prefs.putUInt("cThrow", d.throwUntil);
  prefs.putUInt("c150", d.today150Until);
  prefs.putUInt("c300", d.today300Until);
  prefs.putUInt("c450", d.today450Until);
  prefs.putUChar("sl1", d.slot[0]);
  prefs.putUChar("sl2", d.slot[1]);
  prefs.putUChar("sl3", d.slot[2]);
  prefs.putUInt("c777", d.win777Until);
  prefs.putBool("alOn", d.alarmOn);
  prefs.putUChar("alH", d.alarmH);
  prefs.putUChar("alM", d.alarmM);
  prefs.putUChar("alVol", d.alarmVol);
  prefs.putUShort("timerMin", d.timerMin);
  prefs.putChar("tz", d.tzOffset);
  prefs.putBool("lim", d.limitless);
  prefs.putBool("eco", d.eco);
  prefs.putBool("thm", d.darkTheme);
  prefs.putUChar("wfMode", d.wifiMode);
  dirty = false;
  lastCommit = millis();
}

void markDirty() { dirty = true; }

void loop() {
  if (dirty && millis() - lastCommit >= NVS_COMMIT_MS) saveNow();
}

void resetAll() {
  const uint8_t vol = d.vol;  // préférences de l'appareil : conservées par le RESET
  const uint8_t bri = d.bright;
  const bool alOn = d.alarmOn;   // l'alarme est aussi un réglage de l'appareil
  const uint8_t alH = d.alarmH, alM = d.alarmM;
  const uint8_t alVol = d.alarmVol;
  const uint16_t tmMin = d.timerMin;   // dernière durée du minuteur : réglage de l'appareil
  const int8_t tz = d.tzOffset;        // fuseau horaire : réglage de l'appareil
  const bool lim = d.limitless;   // réglage de l'appareil, conservé comme le volume
  const bool eco = d.eco;         // idem pour le mode ÉCO
  const bool thm = d.darkTheme;   // idem pour le thème de couleurs
  const uint8_t wfm = d.wifiMode;   // idem pour le mode Wi-Fi
  prefs.clear();
  d = PetData();
  d.vol = vol;
  d.bright = bri;
  d.alarmOn = alOn;
  d.alarmH = alH;
  d.alarmM = alM;
  d.alarmVol = alVol;
  d.timerMin = tmMin;
  d.tzOffset = tz;
  d.limitless = lim;
  d.eco = eco;
  d.darkTheme = thm;
  d.wifiMode = wfm;
  saveNow();
}
}  // namespace storage
