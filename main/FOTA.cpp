#include "FOTA.h"
#include "BLE_MOKO.h"
#include "Debug.h"
#include "GPRS.h"
#include "MQTT.h"
#include <ArduinoJson.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>              // Necesario para WiFi.status() y WL_CONNECTED
#include <WiFiClientSecure.h>  // Para conexion HTTPS y client.setInsecure()
#include "esp_system.h"
#include "esp_task_wdt.h"

FOTAClass FOTA;

static const int FOTA_PROGRESS_STEP = 5;
static bool updateStarted = false;  // Para evitar ejecuciones concurrentes
static bool fotaPending = false;
static String pendingFotaUrl = "";
static bool postBootChecked = false;

extern TinyGsm modem;
extern uint en_modem;
extern Preferences preferences;
extern String ident;
extern String topic1;
extern String versionado;
extern unsigned long mqttUltimaConexionOK;

struct FotaDownloadResult {
  bool ok = false;
  bool shouldRestart = false;
  String errorCode = "";
  String message = "";
  size_t written = 0;
  size_t total = 0;
  int progress = 0;
  unsigned long elapsedS = 0;
};

static bool publishFotaStatus(const char* status,
                              int progress,
                              size_t bytesWritten,
                              size_t bytesTotal,
                              const char* transport,
                              const String& url,
                              unsigned long elapsedS,
                              const char* errorCode = nullptr,
                              const String& message = "",
                              const String& fromVer = "",
                              const String& toVer = "",
                              bool allowReconnect = false) {
  if (!mqtt.connected()) {
    if (!allowReconnect) {
      return false;
    }
    if (!mqttConnect()) {
      return false;
    }
  }

  String baseTopic = topic1;
  if (baseTopic.length() == 0) {
    baseTopic = "DVL/LILY-GO/" + ident;
  }
  String topicStatus = baseTopic + "/FOTA/STATUS";
  topicStatus.toUpperCase();

  StaticJsonDocument<640> doc;
  doc["topic"] = topicStatus;
  doc["ident"] = ident;
  doc["status"] = status;
  doc["progress"] = progress;

  String fecha = printCurrentTime();
  if (fecha.length() > 0) {
    doc["date"] = fecha;
  }

  doc["from_version"] = (fromVer.length() > 0) ? fromVer : versionado;
  if (toVer.length() > 0) {
    doc["to_version"] = toVer;
  }
  if (transport != nullptr && strlen(transport) > 0) {
    doc["transport"] = transport;
  }
  if (bytesTotal > 0 || bytesWritten > 0) {
    doc["bytes_written"] = (unsigned long)bytesWritten;
    doc["bytes_total"] = (unsigned long)bytesTotal;
  }
  if (strcmp(status, "downloading") == 0 ||
      strcmp(status, "rebooting") == 0 ||
      strcmp(status, "error") == 0) {
    doc["elapsed_s"] = elapsedS;
  }
  if (url.length() > 0 &&
      (strcmp(status, "started") == 0 ||
       strcmp(status, "error") == 0 ||
       strcmp(status, "completed") == 0 ||
       strcmp(status, "rebooting") == 0)) {
    doc["url"] = url;
  }
  if (errorCode != nullptr && strlen(errorCode) > 0) {
    doc["error_code"] = errorCode;
  }
  if (message.length() > 0) {
    doc["message"] = message;
  }

  if (doc.overflowed()) {
    DVL_PRINTLN("[FOTA] ADVERTENCIA: JSON de estado FOTA excedio buffer.");
    return false;
  }

  String payload;
  if (!payload.reserve(measureJson(doc) + 1)) {
    return false;
  }
  serializeJson(doc, payload);

  bool sent = mqtt.publish(topicStatus.c_str(), payload.c_str());
  if (sent) {
    mqttUltimaConexionOK = millis();
    mqtt.loop();
  }
  DVL_PRINTF("[FOTA/STATUS] %s (%s)\n", payload.c_str(), sent ? "OK" : "FAIL");
  return sent;
}

