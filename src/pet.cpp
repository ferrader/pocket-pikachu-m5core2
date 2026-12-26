// Portage de la logique de Pocket Pikachu (script.js) sous forme de machine à états.
//
// Principe : l'original enchaîne setInterval/setTimeout. Ici :
//  - un "Player" joue une suite (image, durée) en boucle ou non, puis appelle une
//    fonction de fin (équivalent de clearInterval + appel suivant) ;
//  - 4 minuteurs logiciels (équivalents de actionTimeOut / auxiliarTimeout*) ;
//  - tout est piloté par millis() depuis pet::loop(), sans delay().
#include "pet.h"
#include <Arduino.h>
#include <time.h>
#include <M5Unified.h>
#include "anims.h"
#include "config.h"
#include "display.h"
#include "power.h"
#include "rtc_clock.h"
#include "storage.h"
#include "wifi_config.h"   // timezoneChanged() (page TIMEZONE) ; apActive(), staIp(), staSsid() (page WIFI)
#include "alarm_sound.h"   // sonnerie de l'alarme (PCM généré par tools/gen_alarm_sound.py)

namespace pet {
namespace {
using Fn = void (*)();
constexpr uint16_t BLANK = lcd::NONE;
PetData& D = storage::d;

// ------------------------------------------------------------------ état global
enum class Mode : uint8_t { OFF, RESTART, POKEBALL, PET, CLOCK, CLOCK_SET, STATE, GIFT,
                            SETTINGS, SETTINGS_REL, SETTINGS_DIFF, END, GAME,
                            ALARM, ALARM_SET,     // page ALARM du menu horloge + son réglage
                            TIMER, TIMER_SET,     // page TIMER (minuteur, après ALARM) + son réglage
                            TZONE, TZONE_SET };   // page TIMEZONE (après TIMER) + son sous-menu
enum class St : uint8_t {   // animStatus de l'original quand Mode == PET
  None, Stand, StandMad, StandLike, StandLove, Left, BackFromLeft, Sleeping, Eating, BrushTeeth,
  BathTime, Licking, Sandcastle, Reading, WatchTV, Computer, BuildingBlocks, Studying,
  SleepStudying, FlyKite, FlyKiteFast, PlayingRC, PlayingYoyo, Walking, YawnHappy, Tongue,
  HappySteps, HeartSmiles, WriteLetter, BackFlip, Piano, Flying, Diving, RollingBall, Horn, Busy
};
const char* const ST_NAMES[] = {
  "none", "stand", "standMad", "standLike", "standLove", "left", "backFromLeft", "sleeping",
  "eating", "brushTeeth", "bathTime", "licking", "sandcastle", "reading", "watchTV", "computer",
  "buildingBlocks", "studying", "sleepStudying", "flyKite", "flyKiteFast", "playingRC",
  "playingYoyo", "walking", "yawnHappy", "tongueAnim", "happySteps", "heartSmiles",
  "writeLetter", "backFlip", "piano", "flying", "diving", "rollingBall", "playingHorn", "busy"};

Mode mode = Mode::OFF;
St st = St::None;
int8_t menuSel = 0;            // 0 horloge, 1 cadeau, 2 jeu, 3 réglages
constexpr int8_t MENU_LAST = 3; // index de la dernière icône du menu
uint32_t offAt = 0;            // extinction programmée (0 = désactivée)

// Variables de l'original
int randomAnim = 1, randomActivity = 1, randomAnimEat = 1;
bool isLateAwake = false, isWalking = false, avoidEatAfterWalk = false, justRestarted = false;
bool stopPlaying = false, isStudySleeping = false, throwTableOk = false;
int consecutiveSteps = 0;
uint32_t lastStepMs = 0;
int sleepWakeBase = 0;         // pas au moment du réveil (sleeping)
bool bathLookIsShower = true;

// Cadeau
int8_t gCent = 0, gDec = 0, gUnit = 0;
uint8_t gSel = 0;              // 0 cent, 1 dec, 2 unit, 3 give
bool gBlink = false;
uint32_t gNotEnoughAt = 0;

// Machine à sous : pas comptés depuis le démarrage (roulete.hackSteps, non persisté)
uint32_t hackSteps = 0;

// Réglages
constexpr uint8_t SET_DIFF = 0;        // niveau de difficulté (page d'ouverture des réglages)
constexpr uint8_t SET_REL = 1;         // relDrop
constexpr uint8_t SET_SOUND = 2;
constexpr uint8_t SET_ALARM_VOL = 3;   // volume de la sonnerie de l'alarme (D.alarmVol)
constexpr uint8_t SET_BRIGHT = 4;
constexpr uint8_t SET_LIMIT = 5;
constexpr uint8_t SET_ECO = 6;         // économie d'énergie ON / OFF
constexpr uint8_t SET_THEME = 7;       // thème de couleurs Color / Dark
constexpr uint8_t SET_WIFI_FORCE = 8;  // mode Wi-Fi AUTO / OFF / ON (D.wifiMode), juste avant WIFI
constexpr uint8_t SET_WIFI = 9;        // informations Wi-Fi (lecture seule), juste avant RESET
constexpr uint8_t SET_RESET = 10;      // RESET : STEP (compteur de pas) ou ALL (partie), dernière page
constexpr uint8_t SET_LAST = SET_RESET;
uint8_t setSel = SET_DIFF;             // page courante des réglages (SET_*)
// Ordre des pages (A précédente, C suivante, sans boucle) : DIFF LEVEL, REL DROP, SOUND,
// ALARM VOL, BRIGHT, LIMITLESS, ECO, THEME, WIFI MODE, WIFI, RESET.
static_assert(SET_THEME + 1 == SET_WIFI_FORCE && SET_WIFI_FORCE + 1 == SET_WIFI &&
              SET_WIFI + 1 == SET_RESET && SET_LAST == SET_RESET, "ordre des pages des réglages");
// Page WIFI : état affiché (mode + adresse IP), pour ne la redessiner que s'il change.
uint64_t wifiShownSig = 0;
// Page RESET : deux choix, curseur « > » devant le choix sélectionné (resetSel).
//   STEP : remise à zéro du compteur de pas (D.steps = 0, sauvegarde, 1 seul B, comme l'ancienne
//          1re page RESET supprimée) ;
//   ALL  : même remise à zéro que l'écran de fin de partie (restartTamagotchi()).
// Pour ALL, RESET_ALL_CONFIRM = true : un 1er B affiche « SURE? », un 2e B confirme (A / C annule) ;
// false : 1 seul B.
constexpr uint8_t RESET_SEL_STEP = 0, RESET_SEL_ALL = 1;
uint8_t resetSel = RESET_SEL_STEP;
constexpr bool RESET_ALL_CONFIRM = true;
bool resetAllPending = false;          // « SURE? » affiché, en attente du 2e B
// Luminosité : niveaux D.bright 0..3 = 25 / 50 / 75 / 100 % -> lcd::setBrightness() (rétroéclairage du Core2, AXP192)
// (pas de 0 % : l'écran reste toujours visible)
constexpr uint8_t BRIGHT_LEVELS[4] = {64, 128, 191, 255};
constexpr uint8_t BRIGHT_PCT[4] = {25, 50, 75, 100};
// Volume des bips : niveaux D.vol 0..4 = 0 / 25 / 50 / 75 / 100 % -> M5.Speaker.setVolume()
constexpr uint8_t VOL_LEVELS[5] = {0, 64, 128, 191, 255};
constexpr uint8_t VOL_PCT[5] = {0, 25, 50, 75, 100};
void applyVolume() { M5.Speaker.setVolume(VOL_LEVELS[D.vol]); }
// Volume de l'alarme (D.alarmVol, mêmes niveaux) : appliqué au lancement de l'extrait sonore
// de la sonnerie (il multiplie l'amplitude des échantillons) ; le volume général est restauré
// par stopRinging() et avant chaque bip de bouton (beep()).
void applyAlarmVolume() { M5.Speaker.setVolume(VOL_LEVELS[D.alarmVol]); }
uint8_t diffSel = 1;

// Réglage de l'heure
// Champs : 0 heures, 1 minutes, 2 jour, 3 mois, 4 année (2 chiffres, 24..99 = 2024..2099,
// plage acceptée par rtc::readRtc()). B passe au champ suivant, le dernier valide le tout.
uint8_t csField = 0, csH = 12, csM = 0;
uint8_t csD = 1, csMo = 1, csY = 26;
constexpr uint8_t CS_LAST = 4;
constexpr uint8_t CS_YEAR_MIN = 24, CS_YEAR_MAX = 99;
uint8_t csDim() { return rtc::daysInMonth(2000 + csY, csMo); }
void csClampDay() { if (csD > csDim()) csD = csDim(); }   // ex. 31/03 -> février : 28 ou 29
// A (dir = -1) / C (dir = +1) sur le champ sélectionné, avec bouclage comme l'heure.
void csAdjust(int dir) {
  switch (csField) {
    case 0: csH = (csH + (dir > 0 ? 1 : 23)) % 24; break;
    case 1: csM = (csM + (dir > 0 ? 1 : 59)) % 60; break;
    case 2: csD = dir > 0 ? (csD >= csDim() ? 1 : csD + 1) : (csD <= 1 ? csDim() : csD - 1); break;
    case 3: csMo = dir > 0 ? (csMo >= 12 ? 1 : csMo + 1) : (csMo <= 1 ? 12 : csMo - 1); csClampDay(); break;
    default:
      csY = dir > 0 ? (csY >= CS_YEAR_MAX ? CS_YEAR_MIN : csY + 1)
                    : (csY <= CS_YEAR_MIN ? CS_YEAR_MAX : csY - 1);
      csClampDay();   // 29/02 d'une année bissextile -> 28/02
      break;
  }
}
// Réglage de l'alarme (valeurs provisoires, enregistrées dans D.alarmH/M à la validation)
uint8_t asField = 0, asH = 7, asM = 0;

int rnd(int lo, int hi) { return lo + (int)(esp_random() % (uint32_t)(hi - lo + 1)); }
uint32_t nowS() { return rtc::epoch(); }
bool cookie(uint32_t until) { return until > nowS(); }
void setCookie(uint32_t& until, uint32_t dur) { until = nowS() + dur; storage::markDirty(); }

// Seuils selon la difficulté (settings.dificultyLevels[..].unlockAnims)
const int32_t UNLOCK[3][4] = {{1500, 3000, 4500, 10000},
                              {15000, 30000, 45000, 100000},
                              {150000, 300000, 450000, 1000000}};
// Fin de partie effective : jamais en mode limitless (un reachEnd déjà enregistré est ignoré).
bool endReached() { return D.reachEnd && !D.limitless; }

// Horaires (dépendent de hasReach300)
bool inList(int h, std::initializer_list<int> l) { for (int x : l) if (x == h) return true; return false; }
int sleepHour() { return D.reach300 ? 21 : 20; }
bool isEatHour(int h) { return D.reach300 ? inList(h, {12, 18}) : inList(h, {10, 12, 18}); }
bool isLickHour(int h) { return h == 15; }
bool isPlayHour(int h) { return inList(h, {9, 10, 11, 13, 14, 16, 17}); }
bool isYoyoKiteHour(int h) { return h == 16 || h == 17; }
bool isTvHour(int h) { return D.reach300 ? inList(h, {18, 19, 20}) : inList(h, {18, 19}); }
bool isGreetHour(int h) { return D.reach300 ? inList(h, {8, 12, 18, 19}) : inList(h, {8, 12, 18}); }
bool isBathHour(int h) { return h == (D.reach300 ? 20 : 19); }
bool isSleepTime(int h) { return (h >= sleepHour() && h <= 23) || h < 8; }

// ------------------------------------------------------------------ sortie
// Vibreur non bloquant : démarré uniquement sur front montant (moteur à l'arrêt),
// arrêté par vibLoop() quand millis() - vibStart >= vibDur (sûr au débordement de millis()).
constexpr uint32_t VIB_MAX_MS = 1000;   // borne de sécurité sur la durée
bool vibOn = false;
uint32_t vibStart = 0, vibDur = 0;
void vibrate(uint32_t ms) {
  if (vibOn) return;                    // déjà en cours : pas de relance tant que ça vibre
  vibStart = millis();
  vibDur = ms > VIB_MAX_MS ? VIB_MAX_MS : ms;
  vibOn = true;
  M5.Power.setVibration(160);   // moteur de vibration du Core2 (piloté par le PMIC via M5Unified)
}
// Bip court non bloquant : M5.Speaker.tone() rend la main immédiatement (lecture gérée
// par la tâche audio de M5Unified) ; un nouveau bip remplace le précédent.
// Passe par power::tone(), qui rallume l'ampli s'il a été coupé entre deux bips.
// Volume réglé par la page SOUND (D.vol, appliqué par applyVolume()) ; à 0 % aucun bip n'est
// joué (silence total). Le vibreur n'est pas concerné.
void beep(uint16_t freq = BEEP_FREQ_HZ) {
  if (D.vol == 0) return;
  applyVolume();   // au cas où la sonnerie de l'alarme aurait laissé son propre volume
  power::tone(freq, BEEP_MS);
}
void vibLoop() {
  if (vibOn && millis() - vibStart >= vibDur) {
    bool ok = M5.Power.setVibration(0);
    if (ok) vibOn = false;
    else { vibStart = millis(); vibDur = 50; }      // échec I2C : nouvel essai dans 50 ms
  }
}

// ------------------------------------------------------------------ Player
struct Step { uint16_t f; uint16_t ms; };
struct Player {
  Step buf[64];
  uint8_t n = 0, i = 0;
  bool loop = false, active = false;
  uint32_t t0 = 0, limitAt = 0;
  Fn then = nullptr;
} P;

void showF(uint16_t f) { if (f == BLANK) lcd::clear(); else lcd::showFrame(f); }
void stopPlayer() { P.active = false; P.then = nullptr; P.limitAt = 0; }
void seqClear() { stopPlayer(); P.n = 0; }
void seqAdd(uint16_t f, uint16_t ms) { if (P.n < 64) P.buf[P.n++] = {f, ms}; }
void seqAddRange(uint16_t first, uint8_t count, uint16_t ms) { for (uint8_t k = 0; k < count; ++k) seqAdd(first + k, ms); }
void seqStart(bool loop, Fn then = nullptr, uint32_t limitMs = 0) {
  if (P.n == 0) return;
  P.loop = loop; P.then = then; P.i = 0; P.active = true; P.t0 = millis();
  P.limitAt = limitMs ? millis() + limitMs : 0;
  showF(P.buf[0].f);
}
void play(std::initializer_list<Step> s, bool loop, Fn then = nullptr, uint32_t limitMs = 0) {
  seqClear();
  for (const Step& x : s) seqAdd(x.f, x.ms);
  seqStart(loop, then, limitMs);
}
void still(uint16_t f) { stopPlayer(); showF(f); }

void playerLoop() {
  if (!P.active) return;
  uint32_t now = millis();
  if (P.limitAt && (int32_t)(now - P.limitAt) >= 0) {
    Fn t = P.then; stopPlayer(); if (t) t(); return;
  }
  if (now - P.t0 < P.buf[P.i].ms) return;
  P.t0 = now;
  if (++P.i >= P.n) {
    if (P.loop) P.i = 0;
    else { Fn t = P.then; stopPlayer(); if (t) t(); return; }
  }
  uint16_t f = P.buf[P.i].f;
  showF(f);
  // Marche : un bip court au moment où une image de pas (walking1/walking2) apparaît.
  // Exécuté uniquement au changement d'image -> un seul bip par pas, non bloquant.
  if (st == St::Walking && (f == F_WALK_WALKING1 || f == F_WALK_WALKING2)) beep(WALK_BEEP_HZ);
}

// ------------------------------------------------------------------ minuteurs
enum { T_ACTION, T_AUX1, T_AUX2, T_AUX3, T_COUNT };
struct Timer { uint32_t at; Fn fn; bool on; } T[T_COUNT];
void setTimer(int k, uint32_t ms, Fn fn) { T[k] = {millis() + ms, fn, true}; }
void clearTimer(int k) { T[k].on = false; }
void clearAllTimers() { for (auto& t : T) t.on = false; }
void timersLoop() {
  uint32_t now = millis();
  for (auto& t : T)
    if (t.on && (int32_t)(now - t.at) >= 0) { t.on = false; if (t.fn) t.fn(); }
}
void clearAll() { stopPlayer(); clearAllTimers(); }

// ------------------------------------------------------------------ affichages composés
void orDigit(uint16_t animId, int digit) { lcd::orFrame(animFrameIdOf(animId, digit)); }
void blitRect(uint16_t src, int sx, int sy, int w, int h, int dx, int dy);
void drawText(const char* t, int x, int y);

// Cloche + état de l'alarme sous l'heure : image d'origine « OFF », ou la même cloche
// suivie de « ON » (même police que le OFF d'origine).
void drawAlarmIcon(bool on) {
  if (!on) { lcd::orFrame(F_CLOCK_ALARMOFF); return; }
  blitRect(F_CLOCK_ALARMOFF, 9, 14, 7, 7, 9, 14);   // cloche seule
  drawText("ON", 18, 15);
}

// Écran horloge : heure (chiffres, deux-points, AM/PM) descendue de CLOCK_TIME_DY pixels de
// la grille (lignes 5-9 -> 7-11) pour la séparer de la date (lignes 0-4). Cloche inchangée.
constexpr int CLOCK_TIME_DY = 2;
// Superpose une image décalée de dy lignes de la grille (pixels hors grille ignorés).
void orFrameShifted(uint16_t id, int dy) {
  if (dy == 0) { lcd::orFrame(id); return; }
  const uint8_t* f = animFrame(id);
  if (!f) return;
  for (int i = 0; i < ANIM_W * ANIM_H; ++i)
    if (f[i >> 3] & (0x80 >> (i & 7))) lcd::setPixel(i % ANIM_W, i / ANIM_W + dy, true);
}

void drawClock(uint8_t h24, uint8_t m, bool dots, int blankField = -1, int dy = 0) {
  // Original : hours = h % 12, pm = h > 12 (bug à midi corrigé : pm = h >= 12)
  lcd::clear();
  if (dots) orFrameShifted(F_CLOCK_DOTS, dy);
  if (blankField != 0) {
    orFrameShifted(animFrameIdOf(A_CLOCK_HOURS, h24 % 12), dy);
    orFrameShifted(animFrameIdOf(A_CLOCK_AMPM, h24 >= 12 ? 1 : 0), dy);
  }
  if (blankField != 1) {
    orFrameShifted(animFrameIdOf(A_CLOCK_MINUTESDECEN, m / 10), dy);
    orFrameShifted(animFrameIdOf(A_CLOCK_MINUTESUNIT, m % 10), dy);
  }
  drawAlarmIcon(D.alarmOn);
}

int friendState() {   // 0 left, 1 mad, 2 ok, 3 likes, 4 loves
  int f = D.friendship;
  if (f <= -1500) return 0;
  if (f <= -500) return 1;
  if (f <= 1500) return 2;
  if (f <= 3000) return 3;
  return 4;
}

void displayState() {
  static const uint16_t S[] = {F_STATUS_LEFT, F_STATUS_MAD, F_STATUS_OK, F_STATUS_LIKES, F_STATUS_LOVES};
  lcd::showFrame(S[friendState()]);
  static const uint16_t POS[] = {A_TOTALSTEPS_UNIT, A_TOTALSTEPS_DEC, A_TOTALSTEPS_CENT,
                                 A_TOTALSTEPS_MIL, A_TOTALSTEPS_MILDEC, A_TOTALSTEPS_MILCENT};
  int32_t v = D.totalSteps;
  for (int k = 0; k < 6; ++k) {
    orDigit(POS[k], v % 10);
    v /= 10;
    if (v == 0) break;
  }
}

void displayWatts() {
  static const uint16_t POS[] = {A_WATTS_UNIT, A_WATTS_DEC, A_WATTS_CENT, A_WATTS_MIL};
  int32_t v = D.watts < 0 ? 0 : (D.watts > 9999 ? 9999 : D.watts);
  for (int k = 0; k < 4; ++k) {
    orDigit(POS[k], v % 10);
    v /= 10;
    if (v == 0) break;
  }
}

int givenAmount() { return gCent * 100 + gDec * 10 + gUnit; }
void resetGiven() { gCent = gDec = gUnit = 0; gSel = 0; }

void drawGift() {
  lcd::clear();
  displayWatts();
  lcd::orFrame(F_GIFT_BASE);
  if (gBlink || gSel != 2) orDigit(A_GIVENWATTS_UNIT, gUnit);
  if (gBlink || gSel != 1) orDigit(A_GIVENWATTS_DEC, gDec);
  if (gBlink || gSel != 0) orDigit(A_GIVENWATTS_CENT, gCent);
  if (gBlink && gSel == 3) {
    if (givenAmount() <= D.watts) lcd::orFrame(F_GIFT_GIVE);
    else { lcd::orFrame(F_GIFT_NOTENOUFF); if (!gNotEnoughAt) gNotEnoughAt = millis() + 500; }
  }
}

void showStepsCounter() { lcd::setSteps(D.steps); }
// Délai propre au mode ÉCO (ECO_SCREEN_OFF_MS), SCREEN_OFF_MS sinon.
void armScreenOff() { offAt = millis() + (D.eco ? ECO_SCREEN_OFF_MS : SCREEN_OFF_MS); }

// ------------------------------------------------------------------ déclarations
void basicAnim(bool avoidActivity = false, bool avoidSleep = false, bool avoidGreeting = false,
               bool avoidEat = false, bool justRestart = false);
void afterGreeting() { basicAnim(true, false, true, true); }
void afterGreetingDelayed1() { setTimer(T_AUX2, 1000, afterGreeting); }
void afterGreetingDelayed15() { setTimer(T_AUX1, 1500, afterGreeting); }
void afterGreetingDelayed2() { setTimer(T_AUX2, 2000, afterGreeting); }

void addFriendship(int amount) {
  D.friendship += amount;
  storage::markDirty();
}

// ------------------------------------------------------------------ animations de base
void standBasic() {
  st = St::Stand;
  play({{F_STANDBASIC_STAND, 3000}, {F_STANDBASIC_EXTEND, 1000}}, true);
}
void standMad() {
  st = St::StandMad;
  play({{F_STANDMAD_STAND, 3000}, {F_STANDMAD_EXTEND, 1000}}, true);
}
void standLike() {
  st = St::StandLike;
  seqClear();
  for (int k = 0; k < 6; ++k) seqAdd(F_STANDLIKE_LEFT, 500);
  seqAdd(F_STANDLIKE_BACKRIGHT, 500);
  seqAdd(F_STANDLIKE_BACKLEFT, 500);
  for (int k = 0; k < 7; ++k) seqAdd(F_STANDLIKE_RIGHT, 500);
  seqAdd(F_STANDLIKE_BACKLEFT, 500);
  seqAdd(F_STANDLIKE_BACKRIGHT, 500);
  seqStart(true);
}
void standLikeLook() {
  st = St::StandLike;
  seqClear();
  seqAdd(F_STANDLIKE_LOOKLEFT, 600);
  seqAdd(F_STANDLIKE_LOOKRIGHT, 600);
  seqAdd(F_STANDLIKE_HAPPYSTAND1, 2000);
  seqAdd(F_STANDLIKE_HAPPYSTAND2, 2000);
  seqStart(false, [] {  // puis boucle happyStand1/2 toutes les 2 s
    play({{F_STANDLIKE_HAPPYSTAND1, 2000}, {F_STANDLIKE_HAPPYSTAND2, 2000}}, true);
  });
}
void standLove() {
  st = St::StandLove;
  seqClear();
  for (int k = 0; k < 7; ++k) seqAdd(F_STANDLOVE_TAILRIGHTUP, 333);
  seqAdd(F_STANDLOVE_TAILRIGHTDOWN, 333);
  seqAdd(F_STANDLOVE_TAILLEFTDOWN, 333);
  for (int k = 0; k < 9; ++k) seqAdd(F_STANDLOVE_TAILLEFTUP, 333);
  seqAdd(F_STANDLOVE_TAILLEFTDOWN, 333);
  seqAdd(F_STANDLOVE_TAILRIGHTDOWN, 333);
  seqStart(true);
}
void standLoveLook() {
  st = St::StandLove;
  play({{F_STANDLOVE_HELLOLEFT, 500}, {F_STANDLOVE_HELLORIGHT, 500},
        {F_STANDLOVE_HELLOLEFT, 500}, {F_STANDLOVE_HELLORIGHT, 500}}, false, standLove);
}
void leftAnim() {
  st = St::Left;
  play({{F_STANDLEFT, 500}, {BLANK, 500}}, true);
}
void backFromLeft() {
  st = St::BackFromLeft;
  play({{F_BACKFROMLEFT_FALL, 500}, {F_BACKFROMLEFT_HIT, 500}, {F_BACKFROMLEFT_FALL, 500},
        {F_BACKFROMLEFT_HIT, 500}, {F_BACKFROMLEFT_DIZZYRIGHT, 500}, {F_BACKFROMLEFT_DIZZYLEFT, 500},
        {F_BACKFROMLEFT_DIZZYRIGHT, 500}, {F_BACKFROMLEFT_DIZZYLEFT, 500}, {F_STANDMAD_STAND, 1000}},
       false, [] {
         D.friendship = -1400;
         storage::markDirty();
         basicAnim(true, true, true, true);
       });
}

// ------------------------------------------------------------------ sommeil
uint16_t slp1 = F_SLEEP_FRONTSLEEP, slp2 = F_SLEEP_FRONTSLEEP2;
void sleepLoop() { play({{slp1, 1200}, {slp2, 1200}}, true); }
void sleeping() {
  st = St::Sleeping;
  int h = rtc::hour();
  bool goneSleep = cookie(D.sleepUntil);
  if ((!goneSleep && h == sleepHour()) || randomAnim <= 3) { slp1 = F_SLEEP_FRONTSLEEP; slp2 = F_SLEEP_FRONTSLEEP2; }
  else if (randomAnim <= 6) { slp1 = F_SLEEP_SIDESLEEP; slp2 = F_SLEEP_SIDESLEEP2; }
  else { slp1 = F_SLEEP_BACKSLEEP; slp2 = F_SLEEP_BACKSLEEP2; }
  if (h == sleepHour() && !goneSleep) {
    play({{F_SLEEP_GOINGTOSLEEP, 2000}, {F_SLEEP_ENTERINGBED, 1000}}, false, [] {
      setCookie(D.sleepUntil, COOKIE_1H);
      sleepLoop();
    });
  } else {
    sleepLoop();
  }
}

// ------------------------------------------------------------------ repas / hygiène
uint16_t eatStart, eatNom, eatNom2, eatAngry;
void eating() {
  st = St::Eating;
  int limit = D.reach300 ? 5 : 7;
  bool today300 = cookie(D.today300Until);
  if (randomAnimEat <= limit && !today300) {
    eatStart = F_EATING_EATINGTOAST; eatNom = F_EATING_NOMNOMTOAST; eatNom2 = F_EATING_NOMNOMTOAST2;
    eatAngry = F_EATING_ANGRYTOAST; throwTableOk = true;
  } else if (randomAnimEat >= limit + 1 && (!D.reach300 || randomAnimEat <= 10) && !today300) {
    eatStart = F_EATING_EATINGONIGIRI; eatNom = F_EATING_NONOMONIGIRI; eatNom2 = F_EATING_NONOMONIGIRI2;
    eatAngry = F_EATING_ANGRYONIGIRI; throwTableOk = true;
  } else {
    eatStart = F_EATING_EATINGCHOPSTICKS; eatNom = F_EATING_NOMNOMCHOPSTICKS;
    eatNom2 = F_EATING_NOMNOMCHOPSTICKS2; throwTableOk = false;
  }
  setCookie(D.eatUntil, COOKIE_1H);
  // L'original affiche la 1re image au 1er tick (écran vide 500 ms avant)
  play({{BLANK, 500}, {eatStart, 500}, {eatNom, 500}, {eatNom2, 500}, {eatNom, 500}}, false, [] {
    play({{eatStart, 500}, {eatNom, 500}, {eatNom2, 500}, {eatNom, 500}}, true);
  });
}
void eatingThrowTable() {
  st = St::Busy;
  play({{eatAngry, 2000}, {F_EATING_ANGRY2, 750}, {F_EATING_ANGRY3, 2500}}, false, [] {
    setCookie(D.throwUntil, COOKIE_1H);
    addFriendship(-200);
    basicAnim(true, true, true, true);
  });
}
void brushTeeth(bool fast = false) {
  st = St::BrushTeeth;
  uint16_t ms = fast ? 500 : 1500;
  setCookie(D.brushUntil, COOKIE_1H);
  play({{F_BRUSHTEETH_BRUSH1, ms}, {F_BRUSHTEETH_BRUSH2, ms}}, true);
}
void bathTime() {
  st = St::BathTime;
  bool shower = !D.reach300 || (randomAnim <= 5 && !cookie(D.today300Until));
  bathLookIsShower = shower;
  if (shower) play({{F_BATH_SHOWER1, 700}, {F_BATH_SHOWER2, 700}}, true);
  else play({{F_BATH_BATH1, 700}, {F_BATH_BATH2, 700}}, true);
  setCookie(D.bathUntil, COOKIE_1H);
}

// ------------------------------------------------------------------ activités
bool lickIsLolly = true;
void licking() {
  st = St::Licking;
  lickIsLolly = !D.reach300 || (randomAnim <= 5 && !cookie(D.today300Until));
  if (lickIsLolly) play({{F_LICKING_LOLLYPOP1, 1000}, {F_LICKING_LOLLYPOP2, 1000}}, true);
  else play({{F_LICKING_ICECREAM1, 1000}, {F_LICKING_ICECREAM2, 1000}}, true);
}
void lickingThrow() {
  st = St::Busy;
  play({{(uint16_t)(lickIsLolly ? F_LICKING_LOLLYPOPFALL : F_LICKING_ICECREAMFALL), 3000}}, false, [] {
    addFriendship(-30);
    randomAnim = rnd(1, 10);
    basicAnim(true, false, true, true);
  });
}
void sandcastle(bool fast = false) {
  st = St::Sandcastle;
  uint16_t ms = fast ? 500 : 2000;
  play({{F_SANDCASTLE_SAND1, ms}, {F_SANDCASTLE_SAND2, ms}}, true);
}
void reading() {
  st = St::Reading;
  play({{F_READING_SAND1, 800}, {F_READING_SAND2, 800}}, true);
}
void watchTV(bool shake = false) {
  st = St::WatchTV;
  if (shake) play({{F_WATCHTV_STAND1, 800}, {F_WATCHTV_JUMP, 800}}, true);
  else play({{F_WATCHTV_STAND1, 1000}, {F_WATCHTV_STAND2, 1000}}, true);
}
void computer(bool shake = false) {
  st = St::Computer;
  if (shake) play({{F_COMPUTER_STAND, 500}, {F_COMPUTER_TABTAB, 500}}, true);
  else play({{F_COMPUTER_STAND, 1000}, {F_COMPUTER_LOOKUP, 1000}}, true);
}
void buildingBlocks() {
  st = St::BuildingBlocks;
  seqClear();
  seqAdd(F_BUILDINGBLOCKS_HOLD, 1200);
  seqAdd(F_BUILDINGBLOCKS_TRY, 1200);
  for (int k = 1; k < 9; ++k) seqAdd(k % 2 == 0 ? F_BUILDINGBLOCKS_SHAKE : F_BUILDINGBLOCKS_HOLDTRY, 125);
  seqAdd(F_BUILDINGBLOCKS_HOLDTRY, 1200);
  seqStart(true);
}
void buildingBlocksThrow() {
  st = St::Busy;
  seqClear();
  for (int k = 1; k < 18; ++k) seqAdd(k % 2 == 0 ? F_BUILDINGBLOCKS_SHAKE : F_BUILDINGBLOCKS_HOLDTRY, 125);
  seqAdd(F_BUILDINGBLOCKS_HOLDTRY, 1000);
  seqAdd(F_BUILDINGBLOCKS_FALL, 3000);
  seqStart(false, [] {
    addFriendship(-30);
    randomAnim = rnd(1, 10);
    basicAnim(true, false, true, true);
  });
}
uint8_t studySubject = 0;  // 0 history, 1 maths, 2 english
void study(uint8_t subject) {
  studySubject = subject;
  if (isStudySleeping) {
    st = St::SleepStudying;
    play({{F_STUDY_STUDYSLEEP1, 2000}, {F_STUDY_STUDYSLEEP2, 2000}}, true);
    return;
  }
  st = St::Studying;
  still(F_STUDY_STUDYSTAND);
}
void studyAsk() {
  static const uint16_t ASK[] = {F_STUDY_STUDYASKHISTORY, F_STUDY_STUDYASKMATHS, F_STUDY_STUDYASKENGLISH};
  static const uint16_t ANS[] = {F_STUDY_STUDYANSWERHISTORY, F_STUDY_STUDYANSWERMATHS, F_STUDY_STUDYANSWERENGLISH};
  static const uint16_t DUR[] = {2000, 3500, 2500};
  seqClear();
  seqAdd(F_STUDY_STUDYSTAND, 1000);  // tick de l'intervalle d'origine
  seqAdd(ASK[studySubject], 2500);
  seqAdd(F_STUDY_STUDYSTAND, 1500);
  seqAdd(ANS[studySubject], DUR[studySubject]);
  seqStart(false, [] { study(studySubject); });
}
void flyKite(bool fast = false) {
  st = fast ? St::FlyKiteFast : St::FlyKite;
  seqClear();
  if (!fast) {
    seqAddRange(F_FLYINGKITE_KITELEFT1, 23, 600);
    seqAdd(BLANK, 8000);
    seqAddRange(F_FLYINGKITE_KITERIGHT1, 23, 600);
    seqAdd(BLANK, 8000);
  } else {
    seqAddRange(F_FLYINGKITE_KITELEFTFAST1, 8, 600);
    seqAdd(BLANK, 3000);
    seqAddRange(F_FLYINGKITE_KITERIGHTFAST1, 9, 600);
    seqAdd(BLANK, 3000);
  }
  seqStart(true);
}
void playingRC(bool fast = false) {
  st = St::PlayingRC;
  uint16_t sp = fast ? 400 : 800, back = fast ? 1200 : 2400;
  seqClear();
  for (int k = 0; k < 10; ++k) seqAdd(F_RADIOCONTROL_RADIO1 + k, (k == 4 || k == 9) ? back + sp : sp);
  seqStart(true);
}
void playingYoyo(bool dog = false) {
  st = St::PlayingYoyo;
  seqClear();
  if (dog) {   // tour "promener le chien" une fois, puis retour au yoyo normal
    seqAdd(F_YOYO_YOYODOG1, 400); seqAdd(F_YOYO_YOYODOG2, 400); seqAdd(F_YOYO_YOYODOG3, 400);
    seqAdd(F_YOYO_YOYO2, 400); seqAdd(F_YOYO_YOYO1, 1400);
    seqStart(false, [] { playingYoyo(false); });
    return;
  }
  seqAdd(F_YOYO_YOYO1, 400); seqAdd(F_YOYO_YOYO2, 400); seqAdd(F_YOYO_YOYO3, 400);
  seqAdd(F_YOYO_YOYO2, 400); seqAdd(F_YOYO_YOYO1, 1400);
  seqStart(true);
}

// ------------------------------------------------------------------ salutations / récompenses
void yawnAnim() {
  st = St::YawnHappy;
  play({{F_HAPPY1_HAPPYSTAND, 1500}, {F_HAPPY1_HAPPYSTARTSCREAM, 500}, {F_HAPPY1_SCREAM1, 1000},
        {F_HAPPY1_SCREAM2, 1500}, {F_HAPPY1_SCREAM1, 1000}, {F_HAPPY1_SCREAM2, 1500},
        {F_HAPPY1_SCREAM1, 1000}, {F_HAPPY1_HAPPYSTARTSCREAM, 500}, {F_HAPPY1_HAPPYSTAND, 500}},
       false, afterGreetingDelayed15);
}
void tongueAnim() {
  st = St::Tongue;
  play({{F_TONGUEMAD_START, 2000}, {F_TONGUEMAD_TONGUE1, 500}, {F_TONGUEMAD_TONGUE2, 500},
        {F_TONGUEMAD_TONGUE3, 1000}, {F_TONGUEMAD_TONGUE2, 500}, {F_TONGUEMAD_TONGUE3, 1000},
        {F_TONGUEMAD_TONGUE2, 500}, {F_TONGUEMAD_TONGUE3, 1000}, {F_TONGUEMAD_TONGUE2, 500},
        {F_TONGUEMAD_START, 2000}}, false, afterGreeting);
}
void happySteps() {
  st = St::HappySteps;
  play({{BLANK, 1000}, {F_HAPPY2_START, 1000}, {F_HAPPY2_RIGHTSTEP, 1000}, {F_HAPPY2_START, 1000},
        {F_HAPPY2_LEFTSTEP, 1000}, {F_HAPPY2_START, 1000}, {F_HAPPY2_RIGHTSTEP, 1000},
        {F_HAPPY2_START, 1000}, {F_HAPPY2_LEFTSTEP, 1000}, {F_HAPPY2_START, 1}}, false, afterGreetingDelayed2);
}
void heartSmiles() {
  st = St::HeartSmiles;
  play({{F_HEARTSMILES_STAND, 1000}, {F_HEARTSMILES_LOVERIGHT, 1000}, {F_HEARTSMILES_STAND, 1000},
        {F_HEARTSMILES_LOVELEFT, 1000}, {F_HEARTSMILES_STAND, 1000}, {F_HEARTSMILES_LOVERIGHT, 1000},
        {F_HEARTSMILES_STAND, 1000}}, false, afterGreetingDelayed1);
}
void writingLetter() {
  st = St::WriteLetter;
  play({{F_LETTER_WRITE1, 600}, {F_LETTER_WRITE2, 600}}, true, [] {
    play({{F_LETTER_LETTER, 4000}}, false, afterGreeting);
  }, 16000);
}
void backFlip() {
  st = St::BackFlip;
  play({{BLANK, 500}, {F_BACKFLIP_STAND, 1500}, {F_BACKFLIP_CHARGE, 500}, {F_BACKFLIP_JUMP1, 500},
        {F_BACKFLIP_JUMP2, 500}, {F_BACKFLIP_JUMP3, 500}, {F_BACKFLIP_CHARGE, 500},
        {F_BACKFLIP_STAND, 2000}}, false, afterGreeting);
}
void playPiano() {
  st = St::Piano;
  play({{BLANK, 600}, {F_PIANO_RIGHT, 600}, {F_PIANO_LEFT, 600}}, false, [] {
    play({{F_PIANO_RIGHT, 600}, {F_PIANO_LEFT, 600}}, true, afterGreeting, 18000 - 1800);
  });
}
void flying() {
  st = St::Flying;
  seqClear();
  seqAddRange(F_FLYING_ENTER1, 9, 500);
  seqAdd(BLANK, 9000);
  seqAddRange(F_FLYING_FLYAWAY1, 18, 500);
  seqAdd(BLANK, 1000);
  seqStart(false, afterGreeting);
}
void diving() {   // approximation : l'original superpose des sous-images à 100/200 ms
  st = St::Diving;
  play({{F_DIVING_DIVING1, 1000}, {F_DIVING_DIVING2, 100}, {F_DIVING_DIVING3, 1000}}, true, [] {
    seqClear();
    seqAddRange(F_DIVING_DIVING1, 17, 550);
    seqAdd(BLANK, 500);
    seqStart(false, afterGreeting);
  }, 35000);
}
void rollingBall() {
  st = St::RollingBall;
  seqClear();
  seqAddRange(F_ROLLINGBALL_ROLLINGLEFT1, 18, 500);
  seqAdd(BLANK, 10000);
  seqAddRange(F_ROLLINGBALL_ROLLINGRIGHT1, 18, 500);
  seqAdd(BLANK, 6000);
  seqStart(false, afterGreeting);
}
void playingHorn() {
  st = St::Horn;
  seqClear();
  seqAddRange(F_HORN_HORNLEFT1, 23, 600);
  seqAdd(BLANK, 8000);
  seqAddRange(F_HORN_HORNRIGHT1, 23, 600);
  seqAdd(BLANK, 6000);
  seqStart(false, afterGreeting);
}

void randomGreeting() {
  int r = rnd(1, 10);
  if (!D.reach300) { if (r <= 8) yawnAnim(); else heartSmiles(); }
  else if (!D.reach450) {
    if (r <= 3) heartSmiles(); else if (r <= 6) happySteps(); else if (r <= 8) writingLetter(); else backFlip();
  } else {
    if (r <= 3) backFlip(); else if (r <= 6) playPiano(); else if (r <= 8) playingHorn(); else flying();
  }
}

// Réaction au cadeau (updateFriendshipLevel avec isAnim)
void giftReaction(int amount, int originalState) {
  int r = rnd(1, 10);
  if (amount == 0) tongueAnim();
  else if (amount < 100) yawnAnim();
  else if (amount < 300) happySteps();
  else if (amount < 400) { if (r >= 5) heartSmiles(); else backFlip(); }
  else if (amount < 500) { if (r <= 4 || originalState == 1) heartSmiles(); else if (r <= 8) backFlip(); else writingLetter(); }
  else if (amount < 700) { if (r <= 3) heartSmiles(); else if (r <= 6) backFlip(); else writingLetter(); }
  else if (amount < 800) { if (r <= 4) rollingBall(); else if (r <= 8) diving(); else flying(); }
  else if (amount < 899) { if (r <= 3) playPiano(); else if (r <= 6) flying(); else if (r <= 8) diving(); else rollingBall(); }
  else { if (r <= 2) playPiano(); else if (r <= 4) flying(); else if (r <= 6) diving(); else if (r <= 8) rollingBall(); else playingHorn(); }
}

// ------------------------------------------------------------------ basicAnim (cœur)
void basicAnim(bool avoidActivity, bool avoidSleep, bool avoidGreeting, bool avoidEat, bool justRestart) {
  clearAll();
  mode = Mode::PET;
  justRestarted = justRestarted || justRestart;
  avoidActivity = avoidActivity || stopPlaying;
  st = St::Stand;
  int h = rtc::hour(), m = rtc::minute();

  if (D.friendship <= -1500) { leftAnim(); return; }

  if (!avoidSleep && !justRestarted && !isLateAwake && isSleepTime(h)) { sleeping(); return; }

  bool hadEat = cookie(D.eatUntil), brushed = cookie(D.brushUntil), bathed = cookie(D.bathUntil);
  if (!cookie(D.throwUntil) && !justRestarted && !avoidEat && isEatHour(h) && !brushed && m <= 30) {
    if (!hadEat) eating(); else brushTeeth();
    return;
  }
  if (!avoidActivity && !justRestarted && isLickHour(h)) { licking(); return; }
  if (D.friendship <= -500) { standMad(); return; }

  bool t150 = cookie(D.today150Until), t300 = cookie(D.today300Until), t450 = cookie(D.today450Until);
  if (!justRestarted && isBathHour(h) && (!bathed || !brushed)) {
    if (!bathed) bathTime(); else brushTeeth();
    return;
  }
  if (!avoidActivity && isYoyoKiteHour(h) && randomAnim >= 4 &&
      ((D.reach150 && randomAnim > 5) || D.reach300 || t150)) {
    if (randomActivity <= 10 || !D.reach300) flyKite(); else playingYoyo();
    return;
  }
  if (!avoidActivity && isPlayHour(h) && randomAnim >= 4) {
    if (randomActivity <= 7) { if (!D.reach300) sandcastle(); else study(1); }
    else if (randomActivity <= 14) { if (!D.reach300) buildingBlocks(); else study(0); }
    else { if (!D.reach300) reading(); else if (!D.reach450) sandcastle(); else study(2); }
    return;
  }
  if (!avoidActivity && isTvHour(h) && randomAnim <= 4) {
    if (!D.reach300) watchTV();
    else if (!D.reach450) { if (randomActivity <= 10 || t300) playingRC(); else watchTV(); }
    else { if (randomActivity <= 2 || t450) computer(); else if (randomActivity <= 10) watchTV(); else playingRC(); }
    return;
  }
  if (!avoidGreeting && isGreetHour(h)) { randomGreeting(); return; }
  int fs = friendState();
  if (fs == 2) standBasic();
  else if (fs == 3) standLike();
  else standLove();
}

// ------------------------------------------------------------------ marche / pas
void walkingStart() {
  st = St::Walking;
  randomAnim = 3;   // pour éviter de jouer après la marche
  play({{F_WALK_STAND, 750}, {F_WALK_WALKING1, 750}, {F_WALK_STAND, 750}, {F_WALK_WALKING2, 750}}, true);
}
void walkingStop() {
  st = St::Walking;
  still(F_WALK_STAND);
  setTimer(T_AUX1, 2000, [] { basicAnim(true, false, true, true); });
}

// walk() de l'original : compteurs, watts, paliers
void countStep() {
  uint8_t df = D.difficulty;
  int32_t limitMil = UNLOCK[df][3];
  if (!D.limitless && D.totalSteps >= limitMil) { D.reachEnd = true; return; }
  D.steps = D.steps < 99999 ? D.steps + 1 : 99999;
  D.totalSteps++;
  hackSteps++;
  if (++D.stepsToConvert >= 20) { D.stepsToConvert = 0; D.watts++; }
  if (D.totalSteps > UNLOCK[df][0] && !D.reach150) { D.reach150 = true; D.today150Until = nowS() + COOKIE_1D; }
  if (D.totalSteps > UNLOCK[df][1] && !D.reach300) { D.reach300 = true; D.today300Until = nowS() + COOKIE_1D; }
  if (D.totalSteps > UNLOCK[df][2] && !D.reach450) { D.reach450 = true; D.today450Until = nowS() + COOKIE_1D; }
  if (!D.limitless && D.totalSteps == limitMil) { D.reachEnd = true; storage::saveNow(); }
  storage::markDirty();
}

void showEnd() {
  mode = Mode::END;
  clearAll();
  static const uint16_t E[] = {F_FINALSCREEN_TENKSTEPS, F_FINALSCREEN_HUNDREDKSTEPS, F_FINALSCREEN_MILLIOMSTEPS};
  still(E[D.difficulty]);
  lcd::setMenu(-1);
  showStepsCounter();
  armScreenOff();   // l'écran de fin s'éteint comme les autres (sinon allumé indéfiniment)
}

// Action différée après une série de pas (ShakingSteps : actionTimeOut)
void stepReaction() {
  switch (st) {
    case St::Left:
      if (consecutiveSteps >= 20) backFromLeft();
      break;
    case St::Stand:
      clearAll();
      setTimer(T_AUX1, 500, [] { still(F_STANDBASIC_LOOK); });
      setTimer(T_AUX2, 3000, [] { basicAnim(true, false, true); });
      break;
    case St::StandMad:
      clearAll();
      setTimer(T_AUX1, 1000, [] { still(F_STANDMAD_LOOK); });
      setTimer(T_AUX2, 4000, [] { basicAnim(); });
      break;
    case St::Sandcastle:
      sandcastle(true);
      setTimer(T_AUX1, 6000, [] { sandcastle(false); });
      break;
    case St::Reading:
      still(F_READING_NEXTPAGE);
      setTimer(T_AUX1, 1100, [] { reading(); });
      break;
    case St::WatchTV:
      watchTV(true);
      setTimer(T_AUX1, 3000, [] { watchTV(false); });
      break;
    case St::Computer:
      computer(true);
      setTimer(T_AUX1, 3000, [] { computer(false); });
      break;
    case St::BrushTeeth:
      brushTeeth(true);
      setTimer(T_AUX1, 4000, [] { brushTeeth(false); });
      break;
    case St::BuildingBlocks: stopPlaying = true; buildingBlocksThrow(); break;
    case St::Licking: stopPlaying = true; lickingThrow(); break;
    case St::StandLike: standLikeLook(); break;
    case St::StandLove: standLoveLook(); break;
    case St::Studying: studyAsk(); break;
    case St::SleepStudying:
      still(F_STUDY_STUDYAWAKE);
      setTimer(T_AUX1, 500, [] { isStudySleeping = false; study(rnd(0, 2)); });
      break;
    case St::PlayingYoyo: playingYoyo(true); break;
    case St::PlayingRC: playingRC(true); break;
    case St::FlyKite:
      clearAll();
      lcd::clear();
      setTimer(T_AUX1, 500, [] { flyKite(true); });
      break;
    case St::BathTime:
      clearAll();
      still(bathLookIsShower ? F_BATH_SHOWERLOOK : F_BATH_BATHLOOK);
      setTimer(T_AUX2, 2000, [] { bathTime(); });
      break;
    case St::Eating:
      if (consecutiveSteps >= 15 && throwTableOk) { clearAll(); eatingThrowTable(); }
      break;
    case St::Sleeping:
      if (consecutiveSteps >= 15) {
        sleepWakeBase = consecutiveSteps;
        clearAll();
        still(F_SLEEP_ENTERINGBED);
        setTimer(T_AUX1, 4000, [] {
          if (consecutiveSteps - sleepWakeBase < 10) {
            randomAnim = rnd(1, 10);   // change la position de sommeil
            basicAnim(true);
          } else {
            isLateAwake = true;
            clearAll();
            still(F_SLEEP_GOINGTOSLEEP);
            setTimer(T_AUX2, 2000, [] {
              addFriendship(-200);   // réveiller Pikachu fait baisser l'amitié
              basicAnim(true, true, true, true);
            });
          }
          consecutiveSteps = 0;
        });
        return;   // ne pas remettre consecutiveSteps à 0 tout de suite
      }
      break;
    default: break;
  }
  consecutiveSteps = 0;
}

uint32_t actionDelayFor(St s) {
  switch (s) {
    case St::Studying: case St::SleepStudying: return 2000;
    case St::PlayingYoyo: case St::PlayingRC: return 500;
    case St::FlyKite: return 3000;
    case St::BathTime: return 2500;
    default: return 1000;
  }
}

// ------------------------------------------------------------------ menus
void goBackToPet() {
  setSel = SET_DIFF;
  clearAll();
  resetGiven();
  menuSel = 0;
  armScreenOff();
  basicAnim(false, false, true, avoidEatAfterWalk);
}

void openClock() { clearAll(); mode = Mode::CLOCK; }
void openGift() {
  clearAll();
  mode = Mode::GIFT;
  offAt = 0;   // pas d'extinction pendant le cadeau
  resetGiven();
  gNotEnoughAt = 0;
  if (D.friendship <= -1500) still(F_GIFT_WHEREISPIKACHU);
  else if (!isLateAwake && isSleepTime(rtc::hour())) still(F_GIFT_SLEEPING);
  else drawGift();
}
bool giftInteractive() { return D.friendship > -1500 && (isLateAwake || !isSleepTime(rtc::hour())); }

void giftGive() {
  int amount = givenAmount();
  int orig = friendState();
  if (amount == 0) D.friendship -= 100; else D.friendship += amount;
  D.watts -= amount;
  storage::saveNow();
  clearAll();
  resetGiven();
  mode = Mode::PET;
  menuSel = 0;
  armScreenOff();
  giftReaction(amount, orig);
}

// Copie un rectangle d'une image source vers la grille (pixels allumés seulement).
void blitRect(uint16_t src, int sx, int sy, int w, int h, int dx, int dy) {
  const uint8_t* f = animFrame(src);
  if (!f) return;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int i = (sy + y) * ANIM_W + (sx + x);
      if (f[i >> 3] & (0x80 >> (i & 7))) lcd::setPixel(dx + x, dy + y, true);
    }
}
// Petite police 3x5 (même style que les textes des images d'origine) pour les pages
// luminosité, son et alarme. Chaque ligne : w bits, bit (w-1) = colonne de gauche.
struct Glyph { char c; uint8_t w; uint8_t r[5]; };
const Glyph GLYPHS[] = {
  {'B', 3, {6, 5, 6, 5, 6}}, {'R', 3, {7, 5, 6, 5, 5}}, {'I', 1, {1, 1, 1, 1, 1}},
  {'G', 3, {7, 4, 5, 5, 7}}, {'H', 3, {5, 5, 7, 5, 5}}, {'T', 3, {7, 2, 2, 2, 2}},
  {'0', 3, {7, 5, 5, 5, 7}}, {'1', 3, {2, 6, 2, 2, 7}}, {'2', 3, {7, 1, 7, 4, 7}},
  {'5', 3, {7, 4, 7, 1, 7}}, {'7', 3, {7, 1, 1, 1, 1}}, {'%', 3, {5, 1, 2, 4, 5}},
  {'A', 3, {7, 5, 7, 5, 5}}, {'L', 3, {4, 4, 4, 4, 7}}, {'M', 5, {17, 27, 21, 17, 17}},
  {'O', 4, {6, 9, 9, 9, 6}}, {'N', 4, {9, 13, 11, 9, 9}},
  {'E', 3, {7, 4, 6, 4, 7}}, {'S', 3, {7, 4, 7, 1, 7}}, {'F', 3, {7, 4, 6, 4, 4}},
  {'U', 3, {5, 5, 5, 5, 7}}, {'?', 3, {7, 1, 2, 0, 2}}, {'C', 3, {7, 4, 4, 4, 7}},
  {'D', 3, {6, 5, 5, 5, 6}}, {'V', 3, {5, 5, 5, 5, 2}},
  // Minuscules (page THEME : « Color », « Dark ») : hauteur d'x sur les 3 lignes du bas
  {'o', 3, {0, 0, 7, 5, 7}}, {'l', 1, {1, 1, 1, 1, 1}}, {'r', 3, {0, 0, 7, 4, 4}},
  {'a', 3, {0, 0, 3, 5, 7}}, {'k', 3, {4, 4, 5, 6, 5}},
  // Page TIMER : chiffres manquants, deux-points, tiret (aucune durée) et P (PAUSE)
  {'3', 3, {7, 1, 7, 1, 7}}, {'4', 3, {5, 5, 7, 1, 1}}, {'6', 3, {7, 4, 7, 5, 7}},
  {'8', 3, {7, 5, 7, 5, 7}}, {'9', 3, {7, 5, 7, 1, 7}}, {':', 1, {0, 1, 0, 1, 0}},
  {'-', 3, {0, 0, 7, 0, 0}}, {'P', 3, {7, 5, 7, 4, 4}},
  // Page TIMEZONE : signe du décalage (« UTC+1 », « +1H ») et Z du titre
  {'+', 3, {0, 2, 7, 2, 0}}, {'Z', 3, {7, 1, 2, 4, 7}},
  // Page WIFI : W, point (adresse IP), espace, minuscules du SSID / mot de passe du point d'accès
  {'W', 5, {17, 17, 21, 21, 10}}, {'.', 1, {0, 0, 0, 0, 1}}, {' ', 1, {0, 0, 0, 0, 0}},
  {'p', 3, {0, 6, 5, 6, 4}}, {'c', 3, {0, 0, 3, 4, 3}}, {'e', 3, {0, 2, 5, 6, 3}},
  {'t', 3, {2, 7, 2, 2, 1}}, {'i', 1, {1, 0, 1, 1, 1}}, {'h', 3, {4, 4, 6, 5, 5}},
  {'u', 3, {0, 0, 5, 5, 7}},
  // Page WIFI (point d'accès) : barre oblique de l'étiquette « AP ID/PASS »
  {'/', 3, {1, 1, 2, 4, 4}},
  // Page WIFI (station) : SSID quelconque, reste de l'ASCII imprimable (0x20..0x7E). Minuscules
  // à jambage (g, j, q, y) sur les lignes 1-4 comme « p » ; autres minuscules comme « o ».
  {'J', 3, {1, 1, 1, 5, 7}}, {'K', 3, {5, 5, 6, 5, 5}}, {'Q', 4, {6, 9, 9, 10, 5}},
  {'X', 3, {5, 5, 2, 5, 5}}, {'Y', 3, {5, 5, 2, 2, 2}},
  {'b', 3, {4, 4, 6, 5, 6}}, {'d', 3, {1, 1, 3, 5, 3}}, {'f', 3, {3, 4, 6, 4, 4}},
  {'g', 3, {0, 3, 5, 3, 6}}, {'j', 2, {1, 0, 1, 1, 2}}, {'m', 5, {0, 0, 26, 21, 21}},
  {'n', 3, {0, 0, 6, 5, 5}}, {'q', 3, {0, 3, 5, 3, 1}}, {'s', 3, {0, 0, 3, 2, 6}},
  {'v', 3, {0, 0, 5, 5, 2}}, {'w', 5, {0, 0, 17, 21, 10}}, {'x', 3, {0, 0, 5, 2, 5}},
  {'y', 3, {0, 5, 5, 2, 4}}, {'z', 3, {0, 0, 7, 2, 7}},
  {'!', 1, {1, 1, 1, 0, 1}}, {'"', 3, {5, 5, 0, 0, 0}}, {'#', 5, {10, 31, 10, 31, 10}},
  {'$', 3, {3, 6, 2, 3, 6}}, {'&', 4, {4, 10, 4, 10, 5}}, {'\'', 1, {1, 1, 0, 0, 0}},
  {'(', 2, {1, 2, 2, 2, 1}}, {')', 2, {2, 1, 1, 1, 2}}, {'*', 3, {0, 5, 2, 5, 0}},
  {',', 2, {0, 0, 0, 1, 2}}, {';', 2, {0, 1, 0, 1, 2}}, {'<', 3, {1, 2, 4, 2, 1}},
  {'=', 3, {0, 7, 0, 7, 0}}, {'>', 3, {4, 2, 1, 2, 4}}, {'@', 4, {6, 9, 11, 8, 7}},
  {'[', 2, {3, 2, 2, 2, 3}}, {'\\', 3, {4, 4, 2, 1, 1}}, {']', 2, {3, 1, 1, 1, 3}},
  {'^', 3, {2, 5, 0, 0, 0}}, {'_', 3, {0, 0, 0, 0, 7}}, {'`', 2, {2, 1, 0, 0, 0}},
  {'{', 3, {3, 2, 4, 2, 3}}, {'|', 1, {1, 1, 1, 1, 1}}, {'}', 3, {6, 2, 1, 2, 6}},
  {'~', 4, {0, 5, 10, 0, 0}},
};
void drawText(const char* t, int x, int y) {
  for (; *t; ++t)
    for (const Glyph& g : GLYPHS) {
      if (g.c != *t) continue;
      for (int row = 0; row < 5; ++row)
        for (int col = 0; col < g.w; ++col)
          if (g.r[row] & (1 << (g.w - 1 - col))) lcd::setPixel(x + col, y + row, true);
      x += g.w + 1;
      break;
    }
}
// Largeur en pixels de la grille d'un texte en police 3x5 (pour le centrer).
int textWidth(const char* t) {
  int w = 0;
  for (; *t; ++t)
    for (const Glyph& g : GLYPHS)
      if (g.c == *t) { w += g.w + 1; break; }
  return w > 0 ? w - 1 : 0;
}
void drawTextCentered(const char* t, int y) { drawText(t, (ANIM_W - textWidth(t)) / 2, y); }
// Pointillée de l'en-tête OPTIONS (ligne 6) : les images d'origine ont les points x = 0..30 pairs
// puis 33 et 35 (décalés d'un pixel, 32 absent). On la redessine au pas régulier de 2 :
// x = 0, 2, ..., 34 allumés, impairs éteints (18 points, tous dans la grille 36 x 30).
void fixSettingsDots() {
  for (int x = 0; x < ANIM_W; ++x) lcd::setPixel(x, 6, (x % 2) == 0);
}
// Flèche des images d'origine des réglages (F_SETTINGS_*, F_SETTINGSREL_*, F_SETTINGSBACKUP_*) :
// trait coudé qui part de la 1re ligne de menu et monte vers le coin haut droit. Pixels
// (grille 36 x 30) : pointe et tige lignes 0-5 x = 31..35, raccord sur la pointillée ligne 6
// (x = 29 et x = 31 ; les points x = 0..30 pairs, 33 et 35 restent, comme sur F_SETTINGSDIFF_*),
// trait vertical x = 28 lignes 7-10 et trait horizontal ligne 10 x = 25..27.
// À appeler juste après l'image ou l'en-tête, AVANT les textes (LIMITLESS occupe x = 3..35 ligne 8-12).
void eraseSettingsArrow() {
  for (int y = 0; y <= 5; ++y)
    for (int x = 31; x < ANIM_W; ++x) lcd::setPixel(x, y, false);
  lcd::setPixel(29, 6, false);
  lcd::setPixel(31, 6, false);
  for (int y = 7; y <= 10; ++y) lcd::setPixel(28, y, false);
  for (int x = 25; x <= 27; ++x) lcd::setPixel(x, 10, false);
  fixSettingsDots();
}
// En-tête commun des pages de réglages (OPTIONS + pointillée, lignes 0-7), sans la flèche.
// Les images d'origine (F_SETTINGS_*, F_SETTINGSBACKUP_*, F_SETTINGSREL_*) ne tracent que
// « OPTION » en pixels (lignes 0-4 : O 1..3, P 5..7, T 9..11, I 13, O 15..17, N 19..21) ;
// le « S » final est ajouté ici avec la police 3 x 5 (x = 23..25, lignes 0-4), sans toucher
// aux images. Grille 36 x 30 : « OPTIONS » x = 1..25 ; x = 26..35 restent libres lignes 0-5
// (la flèche x = 31..35 est effacée avant), ligne 5 vide, pointillée ligne 6 inchangée.
constexpr int SET_HEADER_S_X = 23;
void drawSettingsHeader() {
  blitRect(F_SETTINGS_RELDROP, 0, 0, ANIM_W, 8, 0, 0);
  eraseSettingsArrow();
  drawText("S", SET_HEADER_S_X, 0);                         // OPTION -> OPTIONS
}
// Pages DIFF LEVEL et REL DROP : les images d'origine (F_SETTINGS_DIFFLEVEL / F_SETTINGS_RELDROP)
// sont une liste de 3 lignes « RESET » (8-12), « DIFF-LEVEL » (16-20), « REL-DROP » (24-28) avec
// le curseur sur la ligne choisie. La 1re ligne « RESET » (ancienne page de remise à zéro du compteur
// de pas) n'est plus affichée : même mise en page que les autres pages, en-tête OPTIONS puis
// « > DIFF-LEVEL » ou « > REL-DROP » ligne 8, texte copié de l'image d'origine.
// Grille 36 x 30 : « DIFF-LEVEL » x = 5..32, « REL-DROP » x = 5..33, lignes 8-12.
constexpr int SET_DIFF_TEXT_Y = 16, SET_REL_TEXT_Y = 24;   // lignes du texte dans les images d'origine
void drawSettingsTitle(uint16_t f, int srcY) {
  blitRect(f, 5, srcY, ANIM_W - 5, 5, 5, 8);
}
void showDiffLevelSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawSettingsTitle(F_SETTINGS_DIFFLEVEL, SET_DIFF_TEXT_Y);
}
void showRelDropSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawSettingsTitle(F_SETTINGS_RELDROP, SET_REL_TEXT_Y);
}
// Sous-page REL DROP (B sur REL DROP) : images F_SETTINGSREL_ON / OFF sans leur 1re ligne « RESET »
// ni leur ligne « REL-DROP » du bas : en-tête OPTIONS, titre « REL-DROP » ligne 8 (sans curseur),
// puis l'interrupteur ON / OFF d'origine avec son curseur « > », lignes 15-20 (x = 3..29), inchangé.
void showRelToggle() {
  const uint16_t f = D.relOn ? F_SETTINGSREL_ON : F_SETTINGSREL_OFF;
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  drawSettingsTitle(f, SET_REL_TEXT_Y);
  blitRect(f, 0, 13, ANIM_W, 9, 0, 13);                     // interrupteur + curseur, lignes 13-21
}
// Page luminosité (après ALARM VOL), même mise en page : en-tête OPTIONS, « > BRIGHT » puis le
// niveau en % en dessous. B fait défiler 25 -> 50 -> 75 -> 100 -> 25 %.
void showBrightSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > » de la ligne SOUND
  drawText("BRIGHT", 5, 8);
  char buf[5];
  snprintf(buf, sizeof(buf), "%u%%", (unsigned)BRIGHT_PCT[D.bright]);
  drawText(buf, 5, 16);
}
// Page SOUND : en-tête OPTIONS, ligne « > SOUND » (image d'origine du menu de sauvegarde) et,
// en dessous, le volume en %, comme la page BRIGHT. B : 0 -> 25 -> 50 -> 75 -> 100 -> 0 %.
void showSoundSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 16, 24, 5, 0, 8);      // > SOUND, 1re ligne
  char buf[5];
  snprintf(buf, sizeof(buf), "%u%%", (unsigned)VOL_PCT[D.vol]);
  drawText(buf, 5, 16);
}
// Page ALARM VOL (après SOUND), même mise en page : en-tête OPTIONS, « > ALARM » puis
// « VOL » et le volume de la sonnerie en % en dessous. B : 0 -> 25 -> 50 -> 75 -> 100 -> 0 %.
// Grille 36 x 30 : « VOL » x = 5..16, valeur à x = 19 (« 100% » : x = 19..33), lignes 16-20.
void showAlarmVolSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawText("ALARM", 5, 8);
  drawText("VOL", 5, 16);
  char buf[5];
  snprintf(buf, sizeof(buf), "%u%%", (unsigned)VOL_PCT[D.alarmVol]);
  drawText(buf, 19, 16);
}
// Page LIMITLESS (après BRIGHT), même mise en page : en-tête OPTIONS, « > LIMITLESS » puis
// ON / OFF en dessous. B active / désactive l'objectif de pas.
void showLimitSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawText("LIMITLESS", 3, 8);
  drawText(D.limitless ? "ON" : "OFF", 5, 16);
}
// Page ECO (après LIMITLESS), même mise en page : en-tête OPTIONS, « > ECO » puis ON / OFF
// en dessous. B active / désactive l'économie d'énergie (assombrissement, light sleep...).
void showEcoSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawText("ECO", 5, 8);
  drawText(D.eco ? "ON" : "OFF", 5, 16);
}
// Page THEME (après ECO), même mise en page : en-tête OPTIONS, « > THEME » puis « Color » ou
// « Dark » en dessous. B bascule entre les deux ; la palette change aussitôt.
void showThemeSetting() {
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawText("THEME", 5, 8);
  drawText(D.darkTheme ? "Dark" : "Color", 5, 16);
}
// Page WIFI MODE (après THEME, avant WIFI) : en-tête OPTIONS, « > WIFI » puis « MODE » et
// le libellé du mode en dessous (AUTO, FORCE OFF, FORCE ON). B fait défiler D.wifiMode
// AUTO -> OFF -> ON -> AUTO (voir wifi_config.h) :
//   AUTO : Wi-Fi sur USB seulement (défaut) ;
//   OFF  : Wi-Fi toujours coupé, même sur USB ;
//   ON   : Wi-Fi aussi sur batterie si > 20 % (coupé à 20 % ou moins, repart à 25 %).
// Pris en compte au tour suivant de wifi_config::loop() (OFF : radio coupée aussitôt).
// « WIFI MODE » sur une ligne ferait 34 px (x = 5..38) : déborde de la grille, d'où 2 lignes.
// Grille 36 x 30 (police 3 x 5, largeur variable : A, U, T, F, D, E 3 px, O, N 4 px, M 5 px,
// 1 px d'espace) :
//   lignes 0-7   en-tête OPTIONS + pointillée (ligne 6), curseur x = 0..2 lignes 9-11
//   lignes 8-12  « WIFI »  x = 5..17
//   lignes 16-20 « MODE »  x = 5..22 (M 5..9, O 11..14, D 16..18, E 20..22)
//   lignes 23-27 libellé du mode, pas de curseur sur cette ligne :
//     « AUTO »      16 px, x = 5..20 ;
//     « FORCE OFF » 35 px (F3 O4 R3 C3 E3 espace1 O4 F3 F3 + 8 px d'écart), x = 0..34
//                   (à x = 5 il irait jusqu'à 39 : hors grille) ;
//     « FORCE ON »  32 px (F3 O4 R3 C3 E3 espace1 O4 N4 + 7 px d'écart), x = 0..31
//                   (à x = 5 il irait jusqu'à 36 : hors grille) ;
//   lignes 28-29 libres
void showWifiForceSetting() {
  static const char* const LABEL[WIFI_SET_COUNT] = {"AUTO", "FORCE OFF", "FORCE ON"};   // index WIFI_SET_*
  static const int8_t LABEL_X[WIFI_SET_COUNT] = {5, 0, 0};   // FORCE OFF / ON trop larges à x = 5
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  drawText("WIFI", 5, 8);
  drawText("MODE", 5, 16);
  const uint8_t m = D.wifiMode < WIFI_SET_COUNT ? D.wifiMode : WIFI_SET_AUTO;
  drawText(LABEL[m], LABEL_X[m], 23);
}
// Page RESET (dernière page, après WIFI) : en-tête OPTIONS, titre « RESET » puis les deux choix
// « STEP » et « ALL » ; le curseur « > » est devant le choix sélectionné (pas devant le titre).
// Après un 1er B sur ALL, « SURE? » à la place de « ALL ».
// Grille 36 x 30 (police 3 x 5, 4 px par caractère) :
//   lignes 0-7   en-tête OPTIONS + pointillée (ligne 6)
//   lignes 8-12  « RESET » x = 5..23
//   lignes 16-20 « STEP »  x = 5..19, curseur x = 0..2 lignes 17-19 si sélectionné
//   lignes 23-27 « ALL »   x = 5..15 (« SURE? » x = 5..23), curseur x = 0..2 lignes 24-26
void showResetSetting() {
  static const int ITEM_Y[] = {16, 23};
  still(BLANK);
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  drawText("RESET", 5, 8);
  drawText("STEP", 5, ITEM_Y[RESET_SEL_STEP]);
  drawText(resetAllPending ? "SURE?" : "ALL", 5, ITEM_Y[RESET_SEL_ALL]);
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, ITEM_Y[resetSel] + 1);   // curseur « > »
}
// Page WIFI (après WIFI MODE, avant RESET), lecture seule (B sans effet) :
//   point d'accès (wifi_config::apActive()) : SSID et mot de passe ensemble, sans curseur,
//     en-tête complet comme les autres pages. Grille 36 x 30 :
//       lignes 0-7   en-tête OPTIONS + pointillée (ligne 6), sans la flèche (eraseSettingsArrow())
//       ligne 8      libre
//       lignes 9-13  « AP ID/PASS » (x = 0..34)
//       lignes 16-20 WIFI_AP_SSID  (« Pikachu »  : x = 5..29)
//       lignes 23-27 WIFI_AP_PASS  (« pikapika » : x = 5..31) ; lignes 28-29 libres.
//     Constantes de config.h passées à WiFi.softAP() par startAp() ; une valeur de plus de
//     31 px (x > 35) serait tronquée.
//   station connectée (wifi_config::staIp() et staSsid()) : en-tête complet, puis
//       lignes 8-12   curseur « > » (x = 0..2, lignes 9-11) + SSID (zone x = 5..35, 31 px) ;
//       lignes 13-15  libres
//       lignes 16-20  adresse IP complète (zone x = 5..35, 31 px) ; lignes 21-29 libres.
//     Texte plus large que sa zone : défilement vers la gauche (WifiMarquee, wifiMarqueeTick()),
//     chaque ligne indépendamment ; sinon texte fixe.
//   sinon (radio coupée, scan, connexion en cours) : « > WIFI » ligne 8, « OFFLINE » ligne 16.
// dynamicScreens() la redessine quand le mode Wi-Fi, l'adresse IP ou le SSID change (wifiInfoSig()).
uint64_t wifiInfoSig() {
  uint8_t ip[4];
  if (wifi_config::apActive()) return 2ULL << 32;
  if (wifi_config::staIp(ip)) {
    char ssid[33];
    uint32_t h = 0;                                          // empreinte du SSID (bits 34..63)
    if (wifi_config::staSsid(ssid, sizeof(ssid)))
      for (const char* p = ssid; *p; ++p) h = h * 31 + (uint8_t)*p;
    return ((uint64_t)(h & 0x3FFFFFFFu) << 34) | (1ULL << 32) |
           ((uint32_t)ip[0] << 24) | ((uint32_t)ip[1] << 16) | ((uint32_t)ip[2] << 8) | ip[3];
  }
  return 0;
}
// SSID prêt à afficher (police 3x5) : caractère sans glyphe (contrôle, ou caractère UTF-8
// multi-octets, compté une seule fois) remplacé par « ? ». Pas de troncature (défilement).
void sanitizeSsid(const char* src, char* out, size_t n) {
  size_t k = 0;
  for (const char* p = src; *p && k + 1 < n; ++p) {
    const uint8_t c = (uint8_t)*p;
    if (c >= 0x80 && c <= 0xBF) continue;                    // suite d'un caractère UTF-8
    out[k++] = (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
  }
  out[k] = 0;
}
// Page WIFI (station) : ligne de texte dans la zone x = WIFI_LINE_X..ANIM_W-1 (31 px), 5 lignes
// de haut. Plus large que la zone : défilement vers la gauche de 1 px toutes les
// WIFI_SCROLL_STEP_MS, arrêt WIFI_SCROLL_HOLD_START_MS au début, WIFI_SCROLL_HOLD_END_MS quand
// la fin du texte atteint le bord droit, puis retour au début. Pixels hors zone jamais allumés.
constexpr int WIFI_LINE_X = 5, WIFI_LINE_W = ANIM_W - WIFI_LINE_X;   // 31 px
constexpr uint32_t WIFI_SCROLL_STEP_MS = 200, WIFI_SCROLL_HOLD_START_MS = 1200,
                   WIFI_SCROLL_HOLD_END_MS = 800;
struct WifiMarquee {
  char text[33];
  int y;          // 1re ligne de la grille (8 : SSID, 16 : IP)
  int w;          // largeur du texte en px (textWidth())
  int off;        // décalage vers la gauche en px (0..w - WIFI_LINE_W)
  uint32_t at;    // millis() du dernier changement
};
WifiMarquee wifiLines[2];
bool wifiScrollOn = false;   // page WIFI en station connectée
// Texte décalé de off px vers la gauche, découpé à la zone [x0, ANIM_W - 1] ; zone effacée avant.
void drawWifiLine(const WifiMarquee& m) {
  for (int y = m.y; y < m.y + 5; ++y)
    for (int x = WIFI_LINE_X; x < ANIM_W; ++x) lcd::setPixel(x, y, false);
  int x = WIFI_LINE_X - m.off;
  for (const char* t = m.text; *t && x < ANIM_W; ++t)
    for (const Glyph& g : GLYPHS) {
      if (g.c != *t) continue;
      for (int row = 0; row < 5; ++row)
        for (int col = 0; col < g.w; ++col) {
          const int px = x + col;
          if (px >= WIFI_LINE_X && px < ANIM_W && (g.r[row] & (1 << (g.w - 1 - col))))
            lcd::setPixel(px, m.y + row, true);
        }
      x += g.w + 1;
      break;
    }
}
void wifiLineInit(WifiMarquee& m, const char* t, int y, uint32_t now) {
  snprintf(m.text, sizeof(m.text), "%s", t);
  m.y = y;
  m.w = textWidth(m.text);
  m.off = 0;
  m.at = now;
  drawWifiLine(m);
}
// Appelée par dynamicScreens() : avance chaque ligne trop large d'un pas si son délai est écoulé.
void wifiMarqueeTick(uint32_t now) {
  for (WifiMarquee& m : wifiLines) {
    const int maxOff = m.w - WIFI_LINE_W;
    if (maxOff <= 0) continue;                               // tient dans la zone : fixe
    const uint32_t wait = m.off == 0 ? WIFI_SCROLL_HOLD_START_MS
                        : m.off >= maxOff ? WIFI_SCROLL_HOLD_END_MS : WIFI_SCROLL_STEP_MS;
    if (now - m.at < wait) continue;
    m.at = now;
    m.off = m.off >= maxOff ? 0 : m.off + 1;
    drawWifiLine(m);
  }
}
void showWifiSetting() {
  still(BLANK);
  constexpr int X = 5;
  wifiShownSig = wifiInfoSig();
  wifiScrollOn = false;
  uint8_t ip[4];
  if (wifi_config::apActive()) {
    drawSettingsHeader();                                     // en-tête (avec pointillés, sans curseur ni flèche)
    drawText("AP ID/PASS", 0, 9);                             // sans curseur « > »
    drawText(WIFI_AP_SSID, X, 16);
    drawText(WIFI_AP_PASS, X, 23);
    return;
  }
  drawSettingsHeader();                                     // en-tête (sans curseur ni flèche)
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, 9);       // curseur « > »
  if (wifi_config::staIp(ip)) {
    char ssid[33], shown[33];
    if (!wifi_config::staSsid(ssid, sizeof(ssid))) ssid[0] = 0;
    sanitizeSsid(ssid, shown, sizeof(shown));
    char buf[16];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    const uint32_t now = millis();
    wifiLineInit(wifiLines[0], shown, 8, now);               // SSID, lignes 8-12
    wifiLineInit(wifiLines[1], buf, 16, now);                // adresse IP, lignes 16-20
    wifiScrollOn = true;
  } else {
    drawText("WIFI", X, 8);
    drawText("OFFLINE", X, 16);
  }
}
void showSettings() {
  resetAllPending = false;             // tout changement de page annule la confirmation
  resetSel = RESET_SEL_STEP;           // arrivée sur la page RESET : curseur sur STEP
  if (setSel == SET_RESET) showResetSetting();
  else if (setSel == SET_SOUND) showSoundSetting();
  else if (setSel == SET_ALARM_VOL) showAlarmVolSetting();
  else if (setSel == SET_BRIGHT) showBrightSetting();
  else if (setSel == SET_LIMIT) showLimitSetting();
  else if (setSel == SET_ECO) showEcoSetting();
  else if (setSel == SET_THEME) showThemeSetting();
  else if (setSel == SET_WIFI) showWifiSetting();
  else if (setSel == SET_WIFI_FORCE) showWifiForceSetting();
  else if (setSel == SET_REL) showRelDropSetting();
  else showDiffLevelSetting();                                 // SET_DIFF
}
// Ouverture des réglages (page DIFF LEVEL), commune à l'icône 3 + B et à C long.
void openSettings() {
  clearAll();
  mode = Mode::SETTINGS;
  setSel = SET_DIFF;
  showSettings();
}
void showDiff(bool selected) {
  static const uint16_t N[] = {F_SETTINGSDIFF_EASY, F_SETTINGSDIFF_MEDIUM, F_SETTINGSDIFF_HARD};
  static const uint16_t S[] = {F_SETTINGSDIFF_EASYSELECTED, F_SETTINGSDIFF_MEDIUMSELECTED, F_SETTINGSDIFF_HARDSELECTED};
  still(selected ? S[diffSel] : N[diffSel]);
  fixSettingsDots();                                       // pointillée au pas régulier
}

