// Wi-Fi de configuration piloté par la présence de l'USB et le mode WIFI MODE (voir wifi_config.h).
#include "wifi_config.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <esp_wifi.h>   // esp_wifi_scan_stop() (scan abandonné)
#include <time.h>
#include "config.h"
#include "power.h"
#include "rtc_clock.h"
#include "storage.h"   // storage::d.tzOffset (page TIMEZONE)

namespace wifi_config {
namespace {

// ---- Filtre de la présence USB ----
enum class Usb : uint8_t { UNKNOWN, NO_PMU, ABSENT, PRESENT };
Usb stableUsb = Usb::UNKNOWN;   // état retenu (après WIFI_USB_STABLE_READS lectures)
Usb lastSample = Usb::UNKNOWN;  // dernière lecture brute
uint8_t sameCount = 0;          // lectures identiques de suite
uint32_t lastPollAt = 0;
bool polled = false;

// ---- Wi-Fi forcé (storage::d.wifiMode == WIFI_SET_ON) : filtre du niveau de batterie ----
// UNKNOWN : mode AUTO / OFF ou pas encore de décision ; OK : niveau > WIFI_FORCE_BATT_MIN_PCT ;
// WEAK : niveau <= WIFI_FORCE_BATT_MIN_PCT ou illisible (radio coupée jusqu'au retour à
// >= WIFI_FORCE_BATT_RESUME_PCT).
enum class Batt : uint8_t { UNKNOWN, OK, WEAK };
Batt battState = Batt::UNKNOWN;
uint8_t battCount = 0;          // lectures de suite qui contredisent battState (vers l'autre état)
bool battLastHigh = false;      // sens de ces lectures (UNKNOWN : true = OK)
uint32_t battPollAt = 0;
bool battPolled = false;
uint8_t modeShown = 0xFF;       // dernière valeur de storage::d.wifiMode prise en compte
                                // (0xFF : aucune, 1re décision au 1er tour)

// Clés NVS "s0".."s9" / "p0".."p9" : un seul chiffre.
static_assert(WIFI_MAX_NETWORKS >= 1 && WIFI_MAX_NETWORKS <= 10, "WIFI_MAX_NETWORKS : 1 a 10");

// ---- Réseaux enregistrés (copie en RAM de la liste NVS) ----
struct Net {
  String ssid;
  String pass;   // vide : réseau ouvert
};
Net nets[WIFI_MAX_NETWORKS];
uint8_t netCount = 0;
bool netsLoaded = false;        // liste lue en NVS (relue après un échec d'écriture)

// ---- Candidats du dernier scan : réseaux enregistrés visibles, par RSSI décroissant ----
struct Cand {
  uint8_t net;                  // indice dans nets[]
  int32_t rssi;                 // meilleur RSSI vu pour ce SSID (dBm)
};
Cand cands[WIFI_MAX_NETWORKS];
uint8_t candCount = 0;
uint8_t candNext = 0;           // prochain candidat à essayer

// ---- Machine d'états de la radio ----
enum class State : uint8_t { OFF, SCANNING, CONNECTING, STA, AP };
State state = State::OFF;
uint32_t scanStartAt = 0;
uint32_t connectStartAt = 0;
bool staLinkUp = true;          // liaison station active (lu par timezoneChanged())
bool reconnectPending = false;  // identifiants enregistrés depuis la page : nouvelle tentative
uint32_t reconnectAt = 0;

WebServer server(80);
bool handlersSet = false;
bool serverOn = false;

// ---- Scan demandé depuis la page web (POST /scan lance, GET /scan interroge) ----
// Asynchrone : WiFi.scanNetworks(true), puis WiFi.scanComplete() à chaque tour de loop()
// (webScanPoll()), au plus WIFI_SCAN_TIMEOUT_MS. Résultat mis en JSON puis libéré
// (WiFi.scanDelete()) ; le JSON est rendu une fois à la page puis effacé.
enum class WebScan : uint8_t { IDLE, RUNNING, DONE, ERROR };
WebScan webScan = WebScan::IDLE;
uint32_t webScanStartAt = 0;
bool webScanAddedSta = false;   // point d'accès seul : interface station ajoutée pour le scan
String webScanJson;             // résultat (état DONE)

// ---- NTP (voir les constantes NTP_* de config.h) ----
bool ntpPending = false;        // requête SNTP en cours
uint32_t ntpStartAt = 0;        // début de la requête en cours
uint32_t ntpNextAt = 0;         // prochaine requête (millis), en mode station seulement
bool rtcWritePending = false;   // heure NTP valide reçue : écriture au début de la minute suivante
int rtcWriteMinute = -1;        // minute locale au moment de la réception
bool ntpSynced = false;         // heure système réglée par NTP au moins une fois depuis le démarrage

// Heure système (UTC, réglée par SNTP) -> heure locale = UTC + décalage de la page TIMEZONE
// (storage::d.tzOffset, heures entières). Calcul direct avec gmtime_r() : TZ reste à UTC
// (rtc_clock.cpp et pet.cpp supposent TZ = UTC, heure locale sans fuseau).
void localNow(struct tm& t) {
  const time_t now = time(nullptr) + (time_t)storage::d.tzOffset * 3600;
  gmtime_r(&now, &t);
}

void ntpStart() {
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTime(0, 0, NTP_SERVER);    // redémarre le client SNTP (non bloquant)
  setenv("TZ", "UTC0", 1);         // configTime() règle TZ ; on garde UTC
  tzset();
  ntpPending = true;
  ntpStartAt = millis();
}

void ntpFail() {
  ntpPending = false;
  ntpNextAt = millis() + NTP_RETRY_MS;
}

// Mode station, liaison active : lance la requête quand elle est due, puis surveille la réponse.
void ntpPoll() {
  if (!NTP_ENABLED) return;
  if (!ntpPending) {
    if ((int32_t)(millis() - ntpNextAt) >= 0) ntpStart();
    return;
  }
  if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
    struct tm t;
    localNow(t);
    const int year = t.tm_year + 1900;
    if (year < NTP_MIN_YEAR || year > 2099) {
      ntpFail();
      return;
    }
    ntpPending = false;
    ntpSynced = true;
    ntpNextAt = millis() + NTP_RESYNC_MS;
    rtcWritePending = true;
    rtcWriteMinute = t.tm_min;
  } else if (millis() - ntpStartAt >= NTP_TIMEOUT_MS) {
    ntpFail();
  }
}

// Écriture dans la RTC dès que la minute locale change (secondes à 0, comme rtc::setDateTime()).
// Appelée à chaque tour, même radio coupée : l'heure système continue d'avancer.
void rtcWritePoll() {
  if (!rtcWritePending) return;
  struct tm t;
  localNow(t);
  if (t.tm_min == rtcWriteMinute) return;
  rtcWritePending = false;
  rtc::setDateTime(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
}

// ---- NVS (espace "wifi") ----
// Format : "n" = nombre de réseaux, "s<i>" / "p<i>" = SSID / mot de passe du réseau i.
// Ancien format (un seul réseau) : "ssid" / "pass", migré au premier chargement.
struct NetKey {
  char k[3];
  NetKey(char prefix, uint8_t i) : k{prefix, (char)('0' + i), 0} {}
};

bool putStr(Preferences& p, const char* key, const String& v) {
  const size_t w = p.putString(key, v);
  return v.length() == 0 ? true : w == v.length();
}

bool saveNets() {
  Preferences p;
  bool ok = p.begin("wifi", false);
  if (ok) {
    for (uint8_t i = 0; i < netCount && ok; ++i)
      ok = putStr(p, NetKey('s', i).k, nets[i].ssid) && putStr(p, NetKey('p', i).k, nets[i].pass);
    for (uint8_t i = netCount; i < WIFI_MAX_NETWORKS && ok; ++i) {
      if (p.isKey(NetKey('s', i).k)) p.remove(NetKey('s', i).k);
      if (p.isKey(NetKey('p', i).k)) p.remove(NetKey('p', i).k);
    }
    ok = ok && p.putUChar("n", netCount) == 1;
    // Migration terminée ("n" écrit) : l'ancien réseau unique n'est plus lu.
    if (ok && p.isKey("ssid")) p.remove("ssid");
    if (ok && p.isKey("pass")) p.remove("pass");
    p.end();
  }
  if (!ok) netsLoaded = false;   // RAM et NVS peut-être différentes : relecture au prochain accès
  return ok;
}

void loadNets() {
  if (netsLoaded) return;
  netsLoaded = true;
  netCount = 0;
  Preferences p;
  if (!p.begin("wifi", true)) return;   // espace absent : rien d'enregistré
  if (p.isKey("n")) {
    uint8_t n = p.getUChar("n", 0);
    if (n > WIFI_MAX_NETWORKS) n = WIFI_MAX_NETWORKS;
    for (uint8_t i = 0; i < n; ++i) {
      const String ssid = p.getString(NetKey('s', i).k, "");
      if (ssid.length() == 0) continue;   // entrée illisible : ignorée
      nets[netCount].ssid = ssid;
      nets[netCount].pass = p.getString(NetKey('p', i).k, "");
      ++netCount;
    }
    p.end();
    return;
  }
  // Ancien format : le réseau unique devient le premier élément de la liste.
  const String ssid = p.getString("ssid", "");
  const String pass = p.getString("pass", "");
  p.end();
  if (ssid.length() == 0) return;
  nets[0].ssid = ssid;
  nets[0].pass = pass;
  netCount = 1;
  saveNets();   // échec : ancien format conservé, migration refaite au prochain chargement
}

int findNet(const String& ssid) {
  for (uint8_t i = 0; i < netCount; ++i)
    if (nets[i].ssid == ssid) return i;
  return -1;
}

enum class AddResult : uint8_t { ADDED, UPDATED, FULL, ERROR };

// SSID déjà enregistré : mot de passe remplacé ; sinon ajout en fin de liste.
AddResult addNet(const String& ssid, const String& pass) {
  loadNets();
  const int i = findNet(ssid);
  if (i >= 0) {
    nets[i].pass = pass;
    return saveNets() ? AddResult::UPDATED : AddResult::ERROR;
  }
  if (netCount >= WIFI_MAX_NETWORKS) return AddResult::FULL;
  nets[netCount].ssid = ssid;
  nets[netCount].pass = pass;
  ++netCount;
  return saveNets() ? AddResult::ADDED : AddResult::ERROR;
}

// Renvoie false si le SSID n'est pas enregistré ou si l'écriture échoue.
bool removeNet(const String& ssid) {
  loadNets();
  const int i = findNet(ssid);
  if (i < 0) return false;
  for (uint8_t j = i; j + 1 < netCount; ++j) nets[j] = nets[j + 1];
  --netCount;
  nets[netCount] = Net();
  return saveNets();
}

// ---- Page web ----
String htmlEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    switch (c) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      case '\'': out += F("&#39;"); break;
      default: out += c;
    }
  }
  return out;
}

