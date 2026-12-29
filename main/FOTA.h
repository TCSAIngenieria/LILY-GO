#ifndef FOTA_H
#define FOTA_H

#include <Arduino.h>

class FOTAClass {
public:
  // Encola una solicitud de actualizacion OTA para ejecutarse desde loop()
  bool requestUpdate(const String& url, String* outErr = nullptr);

  // Ejecuta una actualizacion OTA pendiente fuera de callbacks MQTT
  void processPending();

  // Publica confirmacion "completed" tras reiniciar con el nuevo firmware
  void checkAndPublishPostBootResult();

  // Indica si hay una actualizacion en curso o encolada
  bool isBusy() const;

  // Inicia la actualizacion OTA de forma directa (compatibilidad)
  void startUpdate(const String& url);
};

extern FOTAClass FOTA;
bool parsearURL(String url, String &protocol, String &host, int &port, String &path);

#endif
