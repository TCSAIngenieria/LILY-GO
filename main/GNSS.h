#ifndef GNSS_H
#define GNSS_H

#define TINY_GSM_MODEM_SIM7000

#include <Arduino.h>
#include <TinyGsmClient.h>

#define GPS_TIMEOUT_MIN_SEC   30U
#define GPS_TIMEOUT_MAX_SEC   180U
#define GPS_TIMEOUT_DEF_SEC   60U
#define GPS_RETRY_MIN_SEC     300U
#define GPS_RETRY_MAX_SEC     604800U

void enableGPS(void);
void disableGPS(void);

// Configuracion y persistencia NVS
void gpsLoadConfig();
bool gpsSetTiming(uint32_t timeoutSec, uint32_t retrySec, bool updateRetry);
uint32_t gpsGetTimeoutSec();
uint32_t gpsGetRetryIntervalSec();
void gpsSetCoordSource(const String &src);
bool gpsHasValidSavedCoords();

// Maquina de estados no bloqueante (sondeo 1 Hz) y reintentos
bool gpsStartSession(bool isBoot);
void gpsLoop();
bool gpsIsBusy();
bool gpsIsUsingModem();
bool gpsBootCompleted();
void gpsMarkBootSkipped();
bool gpsRequestManualFix(String *outErr = nullptr);
String gpsGetStatusString();

#endif
