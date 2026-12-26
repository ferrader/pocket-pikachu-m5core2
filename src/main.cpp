// Pocket Pikachu pour M5Stack Core2 - boucle principale non bloquante.
// Portage personnel de https://github.com/Alberto-rp/Pocket-pikachu-emulator
#include <M5Unified.h>
#include "config.h"
#include "display.h"
#include "input.h"
#include "pedometer.h"
#include "pet.h"
#include "power.h"
#include "rtc_clock.h"
#include "storage.h"
#include "wifi_config.h"

// Console série (115200) pour tester sans marcher :
//   s        : un pas          w : 25 pas espacés de 300 ms (marche)
//   a b c    : boutons A/B/C   A B C : appuis longs
//   t1830    : règle l'heure à 18:30
//   d        : état courant    r : RESET (comme le combo A + C)
static uint16_t simSteps = 0;
static uint32_t simNext = 0;

static void serialConsole() {
  static char line[16];
  static uint8_t len = 0;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch != '\n' && ch != '\r') { if (len < sizeof(line) - 1) line[len++] = ch; continue; }
    line[len] = 0;
    if (len == 0) continue;
    switch (line[0]) {
      case 's': pet::onStep(); break;
      case 'w': simSteps = 25; break;
      case 'a': input::inject(Ev::A); break;
      case 'b': input::inject(Ev::B); break;
      case 'c': input::inject(Ev::C); break;
      case 'A': input::inject(Ev::A_LONG); break;
      case 'B': input::inject(Ev::B_LONG); break;
      case 'C': input::inject(Ev::C_LONG); break;
      case 'r': input::inject(Ev::RESET); break;
      case 't':
        if (len == 5) {
          int h = (line[1] - '0') * 10 + (line[2] - '0'), m = (line[3] - '0') * 10 + (line[4] - '0');
          if (h >= 0 && h < 24 && m >= 0 && m < 60) rtc::setTime(h, m);
        }
        break;
      case 'd': {
        auto& d = storage::d;
        Serial.printf("[%02u:%02u] %s steps=%ld total=%ld watts=%ld friend=%ld r150=%d r300=%d r450=%d\n",
                      rtc::hour(), rtc::minute(), pet::statusName(), (long)d.steps, (long)d.totalSteps,
                      (long)d.watts, (long)d.friendship, d.reach150, d.reach300, d.reach450);
        Serial.printf("eco=%d dark=%d cpu=%luMHz dim=%d asleep=%d lightSleep=%lu (%lu ms) uptime=%lu ms\n",
                      d.eco, d.darkTheme, (unsigned long)getCpuFrequencyMhz(), lcd::isDimmed(),
                      lcd::isAsleep(), (unsigned long)power::lightSleepCount(),
                      (unsigned long)power::lightSleepMs(), (unsigned long)millis());
        break;
      }
    }
    len = 0;
  }
}

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.internal_spk = true;
  M5.begin(cfg);
  M5.Speaker.setVolume(SPEAKER_VOLUME);
  storage::begin();
  lcd::setDarkTheme(storage::d.darkTheme);   // thème appliqué avant le 1er dessin
  lcd::begin();
  rtc::begin();
  pedometer::begin();
  input::begin();
  power::begin();
  pet::begin(rtc::wasInvalid());
}

static uint32_t lastActivity = 0;   // dernier contact (doigt / évènement)

void loop() {
  const bool eco = storage::d.eco;
  // Thème : bascule immédiate (redessin complet). Podomètre à 50 Hz écran éteint en mode ÉCO
  // (moins de réveils du light sleep).
  lcd::setDarkTheme(storage::d.darkTheme);
  pedometer::setSlow(eco && lcd::isAsleep());
  // Écran en veille, M5.update() (lecture I2C du tactile) n'est fait que toutes les
  // INPUT_SLEEP_POLL_MS, ou tout de suite si un doigt est posé (broche INT du tactile) :
  // aucun appui de réveil n'est perdu. M5.update() et input::update() vont toujours
  // ensemble, sinon un même clic serait compté plusieurs fois.
  // Mode ÉCO : écran allumé, lecture toutes les ECO_INPUT_POLL_MS (même règle d'immédiateté).
  const bool readInputs = power::inputDue(lcd::isAsleep(), eco);
  if (readInputs) M5.update();
  rtc::loop();        // RTC relue chaque seconde, quelle que soit la fréquence CPU
  serialConsole();

  // Entrées lues une seule fois par tour (après M5.update()), puis au plus UN évènement
  // traité par tour : pas de boucle qui pourrait ne jamais se terminer. La file interne
  // (8 places) se vide au fil des tours suivants.
  if (readInputs) input::update();
  // Activité = doigt posé (écran ou boutons A/B/C), évènement en file (console série
  // comprise). Écran éteint ou alarme qui sonne : le compteur repart, pour qu'un réveil
  // commence toujours en pleine luminosité. Le contact rétablit la luminosité AVANT de
  // traiter l'évènement, qui est ensuite traité normalement (rien n'est avalé).
  if (input::busy() || lcd::isAsleep() || pet::isRinging()) lastActivity = millis();
  if (lcd::isDimmed() && (!eco || millis() - lastActivity < ECO_DIM_AFTER_MS)) {
    lcd::setDimmed(false);
    power::setLowPower(lcd::isAsleep());
  }
  Ev e = input::poll();
  if (e != Ev::NONE) pet::onEvent(e);
  if (pedometer::poll()) pet::onStep();
  if (simSteps && (int32_t)(millis() - simNext) >= 0) { simSteps--; simNext = millis() + 300; pet::onStep(); }

  pet::loop();        // alarme vérifiée ici à chaque tour, écran allumé ou non
  storage::loop();
  power::loop();      // coupe l'ampli après SPK_IDLE_OFF_MS de silence
  wifi_config::loop(); // Wi-Fi selon la présence USB et la page WIFI MODE (non bloquant)
  lcd::setWifi(wifi_config::staConnected());   // icône dessinée au prochain present() si l'état change
  lcd::setWifiAp(wifi_config::apActive());     // icône point d'accès, même zone

  // Mode ÉCO : écran allumé sans contact depuis ECO_DIM_AFTER_MS -> luminosité réduite.
  if (eco && !lcd::isAsleep() && !lcd::isDimmed() && millis() - lastActivity >= ECO_DIM_AFTER_MS)
    lcd::setDimmed(true);

  // CPU_MHZ_SLEEP tant que l'écran est en veille, CPU_MHZ_ACTIVE sinon (le réveil remonte déjà
  // la fréquence dans lcd::setBacklight(true), avant tout redessin ou bip).
  // Mode ÉCO : CPU_MHZ_SLEEP aussi pendant l'assombrissement (personne n'interagit).
  power::setLowPower(lcd::isAsleep() || (eco && lcd::isDimmed()));

  // Pause de fin de boucle : delay(1) hors ÉCO ; ÉCO : light sleep (écran éteint, ou allumé si
  // ECO_LIGHT_SLEEP_SCREEN_ON) quand rien n'est en cours (pas simulés, console, appui, alarme,
  // radio Wi-Fi allumée), sinon delay. Voir power::idle().
  const bool lightSleepOk = !pet::isRinging() && !input::busy() &&
                            simSteps == 0 && !Serial.available() &&
                            !wifi_config::active();   // radio allumée : pas de light sleep
  power::idle(eco, lightSleepOk, lcd::isAsleep());
}