String pageHeader() {
  return F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
           "<meta name='viewport' content='width=device-width,initial-scale=1'>"
           "<title>Pikachu Wi-Fi</title><style>"
           "body{font-family:sans-serif;max-width:420px;margin:2em auto;padding:0 1em}"
           "input{width:100%;padding:.5em;margin:.3em 0 1em;box-sizing:border-box}"
           "button{padding:.6em 1.2em}"
           ".net{display:flex;justify-content:space-between;align-items:center;"
           "border-bottom:1px solid #ccc;padding:.4em 0}"
           ".net form{margin:0}.net button{padding:.3em .8em}"
           ".scan{cursor:pointer}.scan:hover{background:#eee}"
           "</style></head><body><h1>Pikachu Wi-Fi</h1>");
}

void handleRoot() {
  String html = pageHeader();
  if (state == State::STA) {
    html += F("<p>Connect&eacute; &agrave; <b>");
    html += htmlEscape(WiFi.SSID());
    html += F("</b>, adresse ");
    html += WiFi.localIP().toString();
    html += F("</p>");
  } else {
    html += F("<p>Point d'acc&egrave;s <b>");
    html += htmlEscape(String(WIFI_AP_SSID));
    html += F("</b>, adresse ");
    html += WiFi.softAPIP().toString();
    html += F("</p>");
  }
  loadNets();
  const String current = state == State::STA ? WiFi.SSID() : String();
  html += F("<h2>R&eacute;seaux enregistr&eacute;s (");
  html += netCount;
  html += '/';
  html += WIFI_MAX_NETWORKS;
  html += F(")</h2>");
  if (netCount == 0) html += F("<p>Aucun r&eacute;seau enregistr&eacute;.</p>");
  for (uint8_t i = 0; i < netCount; ++i) {
    const String esc = htmlEscape(nets[i].ssid);
    html += F("<div class='net'><span><b>");
    html += esc;
    html += F("</b>");
    if (nets[i].ssid == current) html += F(" (connect&eacute;)");
    if (nets[i].pass.length() == 0) html += F(" (ouvert)");
    html += F("</span><form method='POST' action='/delete' "
              "onsubmit=\"return confirm('Supprimer ce r&eacute;seau ?')\">"
              "<input type='hidden' name='ssid' value='");
    html += esc;
    html += F("'><button type='submit'>Supprimer</button></form></div>");
  }
  html += F("<p>&Agrave; chaque branchement de l'USB, la carte se connecte au r&eacute;seau "
            "enregistr&eacute; dont le signal est le meilleur.</p>"
            "<h2>Ajouter un r&eacute;seau</h2>");
  if (netCount >= WIFI_MAX_NETWORKS)
    html += F("<p>Liste pleine : supprimez un r&eacute;seau pour en ajouter un autre "
              "(le mot de passe d'un r&eacute;seau d&eacute;j&agrave; enregistr&eacute; peut "
              "toujours &ecirc;tre modifi&eacute;).</p>");
  html += F("<p><button type='button' id='scanBtn' onclick='scan()'>Scanner les r&eacute;seaux</button></p>"
            "<div id='scanList'></div>"
            "<form method='POST' action='/save'>"
            "<label>R&eacute;seau (SSID)</label><input id='ssid' name='ssid' maxlength='32' required>"
            "<label>Mot de passe (vide si r&eacute;seau ouvert)</label>"
            "<input id='pass' name='pass' type='password' maxlength='63'>"
            "<button type='submit'>Enregistrer</button></form>"
            "<p>SSID d&eacute;j&agrave; enregistr&eacute; : son mot de passe est remplac&eacute;.</p>"
            // Scan : POST /scan puis GET /scan chaque seconde, 15 essais au plus. Un clic sur un
            // réseau remplit seulement le champ SSID (rien n'est enregistré).
            "<script>"
            "function scan(){"
            "var b=document.getElementById('scanBtn'),l=document.getElementById('scanList'),t=0;"
            "b.disabled=true;l.textContent='Recherche en cours...';"
            "function end(m){b.disabled=false;if(m)l.textContent=m;}"
            "function fail(){end('Scan impossible, r\u00e9essayez.');}"
            "function show(n){l.textContent='';"
            "if(!n.length){end('Aucun r\u00e9seau visible.');return;}"
            "n.forEach(function(x){var e=document.createElement('div'),a=document.createElement('b'),"
            "c=document.createElement('span');e.className='net scan';a.textContent=x.ssid;"
            "c.textContent=x.rssi+' dBm, '+(x.open?'ouvert':'prot\u00e9g\u00e9');"
            "e.appendChild(a);e.appendChild(c);"
            "e.onclick=function(){document.getElementById('ssid').value=x.ssid;"
            "document.getElementById('pass').focus();};l.appendChild(e);});"
            "var p=document.createElement('p');p.textContent='Cliquez sur un r\u00e9seau pour remplir le champ SSID.';"
            "l.appendChild(p);end();}"
            "function poll(){fetch('/scan').then(function(r){return r.json();}).then(function(d){"
            "if(d.status=='done')show(d.networks);"
            "else if(d.status=='running'&&++t<15)setTimeout(poll,1000);"
            "else fail();}).catch(function(){if(++t<15)setTimeout(poll,1000);else fail();});}"
            "fetch('/scan',{method:'POST'}).then(function(){setTimeout(poll,1000);},"
            "function(){setTimeout(poll,1000);});}"
            "</script>"
            "</body></html>");
  server.send(200, "text/html", html);
}

