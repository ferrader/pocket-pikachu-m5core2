#pragma once
#include <stdint.h>

namespace lcd {
static constexpr uint16_t NONE = 0xFFFF;   // "pas d'image" = écran vide

void begin();
void clear();                         // tous les pixels éteints
void fillAll();                       // tous les pixels allumés (test / reset)
void orFrame(uint16_t frameId);       // superpose une image
void showFrame(uint16_t frameId);     // clear + orFrame
void setPixel(int x, int y, bool on); // pixel (x 0..35, y 0..29) de la grille
void present();                       // redessine uniquement les pixels modifiés
void setBacklight(bool on);           // false : veille (rétroéclairage coupé + LCD en sommeil)
                                      // true  : réveil, luminosité choisie (setBrightness) restaurée
bool isAsleep();                      // vrai quand l'écran est réellement en veille
void setBrightness(uint8_t v);         // 0..255 ; 0 = rétroéclairage coupé (écran noir)
// Mode ÉCO : luminosité réduite à ECO_DIM_BRIGHT (jamais au-dessus du réglage) sans
// toucher au réglage mémorisé ; false la rétablit. Le réveil de veille annule l'assombrissement.
void setDimmed(bool dim);
bool isDimmed();
// Thème de couleurs (true = Dark, fond noir). Un changement provoque un redessin complet.
void setDarkTheme(bool dark);
// Indicateurs latéraux (barre de menu et compteur de pas de l'original)
void setMenu(int8_t sel, bool allOn = false);   // -1 = masqué, 0 horloge, 1 cadeau, 2 jeu, 3 réglages
void setSteps(int32_t steps);                   // -1 = masqué
// Icône réseau « ((•)) » en bas à gauche : true = connecté en mode station.
void setWifi(bool connected);
// Même icône suivie de « AP » quand le point d'accès de configuration est actif ; prioritaire.
void setWifiAp(bool active);
// Date affichée au-dessus de l'heure (écran horloge) : texte centré dans les DATE_ROWS
// premières lignes de la grille, aux couleurs du thème. nullptr ou "" = masquée (les
// pixels de la grille sont alors redessinés normalement dans cette zone).
static constexpr int DATE_ROWS = 5;
void setDate(const char* text);
}
