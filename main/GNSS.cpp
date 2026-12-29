#include "GNSS.h"
#include "ClockSync.h"
#include "Debug.h"
#include "FOTA.h"
#include "Flash.h"
#include "GPRS.h"
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <math.h>
#include <stdlib.h>

#ifndef LED_PIN
#define LED_PIN 2
#endif

extern TinyGsm modem;
extern PubSubClient mqtt;
extern Preferences preferences;
extern uint en_modem;
extern uint en_gps;
extern bool TINY_GSM_USE_GPRS;
extern bool TINY_GSM_USE_WIFI;
extern bool faseGPS;
extern bool isModemReady;
extern bool isModemConnected;
extern bool isGprsActive;
extern unsigned long lastGprsConnectAttempt;
extern unsigned long lastReconnectAttempt;
extern unsigned long mqttUltimaConexionOK;
extern String ultimaLat;
extern String ultimaLon;

enum GpsState : uint8_t {
  GPS_STATE_IDLE = 0,
  GPS_STATE_ACQUIRING,
  GPS_STATE_COOLDOWN
};

static GpsState gpsState = GPS_STATE_IDLE;
static bool gpsBootSession = false;
static bool gpsBootDone = false;
static bool gpsPausedGprs = false;
static bool gpsManualPending = false;
static unsigned long gpsManualRequestedAt = 0;

static unsigned long gpsSessionStartMs = 0;
static unsigned long gpsLastPollMs = 0;
static unsigned long gpsCooldownStartMs = 0;
static unsigned long gpsLastBlinkMs = 0;
static unsigned long gpsLastAttemptEndMs = 0;

static uint32_t gpsTimeoutSec = GPS_TIMEOUT_DEF_SEC;
static uint32_t gpsRetryIntervalSec = 0;

static String gpsCoordSource = "N/A";
static String gpsLastOutcome = "N/A";
static int gpsLastVsat = 0;
static int gpsLastUsat = 0;
static float gpsLastHdop = -1.0f;

// Mejor candidato valido temporal mientras refina dentro de la ventana
static bool gpsCandValid = false;
static float gpsCandLat = 0.0f;
static float gpsCandLon = 0.0f;
static float gpsCandHdop = 999.0f;
static int gpsCandVsat = 0;
static int gpsCandUsat = 0;
static int gpsCandYear = 0, gpsCandMonth = 0, gpsCandDay = 0;
static int gpsCandHour = 0, gpsCandMin = 0, gpsCandSec = 0;

static bool parseCoordNumber(const String &raw, float minVal, float maxVal, float &out) {
  String s = raw;
  s.trim();
  if (s.length() == 0 || s.equalsIgnoreCase("N/A")) return false;
  char *endPtr = nullptr;
  float val = strtof(s.c_str(), &endPtr);
  if (endPtr == s.c_str() || *endPtr != '\0' || !isfinite(val)) return false;
  if (val < minVal || val > maxVal) return false;
  out = val;
  return true;
}

static bool isValidGpsCoords(float lat, float lon) {
  if (!isfinite(lat) || !isfinite(lon)) return false;
  if (lat < -90.0f || lat > 90.0f || lon < -180.0f || lon > 180.0f) return false;
  if (fabsf(lat) <= 0.0001f && fabsf(lon) <= 0.0001f) return false;
  return true;
}

void enableGPS(void) {
  // Alimentacion de antena GNSS en LilyGO T-SIM7000G
  modem.sendAT("+CGPIO=0,48,1,1");
  if (modem.waitResponse(3000L) != 1) {
    DVL_PRINTLN("[GPS] ADVERTENCIA: Set GPS Power HIGH fallo.");
  }
  // Multi-constelacion: GPS + GLONASS + BeiDou (reduce TTFF)
  modem.sendAT("+CGNSMOD=1,1,1,0");
  if (modem.waitResponse(2000L) != 1) {
    DVL_PRINTLN("[GPS] ADVERTENCIA: No se pudo configurar CGNSMOD multi-constelacion.");
  }
  modem.enableGPS();
}

void disableGPS(void) {
  modem.sendAT("+CGPIO=0,48,1,0");
  if (modem.waitResponse(3000L) != 1) {
    DVL_PRINTLN("[GPS] ADVERTENCIA: Set GPS Power LOW fallo.");
  }
  modem.disableGPS();
}