void handleSave() {
  const String ssid = server.arg("ssid");
  const String pass = server.arg("pass");
  String html = pageHeader();
  if (ssid.length() < 1 || ssid.length() > 32) {
    html += F("<p>SSID invalide (1 &agrave; 32 caract&egrave;res).</p><p><a href='/'>Retour</a></p></body></html>");
    server.send(400, "text/html", html);
    return;
  }
  if (pass.length() != 0 && (pass.length() < 8 || pass.length() > 63)) {
    html += F("<p>Mot de passe invalide (vide, ou 8 &agrave; 63 caract&egrave;res).</p>"
              "<p><a href='/'>Retour</a></p></body></html>");
    server.send(400, "text/html", html);
    return;
  }
  const AddResult r = addNet(ssid, pass);
  if (r == AddResult::FULL) {
    html += F("<p>Liste pleine (");
    html += WIFI_MAX_NETWORKS;
    html += F(" r&eacute;seaux) : supprimez-en un d'abord.</p><p><a href='/'>Retour</a></p></body></html>");
    server.send(409, "text/html", html);
    return;
  }
  if (r == AddResult::ERROR) {
    html += F("<p>Erreur d'enregistrement.</p><p><a href='/'>Retour</a></p></body></html>");
    server.send(500, "text/html", html);
    return;
  }
  html += F("<p>R&eacute;seau <b>");
  html += htmlEscape(ssid);
  html += r == AddResult::ADDED ? F("</b> ajout&eacute;.") : F("</b> mis &agrave; jour.");
  html += F(" Recherche du r&eacute;seau enregistr&eacute; au meilleur signal... Si aucune "
            "connexion n'aboutit (15 s par r&eacute;seau essay&eacute;), le point d'acc&egrave;s <b>");
  html += htmlEscape(String(WIFI_AP_SSID));
  html += F("</b> reviendra.</p></body></html>");
  server.send(200, "text/html", html);
  // Laisse partir la réponse avant de couper la liaison (le point d'accès, par exemple).
  reconnectPending = true;
  reconnectAt = millis() + 1000;
}