bool parsearURL(String url, String &protocol, String &host, int &port, String &path) {
  url.trim();
  int protoEnd = url.indexOf("://");
  if (protoEnd == -1) return false;

  protocol = url.substring(0, protoEnd);
  String rest = url.substring(protoEnd + 3);
  int slashIdx = rest.indexOf('/');
  if (slashIdx == -1) {
    host = rest;
    path = "/";
  } else {
    host = rest.substring(0, slashIdx);
    path = rest.substring(slashIdx);
  }

  int colonIdx = host.indexOf(':');
  if (colonIdx != -1) {
    port = host.substring(colonIdx + 1).toInt();
    host = host.substring(0, colonIdx);
  } else {
    port = (protocol.equalsIgnoreCase("https")) ? 443 : 80;
  }
  return host.length() > 0 && port > 0;
}

static bool realizarFOTAGenerico(Client* netClient,
                                 const String& host,
                                 int port,
                                 const String& path,
                                 unsigned long timeoutSegundos,
                                 const char* transport,
                                 const String& url,
                                 FotaDownloadResult& res) {
  DVL_PRINTLN("[FOTA] Conectando a " + host + ":" + String(port));
  netClient->setTimeout(15000); // 15 segundos para operaciones de socket

  if (!netClient->connect(host.c_str(), port)) {
    DVL_PRINTLN("[FOTA] ERROR: No se pudo conectar al servidor.");
    res.errorCode = "CONNECT_FAILED";
    res.message = "No se pudo conectar al servidor " + host + ":" + String(port);
    return false;
  }

  DVL_PRINTLN("[FOTA] Enviando peticion HTTP GET...");
  netClient->print(String("GET ") + path + " HTTP/1.1\r\n" +
                   "Host: " + host + "\r\n" +
                   "Connection: close\r\n\r\n");

  // Leer linea de estado HTTP y cabeceras
  int httpStatus = 0;
  bool statusLineRead = false;
  int contentLength = 0;
  bool headerEnded = false;
  unsigned long startTime = millis();
  unsigned long timeoutMs = timeoutSegundos * 1000UL;

  while (netClient->connected() && !headerEnded) {
    if (millis() - startTime > 15000UL) {
      DVL_PRINTLN("[FOTA] Timeout esperando fin de cabeceras.");
      netClient->stop();
      res.errorCode = "HEADER_TIMEOUT";
      res.message = "Timeout esperando cabeceras HTTP";
      return false;
    }

    if (netClient->available()) {
      String line = netClient->readStringUntil('\n');
      line.trim();
      if (!statusLineRead) {
        if (line.length() == 0) {
          continue;
        }
        statusLineRead = true;
        if (line.startsWith("HTTP/")) {
          int firstSpace = line.indexOf(' ');
          if (firstSpace != -1) {
            httpStatus = line.substring(firstSpace + 1).toInt();
          }
        }
        if (httpStatus != 200) {
          DVL_PRINTF("[FOTA] ERROR: Codigo HTTP invalido (%d): %s\n", httpStatus, line.c_str());
          netClient->stop();
          res.errorCode = "HTTP_STATUS";
          res.message = "Servidor respondio HTTP " + String(httpStatus);
          return false;
        }
        continue;
      }

      if (line.length() == 0) {
        headerEnded = true;
      } else {
        String lowerLine = line;
        lowerLine.toLowerCase();
        if (lowerLine.startsWith("content-length:")) {
          String clVal = line.substring(15);
          clVal.trim();
          contentLength = clVal.toInt();
        }
      }
    } else {
      delay(10);
    }
  }

  if (!headerEnded) {
    DVL_PRINTLN("[FOTA] ERROR: Conexion cerrada antes de completar cabeceras HTTP.");
    netClient->stop();
    res.errorCode = "HEADER_TIMEOUT";
    res.message = "Cabeceras HTTP incompletas";
    return false;
  }

  if (contentLength <= 0) {
    DVL_PRINTLN("[FOTA] ERROR: Content-Length invalido o no recibido.");
    netClient->stop();
    res.errorCode = "INVALID_CONTENT_LENGTH";
    res.message = "Content-Length invalido o ausente";
    return false;
  }

  res.total = (size_t)contentLength;
  DVL_PRINTF("[FOTA] Tamano del firmware: %d bytes\n", contentLength);

  // Defensa preventiva: abortar cualquier sesion Update previa abierta en RAM
  if (Update.isRunning()) {
    DVL_PRINTLN("[FOTA] ADVERTENCIA: Sesion Update previa activa, abortando...");
    Update.abort();
  }

  if (!Update.begin(contentLength)) {
    uint8_t errCode = Update.getError();
    String errStr = Update.errorString();
    DVL_PRINTF("[FOTA] ERROR en Update.begin(): %s (code %u)\n", errStr.c_str(), (unsigned)errCode);
    Update.abort();
    netClient->stop();
    res.errorCode = (errCode == UPDATE_ERROR_SPACE) ? "NO_SPACE" : "UPDATE_BEGIN_FAILED";
    res.message = errStr + " (code " + String(errCode) + ")";
    return false;
  }

  DVL_PRINTLN("[FOTA] Descargando y flasheando...");
  size_t written = 0;
  uint8_t buffer[512];
  unsigned long lastReset = millis();
  startTime = millis(); // Resetear tiempo de descarga
  unsigned long ultimoAvanceMs = millis();
  size_t ultimoWritten = 0;
  int nextMilestone = FOTA_PROGRESS_STEP;

  publishFotaStatus("downloading", 0, 0, (size_t)contentLength, transport, url, 0);

  while ((netClient->connected() || netClient->available() > 0) &&
         written < (size_t)contentLength) {
    // Control de timeout por falta de avance (10 minutos)
    if (written > ultimoWritten) {
      ultimoWritten = written;
      ultimoAvanceMs = millis();
    } else if (millis() - ultimoAvanceMs > 600000UL) { // 10 minutos
      DVL_PRINTLN("[FOTA] ERROR: Sin avance por mas de 10 minutos.");
      Update.abort();
      netClient->stop();
      res.written = written;
      res.progress = (int)(((uint64_t)written * 100ULL) / (uint64_t)contentLength);
      res.elapsedS = (millis() - startTime) / 1000UL;
      res.errorCode = "STALL_TIMEOUT";
      res.message = "Sin avance por mas de 10 minutos";
      res.shouldRestart = true;
      return false;
    }

    if (millis() - startTime > timeoutMs) {
      DVL_PRINTLN("[FOTA] ERROR: Timeout de descarga excedido.");
      Update.abort();
      netClient->stop();
      res.written = written;
      res.progress = (int)(((uint64_t)written * 100ULL) / (uint64_t)contentLength);
      res.elapsedS = (millis() - startTime) / 1000UL;
      res.errorCode = "DOWNLOAD_TIMEOUT";
      res.message = "Timeout de descarga excedido";
      return false;
    }

    int available = netClient->available();
    if (available > 0) {
      int toRead = min(available, (int)sizeof(buffer));
      int bytesRead = netClient->readBytes(buffer, toRead);
      if (bytesRead > 0) {
        int writtenBytes = Update.write(buffer, bytesRead);
        if (writtenBytes != bytesRead) {
          uint8_t errCode = Update.getError();
          String errStr = Update.errorString();
          DVL_PRINTF("[FOTA] ERROR en Update.write(): %s (code %u)\n", errStr.c_str(), (unsigned)errCode);
          Update.abort();
          netClient->stop();
          res.written = written;
          res.progress = (int)(((uint64_t)written * 100ULL) / (uint64_t)contentLength);
          res.elapsedS = (millis() - startTime) / 1000UL;
          res.errorCode = "WRITE_FAILED";
          res.message = "Fallo al escribir flash: " + errStr + " (code " + String(errCode) + ")";
          return false;
        }
        written += writtenBytes;
        res.written = written;

        int pct = (int)(((uint64_t)written * 100ULL) / (uint64_t)contentLength);
        if (pct >= nextMilestone && nextMilestone < 100) {
          int reportPct = (pct >= 100) ? 95 : (pct / FOTA_PROGRESS_STEP) * FOTA_PROGRESS_STEP;
          unsigned long elapsedS = (millis() - startTime) / 1000UL;
          publishFotaStatus("downloading", reportPct, written, (size_t)contentLength,
                            transport, url, elapsedS);
          nextMilestone = reportPct + FOTA_PROGRESS_STEP;
        }

        // Mostrar progreso por consola serial
        if (millis() - lastReset > 1000UL) {
          float porcentaje = ((float)written / contentLength) * 100.0f;
          DVL_PRINTF("[FOTA] Progreso: %.1f%% (%u/%d bytes)\n",
                     porcentaje, (unsigned)written, contentLength);
          lastReset = millis();
        }
      }
    } else {
      delay(5);
    }
    yield();
  }

  netClient->stop();
  res.written = written;
  res.elapsedS = (millis() - startTime) / 1000UL;
  res.progress = (int)(((uint64_t)written * 100ULL) / (uint64_t)contentLength);

  if (written == (size_t)contentLength) {
    DVL_PRINTLN("[FOTA] Finalizando actualizacion...");
    if (Update.end(true)) {
      res.ok = true;
      res.progress = 100;
      DVL_PRINTLN("[FOTA] ¡FOTA Exitoso!");
      return true;
    } else {
      uint8_t errCode = Update.getError();
      String errStr = Update.errorString();
      DVL_PRINTF("[FOTA] Error en Update.end(): %s (code %u)\n", errStr.c_str(), (unsigned)errCode);
      Update.abort();
      res.errorCode = "UPDATE_END_FAILED";
      res.message = errStr + " (code " + String(errCode) + ")";
      return false;
    }
  } else {
    DVL_PRINTF("[FOTA] Descarga incompleta: %u/%d bytes\n", (unsigned)written, contentLength);
    Update.abort();
    res.errorCode = "INCOMPLETE";
    res.message = "Descarga incompleta: " + String((unsigned)written) + "/" +
                  String(contentLength) + " bytes";
    return false;
  }
}

