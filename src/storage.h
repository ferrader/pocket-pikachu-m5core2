#pragma once
#include <stdint.h>

// Données persistantes (équivalent localStorage + cookies de l'original)
// Durée maximale du minuteur : 99 h 59 min.
static constexpr uint16_t TIMER_MAX_MIN = 99 * 60 + 59;

struct PetData {
  bool     initDone = false;       // InitTamagotchi
  int32_t  steps = 0;              // compteur affiché (remis à 0 par le menu)
  int32_t  totalSteps = 0;
  int32_t  watts = 50;
  int32_t  friendship = 0;         // friendshipLevel
  int32_t  stepsToConvert = 0;     // 20 pas = 1 watt
  bool     reach150 = false, reach300 = false, reach450 = false, reachEnd = false;
  bool     relOn = true;           // baisse quotidienne de l'amitié
  uint8_t  vol = 2;                // volume des bips 0..4 = 0 / 25 / 50 / 75 / 100 % (défaut 50 %) ; clé NVS "vol"
  uint8_t  bright = 1;             // luminosité 0..3 = 25 / 50 / 75 / 100 % (défaut 50 %) ; clé NVS "brl"
  uint8_t  difficulty = 1;         // 0 easy, 1 medium, 2 hard
  uint32_t lastDay = 0;            // jour (epoch/86400) de dernière connexion
  uint32_t initEpoch = 0;
  // "Cookies" : epoch (s) jusqu'auquel le drapeau est actif
  uint32_t eatUntil = 0, brushUntil = 0, bathUntil = 0, sleepUntil = 0, throwUntil = 0;
  uint32_t today150Until = 0, today300Until = 0, today450Until = 0;
  // Machine à sous : positions des 3 rouleaux (selectedSlot1..3) et cookie has_win_777 (6 h)
  uint8_t  slot[3] = {0, 0, 0};
  uint32_t win777Until = 0;
  // Alarme (page ALARM du menu horloge) ; clés NVS "alOn", "alH", "alM".
  // Clés absentes (anciens réglages) -> alarme désactivée, 07:00.
  bool     alarmOn = false;
  uint8_t  alarmH = 7;             // 0..23
  uint8_t  alarmM = 0;             // 0..59
  // Volume de la sonnerie de l'alarme (page ALARM VOL des réglages), indépendant de vol :
  // 0..4 = 0 / 25 / 50 / 75 / 100 %. Clé NVS "alVol" ; clé absente -> valeur de vol.
  uint8_t  alarmVol = 2;
  // Minuteur (page TIMER du menu horloge) : dernière durée réglée, en minutes (1..TIMER_MAX_MIN).
  // 0 = aucune durée réglée (premier usage) : le minuteur ne peut pas démarrer.
  // Clé NVS "timerMin" ; clé absente -> 0.
  uint16_t timerMin = 0;
  // Mode « limitless » (page LIMITLESS des réglages) : plus d'objectif de pas, pas d'écran
  // de fin. Clé NVS "lim" ; clé absente (anciens réglages) -> désactivé.
  bool     limitless = false;
  // Mode ÉCO (page ECO des réglages) : clé NVS "eco" ; clé absente -> activé.
  bool     eco = true;
  // Thème de couleurs (page THEME des réglages) : true « Dark » (fond noir), false « Color »
  // (palette d'origine). Clé NVS "thm" ; clé absente -> Dark.
  bool     darkTheme = true;
};

namespace storage {
extern PetData d;
void begin();                 // charge depuis NVS
void markDirty();             // sauvegarde différée (<= NVS_COMMIT_MS)
void saveNow();               // sauvegarde immédiate
void loop();                  // à appeler dans loop()
void resetAll();              // équivalent localStorage.clear()
}