void handleDelete() {
  const String ssid = server.arg("ssid");
  String html = pageHeader();
  loadNets();
  if (findNet(ssid) < 0) {
    html += F("<p>R&eacute;seau inconnu.</p><p><a href='/'>Retour</a></p></body></html>");
    server.send(404, "text/html", html);
    return;
  }
  if (!removeNet(ssid)) {
    html += F("<p>Erreur d'enregistrement.</p><p><a href='/'>Retour</a></p></body></html>");
    server.send(500, "text/html", html);
    return;
  }
  html += F("<p>R&eacute;seau <b>");
  html += htmlEscape(ssid);
  html += F("</b> supprim&eacute;.");
  if (state == State::STA && WiFi.SSID() == ssid)
    html += F(" La connexion en cours est conserv&eacute;e jusqu'au d&eacute;branchement de l'USB.");
  html += F("</p><p><a href='/'>Retour</a></p></body></html>");
  server.send(200, "text/html", html);
}

String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 4);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((uint8_t)c < 0x20) {
      static const char HEX_DIGITS[] = "0123456789abcdef";
      out += F("\\u00");
      out += HEX_DIGITS[(uint8_t)c >> 4];
      out += HEX_DIGITS[(uint8_t)c & 0x0F];
    } else {
      out += c;
    }
  }
  return out;
}