bool FOTAClass::isBusy() const {
  return updateStarted || fotaPending;
}

bool FOTAClass::requestUpdate(const String& url, String* outErr) {
  String cleanUrl = url;
  cleanUrl.trim();
  if (cleanUrl.length() == 0) {
    if (outErr != nullptr) *outErr = "URL FOTA vacia";
    publishFotaStatus("error", 0, 0, 0, "NONE", "", 0, "INVALID_URL", "URL FOTA vacia");
    return false;
  }
  if (updateStarted || fotaPending) {
    if (outErr != nullptr) *outErr = "FOTA ya en curso";
    publishFotaStatus("error", 0, 0, 0, "", cleanUrl, 0, "ALREADY_RUNNING", "FOTA ya en curso");
    return false;
  }
  pendingFotaUrl = cleanUrl;
  fotaPending = true;
  DVL_PRINTLN("[FOTA] Solicitud encolada: " + cleanUrl);
  return true;
}

void FOTAClass::processPending() {
  if (!fotaPending || updateStarted) {
    return;
  }
  String url = pendingFotaUrl;
  pendingFotaUrl = "";
  fotaPending = false;
  startUpdate(url);
}

void FOTAClass::checkAndPublishPostBootResult() {
  if (postBootChecked || !mqtt.connected()) {
    return;
  }

  bool pending = false;
  String prevVer = "";
  String lastUrl = "";
  if (preferences.begin("fota", true)) {
    pending = preferences.getBool("pending", false);
    prevVer = preferences.getString("prev_ver", "");
    lastUrl = preferences.getString("url", "");
    preferences.end();
  }

  if (!pending) {
    postBootChecked = true;
    return;
  }

  if (publishFotaStatus("completed", 100, 0, 0, "", lastUrl, 0,
                        nullptr, "Actualizacion completada", prevVer, versionado, false)) {
    if (preferences.begin("fota", false)) {
      preferences.putBool("pending", false);
      preferences.end();
    }
    postBootChecked = true;
  }
}