void gpsLoadConfig() {
  if (preferences.begin("gps_cfg", true)) {
    uint32_t t = preferences.getUInt("timeout", GPS_TIMEOUT_DEF_SEC);
    uint32_t r = preferences.getUInt("retry", 0);
    preferences.end();

    if (t >= GPS_TIMEOUT_MIN_SEC && t <= GPS_TIMEOUT_MAX_SEC) {
      gpsTimeoutSec = t;
    } else {
      gpsTimeoutSec = GPS_TIMEOUT_DEF_SEC;
    }
    if (r == 0 || (r >= GPS_RETRY_MIN_SEC && r <= GPS_RETRY_MAX_SEC)) {
      gpsRetryIntervalSec = r;
    } else {
      gpsRetryIntervalSec = 0;
    }
  }

  gpsCoordSource = leer_de_flash("src", "N/A");
  if (gpsCoordSource != "GPS" && gpsCoordSource != "MANUAL") {
    gpsCoordSource = gpsHasValidSavedCoords() ? "MANUAL" : "N/A";
  }
  gpsLastAttemptEndMs = millis();

  DVL_PRINTF("[GPS] Config cargada: EN_GPS=%u | TIMEOUT=%us | REINTENTO=%us | ORIGEN=%s\n",
             en_gps, (unsigned)gpsTimeoutSec, (unsigned)gpsRetryIntervalSec,
             gpsCoordSource.c_str());
}

bool gpsSetTiming(uint32_t timeoutSec, uint32_t retrySec, bool updateRetry) {
  if (timeoutSec < GPS_TIMEOUT_MIN_SEC || timeoutSec > GPS_TIMEOUT_MAX_SEC) {
    return false;
  }
  if (updateRetry && retrySec != 0 &&
      (retrySec < GPS_RETRY_MIN_SEC || retrySec > GPS_RETRY_MAX_SEC)) {
    return false;
  }

  uint32_t newRetry = updateRetry ? retrySec : gpsRetryIntervalSec;
  if (!preferences.begin("gps_cfg", false)) {
    return false;
  }
  preferences.putUInt("timeout", timeoutSec);
  if (updateRetry) {
    preferences.putUInt("retry", newRetry);
  }
  preferences.end();

  gpsTimeoutSec = timeoutSec;
  gpsRetryIntervalSec = newRetry;
  gpsLastAttemptEndMs = millis();
  return true;
}

uint32_t gpsGetTimeoutSec() {
  return gpsTimeoutSec;
}

uint32_t gpsGetRetryIntervalSec() {
  return gpsRetryIntervalSec;
}

void gpsSetCoordSource(const String &src) {
  gpsCoordSource = src;
  guardar_en_flash("src", src);
}

bool gpsHasValidSavedCoords() {
  float lat = 0.0f, lon = 0.0f;
  return parseCoordNumber(ultimaLat, -90.0f, 90.0f, lat) &&
         parseCoordNumber(ultimaLon, -180.0f, 180.0f, lon) &&
         isValidGpsCoords(lat, lon);
}

bool gpsIsBusy() {
  return gpsState != GPS_STATE_IDLE;
}

bool gpsIsUsingModem() {
  return gpsState != GPS_STATE_IDLE;
}

bool gpsBootCompleted() {
  return gpsBootDone;
}

void gpsMarkBootSkipped() {
  gpsBootDone = true;
  gpsLastOutcome = "OMITIDO";
  gpsLastAttemptEndMs = millis();
}

static void aceptarFix(float lat, float lon, int vsat, int usat, float hdop,
                       int yr, int mo, int dy, int hr, int mi, int sc,
                       bool esFallback) {
  setClockFromGpsUtc(yr, mo, dy, hr, mi, sc);
  String nuevaLat = String(lat, 6);
  String nuevaLon = String(lon, 6);
  ultimaLat = nuevaLat;
  ultimaLon = nuevaLon;
  guardar_en_flash("lat", nuevaLat);
  guardar_en_flash("lon", nuevaLon);
  gpsSetCoordSource("GPS");

  gpsLastVsat = vsat;
  gpsLastUsat = usat;
  gpsLastHdop = (hdop > 0.0f && hdop < 99.0f) ? hdop : -1.0f;
  gpsLastOutcome = "FIX_OK";

  DVL_PRINTF("[GPS] FIX %s: LAT=%s LON=%s | SAT=%d/%d | HDOP=%.2f\n",
             esFallback ? "(mejor candidato)" : "conseguido",
             ultimaLat.c_str(), ultimaLon.c_str(),
             gpsLastUsat, gpsLastVsat,
             gpsLastHdop > 0.0f ? gpsLastHdop : 0.0f);
}

