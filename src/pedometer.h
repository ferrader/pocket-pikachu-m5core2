#pragma once
#include <stdint.h>

namespace pedometer {
void begin();
// Renvoie true si un pas vient d'être détecté (appel non bloquant, à chaque loop)
bool poll();
bool available();
// V8 : millisecondes avant le prochain échantillon IMU (0 = dû maintenant ; IMU absente :
// UINT32_MAX). Sert à dimensionner le light sleep sans changer la cadence.
uint32_t msUntilNextSample();
// V8 : true -> échantillonnage à ECO_IMU_SLEEP_PERIOD_MS (écran éteint en mode ÉCO) ;
// false -> IMU_PERIOD_MS (100 Hz, comportement d'origine).
void setSlow(bool slow);
}