void FOTAClass::startUpdate(const String& url) {
  if (updateStarted) {
    DVL_PRINTLN("FOTA ya iniciada, ignorando llamada.");
    publishFotaStatus("error", 0, 0, 0, "", url, 0, "ALREADY_RUNNING", "FOTA ya en curso");
    return;
  }
  updateStarted = true;

  DVL_PRINTLN("Iniciando actualizacion FOTA desde:");
  DVL_PRINTLN(url);

  String protocol, host, path;
  int port;
  if (!parsearURL(url, protocol, host, port, path)) {
    DVL_PRINTLN("[FOTA] ERROR: URL invalida.");
    publishFotaStatus("error", 0, 0, 0, "NONE", url, 0, "INVALID_URL", "URL invalida", "", "", true);
    updateStarted = false;
    return;
  }

  // Determinar transporte activo
  const char* transport = "NONE";
  if (WiFi.status() == WL_CONNECTED) {
    transport = "WIFI";
  } else if (en_modem && modem.isGprsConnected()) {
    transport = "GPRS";
  } else {
    DVL_PRINTLN("[FOTA] ERROR: No hay conexion activa de red (WiFi desconectado y GPRS desconectado).");
    publishFotaStatus("error", 0, 0, 0, "NONE", url, 0, "NO_NETWORK",
                      "Sin conexion activa (WiFi y GPRS desconectados)");
    updateStarted = false;
    return;
  }

  // Cargar configuraciones de Preferences
  preferences.begin("fota_cfg", true);
  unsigned long timeout = preferences.getULong("timeout", 600);
  int secure = preferences.getInt("secure", 0);
  preferences.end();

  // Notificar inicio antes de pausar BLE o desactivar WDT
  publishFotaStatus("started", 0, 0, 0, transport, url, 0);
  unsigned long tStartWait = millis();
  while (millis() - tStartWait < 100UL) {
    mqtt.loop();
    delay(10);
  }

  // Desactivar watchdog durante descarga y escritura de flash
  esp_task_wdt_delete(NULL);

  FotaDownloadResult res;
  bool usedWifi = (strcmp(transport, "WIFI") == 0);

  if (usedWifi) {
    DVL_PRINTLN("[FOTA] Detectada conexion WiFi. Descargando...");
    setBlePausedForFota(true);
    if (protocol.equalsIgnoreCase("https")) {
      WiFiClientSecure wifiSecure;
      wifiSecure.setInsecure();
      realizarFOTAGenerico(&wifiSecure, host, port, path, timeout, transport, url, res);
    } else {
      WiFiClient wifiNormal;
      realizarFOTAGenerico(&wifiNormal, host, port, path, timeout, transport, url, res);
    }
  } else {
    // Usar mux=1 en SIM7000G para no colisionar con el socket MQTT activo (mux=0)
    DVL_PRINTLN("[FOTA] Detectada conexion GPRS (Modem, mux=1). Descargando...");
    if (protocol.equalsIgnoreCase("https")) {
      if (secure == 1) {
#ifdef TINY_GSM_MODEM_SIM7000SSL
        DVL_PRINTLN("[FOTA] Usando conexion segura HTTPS por modem (mux=1)...");
        TinyGsmClientSecure gsmSecure(modem, 1);
        realizarFOTAGenerico(&gsmSecure, host, port, path, timeout, transport, url, res);
#else
        DVL_PRINTLN("[FOTA] ERROR: HTTPS no soportado por modem en modo SIM7000 estandar.");
        res.errorCode = "HTTPS_UNSUPPORTED";
        res.message = "HTTPS no soportado por modem en modo SIM7000 estandar";
#endif
      } else {
        DVL_PRINTLN("[FOTA] GPRS: URL HTTPS pero secure=0. Forzando HTTP por puerto 80.");
        TinyGsmClient gsmNormal(modem, 1);
        realizarFOTAGenerico(&gsmNormal, host, 80, path, timeout, transport, url, res);
      }
    } else {
      TinyGsmClient gsmNormal(modem, 1);
      realizarFOTAGenerico(&gsmNormal, host, port, path, timeout, transport, url, res);
    }
  }

  // Reactivar watchdog inmediatamente antes de reconexiones o publicaciones finales
  esp_task_wdt_add(NULL);
  esp_task_wdt_reset();

  if (res.ok) {
    // Persistir URL y marca de confirmacion post-reinicio UNICAMENTE tras exito real
    if (preferences.begin("fota", false)) {
      preferences.putString("url", url);
      preferences.putString("prev_ver", versionado);
      preferences.putBool("pending", true);
      preferences.end();
    }

    publishFotaStatus("rebooting", 100, res.written, res.total, transport, url,
                      res.elapsedS, nullptr, "FOTA exitoso, reiniciando...", "", "", true);

    unsigned long tWait = millis();
    while (millis() - tWait < 500UL) {
      mqtt.loop();
      esp_task_wdt_reset();
      delay(50);
    }
    ESP.restart();
    return;
  }

  if (usedWifi) {
    setBlePausedForFota(false);
  }

  publishFotaStatus("error", res.progress, res.written, res.total, transport, url,
                    res.elapsedS, res.errorCode.c_str(), res.message, "", "", true);
  if (mqtt.connected()) {
    mqttUltimaConexionOK = millis();
  }

  updateStarted = false;

  if (res.shouldRestart) {
    unsigned long tWait = millis();
    while (millis() - tWait < 500UL) {
      mqtt.loop();
      esp_task_wdt_reset();
      delay(50);
    }
    ESP.restart();
  }
}