// Interface station retirée si elle n'a été ajoutée que pour le scan (le point d'accès reste).
void webScanRestoreMode() {
  if (webScanAddedSta) WiFi.enableSTA(false);
  webScanAddedSta = false;
}

void webScanFail() {
  WiFi.scanDelete();
  webScanRestoreMode();
  webScan = WebScan::ERROR;
}

// Résultat du scan (n réseaux) -> JSON : SSID visibles (masqués ignorés), un par nom (meilleur
// RSSI), triés par RSSI décroissant, au plus WIFI_WEB_SCAN_MAX. Résultat libéré ici.
void webScanBuild(int16_t n) {
  struct Item {
    String ssid;
    int32_t rssi;
    bool open;
  };
  Item items[WIFI_WEB_SCAN_MAX];
  uint8_t count = 0;
  for (int16_t j = 0; j < n; ++j) {
    const String ssid = WiFi.SSID(j);
    if (ssid.length() == 0) continue;
    const int32_t rssi = WiFi.RSSI(j);
    const bool open = WiFi.encryptionType(j) == WIFI_AUTH_OPEN;
    uint8_t k = 0;
    while (k < count && items[k].ssid != ssid) ++k;
    if (k == count) {
      if (count < WIFI_WEB_SCAN_MAX) {
        ++count;
      } else {   // liste pleine : remplace le plus faible s'il est moins bon
        k = 0;
        for (uint8_t m = 1; m < count; ++m)
          if (items[m].rssi < items[k].rssi) k = m;
        if (items[k].rssi >= rssi) continue;
      }
    } else if (items[k].rssi >= rssi) {
      continue;
    }
    items[k].ssid = ssid;
    items[k].rssi = rssi;
    items[k].open = open;
  }
  WiFi.scanDelete();
  webScanRestoreMode();
  for (uint8_t a = 1; a < count; ++a) {   // tri par insertion, RSSI décroissant
    uint8_t b = a;
    while (b > 0 && items[b - 1].rssi < items[b].rssi) {
      std::swap(items[b - 1], items[b]);
      --b;
    }
  }
  webScanJson = F("{\"status\":\"done\",\"networks\":[");
  for (uint8_t i = 0; i < count; ++i) {
    if (i) webScanJson += ',';
    webScanJson += F("{\"ssid\":\"");
    webScanJson += jsonEscape(items[i].ssid);
    webScanJson += F("\",\"rssi\":");
    webScanJson += items[i].rssi;
    webScanJson += F(",\"open\":");
    webScanJson += items[i].open ? F("true}") : F("false}");
  }
  webScanJson += F("]}");
  webScan = WebScan::DONE;
}