// ------------------------------------------------------------------ alarme
// Page ALARM (2e page du menu horloge, C depuis l'heure) : heure de l'alarme avec la même
// présentation que l'horloge, la cloche ON/OFF, et le texte ALARM en dessous.
void drawAlarmPage(uint8_t h24, uint8_t m, int blankField = -1) {
  drawClock(h24, m, true, blankField, CLOCK_TIME_DY);   // heure descendue comme sur l'écran horloge
  drawText("ALARM", 7, 23);
}
void openAlarmPage() { clearAll(); mode = Mode::ALARM; drawAlarmPage(D.alarmH, D.alarmM); }
void startAlarmSetting() {
  clearAll();
  mode = Mode::ALARM_SET;
  asField = 0;
  asH = D.alarmH;
  asM = D.alarmM;
  offAt = 0;   // pas d'extinction pendant le réglage (comme le réglage de l'heure)
}

// Sonnerie non bloquante, cadencée par millis() depuis alarmLoop().
bool ringing = false;
uint32_t ringStart = 0;
bool ringVibDone = false;         // vibration du motif courant déjà lancée
uint32_t ringPeriod = 0;          // index du motif courant
uint32_t lastAlarmMinute = 0;     // minute (epoch/60) du dernier déclenchement : 1 seul par minute

