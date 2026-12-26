#include "input.h"
#include <M5Unified.h>
#include "config.h"
#include "power.h"

namespace input {
namespace {
Ev q[8];
uint8_t qh = 0, qt = 0;
uint32_t comboStart = 0;
bool comboFired = false, comboActive = false;

void push(Ev e) {
  uint8_t n = (qt + 1) & 7;
  if (n == qh) return;   // file pleine
  q[qt] = e;
  qt = n;
}
}

void begin() {
  // Les 3 cercles tactiles sous l'écran du Core2 sont déjà gérés comme BtnA/B/C par M5Unified.
  M5.BtnA.setHoldThresh(HOLD_MS);
  M5.BtnB.setHoldThresh(HOLD_MS);
  M5.BtnC.setHoldThresh(HOLD_MS);
  M5.Touch.setHoldThresh(HOLD_MS);
}

void inject(Ev e) { push(e); }

// Lit l'état des boutons et du tactile UNE seule fois par tour de loop().
// Les accesseurs wasClicked()/wasHold()/wasFlicked() de M5Unified sont const : ils restent
// vrais jusqu'au prochain M5.update(). On les copie donc dans des variables locales ici, et
// poll() se contente de dépiler (les relire à chaque appel ferait boucler indéfiniment).
void update() {
  const bool aPressed = M5.BtnA.isPressed(), cPressed = M5.BtnC.isPressed();
  const bool aClick = M5.BtnA.wasClicked(), bClick = M5.BtnB.wasClicked(), cClick = M5.BtnC.wasClicked();
  const bool aHold = M5.BtnA.wasHold(), bHold = M5.BtnB.wasHold(), cHold = M5.BtnC.wasHold();

  // Combo A + C maintenus 3 s = bouton RESET de l'original
  if (aPressed && cPressed) {
    if (!comboActive) { comboActive = true; comboStart = millis(); comboFired = false; }
    if (!comboFired && millis() - comboStart > RESET_COMBO_MS) { comboFired = true; push(Ev::RESET); }
  } else if (comboActive && !aPressed && !cPressed) {
    comboActive = false;
  }

  if (!comboActive) {
    if (aClick) push(Ev::A);
    if (bClick) push(Ev::B);
    if (cClick) push(Ev::C);
    if (aHold) push(Ev::A_LONG);
    if (bHold) push(Ev::B_LONG);
    if (cHold) push(Ev::C_LONG);
  }

  // Écran tactile : tiers gauche = A, centre = B, droite = C ; glissé = pas simulé (bouton "shake")
  // Les appuis dans la bande des 3 cercles (y brut >= 240) sont déjà convertis en BtnA/B/C
  // par M5Unified : on les ignore ici pour ne pas générer un 2e évènement (en portrait ils
  // tombent hors écran, x >= largeur, et donnaient en plus un faux "C").
  if (M5.Touch.isEnabled() && M5.Touch.getCount() > 0 && M5.Touch.getTouchPointRaw(0).y < 240) {
    const auto t = M5.Touch.getDetail();   // copie locale, lue une seule fois
    const int w = M5.Display.width(), h = M5.Display.height();
    if (t.x >= 0 && t.x < w && t.y >= 0 && t.y < h) {
      int zone = t.x < w / 3 ? 0 : (t.x < 2 * w / 3 ? 1 : 2);
      if (t.wasFlicked()) push(Ev::STEP_SIM);
      else if (t.wasClicked()) push(zone == 0 ? Ev::A : zone == 1 ? Ev::B : Ev::C);
      else if (t.wasHold()) push(zone == 0 ? Ev::A_LONG : zone == 1 ? Ev::B_LONG : Ev::C_LONG);
    }
  }
}

// Core2 : les boutons A/B/C sont des zones du même écran tactile (FT6336) ; pas de bouton
// BOOT accessible. « Activité » = un point de contact vu au dernier M5.update(), ou la broche
// INT du tactile basse (doigt posé, lue sans I2C), ou un évènement en attente.
bool busy() {
  return qh != qt || (M5.Touch.isEnabled() && M5.Touch.getCount() > 0) || power::touchIntActive();
}

Ev poll() {
  if (qh == qt) return Ev::NONE;
  Ev e = q[qh];
  qh = (qh + 1) & 7;
  return e;
}
}  // namespace input
