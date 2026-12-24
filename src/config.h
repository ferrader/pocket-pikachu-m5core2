#pragma once
#include <stdint.h>

// ---- Affichage ----
// Rotation M5GFX (0..3, sens horaire). 0 = portrait 240x320.
// Échelle et décalages de la grille 36x30 sont calculés à l'exécution
// à partir de M5.Display.width()/height() (voir display.cpp).
static constexpr uint8_t LCD_ROTATION = 0;
static constexpr uint16_t COL_BG     = 0x9DEE;  // vert LCD
static constexpr uint16_t COL_PIX_ON = 0x18C3;  // pixel allumé
static constexpr uint16_t COL_PIX_OFF= 0x94AC;  // pixel éteint (léger fantôme)
static constexpr uint8_t  BRIGHT_ON  = 110;     // luminosité au démarrage (la veille coupe
                                                // l'écran puis restaure la luminosité d'avant)

// ---- Temps ----
static constexpr uint32_t SCREEN_OFF_MS   = 30000;  // extinction après 30 s (original : 60 s)
static constexpr uint32_t NVS_COMMIT_MS   = 30000;  // écriture NVS max toutes les 30 s
static constexpr uint32_t COOKIE_1H       = 3600;   // "cookies" d'une heure (s)
static constexpr uint32_t COOKIE_1D       = 86400;

// ---- Son ----
// Haut-parleur interne du Core2 (M5.Speaker). Volume 0..255.
static constexpr uint8_t  SPEAKER_VOLUME = 128;
static constexpr uint16_t BEEP_FREQ_HZ   = 4000;  // bip d'appui
static constexpr uint32_t BEEP_MS        = 30;    // durée d'un bip (non bloquant)
static constexpr uint16_t WALK_BEEP_HZ   = 1500;  // petit "tap" à chaque pas visible de la marche

// ---- Alarme ----
// Signal non bloquant : sonnerie PCM en boucle + une vibration à chaque période, pendant
// ALARM_RING_MS au plus (n'importe quel bouton / appui tactile l'arrête avant).
static constexpr uint32_t ALARM_RING_MS     = 30000; // durée maximale de la sonnerie
static constexpr uint32_t ALARM_PERIOD_MS   = 1000;  // un motif par seconde
static constexpr uint8_t  ALARM_BEEPS       = 3;     // bips par motif
static constexpr uint32_t ALARM_BEEP_GAP_MS = 200;   // écart entre deux bips du motif
static constexpr uint32_t ALARM_BEEP_MS     = 120;   // durée d'un bip d'alarme
static constexpr uint16_t ALARM_BEEP_HZ     = 2700;
// Sonnerie = extrait PCM de src/alarm_sound.h (tools/gen_alarm_sound.py), répété tant que
// l'alarme (ou le minuteur) sonne ; ALARM_BEEP_* ne servent plus. Crête des échantillons à
// 100 % du volume alarme (échelle 16 bits). Core2 : appliquée par le volume du canal
// ALARM_PCM_CHANNEL de M5.Speaker (voir power::playPcm()) ; le bip d'origine (sinus 8 bits
// de M5Unified) atteint déjà la saturation à 100 %.
static constexpr int32_t  ALARM_PCM_PEAK    = 24000;
// Canal virtuel de M5.Speaker réservé à la sonnerie PCM (0..7). Les bips (tone(), canal
// automatique) prennent le canal libre le plus haut (7 en premier).
static constexpr uint8_t  ALARM_PCM_CHANNEL = 0;
static constexpr uint32_t ALARM_VIB_MS      = 400;   // vibration au début de chaque motif

// ---- Podomètre ----
// L'original compare |‖a‖ - 9.81| à 3.0 en m/s² (le commentaire du JS dit "G" mais
// l'unité est bien m/s²). 3.0 m/s² = 0.306 g. Mettre 3.0f ici pour un vrai seuil de 3 G
// (il faudrait alors secouer violemment la carte).
static constexpr float    STEP_THRESHOLD_G = 3.0f / 9.81f;
static constexpr uint32_t STEP_DELAY_MS    = 250;
static constexpr uint32_t IMU_PERIOD_MS    = 10;    // 100 Hz