void stopRinging() {
  ringing = false;
  power::stopSound();   // sans relancer l'ampli s'il est déjà coupé
  applyVolume();        // fin de sonnerie : retour au volume général des bips
}
void wake();
void alarmLoop() {
  const uint32_t now = millis();
  // Déclenchement : alarme active et heure RTC == heure de l'alarme (une fois par minute).
  // Pas pendant le démarrage (RESTART / POKEBALL) ni pendant un réglage d'heure ou d'alarme.
  if (!ringing && D.alarmOn && mode != Mode::RESTART && mode != Mode::POKEBALL &&
      mode != Mode::CLOCK_SET && mode != Mode::ALARM_SET) {
    const uint32_t minuteNow = rtc::epoch() / 60;
    if (minuteNow != lastAlarmMinute && rtc::hour() == D.alarmH && rtc::minute() == D.alarmM) {
      lastAlarmMinute = minuteNow;
      if (mode == Mode::OFF) wake();   // écran en veille : on le rallume
      else if (offAt) armScreenOff();  // repousse l'extinction si elle est armée
      ringing = true;
      ringStart = now;
      ringVibDone = false;
      ringPeriod = 0;
    }
  }
  if (!ringing) return;
  const uint32_t el = now - ringStart;
  if (el >= ALARM_RING_MS || !D.alarmOn) { stopRinging(); return; }
  const uint32_t period = el / ALARM_PERIOD_MS;
  if (period != ringPeriod) { ringPeriod = period; ringVibDone = false; }
  if (!ringVibDone) { ringVibDone = true; vibrate(ALARM_VIB_MS); }   // début de chaque motif
  // Son : extrait ALARM_PCM lu en boucle par la tâche audio (non bloquant) jusqu'à stopRinging().
  // Volume dédié de la page ALARM VOL (D.alarmVol), rien à 0 % (la vibration reste).
  // Relancé si plus rien ne joue (1er passage, ou un bip a remplacé la lecture).
  // power::playPcm() rallume l'ampli (wake() a déjà remis le CPU à CPU_MHZ_ACTIVE).
  if (D.alarmVol > 0 && !power::soundPlaying()) {
    applyAlarmVolume();
    power::playPcm(ALARM_PCM, ALARM_PCM_LEN, ALARM_PCM_RATE, true);
  }
}

