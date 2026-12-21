#pragma once
#include <stdint.h>
#include "input.h"

// Machine à états non bloquante : portage de la logique de script.js
namespace pet {
void begin(bool askClockSetting);
void loop();               // à appeler à chaque tour de loop() (basé sur millis())
void onEvent(Ev e);
void onStep();             // un pas détecté (podomètre ou simulation)
void startClockSetting();
const char* statusName();  // pour le débogage série
bool isRinging();          // V8 : alarme en train de sonner (pas d'assombrissement / light sleep)
}
