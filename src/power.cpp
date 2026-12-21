#include "power.h"
#include <M5Unified.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include "config.h"
#include "pedometer.h"

namespace power {
namespace {
bool lowPower = false;
uint32_t lastInputAt = 0;     // dernière lecture des entrées (millis)
bool touchIntOk = false;      // broche INT du tactile utilisable (Core2 : GPIO39)
uint32_t soundEndAt = 0;      // fin prévue du dernier bip (millis)

// V8 : light sleep
bool wakeGpioOk = false;      // réveil par la broche INT du tactile configuré
bool vbusCached = true;       // USB présent (relu toutes les ECO_VBUS_CHECK_MS)
uint32_t vbusReadAt = 0;
bool vbusRead = false;
uint32_t lsCount = 0;
uint64_t lsUs = 0;

// Core2 : l'USB passe par un pont USB-série (pas d'USB natif / HWCDC sur l'ESP32) ; seule la
// présence de VBUS, lue sur l'AXP192, indique une alimentation USB. Lecture I2C impossible :
// true par prudence (pas de light sleep).
bool onUsbPower() {
  const uint32_t now = millis();
  if (!vbusRead || now - vbusReadAt >= ECO_VBUS_CHECK_MS) {
    vbusRead = true;
    vbusReadAt = now;
    vbusCached = (M5.getBoard() == m5::board_t::board_M5StackCore2) ? M5.Power.Axp192.isVBUS() : true;
  }
  return vbusCached;
}

bool lightSleep(uint32_t ms) {
  if (esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL) != ESP_OK) return false;
  Serial.flush();   // UART0 : rien ne doit rester dans la FIFO pendant le sommeil
  const int64_t t0 = esp_timer_get_time();
  const bool ok = esp_light_sleep_start() == ESP_OK;
  if (ok) { ++lsCount; lsUs += (uint64_t)(esp_timer_get_time() - t0); }
  return ok;
}
}

void begin() {
  // Core2 : le FT6336 est configuré par M5GFX en « INT polling mode » : sa broche INT
  // (GPIO39, déjà en entrée) reste à 0 tant qu'un doigt est posé. La lire ne coûte qu'un
  // accès registre, sans I2C : on s'en sert pour ne rater aucun appui pendant la veille.
  touchIntOk = (M5.getBoard() == m5::board_t::board_M5StackCore2) && M5.Touch.isEnabled();
  setLowPower(false);
  // V8 : source de réveil du light sleep = INT du tactile au niveau bas (doigt posé sur
  // l'écran ou sur un des 3 boutons tactiles). Seul le type d'interruption de la broche
  // change ; aucune ISR n'est activée, gpio_get_level() inchangé. Pas de bouton BOOT
  // accessible sur le Core2 (le bouton d'alimentation est géré par l'AXP192).
  wakeGpioOk = touchIntOk &&
               gpio_wakeup_enable(GPIO_NUM_39, GPIO_INTR_LOW_LEVEL) == ESP_OK &&
               esp_sleep_enable_gpio_wakeup() == ESP_OK;
  if (!wakeGpioOk) Serial.println("[power] reveil GPIO indisponible : pas de light sleep");
}

void setLowPower(bool low) {
  if (low == lowPower) return;
  // 80 MHz : plus basse fréquence où le bus APB reste à 80 MHz (en dessous, I2C, UART
  // et SPI changeraient d'horloge). setCpuFrequencyMhz() recale aussi le tick FreeRTOS,
  // donc millis(), vTaskDelay() et les timers restent justes. L'I2S du haut-parleur
  // tire son horloge de la PLL fixe (160 MHz) : la hauteur des bips ne change pas.
  if (setCpuFrequencyMhz(low ? CPU_MHZ_SLEEP : CPU_MHZ_ACTIVE)) lowPower = low;
}

bool isLowPower() { return lowPower; }

bool touchIntActive() { return touchIntOk && gpio_get_level(GPIO_NUM_39) == 0; }

bool inputDue(bool screenAsleep, bool eco) {
  const uint32_t now = millis();
  if (!screenAsleep && !eco) { lastInputAt = now; return true; }   // V7 : chaque tour
  // Doigt posé (INT à 0) : lecture immédiate et à chaque tour tant que le doigt reste,
  // pour que M5Unified voie l'appui ET le relâchement (clic / appui long / glissé).
  if (touchIntActive()) { lastInputAt = now; return true; }
  // Sinon lecture espacée (relâchement, sécurité si INT n'est pas disponible).
  const uint32_t period = screenAsleep ? INPUT_SLEEP_POLL_MS : ECO_INPUT_POLL_MS;
  if (now - lastInputAt >= period) { lastInputAt = now; return true; }
  return false;
}

void idle(bool eco, bool lightSleepOk, bool screenAsleep) {
  if (!eco) { delay(1); return; }   // V7
  // Pause quand le matériel empêche le light sleep (USB, son, contact) : delay(1) écran éteint
  // (cadence du podomètre et des entrées préservée), delay(ECO_LOOP_MS) écran allumé.
  const uint32_t fallbackMs = screenAsleep ? 1 : ECO_LOOP_MS;
  const bool allowed = ECO_LIGHT_SLEEP && wakeGpioOk && (screenAsleep || ECO_LIGHT_SLEEP_SCREEN_ON);
  if (!lightSleepOk || !allowed) { delay(ECO_LOOP_MS); return; }
  // Conditions matérielles : son terminé et tâche I2S / ampli arrêtés, aucun contact, sur batterie.
  if (M5.Speaker.isRunning() || M5.Speaker.isPlaying() || touchIntActive() || onUsbPower()) {
    delay(fallbackMs);
    return;
  }
  uint32_t ms = pedometer::msUntilNextSample();
  if (ms > ECO_SLEEP_MAX_MS) ms = ECO_SLEEP_MAX_MS;
  if (ms < 2 || !lightSleep(ms)) delay(1);   // trop court pour valoir un light sleep
}

uint32_t lightSleepCount() { return lsCount; }
uint32_t lightSleepMs() { return (uint32_t)(lsUs / 1000ULL); }

void tone(uint16_t freq, uint32_t ms) {
  if (!M5.Speaker.isEnabled()) return;
  // Ampli coupé entre les bips : begin() rallume l'ampli (AXP192 GPIO2 = SPK_EN sur le
  // Core2) et relance l'I2S. tone() le ferait aussi tout seul, mais l'appel explicite
  // rend l'intention claire. Le volume (setVolume) est conservé par M5Unified.
  if (!M5.Speaker.isRunning()) M5.Speaker.begin();
  M5.Speaker.tone(freq, ms);
  soundEndAt = millis() + ms;
}

void stopSound() {
  if (M5.Speaker.isRunning()) M5.Speaker.stop();
}

void loop() {
  // Coupe l'ampli (et la tâche I2S) après SPK_IDLE_OFF_MS sans son. Ce délai de grâce
  // évite d'éteindre / rallumer l'ampli entre les bips rapprochés (motif d'alarme, jeu,
  // marche) et laisse le temps au tampon DMA de se vider après la fin du bip.
  if (M5.Speaker.isRunning() && !M5.Speaker.isPlaying() &&
      (int32_t)(millis() - soundEndAt) >= (int32_t)SPK_IDLE_OFF_MS) {
    M5.Speaker.end();
  }
}
}  // namespace power