// ------------------------------------------------------------------ minuteur
// Page TIMER (3e page du menu horloge, C depuis ALARM). Décompte basé sur millis() (qui
// continue pendant le light sleep), vérifié à chaque tour de pet::loop() : il continue écran
// éteint et dans les autres menus. Durée réglable de 1 min à 99 h 59 min (D.timerMin, clé NVS
// "timerMin", 0 = jamais réglée -> démarrage impossible).
//   Arrêté : B démarre (sans durée : ouvre le réglage), B long règle la durée.
//   En cours : B met en pause ; en pause : B reprend. B long annule (retour à la durée réglée).
//   Réglage : A / C -/+ sur le champ qui clignote, B heures -> minutes -> validation, A long annule.
// À zéro : même sonnerie que l'alarme (ALARM_PCM, volume D.alarmVol, ALARM_RING_MS au plus),
// arrêtée par n'importe quel bouton.
enum class TSt : uint8_t { IDLE, RUN, PAUSE };
TSt tst = TSt::IDLE;
uint32_t tEndMs = 0;              // RUN : millis() de fin
uint32_t tLeftMs = 0;             // PAUSE : temps restant
uint8_t tsField = 0, tsH = 0, tsM = 0;   // réglage (provisoire, enregistré à la validation)

bool timerRinging = false;
uint32_t tRingStart = 0;
bool tRingVibDone = false;
uint32_t tRingPeriod = 0;