// À chaque tour de loop() (serveur actif) : suivi du scan web, sans attente.
void webScanPoll() {
  if (webScan != WebScan::RUNNING) return;
  const int16_t n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) {
    if (millis() - webScanStartAt >= WIFI_SCAN_TIMEOUT_MS) {
      esp_wifi_scan_stop();
      webScanFail();
    }
    return;
  }
  if (n < 0) webScanFail();
  else webScanBuild(n);
}

void webScanReset() {
  if (webScan == WebScan::RUNNING) esp_wifi_scan_stop();
  if (webScan == WebScan::RUNNING || webScan == WebScan::DONE) WiFi.scanDelete();
  webScanAddedSta = false;         // la radio va être arrêtée : mode non restauré
  webScan = WebScan::IDLE;
  webScanJson = String();
}

void sendJson(int code, const String& json) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", json);
}

void handleScanStart() {
  if (webScan != WebScan::RUNNING) {
    webScanJson = String();
    webScanAddedSta = (WiFi.getMode() & WIFI_MODE_STA) == 0;   // point d'accès seul
    if (WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING) {   // asynchrone : suivi par webScanPoll()
      webScan = WebScan::RUNNING;
      webScanStartAt = millis();
    } else {
      webScanFail();
    }
  }
  sendJson(webScan == WebScan::RUNNING ? 202 : 500,
           webScan == WebScan::RUNNING ? F("{\"status\":\"running\"}") : F("{\"status\":\"error\"}"));
}

void handleScanPoll() {
  switch (webScan) {
    case WebScan::RUNNING:
      sendJson(200, F("{\"status\":\"running\"}"));
      break;
    case WebScan::DONE:
      sendJson(200, webScanJson);
      webScanJson = String();       // rendu une seule fois
      webScan = WebScan::IDLE;
      break;
    case WebScan::ERROR:
      sendJson(200, F("{\"status\":\"error\"}"));
      webScan = WebScan::IDLE;
      break;
    case WebScan::IDLE:
      sendJson(200, F("{\"status\":\"idle\"}"));
      break;
  }
}

void handleNotFound() {
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

void serverStart() {
  if (!handlersSet) {
    server.on("/", HTTP_GET, handleRoot);
    server.on("/save", HTTP_POST, handleSave);
    server.on("/delete", HTTP_POST, handleDelete);
    server.on("/scan", HTTP_POST, handleScanStart);
    server.on("/scan", HTTP_GET, handleScanPoll);
    server.onNotFound(handleNotFound);
    server.enableDelay(false);   // pas de delay(1) dans handleClient() : cadence de loop() inchangée
    handlersSet = true;
  }
  server.begin();
  serverOn = true;
}

void serverStop() {
  if (!serverOn) return;
  server.stop();
  serverOn = false;
  webScanReset();                  // scan web abandonné, résultat libéré
}

// ---- Radio ----
void startAp() {
  WiFi.mode(WIFI_AP);
  if (WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS)) {
    serverStart();
    state = State::AP;
  } else {
    WiFi.mode(WIFI_OFF);
    state = State::OFF;
  }
}

// Résultat du scan (n réseaux vus) -> candidats : réseaux enregistrés visibles, meilleur RSSI
// de chaque SSID (plusieurs points d'accès possibles), triés par RSSI décroissant (à égalité,
// ordre de la liste). Le résultat du scan est libéré ici.
void buildCandidates(int16_t n) {
  candCount = 0;
  candNext = 0;
  for (int16_t j = 0; j < n; ++j) {
    const int found = findNet(WiFi.SSID(j));
    if (found < 0) continue;
    const uint8_t i = (uint8_t)found;
    const int32_t rssi = WiFi.RSSI(j);
    uint8_t c = 0;
    while (c < candCount && cands[c].net != i) ++c;
    if (c == candCount) {
      cands[candCount].net = i;
      cands[candCount].rssi = rssi;
      ++candCount;
    } else if (rssi > cands[c].rssi) {
      cands[c].rssi = rssi;
    }
  }
  WiFi.scanDelete();
  for (uint8_t a = 1; a < candCount; ++a) {   // tri par insertion (stable), au plus 5 éléments
    const Cand k = cands[a];
    uint8_t b = a;
    while (b > 0 && (cands[b - 1].rssi < k.rssi ||
                     (cands[b - 1].rssi == k.rssi && cands[b - 1].net > k.net))) {
      cands[b] = cands[b - 1];
      --b;
    }
    cands[b] = k;
  }
}