// ---- Économie de batterie ----
// Écran en veille : processeur ralenti et entrées lues moins souvent ; tout revient à la
// normale au réveil. Pas de deep sleep (podomètre et alarme continus).
// Le bus APB reste à 80 MHz : SPI de l'écran ILI9342C, I2C (MPU6886, BM8563, AXP192, FT6336)
// et I2S du haut-parleur gardent leurs horloges.
static constexpr uint32_t CPU_MHZ_ACTIVE      = 160;   // écran allumé
static constexpr uint32_t CPU_MHZ_SLEEP       = 80;    // écran en veille (APB inchangé à 80 MHz)
static constexpr uint32_t INPUT_SLEEP_POLL_MS = 50;    // lecture boutons / tactile en veille
                                                       // (immédiate dès qu'un doigt est posé)
static constexpr uint32_t SPK_IDLE_OFF_MS     = 2000;  // ampli coupé après 2 s sans bip

// ---- Mode ÉCO (page ECO des réglages, activé par défaut) ----
// ECO OFF : entrées lues à chaque tour écran allumé, delay(1) en fin de boucle, pas de light sleep.
// ECO ON ajoute :
//  - luminosité réduite après ECO_DIM_AFTER_MS sans toucher l'écran (ni les boutons tactiles
//    A/B/C) ; rétablie au premier contact (l'appui est traité normalement) ; CPU à
//    CPU_MHZ_SLEEP pendant l'assombrissement ;
//  - extinction de l'écran après ECO_SCREEN_OFF_MS ;
//  - boucle cadencée à ECO_LOOP_MS et tactile lu toutes les ECO_INPUT_POLL_MS écran allumé
//    (lecture immédiate dès qu'un doigt est posé : broche INT du FT6336, GPIO39) ;
//  - sur batterie (pas de VBUS, lu sur l'AXP192) : light sleep entre deux échantillons du
//    podomètre (réveil par minuterie ou doigt posé). Podomètre et alarme inchangés.
static constexpr uint32_t ECO_DIM_AFTER_MS   = 20000; // assombrissement après 20 s sans contact
static constexpr uint8_t  ECO_DIM_BRIGHT     = 20;    // luminosité assombrie (0..255, ~8 %)
static constexpr uint32_t ECO_SCREEN_OFF_MS  = 30000; // extinction après 30 s en mode ÉCO (normal : SCREEN_OFF_MS)
static constexpr uint32_t ECO_LOOP_MS        = 5;     // pause de fin de boucle écran allumé
static constexpr uint32_t ECO_INPUT_POLL_MS  = 10;    // lecture du tactile écran allumé
static constexpr bool     ECO_LIGHT_SLEEP    = true;  // false : jamais de light sleep (delay seul)
static constexpr uint32_t ECO_SLEEP_MAX_MS   = 50;    // durée maximale d'un light sleep
static constexpr uint32_t ECO_VBUS_CHECK_MS  = 2000;  // relecture de la présence USB (AXP192)
// Light sleep aussi écran ALLUMÉ (sur batterie). L'ILI9342C garde son image dans sa GRAM et
// le rétroéclairage est alimenté par l'AXP192 (DC3), indépendant de l'ESP32 : le processeur
// peut dormir entre deux échantillons du podomètre au lieu de tourner dans delay(). Mêmes
// garde-fous qu'écran éteint (USB, son, doigt posé, alarme). false : delay(ECO_LOOP_MS).
static constexpr bool     ECO_LIGHT_SLEEP_SCREEN_ON = true;
// Podomètre échantillonné à 50 Hz au lieu de 100 Hz écran éteint en mode ÉCO : deux fois
// moins de réveils du light sleep. Un pas produit un pic d'accélération de ~100 ms et
// l'anti-rebond est de 250 ms : 20 ms d'écart suffisent. IMU_PERIOD_MS pour revenir à 100 Hz.
static constexpr uint32_t ECO_IMU_SLEEP_PERIOD_MS = 20;

// ---- Thème de couleurs (page THEME des réglages) ----
// « Color » = COL_* ci-dessus (vert LCD d'origine), « Dark » = DARK_* (fond noir, pixels
// allumés en vert LCD, pixels éteints en fantôme presque noir). Dark par défaut
// (PetData::darkTheme). NB : sur l'écran LCD rétroéclairé du Core2, contrairement à l'AMOLED,
// un pixel noir consomme autant qu'un pixel clair : le thème est ici un choix visuel.
static constexpr uint16_t DARK_BG            = 0x0000;  // fond : noir
static constexpr uint16_t DARK_PIX_ON        = 0x9DEE;  // pixel allumé : le vert LCD d'origine
static constexpr uint16_t DARK_PIX_OFF       = 0x0841;  // fantôme très sombre
