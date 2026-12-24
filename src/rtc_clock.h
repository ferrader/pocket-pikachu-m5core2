#pragma once
#include <stdint.h>

namespace rtc {
void begin();                 // détecte et lit le RTC (5 essais) ; heure par défaut si invalide
bool wasInvalid();            // vrai si le RTC n'était pas réglé au démarrage
void loop();                  // rafraîchit le cache (1 lecture I2C / s)
uint32_t epoch();             // secondes depuis 1970 (heure locale)
uint8_t hour();
uint8_t minute();
uint32_t day();               // epoch / 86400
void setTime(uint8_t h, uint8_t m);
// Règle date ET heure (secondes à 0) : year 2024..2099, month 1..12, day 1..jours du mois.
void setDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t h, uint8_t m);
uint8_t daysInMonth(uint16_t year, uint8_t month);   // 28..31 (années bissextiles gérées)
}
