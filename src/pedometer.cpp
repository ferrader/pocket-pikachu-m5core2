#include "pedometer.h"
#include <M5Unified.h>
#include <math.h>
#include "config.h"

namespace pedometer {
namespace {
bool ok = false, firstRead = true;
uint32_t lastSample = 0, lastStep = 0;
uint32_t period = IMU_PERIOD_MS;   // V8 : cadence courante
}

void begin() { ok = M5.Imu.isEnabled(); }
bool available() { return ok; }
void setSlow(bool slow) { period = slow ? ECO_IMU_SLEEP_PERIOD_MS : IMU_PERIOD_MS; }

uint32_t msUntilNextSample() {
  if (!ok) return UINT32_MAX;
  uint32_t dt = millis() - lastSample;
  return dt >= period ? 0 : period - dt;
}

bool poll() {
  if (!ok) return false;
  uint32_t now = millis();
  if (now - lastSample < period) return false;
  lastSample = now;
  float ax, ay, az;
  if (!M5.Imu.getAccel(&ax, &ay, &az)) return false;   // en g
  if (firstRead) { firstRead = false; return false; }  // comme l'original : 1re lecture ignorée
  float userForce = fabsf(sqrtf(ax * ax + ay * ay + az * az) - 1.0f);
  if (userForce > STEP_THRESHOLD_G && now - lastStep > STEP_DELAY_MS) {
    lastStep = now;
    return true;
  }
  return false;
}
}  // namespace pedometer