// Connexion au candidat suivant (non bloquant). false : plus aucun candidat.
bool connectNext() {
  while (candNext < candCount) {
    const uint8_t i = cands[candNext++].net;
    if (i >= netCount) continue;   // liste modifiée depuis le scan (ne devrait pas arriver)
    const Net& net = nets[i];
    WiFi.begin(net.ssid.c_str(), net.pass.length() ? net.pass.c_str() : nullptr);   // non bloquant
    connectStartAt = millis();
    state = State::CONNECTING;
    return true;
  }
  return false;
}

void scanAbort() {
  if (state == State::SCANNING) esp_wifi_scan_stop();
  WiFi.scanDelete();
  candCount = 0;
  candNext = 0;
}

void startSta() {
  loadNets();
  WiFi.persistent(false);          // identifiants gérés ici (NVS "wifi"), pas par le pilote
  if (netCount == 0) {
    startAp();
    return;
  }
  WiFi.setHostname(WIFI_HOSTNAME);
  WiFi.mode(WIFI_STA);
  if (WiFi.scanNetworks(true) != WIFI_SCAN_RUNNING) {   // asynchrone : suivi dans loop()
    WiFi.scanDelete();
    startAp();
    return;
  }
  scanStartAt = millis();
  state = State::SCANNING;
}

void radioOff() {
  serverStop();
  scanAbort();                     // scan en cours arrêté, résultat libéré
  const wifi_mode_t m = WiFi.getMode();
  if (m & WIFI_MODE_AP) WiFi.softAPdisconnect(false);
  if (m & WIFI_MODE_STA) WiFi.disconnect(true, false, 0);
  WiFi.mode(WIFI_OFF);             // esp_wifi_stop() + esp_wifi_deinit() (pilote arrêté)
  state = State::OFF;
  reconnectPending = false;
  ntpPending = false;              // requête abandonnée : refaite à la prochaine connexion
}

// Lecture filtrée de l'AXP192 ; renvoie true quand l'état retenu change.
bool pollUsb() {
  const uint32_t now = millis();
  if (polled && now - lastPollAt < WIFI_USB_POLL_MS) return false;
  polled = true;
  lastPollAt = now;
  Usb s;
  if (!power::pmuAvailable()) s = Usb::NO_PMU;
  else s = power::isUsbPresent() ? Usb::PRESENT : Usb::ABSENT;
  if (s == lastSample) {
    if (sameCount < 255) ++sameCount;
  } else {
    lastSample = s;
    sameCount = 1;
  }
  if (sameCount >= WIFI_USB_STABLE_READS && s != stableUsb) {
    stableUsb = s;
    return true;
  }
  return false;
}

// Lecture filtrée du niveau de batterie, seulement en mode WIFI_SET_ON ; renvoie true quand
// battState change. Hystérésis : WEAK à <= WIFI_FORCE_BATT_MIN_PCT, OK à >= WIFI_FORCE_BATT_RESUME_PCT ;
// entre les deux, état inchangé. Nombre de lectures de suite exigé : WIFI_FORCE_BATT_FIRST_READS
// depuis UNKNOWN, WIFI_FORCE_BATT_OFF_READS pour couper, WIFI_FORCE_BATT_ON_READS pour repartir.
bool pollBattery() {
  if (storage::d.wifiMode != WIFI_SET_ON) {
    const bool changed = battState != Batt::UNKNOWN;
    battState = Batt::UNKNOWN;     // mode ON choisi plus tard : nouvelle 1re décision
    battCount = 0;
    battPolled = false;
    return changed;
  }
  const uint32_t now = millis();
  if (battPolled && now - battPollAt < WIFI_FORCE_BATT_POLL_MS) return false;
  battPolled = true;
  battPollAt = now;
  const int pct = power::batteryLevel();   // -1 : illisible -> traité comme batterie faible
  bool high;
  if (pct >= WIFI_FORCE_BATT_RESUME_PCT) high = true;
  else if (pct <= WIFI_FORCE_BATT_MIN_PCT) high = false;
  else high = battState == Batt::OK;       // zone d'hystérésis (21..24 % avec 20 / 25 %)
  const Batt target = high ? Batt::OK : Batt::WEAK;
  if (target == battState) { battCount = 0; return false; }
  if (battCount == 0 || high != battLastHigh) { battLastHigh = high; battCount = 0; }
  if (battCount < 255) ++battCount;
  const uint8_t need = battState == Batt::UNKNOWN ? WIFI_FORCE_BATT_FIRST_READS
                       : high                      ? WIFI_FORCE_BATT_ON_READS
                                                   : WIFI_FORCE_BATT_OFF_READS;
  if (battCount < need) return false;
  battState = target;
  battCount = 0;
  return true;
}
}  // namespace

