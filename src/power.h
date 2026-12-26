#pragma once
#include <stdint.h>

// Économie de batterie : fréquence du processeur, cadence de lecture des entrées,
// light sleep en mode ÉCO et alimentation de l'ampli du haut-parleur. Pas de deep sleep :
// le podomètre et la détection de l'alarme tournent en permanence dans loop().
namespace power {
void begin();

// Fréquence CPU. setLowPower(true) : CPU_MHZ_SLEEP ; false : CPU_MHZ_ACTIVE.
// À 80 MHz le bus APB reste à 80 MHz : I2C (IMU, RTC, AXP, tactile), UART, SPI et
// millis() gardent exactement les mêmes horloges.
void setLowPower(bool low);
bool isLowPower();

// Faut-il lire les entrées (M5.update() + input::update()) à ce tour de loop() ?
// Toujours vrai écran allumé ; écran en veille : toutes les INPUT_SLEEP_POLL_MS, ou
// immédiatement si le contrôleur tactile signale un doigt posé (broche INT).
// eco = true : écran allumé, lecture toutes les ECO_INPUT_POLL_MS (immédiate si doigt posé).
bool inputDue(bool screenAsleep, bool eco = false);

// Broche INT du tactile FT6336 (GPIO39) basse = doigt posé (écran ou boutons A/B/C).
bool touchIntActive();

// Pause de fin de loop().
//  - eco = false : delay(1) ;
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
// Sonnerie : allume l'ampli si besoin puis lit le tampon PCM mono 8 bits non signé (128 = silence)
// à rate Hz sur le canal ALARM_PCM_CHANNEL de M5.Speaker (non bloquant, rééchantillonnage par
// M5Unified). loop : répété jusqu'à stopSound(). Amplitude = volume maître M5.Speaker (réglé par
// l'appelant) x volume du canal, calculé pour une crête ALARM_PCM_PEAK au volume maître 255.
// Un bip (tone()) interrompt la lecture, comme sur la carte Waveshare.
void playPcm(const uint8_t* data, uint32_t len, uint16_t rate, bool loop);
bool soundPlaying();   // bip ou lecture PCM en cours
void stopSound();   // coupe le son en cours (l'ampli sera coupé par loop() ensuite)
void loop();        // coupe l'ampli après SPK_IDLE_OFF_MS de silence

// ---- État de charge (PMIC du Core2 : AXP192 v1.0 ou AXP2101 v1.1, détecté par M5Unified) ----
// Chaque appel fait une lecture I2C (quelques dizaines de µs) : ne pas appeler à chaque tour.
bool pmuAvailable();     // PMIC détecté et lisible
bool isCharging();       // charge en cours
bool isBatteryFull();    // charge terminée (AXP192 : approximation, voir power.cpp)
bool isUsbPresent();     // alimentation USB présente (VBUS ; AXP192 : VBUS ou ACIN) ; false si illisible
bool isBatteryPresent(); // batterie détectée ; false si PMIC illisible
// Niveau de la jauge : 0..100, -1 si PMIC illisible ou pas de batterie.
int batteryLevel();
}