static void cerrarSesionGps() {
  disableGPS();
  gpsCandValid = false;
  gpsState = GPS_STATE_COOLDOWN;
  gpsCooldownStartMs = millis();
}

bool gpsStartSession(bool isBoot) {
  if (gpsState != GPS_STATE_IDLE || !en_modem) {
    return false;
  }

  gpsBootSession = isBoot;
  gpsCandValid = false;
  gpsCandHdop = 999.0f;
  gpsLastOutcome = "BUSCANDO";
  gpsPausedGprs = false;

  // En reintentos o fix manual, solo pausamos GPRS/MQTT si celular es el transporte activo
  if (!isBoot && TINY_GSM_USE_GPRS && !TINY_GSM_USE_WIFI) {
    gpsPausedGprs = true;
    DVL_PRINTLN("[GPS] Pausando sesion celular/MQTT para adquisicion GNSS (reportes se guardaran en Flash)...");
    if (mqtt.connected()) {
      mqtt.disconnect();
    }
    if (isGprsActive || modem.isGprsConnected()) {
      modem.gprsDisconnect();
    }
    isGprsActive = false;
    isModemConnected = false;
    clockModemReset();
    mqttUltimaConexionOK = millis();
  } else if (!isBoot) {
    DVL_PRINTLN("[GPS] Iniciando adquisicion GNSS en paralelo con WiFi...");
  } else {
    DVL_PRINTF("[GPS] Iniciando busqueda GNSS no bloqueante (timeout: %us)...\n",
               (unsigned)gpsTimeoutSec);
  }

  enableGPS();
  gpsSessionStartMs = millis();
  gpsLastPollMs = 0; // Primer sondeo inmediato
  gpsLastBlinkMs = millis();
  gpsState = GPS_STATE_ACQUIRING;
  return true;
}

bool gpsRequestManualFix(String *outErr) {
  if (!en_modem) {
    if (outErr) *outErr = "Modem deshabilitado (EN_MODEM=0)";
    return false;
  }
  if (FOTA.isBusy()) {
    if (outErr) *outErr = "FOTA en curso";
    return false;
  }
  if (gpsIsBusy() || gpsManualPending) {
    if (outErr) *outErr = "Adquisicion GPS ya en curso";
    return false;
  }
  gpsManualPending = true;
  gpsManualRequestedAt = millis();
  return true;
}