void loop() {
  if (!WIFI_ENABLED) return;
  rtcWritePoll();

  // Décision prise seulement quand l'état USB retenu, l'état batterie retenu ou le mode
  // WIFI MODE change (comme avant : pas de nouvelle tentative en boucle si startAp() échoue).
  // Changement de mode : décision au tour suivant la page des réglages (OFF : radio coupée
  // aussitôt ; AUTO / ON : allumée ou coupée selon l'USB et, en ON, la batterie).
  const bool usbChanged = pollUsb();
  const bool battChanged = pollBattery();   // filtre de batterie lu seulement en mode ON
  const uint8_t mode = storage::d.wifiMode;
  const bool modeChanged = mode != modeShown;
  modeShown = mode;
  if (usbChanged || battChanged || modeChanged) {
    // Radio voulue : mode OFF -> jamais ; AUTO -> USB présent (comportement d'origine) ;
    // ON -> USB présent ou batterie OK. Sinon (USB absent / inconnu / AXP192 illisible) : coupée.
    const bool usb = stableUsb == Usb::PRESENT;
    const bool want = mode == WIFI_SET_OFF ? false
                      : mode == WIFI_SET_ON  ? (usb || battState == Batt::OK)
                                              : usb;
    if (want) {
      if (state == State::OFF) startSta();
    } else if (state != State::OFF) {
      radioOff();
    }
  }
  if (state == State::OFF) return;

  if (reconnectPending && (int32_t)(millis() - reconnectAt) >= 0) {
    radioOff();                    // repart de zéro (point d'accès ou connexion précédente)
    startSta();
    if (state == State::OFF) return;
  }

  switch (state) {
    case State::SCANNING: {
      const int16_t n = WiFi.scanComplete();
      if (n == WIFI_SCAN_RUNNING) {
        if (millis() - scanStartAt >= WIFI_SCAN_TIMEOUT_MS) {
          scanAbort();
          startAp();
        }
        break;
      }
      buildCandidates(n > 0 ? n : 0);   // n < 0 : scan en échec, aucun candidat
      if (!connectNext()) startAp();     // aucun réseau enregistré visible
      break;
    }
    case State::CONNECTING:
      if (WiFi.status() == WL_CONNECTED) {
        serverStart();
        staLinkUp = true;
        state = State::STA;
        ntpNextAt = millis();      // synchronisation NTP à chaque nouvelle connexion
        ntpPoll();
      } else if (millis() - connectStartAt >= WIFI_CONNECT_TIMEOUT_MS) {
        WiFi.disconnect(false, false, 0);
        if (!connectNext()) startAp();   // réseau suivant par signal décroissant, sinon AP
      }
      break;
    case State::STA: {
      // Le pilote se reconnecte seul (autoReconnect) ; on ne fait que suivre l'état de la liaison.
      const bool up = WiFi.status() == WL_CONNECTED;
      staLinkUp = up;
      // NTP seulement liaison active ; liaison perdue : requête abandonnée après le délai max.
      if (up) ntpPoll();
      else if (ntpPending && millis() - ntpStartAt >= NTP_TIMEOUT_MS) ntpFail();
      server.handleClient();
      webScanPoll();
      break;
    }
    case State::AP:
      server.handleClient();
      webScanPoll();
      break;
    case State::OFF:
      break;
  }
}

bool active() { return state != State::OFF; }
bool staConnected() { return state == State::STA && staLinkUp; }
bool apActive() { return state == State::AP; }
bool staIp(uint8_t ip[4]) {
  if (!staConnected()) return false;
  const IPAddress a = WiFi.localIP();
  for (int i = 0; i < 4; ++i) ip[i] = a[i];
  return true;
}
bool staSsid(char* out, size_t n) {
  if (!out || n == 0 || !staConnected()) return false;
  const String s = WiFi.SSID();
  const size_t len = s.length() < n - 1 ? s.length() : n - 1;
  memcpy(out, s.c_str(), len);
  out[len] = 0;
  return true;
}

void timezoneChanged() {
  if (!WIFI_ENABLED || !NTP_ENABLED) return;
  if (ntpSynced) {
    // L'heure système (UTC) est connue : RTC réécrite à la minute suivante avec le nouveau
    // décalage, même radio coupée (rtcWritePoll() est appelée à chaque tour de loop()).
    struct tm t;
    localNow(t);
    rtcWritePending = true;
    rtcWriteMinute = t.tm_min;
  } else if (state == State::STA && staLinkUp && !ntpPending) {
    ntpNextAt = millis();          // connecté mais jamais synchronisé : nouvelle requête tout de suite
  }
}
}  // namespace wifi_config