uint32_t timerRemainingMs() {
  if (tst == TSt::PAUSE) return tLeftMs;
  if (tst != TSt::RUN) return (uint32_t)D.timerMin * 60000UL;
  const int32_t left = (int32_t)(tEndMs - millis());
  return left > 0 ? (uint32_t)left : 0;
}
// Grille 36 x 30 : « TIMER » ligne 4, temps H:MM:SS centré ligne 12, état ligne 21.
void drawTimerPage() {
  lcd::clear();
  drawTextCentered("TIMER", 4);
  char buf[12];
  if (mode == Mode::TIMER_SET) {
    // Réglage : HH:MM, le champ sélectionné clignote (éteint 200 ms toutes les 600 ms)
    const bool blinkOff = (millis() % 600) < 200;
    char hh[4], mm[4];
    snprintf(hh, sizeof(hh), "%02u", (unsigned)tsH);
    snprintf(mm, sizeof(mm), "%02u", (unsigned)tsM);
    if (blinkOff && tsField == 0) hh[0] = 0;
    if (blinkOff && tsField == 1) mm[0] = 0;
    // Position fixe (largeur de « 00:00 ») pour que rien ne bouge pendant le clignotement
    const int x0 = (ANIM_W - textWidth("00:00")) / 2;
    drawText(hh, x0, 12);
    drawText(":", x0 + 8, 12);
    drawText(mm, x0 + 10, 12);
    drawTextCentered("SET", 21);
    return;
  }
  if (tst == TSt::IDLE && D.timerMin == 0) {
    drawTextCentered("-:--:--", 12);   // aucune durée réglée
  } else {
    const uint32_t s = (timerRemainingMs() + 999) / 1000;   // arrondi à la seconde supérieure
    snprintf(buf, sizeof(buf), "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
             (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    drawTextCentered(buf, 12);
  }
  if (tst == TSt::PAUSE && (millis() % 1000) < 500) drawTextCentered("PAUSE", 21);
}
void openTimerPage() { clearAll(); mode = Mode::TIMER; drawTimerPage(); }
void startTimerSetting() {
  clearAll();
  mode = Mode::TIMER_SET;
  tsField = 0;
  tsH = D.timerMin / 60;   // dernière durée réglée (00:00 au premier usage)
  tsM = D.timerMin % 60;
  offAt = 0;   // pas d'extinction pendant le réglage (comme l'alarme)
  drawTimerPage();
}
void timerStart() {
  if (D.timerMin == 0) return;   // jamais réglé : démarrage impossible
  tEndMs = millis() + (uint32_t)D.timerMin * 60000UL;
  tst = TSt::RUN;
}
void timerPause() { tLeftMs = timerRemainingMs(); tst = TSt::PAUSE; }
void timerResume() { tEndMs = millis() + tLeftMs; tst = TSt::RUN; }
void timerCancel() { tst = TSt::IDLE; }

void stopTimerRinging() {
  timerRinging = false;
  power::stopSound();
  applyVolume();        // retour au volume général des bips
}
void timerLoop() {
  const uint32_t now = millis();
  // Fin du décompte. Reportée (le décompte reste à 0) pendant le démarrage et les réglages
  // d'heure / d'alarme, comme le déclenchement de l'alarme.
  if (tst == TSt::RUN && (int32_t)(now - tEndMs) >= 0 && mode != Mode::RESTART &&
      mode != Mode::POKEBALL && mode != Mode::CLOCK_SET && mode != Mode::ALARM_SET) {
    tst = TSt::IDLE;                 // la durée réglée reste prête pour le prochain départ
    if (mode == Mode::OFF) wake();   // écran en veille : on le rallume
    else if (offAt) armScreenOff();  // repousse l'extinction si elle est armée
    timerRinging = true;
    tRingStart = now;
    tRingVibDone = false;
    tRingPeriod = 0;
  }
  if (!timerRinging) return;
  const uint32_t el = now - tRingStart;
  if (el >= ALARM_RING_MS) { stopTimerRinging(); return; }
  const uint32_t period = el / ALARM_PERIOD_MS;
  if (period != tRingPeriod) { tRingPeriod = period; tRingVibDone = false; }
  if (!tRingVibDone) { tRingVibDone = true; vibrate(ALARM_VIB_MS); }
  // Même extrait PCM et même volume que l'alarme, relancé si plus rien ne joue.
  if (D.alarmVol > 0 && !power::soundPlaying()) {
    applyAlarmVolume();
    power::playPcm(ALARM_PCM, ALARM_PCM_LEN, ALARM_PCM_RATE, true);
  }
}

// ------------------------------------------------------------------ fuseau horaire
// Page TIMEZONE (4e page du menu horloge, C depuis TIMER) : décalage UTC courant (D.tzOffset,
// clé NVS "tz", TZ_OFFSET_MIN_H..TZ_OFFSET_MAX_H, défaut UTC+1). B ouvre le sous-menu :
//   « -1H », « +1H », « RETOUR » ; A / C déplacent le curseur « > », B exécute le choix.
//   -1H / +1H : décalage modifié (bornes respectées), enregistré en NVS et affiché aussitôt ;
//   la synchronisation NTP l'utilise (wifi_config::timezoneChanged(), voir wifi_config.h).
//   RETOUR ou A long : retour à la page TIMEZONE.
// Pas de changement d'heure automatique : heure d'été de Paris = UTC+2 (+1H au printemps,
// -1H à l'automne).
uint8_t tzSel = 0;                        // 0 « -1H », 1 « +1H », 2 « RETOUR »
constexpr uint8_t TZ_SEL_LAST = 2;
void tzLabel(char* buf, size_t n) { snprintf(buf, n, "UTC%+d", (int)D.tzOffset); }   // UTC+1, UTC-5
// Grille 36 x 30 : « TIMEZONE » ligne 4, décalage centré ligne 12 (même mise en page que TIMER).
void drawTzPage() {
  lcd::clear();
  drawTextCentered("TIMEZONE", 4);
  char buf[8];
  tzLabel(buf, sizeof(buf));
  drawTextCentered(buf, 12);
}
// Sous-menu : décalage centré ligne 1, puis les 3 choix lignes 9, 16, 23 (x = 5) et le curseur
// « > » de la page des réglages devant le choix sélectionné (x = 0..2, comme les réglages).
void drawTzMenu() {
  static const char* const ITEMS[] = {"-1H", "+1H", "RETOUR"};
  static const int ITEM_Y[] = {9, 16, 23};
  lcd::clear();
  char buf[8];
  tzLabel(buf, sizeof(buf));
  drawTextCentered(buf, 1);
  for (uint8_t i = 0; i <= TZ_SEL_LAST; ++i) drawText(ITEMS[i], 5, ITEM_Y[i]);
  blitRect(F_SETTINGSBACKUP_SOUND, 0, 17, 3, 3, 0, ITEM_Y[tzSel] + 1);   // curseur « > »
}
void openTzPage() { clearAll(); mode = Mode::TZONE; drawTzPage(); }
void openTzMenu() { clearAll(); mode = Mode::TZONE_SET; tzSel = 0; drawTzMenu(); }
void tzAdjust(int dir) {
  const int v = D.tzOffset + dir;
  if (v < TZ_OFFSET_MIN_H || v > TZ_OFFSET_MAX_H) return;   // borne atteinte : inchangé
  D.tzOffset = (int8_t)v;
  storage::saveNow();
  wifi_config::timezoneChanged();
}

// ------------------------------------------------------------------ jeu (machine à sous)
// Portage de rouletteGame() / showResults() / enterButton() 'game' de script.js.
// Étapes : BET (texte BET clignotant, 500 ms) -> B : paie 5 W et lance les 3 rouleaux
// (ou NOT_ENOUGH 500 ms si < 5 W) -> SPIN : B arrête les rouleaux 1, 2 puis 3 ->
// résultat : WIN (gain crédité par tranches de 10) ou perte -> retour à BET.
// Tout est cadencé par millis() depuis gameLoop() (appelée par dynamicScreens()).
enum class GSt : uint8_t { BET, NOT_ENOUGH, SPIN, WIN };
enum : uint8_t { SYM_SEVEN, SYM_FLOWER, SYM_PIKA, SYM_FISH };   // ordre de A_GAME_ROULETTEn_*
// Bandes de l'original (roulete.slot1..3)
const uint8_t STRIP[3][8] = {
  {SYM_SEVEN, SYM_FLOWER, SYM_PIKA, SYM_SEVEN, SYM_FISH, SYM_FLOWER, SYM_SEVEN, SYM_FISH},
  {SYM_SEVEN, SYM_FISH, SYM_FLOWER, SYM_PIKA, SYM_SEVEN, SYM_FISH, SYM_FLOWER, SYM_PIKA},
  {SYM_SEVEN, SYM_FISH, SYM_FLOWER, SYM_PIKA, SYM_FISH, SYM_FLOWER, SYM_PIKA, SYM_FISH}};
const uint8_t RANDOM_WIN[5] = {SYM_FISH, SYM_FISH, SYM_FLOWER, SYM_PIKA, SYM_FLOWER};
const uint16_t REEL_MS[3] = {166, 170, 174};   // périodes décalées de l'original
constexpr int32_t BET_COST = 5;

struct Reel {
  uint8_t from = 0;        // symbole qui sort (image "Gone") quand split
  bool split = false;      // true : Gone(from) + Come(pos) ; false : pos centré
  uint8_t counter = 2;     // compteur de l'original : 2 = prochain tick "sort/arrive", 1 = centré
  bool run = false, stop = false;
  int8_t forced = -1;      // symbole imposé à l'arrêt (-1 = aucun)
  uint32_t next = 0;
} R[3];

GSt gst = GSt::BET;
bool gameStarted = false;      // partie payée en cours (bloque la sortie par A)
bool betBlink = true;
uint8_t stopPresses = 0;       // nombre d'appuis "stop" (étapes 1, 2, 3 de l'original)
uint8_t totalLosses = 0;       // défaites consécutives (non persisté, comme l'original)
uint8_t randomWinSel = SYM_FISH;
int32_t winLeft = 0;           // gain restant à créditer
uint16_t winFrame = F_GAME_WIN30, winPeriod = 200;
uint32_t gNextTick = 0;        // clignotement BET / crédit du gain / fin de NOT_ENOUGH

bool win777Active() { return cookie(D.win777Until); }
uint8_t reelSym(int r) { return STRIP[r][D.slot[r]]; }
uint16_t reelFrame(int r, uint8_t sym, uint8_t phase) {   // phase 0 Come, 1 centré, 2 Gone
  return animFrameIdOf(A_GAME_ROULETTE1_SEVEN + r * 4 + sym, phase);
}

// displayTotalWatts(screen,'game',...) + rouletteGame() : composition complète de l'écran
void gameDraw() {
  lcd::clear();
  displayWatts();
  lcd::orFrame(F_GAME_BASE);
  for (int r = 0; r < 3; ++r) {
    if (R[r].split) {
      lcd::orFrame(reelFrame(r, STRIP[r][R[r].from], 2));
      lcd::orFrame(reelFrame(r, reelSym(r), 0));
    } else {
      lcd::orFrame(reelFrame(r, reelSym(r), 1));
    }
  }
  switch (gst) {
    case GSt::BET:        if (betBlink) lcd::orFrame(F_GAME_BET); break;
    case GSt::NOT_ENOUGH: lcd::orFrame(F_GAME_NOTENOUFF); break;
    case GSt::SPIN:       lcd::orFrame(F_GAME_BET); break;
    case GSt::WIN:        lcd::orFrame(winFrame); break;
  }
}

// resetRoulette() + restartGame()
void gameToBet() {
  for (auto& r : R) { r.run = false; r.stop = false; r.forced = -1; r.split = false; }
  stopPresses = 0;
  gameStarted = false;
  gst = GSt::BET;
  betBlink = false;
  gNextTick = millis() + 500;
  gameDraw();
}

void openGame() {
  clearAll();
  mode = Mode::GAME;
  offAt = 0;   // l'original coupe la mise en veille pendant le jeu
  gameToBet();
  betBlink = true;   // displayTotalWatts(..., initialize=true) : BET affiché d'emblée
  gameDraw();
}

void gameExit() {
  if (gst == GSt::WIN && winLeft > 0) { D.watts += winLeft; winLeft = 0; }   // ne rien perdre en sortie forcée
  for (auto& r : R) r.run = false;
  gameStarted = false;
  storage::saveNow();
  goBackToPet();
}

// Étape 'try' de rouletteGame()
void gameTry() {
  if (D.watts < BET_COST) {
    gst = GSt::NOT_ENOUGH;
    gNextTick = millis() + 500;   // retour à BET après 500 ms
    gameDraw();
    return;
  }
  D.watts -= BET_COST;
  storage::saveNow();
  gameStarted = true;
  stopPlaying = true;   // comme l'original : Pikachu ne joue plus en revenant
  randomWinSel = RANDOM_WIN[rnd(0, 4)];
  stopPresses = 0;
  gst = GSt::SPIN;
  uint32_t now = millis();
  for (int r = 0; r < 3; ++r) {
    R[r].counter = 2; R[r].split = false; R[r].run = true; R[r].stop = false; R[r].forced = -1;
    R[r].next = now + REEL_MS[r];
  }
  gameDraw();
}

// enterButton() pendant la partie : arrêt des rouleaux 1, 2, 3 (avec gains forcés)
void gameStopNext() {
  if (stopPresses >= 3) return;
  int k = stopPresses++;
  R[k].stop = true;
  R[k].forced = -1;
  if (totalLosses == 5) R[k].forced = randomWinSel;              // victoire forcée après 5 défaites
  else if (hackSteps > 150 && !win777Active()) {                  // "hack" des 150 pas -> 777
    R[k].forced = SYM_SEVEN;
    if (k == 2) hackSteps++;                                      // reproduit tel quel l'original
  }
}

// showResults()
void gameResults() {
  uint8_t a = reelSym(0), b = reelSym(1), c = reelSym(2);
  storage::markDirty();
  if (a == b && b == c) {
    totalLosses = 0;
    winPeriod = 200;
    if (a == SYM_PIKA) { winLeft = 50; winFrame = F_GAME_WIN50; }
    else if (a == SYM_SEVEN) {
      winLeft = 500; winFrame = F_GAME_WIN500; winPeriod = 100;
      D.win777Until = nowS() + 6 * 3600;   // cookie has_win_777 : 6 h
    } else { winLeft = 30; winFrame = F_GAME_WIN30; }
    gst = GSt::WIN;
    gNextTick = millis() + winPeriod;
  } else {
    totalLosses++;
    gameToBet();
  }
}

// initSlot1/2/3 : un tick d'un rouleau
void reelTick(int r) {
  Reel& x = R[r];
  if (x.counter == 1) {           // symbole centré
    x.split = false;
    uint8_t s = reelSym(r);
    bool ok = x.stop && (x.forced < 0 || x.forced == s);
    if (ok && r == 2) {
      // Rouleau 3 : attend l'arrêt effectif des rouleaux 1 et 2 (voir rapport), et refuse un
      // second 777 tant que le cookie has_win_777 est actif.
      ok = !R[0].run && !R[1].run &&
           !(win777Active() && s == SYM_SEVEN && reelSym(0) == SYM_SEVEN && reelSym(1) == SYM_SEVEN);
    }
    if (ok) {
      x.run = false;
      if (r == 2) gameResults();
      return;
    }
    x.counter = 2;
  } else {                        // le symbole sort, le suivant arrive
    x.from = D.slot[r];
    x.split = true;
    D.slot[r] = (D.slot[r] + 1) % 8;
    x.counter = 1;
  }
}

void gameLoop() {
  uint32_t now = millis();
  switch (gst) {
    case GSt::BET:
      if ((int32_t)(now - gNextTick) >= 0) { gNextTick = now + 500; betBlink = !betBlink; gameDraw(); }
      break;
    case GSt::NOT_ENOUGH:
      if ((int32_t)(now - gNextTick) >= 0) gameToBet();
      break;
    case GSt::SPIN: {
      bool changed = false;
      for (int r = 0; r < 3 && gst == GSt::SPIN; ++r) {
        if (R[r].run && (int32_t)(now - R[r].next) >= 0) {
          R[r].next = now + REEL_MS[r];
          reelTick(r);
          changed = true;
        }
      }
      if (changed && gst == GSt::SPIN) gameDraw();
      break;
    }
    case GSt::WIN:
      if ((int32_t)(now - gNextTick) >= 0) {
        gNextTick = now + winPeriod;
        winLeft -= 10;
        D.watts += 10;
        gameDraw();
        if (winLeft <= 0) { winLeft = 0; storage::saveNow(); gameToBet(); }
      }
      break;
  }
}

// ------------------------------------------------------------------ démarrage / reset
void hatch() {
  vibrate(200);
  mode = Mode::RESTART;
  clearAll();
  play({{BLANK, 200}, {F_START_POP1, 800}, {F_START_POP2, 500}, {BLANK, 1500}}, false, [] {
    D.initDone = true;
    D.lastDay = rtc::day();
    storage::saveNow();
    showStepsCounter();
    menuSel = 0;
    armScreenOff();
    basicAnim(true, true, true, true, true);
  });
}

void pokeInit() {
  mode = Mode::POKEBALL;
  st = St::None;
  lcd::setMenu(-1);
  lcd::setSteps(-1);
  seqClear();
  for (int k = 0; k < 3; ++k) seqAdd(F_START_LEFTGIGGLE, 250);
  seqAdd(F_START_RIGHTGIGLE, 250); seqAdd(F_START_LEFTGIGGLE, 250);
  seqAdd(F_START_RIGHTGIGLE, 250); seqAdd(F_START_LEFTGIGGLE, 1000);
  seqStart(true);
}

void restartTamagotchi() {
  clearAll();
  lcd::setBacklight(true);   // RESET possible écran en veille : il faut le rallumer
  mode = Mode::RESTART;
  vibrate(1000);
  storage::resetAll();
  D.watts = 50;
  D.initEpoch = nowS();
  isLateAwake = true;
  storage::saveNow();
  lcd::fillAll();
  lcd::setMenu(0, true);
  lcd::setSteps(88888);
  setTimer(T_AUX1, 3000, [] { lcd::clear(); pokeInit(); });
}

// Baisse quotidienne de l'amitié (-100 / jour, plancher -1500)
void applyDailyDecay() {
  uint32_t today = rtc::day();
  if (D.lastDay && D.relOn && today > D.lastDay) {
    int32_t drop = (int32_t)(today - D.lastDay) * -100;
    if (D.friendship > -1500) D.friendship = max<int32_t>(-1500, D.friendship + drop);
  }
  D.lastDay = today;
  storage::markDirty();
}

// ------------------------------------------------------------------ extinction / réveil
void switchOff() {
  clearAll();
  resetGiven();
  mode = Mode::OFF;
  st = St::None;
  isLateAwake = false;
  justRestarted = false;   // web : remis à zéro au rechargement de la page
  offAt = 0;
  lcd::clear();
  lcd::setMenu(-1);
  lcd::setSteps(-1);
  lcd::setBacklight(false);
}

void wake() {
  lcd::setBacklight(true);
  applyDailyDecay();
  if (endReached()) { showEnd(); return; }
  mode = Mode::PET;
  st = St::None;
  showStepsCounter();
  menuSel = 0;
  lcd::setMenu(0);
  armScreenOff();
  setTimer(T_AUX1, 500, [] {
    stopPlaying = false;
    randomAnim = rnd(1, 10);
    randomActivity = rnd(1, 20);
    basicAnim();
  });
}

// ------------------------------------------------------------------ gestion des évènements
void onB() {
  switch (mode) {
    case Mode::OFF: wake(); break;
    case Mode::POKEBALL: hatch(); break;
    case Mode::END: restartTamagotchi(); break;   // fin de partie : appui court = RESET
    case Mode::GIFT:
      armScreenOff();
      if (!giftInteractive()) break;
      if (gSel < 3) { gSel++; gNotEnoughAt = 0; }
      else if (givenAmount() <= D.watts) giftGive();
      break;
    case Mode::SETTINGS:
      if (setSel == SET_SOUND) {
        D.vol = (D.vol + 1) % 5;
        applyVolume();
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_ALARM_VOL) {
        D.alarmVol = (D.alarmVol + 1) % 5;
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_BRIGHT) {
        D.bright = (D.bright + 1) % 4;
        lcd::setBrightness(BRIGHT_LEVELS[D.bright]);
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_LIMIT) {
        D.limitless = !D.limitless;
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_ECO) {
        D.eco = !D.eco;
        storage::saveNow();
        if (offAt) armScreenOff();   // extinction armée : délai du nouveau mode
        showSettings();
      }
      else if (setSel == SET_THEME) {
        D.darkTheme = !D.darkTheme;
        lcd::setDarkTheme(D.darkTheme);   // redessin complet avec la nouvelle palette
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_RESET) {
        if (resetSel == RESET_SEL_STEP) { D.steps = 0; storage::saveNow(); showStepsCounter(); beep(2000); }
        else if (RESET_ALL_CONFIRM && !resetAllPending) { resetAllPending = true; showResetSetting(); }
        else { resetAllPending = false; restartTamagotchi(); }   // comme l'écran de fin de partie
      }
      else if (setSel == SET_WIFI) {}   // lecture seule : B sans effet (pas la page DIFF LEVEL)
      else if (setSel == SET_WIFI_FORCE) {
        D.wifiMode = (D.wifiMode + 1) % WIFI_SET_COUNT;   // AUTO -> OFF -> ON -> AUTO
        storage::saveNow();
        showSettings();
      }
      else if (setSel == SET_REL) { mode = Mode::SETTINGS_REL; showRelToggle(); }
      else { mode = Mode::SETTINGS_DIFF; diffSel = D.difficulty; showDiff(true); }
      break;
    case Mode::SETTINGS_REL:
      D.relOn = !D.relOn;
      storage::saveNow();
      showRelToggle();
      break;
    case Mode::SETTINGS_DIFF:
      D.difficulty = diffSel;
      if (D.totalSteps < UNLOCK[diffSel][0]) { D.reach150 = false; D.today150Until = 0; }
      if (D.totalSteps < UNLOCK[diffSel][1]) { D.reach300 = false; D.today300Until = 0; }
      storage::saveNow();
      showDiff(true);
      break;
    case Mode::CLOCK_SET:
      if (++csField > CS_LAST) {
        rtc::setDateTime(2000 + csY, csMo, csD, csH, csM);   // date + heure en une écriture RTC
        applyDailyDecay();
        if (D.initDone) goBackToPet(); else restartTamagotchi();
      }
      break;
    case Mode::CLOCK: armScreenOff(); break;
    case Mode::ALARM:   // B : active / désactive l'alarme
      armScreenOff();
      D.alarmOn = !D.alarmOn;
      storage::saveNow();
      drawAlarmPage(D.alarmH, D.alarmM);
      break;
    case Mode::ALARM_SET:   // B : heures -> minutes -> validation (alarme activée)
      if (++asField > 1) {
        D.alarmH = asH;
        D.alarmM = asM;
        D.alarmOn = true;
        lastAlarmMinute = 0;   // nouvelle heure : peut sonner dès cette minute
        storage::saveNow();
        armScreenOff();
        openAlarmPage();
      }
      break;
    case Mode::TIMER:   // B : démarrer / pause / reprise (sans durée réglée : réglage)
      armScreenOff();
      if (tst == TSt::RUN) timerPause();
      else if (tst == TSt::PAUSE) timerResume();
      else if (D.timerMin == 0) { startTimerSetting(); break; }
      else timerStart();
      drawTimerPage();
      break;
    case Mode::TIMER_SET:   // B : heures -> minutes -> validation (durée >= 1 min)
      if (tsField == 0) { tsField = 1; break; }
      if (tsH == 0 && tsM == 0) break;   // durée nulle refusée : on reste sur les minutes
      D.timerMin = (uint16_t)(tsH * 60 + tsM);
      storage::saveNow();
      armScreenOff();
      openTimerPage();
      break;
    case Mode::TZONE: armScreenOff(); openTzMenu(); break;   // B : ouvre le sous-menu
    case Mode::TZONE_SET:   // B : exécute le choix sélectionné
      armScreenOff();
      if (tzSel == 0) tzAdjust(-1);
      else if (tzSel == 1) tzAdjust(+1);
      else { openTzPage(); break; }   // RETOUR
      drawTzMenu();
      break;
    case Mode::PET:
    case Mode::STATE:
      if (st == St::BackFromLeft || st == St::Busy) break;
      armScreenOff();
      if (menuSel == 0) openClock();
      else if (menuSel == 1) openGift();
      else if (menuSel == 2) { beep(3000); openGame(); }
      else if (menuSel == 3 && !endReached()) openSettings();
      break;
    case Mode::GAME:   // bouton Entrée de l'original
      if (gst == GSt::BET) gameTry();
      else if (gst == GSt::SPIN) gameStopNext();
      break;
    default: break;
  }
}

void onA() {   // précédent / retour
  switch (mode) {
    case Mode::OFF: wake(); break;
    case Mode::END: restartTamagotchi(); break;   // fin de partie : appui court = RESET
    case Mode::PET:
      if (menuSel > 0) menuSel--;
      break;
    case Mode::CLOCK: case Mode::STATE: goBackToPet(); break;
    case Mode::ALARM: armScreenOff(); openClock(); break;   // page précédente : l'heure
    case Mode::ALARM_SET:
      if (asField == 0) asH = (asH + 23) % 24; else asM = (asM + 59) % 60;
      break;
    case Mode::TIMER: armScreenOff(); openAlarmPage(); break;   // page précédente : ALARM
    case Mode::TZONE: armScreenOff(); openTimerPage(); break;   // page précédente : TIMER
    case Mode::TZONE_SET:   // choix précédent
      armScreenOff();
      if (tzSel > 0) { tzSel--; drawTzMenu(); }
      break;
    case Mode::TIMER_SET:
      if (tsField == 0) tsH = (tsH + 99) % 100; else tsM = (tsM + 59) % 60;
      break;
    case Mode::GAME:
      if (!gameStarted) gameExit();
      break;
    case Mode::GIFT:
      if (gSel == 0 || !giftInteractive()) goBackToPet();
      else { gSel = gSel == 3 ? 0 : gSel - 1; gNotEnoughAt = 0; }
      break;
    case Mode::SETTINGS:
      // Page RESET, curseur sur ALL : A remonte sur STEP (et annule « SURE? ») ; sinon page précédente.
      if (setSel == SET_RESET && resetSel == RESET_SEL_ALL) {
        resetSel = RESET_SEL_STEP; resetAllPending = false; showResetSetting();
      }
      else if (setSel > SET_DIFF) { setSel--; showSettings(); }
      break;
    case Mode::SETTINGS_DIFF:
      if (diffSel > 0) { diffSel--; showDiff(diffSel == D.difficulty); }
      break;
    case Mode::SETTINGS_REL: mode = Mode::SETTINGS; setSel = SET_REL; showSettings(); break;
    case Mode::CLOCK_SET: csAdjust(-1); break;
    default: break;
  }
}

void onC() {   // suivant / menu
  switch (mode) {
    case Mode::OFF: wake(); break;
    case Mode::END: restartTamagotchi(); break;   // fin de partie : appui court = RESET
    case Mode::PET:
      if (menuSel < MENU_LAST) menuSel++;
      break;
    case Mode::GIFT:
      if (!giftInteractive()) break;
      if (gSel == 0) gCent = (gCent + 1) % 10;
      else if (gSel == 1) gDec = (gDec + 1) % 10;
      else if (gSel == 2) gUnit = (gUnit + 1) % 10;
      break;
    case Mode::SETTINGS:
      // Page RESET (dernière) : C descend de STEP sur ALL ; sur ALL, C annule « SURE? ».
      if (setSel == SET_RESET) {
        resetSel = RESET_SEL_ALL; resetAllPending = false; showResetSetting();
      }
      else if (setSel < SET_LAST) { setSel++; showSettings(); }
      break;
    case Mode::SETTINGS_DIFF:
      if (diffSel < 2) { diffSel++; showDiff(diffSel == D.difficulty); }
      break;
    case Mode::CLOCK_SET: csAdjust(+1); break;
    case Mode::CLOCK: armScreenOff(); openAlarmPage(); break;   // page suivante : ALARM
    case Mode::ALARM_SET:
      if (asField == 0) asH = (asH + 1) % 24; else asM = (asM + 1) % 60;
      break;
    case Mode::ALARM: armScreenOff(); openTimerPage(); break;   // page suivante : TIMER
    case Mode::TIMER: armScreenOff(); openTzPage(); break;      // page suivante : TIMEZONE
    case Mode::TZONE_SET:   // choix suivant
      armScreenOff();
      if (tzSel < TZ_SEL_LAST) { tzSel++; drawTzMenu(); }
      break;
    case Mode::TIMER_SET:
      if (tsField == 0) tsH = (tsH + 1) % 100; else tsM = (tsM + 1) % 60;
      break;
    default: break;
  }
}

void onALong() {   // retour (depuis n'importe quel sous-menu)
  switch (mode) {
    case Mode::GIFT: case Mode::SETTINGS: case Mode::CLOCK: case Mode::STATE: case Mode::ALARM:
    case Mode::TIMER:   // le minuteur continue en arrière-plan
    case Mode::TZONE:
      goBackToPet();
      break;
    case Mode::TZONE_SET: armScreenOff(); openTzPage(); break;   // retour à la page TIMEZONE
    case Mode::TIMER_SET: armScreenOff(); openTimerPage(); break;   // annule le réglage
    case Mode::ALARM_SET: armScreenOff(); openAlarmPage(); break;   // annule le réglage
    case Mode::GAME: gameExit(); break;   // sortie forcée, même pendant une partie
    case Mode::SETTINGS_REL: case Mode::SETTINGS_DIFF:
      setSel = (mode == Mode::SETTINGS_REL) ? SET_REL : SET_DIFF;
      mode = Mode::SETTINGS;
      showSettings();
      break;
    case Mode::CLOCK_SET:
      if (D.initDone) goBackToPet();
      break;
    default: break;
  }
}

void onBLong() {   // bouton STATE de l'original (amitié + total des pas)
  if (mode == Mode::PET && st != St::BackFromLeft && st != St::Busy) {
    clearAll();
    mode = Mode::STATE;
    displayState();
  } else if (mode == Mode::CLOCK) {
    startClockSetting();
  } else if (mode == Mode::ALARM) {
    startAlarmSetting();
  } else if (mode == Mode::TIMER) {   // arrêté : réglage ; en cours / en pause : annulation
    if (tst == TSt::IDLE) startTimerSetting();
    else { timerCancel(); armScreenOff(); drawTimerPage(); }
  } else if (mode == Mode::END) {
    restartTamagotchi();   // fin de partie : appui long sur B = nouvelle partie (avant : écran bloqué)
  }
}

void onCLong() {   // bouton MENU de l'original (réglages)
  if (mode == Mode::PET && st != St::BackFromLeft && st != St::Busy && !endReached()) {
    openSettings();
  } else if (mode == Mode::GIFT && giftInteractive()) {   // décrémenter le chiffre
    if (gSel == 0) gCent = (gCent + 9) % 10;
    else if (gSel == 1) gDec = (gDec + 9) % 10;
    else if (gSel == 2) gUnit = (gUnit + 9) % 10;
  }
}

// ------------------------------------------------------------------ rendu des écrans dynamiques
uint32_t lastDyn = 0;
void dynamicScreens() {
  uint32_t now = millis();
  if (mode == Mode::CLOCK) {
    if (now - lastDyn >= 250) {
      lastDyn = now;
      drawClock(rtc::hour(), rtc::minute(), (now % 1000) < 500, -1, CLOCK_TIME_DY);
    }
  } else if (mode == Mode::CLOCK_SET) {
    if (now - lastDyn >= 250) {
      lastDyn = now;
      bool blinkOff = (now % 600) < 200;
      // Champs heure (0, 1) : clignotement de l'heure ; champs date (2..4) : voir pet::loop()
      drawClock(csH, csM, true, (blinkOff && csField <= 1) ? csField : -1, CLOCK_TIME_DY);
    }
  } else if (mode == Mode::ALARM) {
    if (now - lastDyn >= 250) { lastDyn = now; drawAlarmPage(D.alarmH, D.alarmM); }
  } else if (mode == Mode::ALARM_SET) {
    if (now - lastDyn >= 250) {
      lastDyn = now;
      bool blinkOff = (now % 600) < 200;
      drawAlarmPage(asH, asM, blinkOff ? asField : -1);
    }
  } else if (mode == Mode::TIMER || mode == Mode::TIMER_SET) {
    if (now - lastDyn >= 250) { lastDyn = now; drawTimerPage(); }
  } else if (mode == Mode::GIFT && giftInteractive()) {
    if (gNotEnoughAt && (int32_t)(now - gNotEnoughAt) >= 0) { gNotEnoughAt = 0; gSel = 0; }
    if (now - lastDyn >= 500) {   // SelectWatts : intervalle 500 ms, clignotement
      lastDyn = now;
      gBlink = !gBlink;
      drawGift();
    }
  } else if (mode == Mode::SETTINGS && setSel == SET_WIFI) {
    if (now - lastDyn >= 250) {   // redessin seulement si le mode Wi-Fi ou l'adresse IP change
      lastDyn = now;
      if (wifiInfoSig() != wifiShownSig) showWifiSetting();
    }
    if (wifiScrollOn) wifiMarqueeTick(now);   // défilement SSID / IP (station connectée)
  } else if (mode == Mode::STATE) {
    if (now - lastDyn >= 500) { lastDyn = now; displayState(); }
  } else if (mode == Mode::GAME) {
    gameLoop();
  }
}
}  // namespace

// ================================================================== API publique
void begin(bool askClockSetting) {
  randomAnimEat = rnd(1, 15);
  if (D.reach450) isStudySleeping = rnd(1, 10) <= 3;
  // Luminosité enregistrée (D.bright déjà validé 0..3 par storage::begin)
  lcd::setBrightness(BRIGHT_LEVELS[D.bright]);
  applyVolume();   // volume enregistré (D.vol déjà validé 0..4 par storage::begin)
  lcd::setBacklight(true);
  if (askClockSetting) { startClockSetting(); return; }
  if (!D.initDone) { restartTamagotchi(); return; }
  switchOff();
  wake();
}

void startClockSetting() {
  clearAll();
  mode = Mode::CLOCK_SET;
  csField = 0;
  csH = rtc::hour();
  csM = rtc::minute();
  time_t e = rtc::epoch();
  struct tm t;
  gmtime_r(&e, &t);
  csD = t.tm_mday;
  csMo = t.tm_mon + 1;
  const int y = t.tm_year + 1900 - 2000;
  csY = (y < CS_YEAR_MIN || y > CS_YEAR_MAX) ? CS_YEAR_MIN : y;
  csClampDay();
  offAt = 0;
  lcd::setBacklight(true);
}

bool isRinging() { return ringing || timerRinging; }   // alarme ou minuteur

const char* statusName() {
  static const char* const M[] = {"off", "restart", "pokeball", "pet", "clock", "clockSet", "state",
                                  "gift", "settings", "settingsRel", "settingsDiff", "end", "game",
                                  "alarm", "alarmSet", "timer", "timerSet", "tzone", "tzoneSet"};
  static char buf[48];
  snprintf(buf, sizeof(buf), "%s/%s", M[(int)mode], ST_NAMES[(int)st]);
  return buf;
}

void onEvent(Ev e) {
  if (e == Ev::NONE) return;
  if (e == Ev::STEP_SIM) { onStep(); return; }
  if (e == Ev::RESET) {
    if (ringing) stopRinging();
    if (timerRinging) stopTimerRinging();
    if (mode != Mode::RESTART && mode != Mode::POKEBALL) restartTamagotchi();
    return;
  }
  // Sonnerie en cours : n'importe quel bouton / appui tactile l'arrête, sans autre action.
  // Idem pour la sonnerie du minuteur (un seul appui arrête les deux).
  if (ringing || timerRinging) {
    if (ringing) stopRinging();
    if (timerRinging) stopTimerRinging();
    if (offAt) armScreenOff();
    return;
  }
  beep();   // bip à chaque appui de bouton (STEP_SIM / RESET exclus ci-dessus)
  // Mode ÉCO : chaque appui repousse l'extinction déjà
  // armée, pour que l'écran ne s'éteigne pas pendant qu'on s'en sert. Les modes qui désarment
  // l'extinction (jeu, cadeau, réglages d'heure...) le font ensuite dans leur gestionnaire.
  if (D.eco && offAt) armScreenOff();
  switch (e) {
    case Ev::A: onA(); break;
    case Ev::B: onB(); break;
    case Ev::C: onC(); break;
    case Ev::A_LONG: onALong(); break;
    case Ev::B_LONG: onBLong(); break;
    case Ev::C_LONG: onCLong(); break;
    default: break;
  }
  if (mode == Mode::GIFT && giftInteractive()) { gBlink = true; drawGift(); lastDyn = millis(); }
  if (mode == Mode::GAME) gameDraw();
}

// ShakingSteps() de l'original
void onStep() {
  if (mode == Mode::RESTART || mode == Mode::POKEBALL || mode == Mode::CLOCK_SET) return;
  countStep();
  if (endReached()) {
    if (mode != Mode::OFF && mode != Mode::END) showEnd();
    return;
  }
  if (mode != Mode::OFF) showStepsCounter();
  consecutiveSteps++;
  lastStepMs = millis();
  clearTimer(T_ACTION);

  if (mode != Mode::PET) { consecutiveSteps = 0; return; }   // pas d'action en menu / écran éteint

  if (isWalking) {
    setTimer(T_ACTION, 1000, [] {
      clearAll();
      isWalking = false;
      consecutiveSteps = 0;
      armScreenOff();
      walkingStop();
    });
    return;
  }

  static const St walkOk[] = {St::Stand, St::StandMad, St::Sandcastle, St::StandLove, St::StandLike,
                              St::Eating, St::BathTime, St::PlayingRC, St::WatchTV, St::Reading,
                              St::BuildingBlocks};
  bool allowed = false;
  for (St s : walkOk) if (s == st) allowed = true;
  if (consecutiveSteps >= 20 && allowed) {
    clearAll();
    isWalking = true;
    offAt = 0;
    if (st == St::Eating) avoidEatAfterWalk = true;
    if (st == St::BathTime) { setCookie(D.bathUntil, COOKIE_1H); setCookie(D.brushUntil, COOKIE_1H); }
    walkingStart();
    setTimer(T_ACTION, 1000, [] {
      clearAll();
      isWalking = false;
      consecutiveSteps = 0;
      armScreenOff();
      walkingStop();
    });
    return;
  }
  setTimer(T_ACTION, actionDelayFor(st), stepReaction);
}

void loop() {
  uint32_t now = millis();
  vibLoop();
  alarmLoop();
  timerLoop();        // minuteur : décompte et sonnerie, écran allumé ou non
  timersLoop();
  playerLoop();
  dynamicScreens();
  if (offAt && (int32_t)(now - offAt) >= 0 && mode != Mode::OFF) { switchOff(); }
  if (mode == Mode::PET || mode == Mode::STATE) lcd::setMenu(menuSel);
  else if (mode == Mode::CLOCK || mode == Mode::ALARM || mode == Mode::TIMER ||
           mode == Mode::TIMER_SET || mode == Mode::TZONE || mode == Mode::TZONE_SET) lcd::setMenu(0);
  else if (mode == Mode::GIFT) lcd::setMenu(1);
  else if (mode == Mode::GAME) lcd::setMenu(2);
  else if (mode == Mode::SETTINGS || mode == Mode::SETTINGS_REL || mode == Mode::SETTINGS_DIFF) lcd::setMenu(3);
  else if (mode != Mode::RESTART) lcd::setMenu(-1);
  // Date jj/mm/aa au-dessus de l'heure (écran horloge seulement), lue sur la même source
  // que l'heure (rtc::epoch(), cache du RTC BM8563 via M5.Rtc). Texte recalculé quand le jour change
  // (minuit, ou heure réglée) ; lcd::setDate() ne redessine que si le texte a changé.
  if (mode == Mode::CLOCK) {
    static uint32_t dateDay = UINT32_MAX;
    static char dateBuf[16];
    const uint32_t today = rtc::day();
    if (today != dateDay) {
      dateDay = today;
      time_t e = rtc::epoch();
      struct tm t;
      gmtime_r(&e, &t);   // l'epoch du RTC est déjà en heure locale (pas de fuseau)
      snprintf(dateBuf, sizeof(dateBuf), "%02u/%02u/%02u", (unsigned)t.tm_mday % 100u,
               (unsigned)(t.tm_mon + 1) % 100u, (unsigned)(t.tm_year + 1900) % 100u);   // jj/mm/aa
    }
    lcd::setDate(dateBuf);
  } else if (mode == Mode::CLOCK_SET) {
    // Réglage : date en cours de réglage au même endroit ; le champ sélectionné (jour, mois,
    // année) clignote comme les champs de l'heure (éteint 200 ms toutes les 600 ms).
    char buf[16];
    snprintf(buf, sizeof(buf), "%02u/%02u/%02u", (unsigned)csD % 100u, (unsigned)csMo % 100u,
             (unsigned)csY % 100u);
    if (csField >= 2 && (now % 600) < 200) { buf[(csField - 2) * 3] = ' '; buf[(csField - 2) * 3 + 1] = ' '; }
    lcd::setDate(buf);
  } else {
    lcd::setDate(nullptr);
  }
  lcd::present();
}
}  // namespace pet
