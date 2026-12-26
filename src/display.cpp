#include "display.h"
#include <M5Unified.h>
#include "anims.h"
#include "config.h"
#include "power.h"

namespace lcd {
namespace {
uint8_t fb[ANIM_FRAME_BYTES];
uint8_t shown[ANIM_FRAME_BYTES];
bool fullRedraw = true;
int8_t menuSel = -1, menuShown = -2;
bool menuAll = false, menuAllShown = false;
int32_t steps = -1, stepsShown = -2;
// Date de l'écran horloge (vide = masquée) ; dateShown = ce qui est réellement à l'écran.
char date[16] = "", dateShown[16] = "";
M5Canvas stepCanvas(&M5.Display);

// Pourcentage de batterie (AXP192 via M5.Power), à côté du compteur de pas.
// Lu au plus toutes les BATT_PERIOD_MS ; redessiné seulement si la valeur change.
static constexpr uint32_t BATT_PERIOD_MS = 10000;
static constexpr int BATT_ZONE = 64;     // largeur (portrait) / hauteur (paysage) réservée en bout de marge
int32_t batt = -1, battShown = -2;
uint32_t battReadAt = 0;
bool battRead = false;
M5Canvas battCanvas(&M5.Display);
// Décalage (px) du texte pas + batterie dans la bande sous la grille, vers la gauche
// (s'éloigne du bord droit de l'écran). Reste dans les zones effacées.
static constexpr int STRIP_TEXT_INSET = 1;
// Taille du texte pas + batterie (police GLCD 6x8) : 2,25, soit des cellules de 18 px de haut
// et 13,5 px de large par caractère.
static constexpr float STRIP_TEXT_SIZE = 2.25f;
static constexpr int STRIP_TEXT_H = 18;   // hauteur des sprites = 8 * STRIP_TEXT_SIZE
// Texte descendu de 3 px à l'intérieur des sprites (la position des sprites ne change pas)
static constexpr int STRIP_TEXT_DY = 3;
// Décalage vertical (px, négatif = vers le haut) du pourcentage de batterie en portrait.
// Le sprite battCanvas (dessin + effacement par fillSprite) est poussé à ce y décalé.
static constexpr int BATT_Y_SHIFT = -1;
// Décalage horizontal (px, négatif = vers la gauche) du pourcentage de batterie en portrait.
// +1 avec BATT_ZONE = 64 : centre x = 240 - 32 - 1 + 1 = 208.
static constexpr int BATT_X_SHIFT = 1;

// Icône réseau « ((•)) » (station connectée ou point d'accès) au début de la bande basse
// (portrait). En point d'accès, texte « AP » à droite (police GLCD 6 x 8 en taille 2 : cellule
// 12 x 16 par caractère) : zone élargie à WIFI_ZONE_AP. Mise en page Core2 240 x 320 : bande
// basse y = 250..319 (70 px), compteur de pas centré à x = 119 (7 chiffres : x = 72..166),
// batterie x = 176..239 ; la zone Wi-Fi (x = 0..59 au plus) ne chevauche ni l'un ni l'autre.
static constexpr int WIFI_ZONE = 36;      // x 0..35 (station ou aucune icône)
static constexpr int WIFI_ZONE_AP = 60;   // x 0..59 en point d'accès (« AP » à x 33..56)
static constexpr int WIFI_ICON = 20;      // icône 20 x 20 (x 8..27)
static constexpr int WIFI_ICON_X = 8;
static constexpr int WIFI_AP_TEXT_DX = 5; // écart entre l'icône et « AP »
static constexpr int WIFI_AP_TEXT_SIZE = 2;
bool wifi = false, wifiAp = false;
uint8_t wifiIcon() { return wifiAp ? 2 : (wifi ? 1 : 0); }   // 0 aucune, 1 station, 2 AP
uint8_t wifiShown = 0;
int wifiZoneW(uint8_t icon) { return icon == 2 ? WIFI_ZONE_AP : WIFI_ZONE; }

// Veille de l'écran : rétroéclairage coupé (AXP) + contrôleur LCD en SLPIN.
// L'extinction réelle est faite dans present(), APRÈS avoir dessiné l'écran vide, pour
// que la mémoire du LCD ne montre pas l'ancienne image pendant un instant au réveil.
bool wantSleep = false;       // demandé par setBacklight(false)
bool asleep = false;          // écran effectivement en veille
uint8_t savedBright = BRIGHT_ON;   // luminosité active / à restaurer au réveil (setBrightness)
bool dimmed = false;               // assombri par le mode ÉCO
// Luminosité réellement envoyée à l'écran (allumé) : réglage, ou niveau assombri.
uint8_t effectiveBright() { return (dimmed && savedBright > ECO_DIM_BRIGHT) ? ECO_DIM_BRIGHT : savedBright; }
uint32_t sleptAt = 0;

// Palette courante (Color = palette d'origine, Dark = fond noir), page THEME.
bool dark = false;
uint16_t colBg = COL_BG, colOn = COL_PIX_ON, colOff = COL_PIX_OFF;
bool bgDirty = false;   // fond entier (interstices des cellules, marges) à repeindre

// Mise en page calculée d'après la taille réelle de l'écran (dépend de la rotation)
int scrW = 320, scrH = 240;
int lcdScale = 8, lcdOffX = 16, lcdOffY = 0;
bool portrait = false;  // true : menu en haut / pas en bas ; false : menu à gauche / pas à droite

void computeLayout() {
  scrW = M5.Display.width();
  scrH = M5.Display.height();
  portrait = scrH > scrW;
  lcdScale = min(scrW / ANIM_W, scrH / ANIM_H);
  lcdOffX = (scrW - ANIM_W * lcdScale) / 2;
  lcdOffY = (scrH - ANIM_H * lcdScale) / 2;
}

inline bool pixOn(const uint8_t* b, int i) { return b[i >> 3] & (0x80 >> (i & 7)); }

void drawPixel(int i, bool on) {
  M5.Display.fillRect(lcdOffX + (i % ANIM_W) * lcdScale, lcdOffY + (i / ANIM_W) * lcdScale,
                      lcdScale - 1, lcdScale - 1, on ? colOn : colOff);
}

// Marge gauche (paysage) ou haute (portrait) : 4 pictogrammes horloge / cadeau / jeu / réglages
static constexpr int MENU_ICONS = 4;
void drawMenu() {
  if (portrait) M5.Display.fillRect(0, 0, scrW, lcdOffY, colBg);
  else          M5.Display.fillRect(0, 0, lcdOffX, scrH, colBg);
  for (int k = 0; k < MENU_ICONS; ++k) {
    bool on = menuAll || menuSel == k;
    uint16_t c = on ? colOn : colOff;
    int cx, cy;
    if (portrait) { cx = scrW * (2 * k + 1) / (2 * MENU_ICONS); cy = lcdOffY / 2; }
    else          { cx = lcdOffX / 2; cy = scrH * (2 * k + 1) / (2 * MENU_ICONS); }
    if (k == 0) {        // horloge
      M5.Display.drawCircle(cx, cy, 6, c);
      M5.Display.drawLine(cx, cy, cx, cy - 4, c);
      M5.Display.drawLine(cx, cy, cx + 3, cy, c);
    } else if (k == 1) { // cadeau
      M5.Display.drawRect(cx - 6, cy - 4, 13, 10, c);
      M5.Display.drawLine(cx, cy - 4, cx, cy + 5, c);
      M5.Display.drawLine(cx - 6, cy, cx + 6, cy, c);
      M5.Display.drawLine(cx, cy - 4, cx - 3, cy - 7, c);
      M5.Display.drawLine(cx, cy - 4, cx + 3, cy - 7, c);
    } else if (k == 2) { // jeu (pièces)
      M5.Display.drawCircle(cx - 2, cy + 1, 4, c);
      M5.Display.drawCircle(cx + 2, cy - 2, 4, c);
    } else {             // réglages (engrenage 13x13 : couronne r=4, moyeu r=1, 8 dents)
      M5.Display.drawCircle(cx, cy, 4, c);
      M5.Display.drawCircle(cx, cy, 1, c);
      M5.Display.fillRect(cx - 1, cy - 6, 3, 2, c);   // dent haut
      M5.Display.fillRect(cx - 1, cy + 5, 3, 2, c);   // dent bas
      M5.Display.fillRect(cx - 6, cy - 1, 2, 3, c);   // dent gauche
      M5.Display.fillRect(cx + 5, cy - 1, 2, 3, c);   // dent droite
      M5.Display.fillRect(cx - 5, cy - 5, 2, 2, c);   // dents diagonales
      M5.Display.fillRect(cx + 4, cy - 5, 2, 2, c);
      M5.Display.fillRect(cx - 5, cy + 4, 2, 2, c);
      M5.Display.fillRect(cx + 4, cy + 4, 2, 2, c);
    }
  }
}

// Marge droite (paysage, texte tourné de 90°) ou basse (portrait, texte droit) : compteur de pas
void drawSteps() {
  if (portrait) {
    int y0 = lcdOffY + ANIM_H * lcdScale;
    // Le début de la bande suit la zone de l'icône réseau affichée (wifiShown) : « AP » n'est
    // jamais effacé ici ; drawWifi() redessine sa zone juste après si elle change.
    const int zw = wifiZoneW(wifiShown);
    M5.Display.fillRect(zw, y0, scrW - BATT_ZONE - zw, scrH - y0, colBg);
    if (steps < 0) return;
    stepCanvas.fillSprite(colBg);
    stepCanvas.setTextColor(colOn, colBg);
    stepCanvas.setTextDatum(middle_center);
    stepCanvas.drawString(String(steps), stepCanvas.width() / 2, stepCanvas.height() / 2 + STRIP_TEXT_DY);
    stepCanvas.pushRotateZoom(&M5.Display, scrW / 2 - STRIP_TEXT_INSET, y0 + (scrH - y0) / 2, 0.0f, 1.0f, 1.0f);
    return;
  }
  int x0 = lcdOffX + ANIM_W * lcdScale;
  M5.Display.fillRect(x0, 0, scrW - x0, scrH - BATT_ZONE, colBg);
  if (steps < 0) return;
  stepCanvas.fillSprite(colBg);
  stepCanvas.setTextColor(colOn, colBg);
  stepCanvas.setTextDatum(middle_center);
  stepCanvas.drawString(String(steps), stepCanvas.width() / 2, stepCanvas.height() / 2 + STRIP_TEXT_DY);
  stepCanvas.pushRotateZoom(&M5.Display, x0 + (scrW - x0) / 2, scrH / 2, 90.0f, 1.0f, 1.0f);
}

// Bas à gauche (portrait), centrée verticalement dans la bande basse. Paysage : marge gauche
// occupée par le menu, icône non dessinée.
void drawWifi() {
  if (!portrait) return;
  const int y0 = lcdOffY + ANIM_H * lcdScale;
  const uint8_t icon = wifiIcon();
  // Efface la plus large des deux zones (ancienne / nouvelle) : pas de reste du texte « AP ».
  M5.Display.fillRect(0, y0, max(wifiZoneW(icon), wifiZoneW(wifiShown)), scrH - y0, colBg);
  if (icon == 0) return;
  const int x = WIFI_ICON_X, yt = y0 + (scrH - y0) / 2 - WIFI_ICON / 2;
  // « ((•)) » : point central et deux arcs de chaque côté (±45°), rayons proportionnels à la
  // demi-taille de l'icône (coordonnées doublées depuis le centre, comparées en 16e de R).
  for (int j = 0; j < WIFI_ICON; ++j)
    for (int i = 0; i < WIFI_ICON; ++i) {
      const int X = 2 * i + 1 - WIFI_ICON, Y = 2 * j + 1 - WIFI_ICON;
      const int32_t r2 = 256 * (X * X + Y * Y), N = WIFI_ICON;
      const bool side = abs(Y) <= abs(X);
      const bool on = r2 <= (4 * N) * (4 * N) ||
                      (side && r2 >= (8 * N) * (8 * N) && r2 <= (11 * N) * (11 * N)) ||
                      (side && r2 >= (13 * N) * (13 * N) && r2 <= (16 * N) * (16 * N));
      if (on) M5.Display.drawPixel(x + i, yt + j, colOn);
    }
  if (icon != 2) return;
  M5.Display.setTextFont(1);
  M5.Display.setTextSize(WIFI_AP_TEXT_SIZE);
  M5.Display.setTextDatum(top_left);
  M5.Display.setTextColor(colOn, colBg);
  M5.Display.drawString("AP", x + WIFI_ICON + WIFI_AP_TEXT_DX, yt + (WIFI_ICON - 7 * WIFI_AP_TEXT_SIZE) / 2);
}

// Même marge que le compteur de pas, dans la zone BATT_ZONE à son extrémité
// (portrait : à droite du nombre de pas ; paysage : en dessous, texte tourné de 90°)
void drawBattery() {
  bool show = batt >= 0;
  battCanvas.fillSprite(colBg);
  if (show) {
    battCanvas.setTextColor(colOn, colBg);
    battCanvas.setTextDatum(middle_center);
    battCanvas.drawString(String(batt) + "%", battCanvas.width() / 2, battCanvas.height() / 2 + STRIP_TEXT_DY);
  }
  if (portrait) {
    int y0 = lcdOffY + ANIM_H * lcdScale;
    battCanvas.pushRotateZoom(&M5.Display, scrW - BATT_ZONE / 2 - STRIP_TEXT_INSET + BATT_X_SHIFT, y0 + (scrH - y0) / 2 + BATT_Y_SHIFT, 0.0f, 1.0f, 1.0f);
  } else {
    int x0 = lcdOffX + ANIM_W * lcdScale;
    battCanvas.pushRotateZoom(&M5.Display, x0 + (scrW - x0) / 2, scrH - BATT_ZONE / 2, 90.0f, 1.0f, 1.0f);
  }
}

// Zone de la date = DATE_ROWS premières lignes de la grille (libres sur l'écran horloge).
// Même rendu que les chiffres de l'heure : glyphes 4 x 5 lus dans les images d'origine des
// minutes (A_CLOCK_MINUTESUNIT, colonnes 17-20, lignes 5-9), « / » de 2 x 5 dans le même
// style. « jj/mm/aa » = 6 x 4 + 2 x 2 + 7 écarts = 35 colonnes <= 36 : la date est posée
// directement sur la grille, cellules de même taille et même position que celles de l'heure
// (lcdScale : 6 px sur l'écran 240 x 320 du Core2), allumées en colOn, éteintes en colOff.
// Si le texte ne tenait pas (format plus long), taille de pixel réduite et centrée.
static constexpr int DIGIT_X0 = 17, DIGIT_Y0 = 5, DIGIT_W = 4, DIGIT_H = 5;
static constexpr int SLASH_W = 2;
static constexpr uint8_t SLASH[DIGIT_H] = {1, 1, 3, 2, 2};   // .# .# ## #. #.
int dateCharW(char c) { return c == '/' ? SLASH_W : DIGIT_W; }
bool dateCharPix(char c, int x, int y) {
  if (c == '/') return SLASH[y] & (1 << (SLASH_W - 1 - x));
  if (c < '0' || c > '9') return false;
  const uint8_t* f = animFrame(animFrameIdOf(A_CLOCK_MINUTESUNIT, c - '0'));
  return f && pixOn(f, (DIGIT_Y0 + y) * ANIM_W + DIGIT_X0 + x);
}
// Pixel (col, row) du texte de la date : false hors texte (écarts et marges).
bool datePix(int col, int row) {
  for (const char* p = date; *p; ++p) {
    const int cw = dateCharW(*p);
    if (col < cw) return dateCharPix(*p, col, row);
    col -= cw;
    if (col == 0) return false;   // colonne d'écart
    --col;
  }
  return false;
}
void drawDate() {
  const int x = lcdOffX, y = lcdOffY, w = ANIM_W * lcdScale, h = DATE_ROWS * lcdScale;
  M5.Display.fillRect(x, y, w, h, colBg);   // efface toute la zone (pas de résidu)
  const int n = strlen(date);
  int cols = n > 0 ? n - 1 : 0;              // une colonne vide entre deux caractères
  for (int k = 0; k < n; ++k) cols += dateCharW(date[k]);
  if (cols == 0) return;
  if (cols <= ANIM_W) {
    // Taille de l'heure : toute la bande redessinée cellule par cellule, alignée sur la grille.
    const int col0 = (ANIM_W - cols) / 2;
    for (int r = 0; r < DATE_ROWS; ++r)
      for (int c = 0; c < ANIM_W; ++c) {
        const bool on = r < DIGIT_H && c >= col0 && datePix(c - col0, r);
        M5.Display.fillRect(x + c * lcdScale, y + r * lcdScale, lcdScale - 1, lcdScale - 1, on ? colOn : colOff);
      }
    return;
  }
  int ps = min(w / cols, h / DIGIT_H);   // repli : pixels plus petits, centrés
  if (ps < 2) ps = 2;
  const int ox = x + (w - cols * ps) / 2, oy = y + (h - DIGIT_H * ps) / 2;
  for (int c = 0; c < cols; ++c)
    for (int r = 0; r < DIGIT_H; ++r)
      M5.Display.fillRect(ox + c * ps, oy + r * ps, ps - 1, ps - 1, datePix(c, r) ? colOn : colOff);
}

void pollBattery() {
  uint32_t now = millis();
  if (battRead && now - battReadAt < BATT_PERIOD_MS) return;
  battRead = true;
  battReadAt = now;
  int32_t v = M5.Power.getBatteryLevel();   // 0..100, < 0 si indisponible
  batt = (v >= 0 && v <= 100) ? v : -1;
}
}  // namespace

void begin() {
  M5.Display.setBrightness(BRIGHT_ON);
  M5.Display.setRotation(LCD_ROTATION);
  computeLayout();
  M5.Display.fillScreen(colBg);
  stepCanvas.setColorDepth(16);
  stepCanvas.createSprite(100, STRIP_TEXT_H);   // 7 chiffres max en taille 2,25 (94,5 px)
  stepCanvas.setTextSize(STRIP_TEXT_SIZE);
  battCanvas.setColorDepth(16);
  battCanvas.createSprite(BATT_ZONE - 4, STRIP_TEXT_H);   // "100%" = 54 px en taille 2,25
  battCanvas.setTextSize(STRIP_TEXT_SIZE);
  memset(fb, 0, sizeof(fb));
  fullRedraw = true;
}

void clear() { memset(fb, 0, sizeof(fb)); }
void fillAll() {
  memset(fb, 0xFF, sizeof(fb));
  fb[ANIM_FRAME_BYTES - 1] &= 0xFF << ((ANIM_FRAME_BYTES * 8) - ANIM_W * ANIM_H);
}
void orFrame(uint16_t id) {
  const uint8_t* f = animFrame(id);
  if (!f) return;
  for (int i = 0; i < ANIM_FRAME_BYTES; ++i) fb[i] |= f[i];
}
void showFrame(uint16_t id) { clear(); orFrame(id); }
void setPixel(int x, int y, bool on) {
  if (x < 0 || x >= ANIM_W || y < 0 || y >= ANIM_H) return;
  const int i = y * ANIM_W + x;
  if (on) fb[i >> 3] |= (0x80 >> (i & 7));
  else    fb[i >> 3] &= ~(0x80 >> (i & 7));
}

void present() {
  if (asleep) return;   // rien à dessiner écran éteint ; tout est redessiné au réveil
  M5.Display.startWrite();
  // Changement de thème : fond entier repeint (interstices entre les cellules compris). Au
  // simple réveil, la GRAM du LCD contient déjà le bon fond : pas de fillScreen.
  if (bgDirty) { M5.Display.fillScreen(colBg); bgDirty = false; fullRedraw = true; }
  const bool dateOn = date[0] != 0;
  const bool dateDirty = fullRedraw || strcmp(date, dateShown) != 0;
  for (int b = 0; b < ANIM_FRAME_BYTES; ++b) {
    if (!fullRedraw && fb[b] == shown[b]) continue;
    for (int k = 0; k < 8; ++k) {
      int i = b * 8 + k;
      if (i >= ANIM_W * ANIM_H) break;
      bool now = pixOn(fb, i);
      if (dateOn && i < DATE_ROWS * ANIM_W) continue;   // zone occupée par la date
      if (fullRedraw || now != pixOn(shown, i)) drawPixel(i, now);
    }
    shown[b] = fb[b];
  }
  if (dateDirty) {
    if (dateOn) drawDate();
    else for (int i = 0; i < DATE_ROWS * ANIM_W; ++i) drawPixel(i, pixOn(fb, i));   // date retirée
    strcpy(dateShown, date);
  }
  if (fullRedraw || menuSel != menuShown || menuAll != menuAllShown) {
    drawMenu();
    menuShown = menuSel;
    menuAllShown = menuAll;
  }
  if (fullRedraw || steps != stepsShown) {
    drawSteps();
    stepsShown = steps;
  }
  if (fullRedraw || wifiIcon() != wifiShown) {
    drawWifi();
    wifiShown = wifiIcon();
  }
  pollBattery();
  if (fullRedraw || batt != battShown) {
    drawBattery();
    battShown = batt;
  }
  fullRedraw = false;
  M5.Display.endWrite();

  if (wantSleep) {
    M5.Display.sleep();   // M5GFX : setBrightness(0) du panneau (coupe DC3/BLDO1) + SLPIN
    asleep = true;
    sleptAt = millis();
  }
}

void setBacklight(bool on) {
  if (!on) { wantSleep = true; return; }   // extinction effective au prochain present()
  wantSleep = false;
  if (!asleep) return;
  // Processeur remis à CPU_MHZ_ACTIVE dès le réveil, avant le redessin complet et avant
  // un éventuel bip d'alarme joué dans le même tour de loop().
  power::setLowPower(false);
  // ILI9342 : 120 ms minimum entre SLPIN et SLPOUT (réveil juste après l'extinction)
  uint32_t dt = millis() - sleptAt;
  if (dt < 120) delay(120 - dt);
  M5.Display.wakeup();   // SLPOUT
  delay(5);              // 5 ms après SLPOUT avant toute autre commande (datasheet)
  dimmed = false;        // réveil en pleine luminosité choisie
  M5.Display.setBrightness(savedBright);   // niveau choisi dans les réglages (setBrightness)
  asleep = false;
  fullRedraw = true;     // la mémoire du LCD n'a pas été mise à jour pendant la veille
}
bool isAsleep() { return asleep; }
void setMenu(int8_t sel, bool allOn) { menuSel = sel; menuAll = allOn; }
void setSteps(int32_t s) { steps = s; }
void setWifi(bool connected) { wifi = connected; }
void setWifiAp(bool active) { wifiAp = active; }
void setBrightness(uint8_t v) {
  savedBright = v;                              // restauré par setBacklight(true) au réveil
  if (!asleep) M5.Display.setBrightness(effectiveBright());   // écran en veille : appliqué au réveil
}
void setDimmed(bool dim) {
  if (dim == dimmed) return;
  dimmed = dim;
  if (!asleep) M5.Display.setBrightness(effectiveBright());   // écran éteint : rien à envoyer
}
bool isDimmed() { return dimmed; }
void setDarkTheme(bool d) {
  if (d == dark) return;
  dark = d;
  colBg  = d ? DARK_BG : COL_BG;
  colOn  = d ? DARK_PIX_ON : COL_PIX_ON;
  colOff = d ? DARK_PIX_OFF : COL_PIX_OFF;
  bgDirty = true;
  fullRedraw = true;   // tout l'écran repeint au prochain present() (au réveil si éteint)
}
void setDate(const char* text) {
  if (!text) text = "";
  strncpy(date, text, sizeof(date) - 1);
  date[sizeof(date) - 1] = 0;
}
}  // namespace lcd
