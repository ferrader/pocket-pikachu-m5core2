#pragma once
#include <stdint.h>

// A = précédent / retour, B = valider / action, C = suivant / menu
enum class Ev : uint8_t { NONE, A, B, C, A_LONG, B_LONG, C_LONG, RESET, STEP_SIM };

namespace input {
void begin();
void update();      // à appeler UNE fois par loop(), juste après M5.update() : lit les entrées
Ev poll();          // dépile un évènement (ne relit jamais les entrées), NONE si file vide
void inject(Ev e);  // utilisé par la console série
bool busy();        // V8 : doigt posé (écran ou boutons tactiles A/B/C) ou évènement en file
}
