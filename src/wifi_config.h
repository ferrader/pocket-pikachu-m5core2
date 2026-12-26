#pragma once
#include <stddef.h>
#include <stdint.h>

// Wi-Fi de configuration piloté par la présence de l'USB et le mode de la page WIFI MODE
// (voir les constantes WIFI_* de config.h).
//
// Machine d'états non bloquante (millis()), appelée à chaque tour de loop() :
//  - toutes les WIFI_USB_POLL_MS : lecture de l'AXP192 (power::pmuAvailable() puis
//    power::isUsbPresent()). Un changement n'est retenu qu'après WIFI_USB_STABLE_READS
//    lectures identiques de suite ;
//  - USB présent : scan asynchrone (WiFi.scanNetworks(true), suivi par WiFi.scanComplete(),
//    au plus WIFI_SCAN_TIMEOUT_MS, résultat libéré par WiFi.scanDelete()). Seuls les réseaux
//    enregistrés en NVS (Preferences, espace "wifi", au plus WIFI_MAX_NETWORKS) présents dans
//    le scan sont retenus, triés par RSSI décroissant (meilleur point d'accès de chaque SSID).
//    Connexion au premier, au plus WIFI_CONNECT_TIMEOUT_MS, puis au suivant en cas d'échec.
//    Réussite : page web de configuration sur l'adresse IP obtenue. Aucun réseau enregistré
//    visible ou tous en échec (ou rien d'enregistré) : point d'accès WIFI_AP_SSID /
//    WIFI_AP_PASS et même page sur http://192.168.4.1/ ;
//  - mode de la page WIFI MODE des réglages (storage::d.wifiMode, clé NVS "wfMode",
//    constantes WIFI_SET_* de config.h) :
//      AUTO (défaut) : comportement USB décrit ici ;
//      OFF : radio jamais démarrée, même USB présent (ni scan, ni connexion, ni NTP, ni point
//            d'accès) ; passage à OFF : radio coupée au tour suivant de loop() ;
//      ON : même démarrage que sur USB, mais aussi sur batterie, tant que power::batteryLevel()
//           > WIFI_FORCE_BATT_MIN_PCT (niveau lu seulement dans ce mode).
//    Niveau <= WIFI_FORCE_BATT_MIN_PCT ou illisible : radio coupée comme ci-dessous ; redémarrage
//    automatique à >= WIFI_FORCE_BATT_RESUME_PCT. Niveau filtré (constantes WIFI_FORCE_BATT_* de
//    config.h) pour ne pas couper / relancer en boucle autour du seuil. USB présent : Wi-Fi
//    allumé quel que soit le niveau ;
//  - mode OFF, USB absent (mode AUTO, ou ON avec batterie faible) ou AXP192 illisible :
//    serveur arrêté, Wi-Fi déconnecté, radio et pilote arrêtés (WiFi.mode(WIFI_OFF) fait esp_wifi_stop() + esp_wifi_deinit()).
//  - Page web : liste des réseaux enregistrés, ajout (SSID déjà connu : mot de passe remplacé)
//    et suppression. Après un ajout : identifiants écrits en NVS, puis nouveau scan et
//    nouvelle tentative de connexion (sans redémarrer la carte). Une suppression ne coupe pas
//    la connexion en cours.
//  - Mode station connecté : synchronisation NTP de la RTC (UTC + décalage de la page TIMEZONE,
//    storage::d.tzOffset ; constantes NTP_* et TZ_OFFSET_* de config.h) à chaque connexion puis
//    une fois par jour, non bloquante ; jamais en point d'accès.
namespace wifi_config {
void loop();            // à appeler à chaque tour de loop() (ne bloque pas)
bool active();          // radio allumée (connexion en cours, connecté ou point d'accès)
bool staConnected();    // lecture seule : connecté à un réseau en mode station (ni AP, ni scan)
bool apActive();        // lecture seule : point d'accès de configuration actif (State::AP)
// Lecture seule : adresse IP station (WiFi.localIP()) dans ip[0..3] et true si staConnected() ;
// sinon false (ip inchangé).
bool staIp(uint8_t ip[4]);
// Lecture seule : SSID du réseau station (WiFi.SSID()) copié dans out (au plus n - 1 octets,
// toujours terminé par '\0') et true si staConnected() (State::STA et liaison active) ;
// sinon false (out inchangé). n == 0 ou out nul : false.
bool staSsid(char* out, size_t n);
// À appeler après un changement de storage::d.tzOffset (page TIMEZONE). Heure déjà reçue par NTP
// depuis le démarrage : RTC réécrite au début de la minute suivante avec le nouveau décalage ;
// sinon le décalage sera appliqué à la prochaine synchronisation (immédiate si connecté).
void timezoneChanged();
}
