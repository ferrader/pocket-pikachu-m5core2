#pragma once
#include <stdint.h>

// Économie de batterie (V7) : fréquence du processeur, cadence de lecture des entrées
// et alimentation de l'ampli du haut-parleur. Aucun light sleep / deep sleep : le
// podomètre (échantillonnage IMU à 100 Hz) et la détection de l'alarme tournent
// en permanence dans loop(), exactement comme en V6.
namespace power {
void begin();

// Fréquence CPU. setLowPower(true) : 80 MHz (écran en veille) ; false : 240 MHz.
// À 80 MHz le bus APB reste à 80 MHz : I2C (IMU, RTC, AXP, tactile), UART, SPI et
// millis() gardent exactement les mêmes horloges.
void setLowPower(bool low);
bool isLowPower();

// Faut-il lire les entrées (M5.update() + input::update()) à ce tour de loop() ?
// Toujours vrai écran allumé ; écran en veille : toutes les INPUT_SLEEP_POLL_MS, ou
// immédiatement si le contrôleur tactile signale un doigt posé (broche INT).
// V8 : eco = true -> écran allumé, lecture toutes les ECO_INPUT_POLL_MS (immédiate si doigt
// posé). eco = false -> comportement V7 (chaque tour écran allumé).
bool inputDue(bool screenAsleep, bool eco = false);

// V8 : broche INT du tactile FT6336 (GPIO39) basse = doigt posé (écran ou boutons A/B/C).
bool touchIntActive();

// V8 : pause de fin de loop().
//  - eco = false : delay(1) (V7) ;
//  - eco = true, lightSleepOk = false : delay(ECO_LOOP_MS) ;
//  - eco = true, lightSleepOk = true : light sleep jusqu'au prochain échantillon du podomètre
//    (<= ECO_SLEEP_MAX_MS) si l'appareil est sur batterie (pas de VBUS sur l'AXP192), aucun son
//    en cours (tâche du haut-parleur arrêtée), aucun doigt posé. Écran allumé, seulement si
//    ECO_LIGHT_SLEEP_SCREEN_ON. Réveil anticipé par la broche INT du tactile. Sinon delay.
void idle(bool eco, bool lightSleepOk, bool screenAsleep);

// Statistiques (console série « d ») : nombre de light sleeps et temps total passé dedans.
uint32_t lightSleepCount();
uint32_t lightSleepMs();

// Haut-parleur : allume l'ampli si besoin puis joue le bip (non bloquant).
void tone(uint16_t freq, uint32_t ms);
void stopSound();   // coupe le son en cours (l'ampli sera coupé par loop() ensuite)
void loop();        // coupe l'ampli après SPK_IDLE_OFF_MS de silence
}