void gpsLoop() {
  unsigned long now = millis();

  // 1. Adquisicion activa a 1 Hz (no bloqueante)
  if (gpsState == GPS_STATE_ACQUIRING) {
    if (gpsPausedGprs) {
      mqttUltimaConexionOK = now; // Evita reinicio falso por MQTT_TIMEOUT
    }

    if (!mqtt.connected() && now - gpsLastBlinkMs >= 300UL) {
      digitalWrite(LED_PIN, !digitalRead(LED_PIN));
      gpsLastBlinkMs = now;
    }

    if (gpsLastPollMs == 0 || now - gpsLastPollMs >= 1000UL) {
      gpsLastPollMs = now;

      float lat = 0.0f, lon = 0.0f, speed = 0.0f, alt = 0.0f, hdop = 0.0f;
      int vsat = 0, usat = 0;
      int yr = 0, mo = 0, dy = 0, hr = 0, mi = 0, sc = 0;

      if (modem.getGPS(&lat, &lon, &speed, &alt, &vsat, &usat, &hdop,
                       &yr, &mo, &dy, &hr, &mi, &sc)) {
        if (isValidGpsCoords(lat, lon)) {
          bool hdopValid = (hdop > 0.0f && hdop < 99.0f);
          int vsatClean = (vsat > 0 && vsat < 100) ? vsat : 0;
          int usatClean = (usat > 0 && usat < 100) ? usat : 0;

          bool calidadOk = (hdopValid && hdop <= 5.0f) ||
                           (!hdopValid && usatClean >= 4);
          if (calidadOk) {
            aceptarFix(lat, lon, vsatClean, usatClean, hdop,
                       yr, mo, dy, hr, mi, sc, false);
            cerrarSesionGps();
            return;
          }

          // Guardar mejor candidato valido mientras sigue refinando
          float candScore = hdopValid ? hdop : 98.0f;
          if (!gpsCandValid || candScore < gpsCandHdop) {
            gpsCandValid = true;
            gpsCandLat = lat;
            gpsCandLon = lon;
            gpsCandHdop = candScore;
            gpsCandVsat = vsatClean;
            gpsCandUsat = usatClean;
            gpsCandYear = yr;
            gpsCandMonth = mo;
            gpsCandDay = dy;
            gpsCandHour = hr;
            gpsCandMin = mi;
            gpsCandSec = sc;
            DVL_PRINTF("[GPS] Candidato parcial (HDOP=%.2f, SAT=%d/%d), refinando...\n",
                       hdopValid ? hdop : 0.0f, usatClean, vsatClean);
          }
        }
      }
    }

    if (now - gpsSessionStartMs >= (unsigned long)gpsTimeoutSec * 1000UL) {
      if (gpsCandValid) {
        aceptarFix(gpsCandLat, gpsCandLon, gpsCandVsat, gpsCandUsat,
                   gpsCandHdop, gpsCandYear, gpsCandMonth, gpsCandDay,
                   gpsCandHour, gpsCandMin, gpsCandSec, true);
      } else {
        gpsLastOutcome = "TIMEOUT";
        DVL_PRINTF("[GPS] Timeout (%us) sin fix GNSS valido.\n", (unsigned)gpsTimeoutSec);
      }
      cerrarSesionGps();
    }
    return;
  }

  // 2. Espera no bloqueante de estabilizacion tras disableGPS() (500 ms)
  if (gpsState == GPS_STATE_COOLDOWN) {
    if (gpsPausedGprs) {
      mqttUltimaConexionOK = now;
    }
    if (now - gpsCooldownStartMs >= 500UL) {
      gpsState = GPS_STATE_IDLE;
      gpsLastAttemptEndMs = now;

      if (gpsBootSession) {
        gpsBootSession = false;
        gpsBootDone = true;
      }

      if (gpsPausedGprs) {
        gpsPausedGprs = false;
        forceModemTechReconfig();
        lastGprsConnectAttempt = 0;
        lastReconnectAttempt = 0;
        mqttUltimaConexionOK = now;
        DVL_PRINTLN("[GPS] Adquisicion finalizada. Reanudando red celular y vaciado de cola Flash...");
      }
    }
    return;
  }

  // 3. Disparos pendientes en IDLE (solo tras terminar fase boot y sin FOTA activa)
  if (faseGPS || !en_modem || !isModemReady || FOTA.isBusy()) {
    return;
  }

  if (gpsManualPending && (now - gpsManualRequestedAt >= 150UL)) {
    gpsManualPending = false;
    gpsStartSession(false);
    return;
  }

  if (gpsRetryIntervalSec > 0) {
    bool debeReintentar = (en_gps == 1) || (en_gps == 2 && !gpsHasValidSavedCoords());
    if (debeReintentar &&
        (now - gpsLastAttemptEndMs >= (unsigned long)gpsRetryIntervalSec * 1000UL)) {
      DVL_PRINTF("[GPS] Ejecutando reintento periodico GNSS (cada %us)...\n",
                 (unsigned)gpsRetryIntervalSec);
      gpsStartSession(false);
    }
  }
}

String gpsGetStatusString() {
  const char *estado = (gpsState == GPS_STATE_ACQUIRING) ? "BUSCANDO" :
                       (gpsState == GPS_STATE_COOLDOWN) ? "COOLDOWN" : "IDLE";

  String prox = "OFF";
  if (gpsRetryIntervalSec > 0 &&
      (en_gps == 1 || (en_gps == 2 && !gpsHasValidSavedCoords()))) {
    unsigned long elapsedS = (millis() - gpsLastAttemptEndMs) / 1000UL;
    unsigned long remS = (elapsedS >= gpsRetryIntervalSec)
                             ? 0UL
                             : (gpsRetryIntervalSec - elapsedS);
    prox = String(remS) + "s";
  }

  String hdopStr = (gpsLastHdop > 0.0f) ? String(gpsLastHdop, 2) : "N/A";
  return "EN_GPS=" + String(en_gps) +
         " | ESTADO=" + String(estado) +
         " | ULTIMO=" + gpsLastOutcome +
         " | ORIGEN=" + gpsCoordSource +
         " | LAT=" + ultimaLat +
         " | LON=" + ultimaLon +
         " | SAT=" + String(gpsLastUsat) + "/" + String(gpsLastVsat) +
         " | HDOP=" + hdopStr +
         " | TIMEOUT=" + String(gpsTimeoutSec) + "s" +
         " | REINTENTO=" + String(gpsRetryIntervalSec) + "s" +
         " | PROX_REINTENTO=" + prox;
}
