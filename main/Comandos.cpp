#include "Comandos.h"
#include "Debug.h"
#include "DS18B20.h"
#include "FOTA.h"
#include "Flash.h"
#include "GNSS.h"
#include "GPRS.h"

extern TinyGsm modem;
#include "Modbus.h"
#include <Preferences.h>
#include "MQTT.h"
#include <WiFi.h>
#include "BridgeAP.h"
#include <errno.h>
#include "MotorEventos.h"
#include "TensionAlimentacion.h"
#include "WebServerConfig.h"
#include <atomic>

extern Preferences preferences;

String startMarker = "DATA,";
String endMarker = "\r";
extern String versionado;
extern std::atomic<uint8_t> bleDebugLevel;
extern String ident;
extern String topic1;
char separator = ',';
String sensorValues[16]; // S0...S15

extern HardwareSerial SensorSerial;
extern float filterADC[2][2];
extern float paramADC[2][2];
extern int cantMed;
extern uint16_t tADC;

uint en_sensor;
uint en_serial;
uint en_modbus;
uint en_ble;
uint en_adc;
uint en_modem;
uint en_gps;

extern unsigned long publishInterval;
extern unsigned long keepAliveInterval;
extern FOTAClass FOTA;
uint32_t serialBaud = 4800;
uint en_wifi;
extern bool TINY_GSM_USE_WIFI;
extern bool TINY_GSM_USE_GPRS;

enum ParidadModbus : uint8_t { PARIDAD_NONE = 0, PARIDAD_EVEN = 1, PARIDAD_ODD = 2 };
static ParidadModbus paridadModbus = PARIDAD_NONE;
const char *obtenerParidadModbus() {
  switch (paridadModbus) {
    case PARIDAD_EVEN: return "EVEN";
    case PARIDAD_ODD: return "ODD";
    default: return "NONE";
  }
}

void cargarConfiguracionUART2() {
  serialBaud = 4800;
  paridadModbus = PARIDAD_NONE;
  if (!preferences.begin("serial_cfg", true)) return;
  serialBaud = preferences.getULong("baud", 4800);
  uint8_t valor = preferences.getUChar("mb_parity", PARIDAD_NONE);
  preferences.end();
  if (valor <= PARIDAD_ODD) paridadModbus = static_cast<ParidadModbus>(valor);
}

static bool configurarUART2(uint32_t baud, ParidadModbus paridad, bool modoModbus) {
  uint32_t formato = SERIAL_8N1;
  if (modoModbus && paridad == PARIDAD_EVEN) formato = SERIAL_8E1;
  else if (modoModbus && paridad == PARIDAD_ODD) formato = SERIAL_8O1;

  if (SensorSerial) SensorSerial.flush();
  SensorSerial.end();
  SensorSerial.setRxBufferSize(2048);
  SensorSerial.begin(baud, formato, 32, 33);
  return static_cast<bool>(SensorSerial);
}

bool iniciarUART2(bool modoModbus) {
  return configurarUART2(serialBaud, paridadModbus, modoModbus);
}

// Ante un fallo al reconfigurar, intentar recuperar el formato anterior.
static bool cambiarUART2(uint32_t baud, ParidadModbus paridad, bool modoModbus) {
  if (configurarUART2(baud, paridad, modoModbus)) return true;
  if (!configurarUART2(serialBaud, paridadModbus, en_modbus != 0)) {
    Serial.println("[UART2] ERROR: No se pudo restaurar la configuracion anterior.");
  }
  return false;
}

// Validar el numero completo antes de reducirlo a uint8_t (257 no es idx 1).
static bool parseModbusIndex(String value, uint8_t &idx) {
  value.trim();
  if (value.length() == 0) return false;
  char *end = nullptr;
  errno = 0;
  long parsed = strtol(value.c_str(), &end, 0);
  if (errno == ERANGE || end == value.c_str() || *end != '\0' ||
      parsed < 1 || parsed > MODBUS_MAX_FRAMES) {
    return false;
  }
  idx = static_cast<uint8_t>(parsed);
  return true;
}

// Validar ID de evento estrictamente numerico dentro de 0..MAX_EVENTOS-1
static bool parseEventoId(const String &raw, int &outId) {
  String s = raw;
  s.trim();
  if (s.length() == 0) return false;
  for (unsigned int i = 0; i < s.length(); i++) {
    if (!isDigit(s[i])) return false;
  }
  long val = s.toInt();
  if (val < 0 || val >= MAX_EVENTOS) return false;
  outId = (int)val;
  return true;
}

String procesarComando(String comando) {
  comando.trim();
  String respuesta = "";

  /* COMANDO LATITUD */
  if (comando.startsWith("DVL+SLAT=")) {
    String nuevaLat = comando.substring(9);
    nuevaLat.trim();
    char *endPtr = nullptr;
    float latVal = strtof(nuevaLat.c_str(), &endPtr);
    if (nuevaLat.length() > 0 && endPtr != nuevaLat.c_str() && *endPtr == '\0' &&
        isfinite(latVal) && latVal >= -90.0f && latVal <= 90.0f) {
      String cleanLat = String(latVal, 6);
      guardar_en_flash("lat", cleanLat);
      ultimaLat = cleanLat;
      gpsSetCoordSource("MANUAL");
      respuesta = "RLAT_OK";
    } else {
      respuesta = "[ERR] Latitud invalida (rango -90.0 a 90.0)";
    }

    /* COMANDO FILTRO ADC */
  } else if (comando.startsWith("DVL+SFIL=")) {
    // Formato: DVL+SFIL=n,m,p
    String args = comando.substring(9);
    int firstComma = args.indexOf(',');
    int secondComma = args.indexOf(',', firstComma + 1);

    if (firstComma > 0 && secondComma > firstComma) {
      int n = args.substring(0, firstComma).toInt();
      float m = args.substring(firstComma + 1, secondComma).toFloat();
      float p = args.substring(secondComma + 1).toFloat();

      if (n >= 0 && n < 2) {
        filterADC[n][0] = m;
        filterADC[n][1] = p;

        preferences.begin("adc_config", false);
        String keyMin = "fil_" + String(n) + "_0";
        String keyVal = "fil_" + String(n) + "_1";
        preferences.putFloat(keyMin.c_str(), m);
        preferences.putFloat(keyVal.c_str(), p);
        preferences.end();

        respuesta = "FILTRO SETEADO OK";
      } else {
        respuesta = "ERROR: Indice fuera de rango (0-1)";
      }
    } else {
      respuesta = "ERROR: Formato incorrecto (n,m,p)";
    }

    /* COMANDO FACTOR ADC */
  } else if (comando.startsWith("DVL+SFACTOR=")) {
    // Formato: DVL+SFACTOR=n,m,p
    String args = comando.substring(12);
    int firstComma = args.indexOf(',');
    int secondComma = args.indexOf(',', firstComma + 1);

    if (firstComma > 0 && secondComma > firstComma) {
      int n = args.substring(0, firstComma).toInt();
      float m = args.substring(firstComma + 1, secondComma).toFloat();
      float p = args.substring(secondComma + 1).toFloat();

      if (n >= 0 && n < 2) {
        paramADC[n][0] = m;
        paramADC[n][1] = p;

        preferences.begin("adc_config", false);
        String keyFactor = "param_" + String(n) + "_0";
        String keyOffset = "param_" + String(n) + "_1";
        preferences.putFloat(keyFactor.c_str(), m);
        preferences.putFloat(keyOffset.c_str(), p);
        preferences.end();

        respuesta = "FACTOR SETEADO OK";
      } else {
        respuesta = "ERROR: Indice fuera de rango (0-1)";
      }
    } else {
      respuesta = "ERROR: Formato incorrecto (n,m,p)";
    }

    /* COMANDO LONGITUD */
  } else if (comando.startsWith("DVL+SLONG=")) {
    String nuevaLon = comando.substring(10);
    nuevaLon.trim();
    char *endPtr = nullptr;
    float lonVal = strtof(nuevaLon.c_str(), &endPtr);
    if (nuevaLon.length() > 0 && endPtr != nuevaLon.c_str() && *endPtr == '\0' &&
        isfinite(lonVal) && lonVal >= -180.0f && lonVal <= 180.0f) {
      String cleanLon = String(lonVal, 6);
      guardar_en_flash("lon", cleanLon);
      ultimaLon = cleanLon;
      gpsSetCoordSource("MANUAL");
      respuesta = "RLONG_OK";
    } else {
      respuesta = "[ERR] Longitud invalida (rango -180.0 a 180.0)";
    }

    /* COMANDOS TRAMA DATOS */
  } else if (comando.startsWith("DVL+SFINI=")) {
    startMarker = comando.substring(10);
    guardarConfiguracionParser();
    respuesta = "[OK] StartMarker: " + startMarker;

  } else if (comando.startsWith("DVL+SFFIN=")) {
    endMarker = comando.substring(10);
    guardarConfiguracionParser();
    respuesta = "[OK] EndMarker: " + endMarker;

  } else if (comando.startsWith("DVL+SPARSE=")) {
    separator = comando.substring(11)[0];
    guardarConfiguracionParser();
    respuesta = "[OK] Separador: " + String(separator);

    /* COMANDOS TIEMPO PUBLICACIoN DATOS */
  } else if (comando.startsWith("DVL+STIME=")) {
    String publishInterval_s = comando.substring(10);
    publishInterval_s.trim();
    char *endPtr = nullptr;
    unsigned long val = strtoul(publishInterval_s.c_str(), &endPtr, 10);
    if (publishInterval_s.length() > 0 && endPtr != nullptr && *endPtr == '\0' && val > 0) {
      String cleanVal = String(val);
      guardar_en_flash("time", cleanVal);
      publishInterval = val;
      respuesta = "TIEMPO SETEADO OK";
    } else {
      respuesta = "[ERR] Intervalo de publicacion invalido (debe ser > 0 segundos)";
    }

  } else if (comando.startsWith("DVL+SKA=")) {
    String ka_s = comando.substring(8);
    unsigned long val = strtoul(ka_s.c_str(), NULL, 10);
    if (val > 0) {
      guardar_en_flash("ka_time", ka_s);
      keepAliveInterval = val;
      respuesta = "KEEP ALIVE SETEADO OK";
    } else {
      respuesta = "[ERR] Intervalo Keep Alive invalido (debe ser > 0 segundos)";
    }

  } else if (comando.startsWith("DVL+SBAUD=")) {
    unsigned long val = strtoul(comando.substring(10).c_str(), NULL, 10);
    if (val == 1200 || val == 2400 || val == 4800 || val == 9600 ||
        val == 19200 || val == 38400 || val == 57600 || val == 115200) {
      if (val == serialBaud) {
        respuesta = ">> BAUD RATE SETEADO A " + String(serialBaud);
      } else if (!cambiarUART2(val, paridadModbus, en_modbus != 0)) {
        respuesta = "ERROR: No se pudo configurar UART2; verificar el puerto";
      } else {
        bool guardado = preferences.begin("serial_cfg", false);
        if (guardado) {
          guardado = preferences.putULong("baud", val) == sizeof(uint32_t);
          preferences.end();
        }
        if (guardado) {
          serialBaud = val;
          modbus_clear_last_values();
          respuesta = ">> BAUD RATE SETEADO A " + String(serialBaud);
        } else {
          if (!iniciarUART2(en_modbus != 0)) Serial.println("[UART2] ERROR al restaurar baud anterior.");
          respuesta = "ERROR: No se pudo guardar baud; verificar configuracion UART2";
        }
      }
    } else {
      respuesta = "ERROR: Baud rate no soportado (1200,2400,4800,9600,19200,38400,57600,115200)";
    }

  } else if (comando.startsWith("DVL+SPARITY_MODBUS=")) {
    String valor = comando.substring(String("DVL+SPARITY_MODBUS=").length());
    valor.trim();
    valor.toUpperCase();
    ParidadModbus nueva;
    if (valor == "NONE") nueva = PARIDAD_NONE;
    else if (valor == "EVEN") nueva = PARIDAD_EVEN;
    else if (valor == "ODD") nueva = PARIDAD_ODD;
    else {
      respuesta = "ERROR: Paridad invalida (NONE, EVEN, ODD)";
      Serial.println(respuesta);
      return respuesta;
    }

    if (nueva == paridadModbus) {
      respuesta = "PARITY_MODBUS=" + String(obtenerParidadModbus());
    } else if (en_modbus && !cambiarUART2(serialBaud, nueva, true)) {
      respuesta = "ERROR: No se pudo configurar UART2; verificar el puerto";
    } else {
      bool guardado = preferences.begin("serial_cfg", false);
      if (guardado) {
        guardado = preferences.putUChar("mb_parity", nueva) == sizeof(uint8_t);
        preferences.end();
      }
      if (guardado) {
        paridadModbus = nueva;
        modbus_clear_last_values();
        respuesta = "PARITY_MODBUS=" + String(obtenerParidadModbus());
      } else {
        if (en_modbus && !iniciarUART2(true)) Serial.println("[UART2] ERROR al restaurar paridad anterior.");
        respuesta = "ERROR: No se pudo guardar paridad; verificar configuracion UART2";
      }
    }

    /* COMANDO APN */
  } else if (comando.startsWith("DVL+SAPN=")) {
    String nuevoAPN = comando.substring(9);
    nuevoAPN.trim();
    guardar_en_flash("apn", nuevoAPN);
    apn = nuevoAPN;
    respuesta = "APN SETEADO OK";

    /* COMANDO ID */
  } else if (comando.startsWith("DVL+ID=")) {
    String ident_s = comando.substring(7);
    ident_s.trim();
    ident_s.toUpperCase();
    if (ident_s.length() > 0) {
      guardar_en_flash("ident", ident_s);
      ident = ident_s;

      topic1 = "DVL/LILY-GO/" + ident;
      topic1.toUpperCase();

      // Desconectar de MQTT para forzar una revinculacion en el main loop
      // con el nuevo ID y nuevas subscripciones a los topicos (COMANDOS, FOTA)
      if (mqtt.connected()) {
        mqtt.disconnect();
      }

      respuesta = "Rident_OK (TOPIC: " + topic1 + ")";
    } else {
      respuesta = "[ERR] ID invalido (no puede estar vacio)";
    }

  } else if (comando.startsWith("DVL+FOTA=")) {
    String urlFOTA = comando.substring(9);
    urlFOTA.trim();
    String fotaErr = "";
    if (FOTA.requestUpdate(urlFOTA, &fotaErr)) {
      respuesta = "FOTA_INICIADA";
    } else {
      respuesta = "[ERR] " + fotaErr;
    }

  } else if (comando.startsWith("DVL+CFG_FOTA=")) {
    String args = comando.substring(13);
    int commaIdx = args.indexOf(',');
    if (commaIdx != -1) {
      unsigned long timeout = strtoul(args.substring(0, commaIdx).c_str(), NULL, 10);
      int secure = args.substring(commaIdx + 1).toInt();
      if (timeout > 0 && (secure == 0 || secure == 1)) {
        preferences.begin("fota_cfg", false);
        preferences.putULong("timeout", timeout);
        preferences.putInt("secure", secure);
        preferences.end();
        respuesta = ">> FOTA CONFIGURADO: TIMEOUT=" + String(timeout) + "s, SEGURIDAD=" + String(secure);
      } else {
        respuesta = "ERROR: Valores invalidos. Formato: DVL+CFG_FOTA=<segundos>,<0|1>";
      }
    } else {
      respuesta = "ERROR: Formato incorrecto. Formato: DVL+CFG_FOTA=<segundos>,<0|1>";
    }

  } else if (comando == "DVL+QCFG_FOTA") {
    preferences.begin("fota_cfg", true);
    unsigned long timeout = preferences.getULong("timeout", 600);
    int secure = preferences.getInt("secure", 0);
    preferences.end();
    respuesta = "TIMEOUT=" + String(timeout) + " | SECURE=" + String(secure);

  } else if (comando == "DVL+VER") {
    respuesta = "VERSION=" + versionado;

    /*comando para habilitar o deshabilitar sensor*/
  } else if (comando.startsWith("DVL+EN_SENSOR=")) {
    String v = comando.substring(String("DVL+EN_SENSOR=").length());
    v.trim();
    en_sensor = (v == "1") ? 1 : 0;
    preferences.begin("enables", false);
    preferences.putUInt("sensor", en_sensor);
    preferences.end();
    if (en_sensor == 1) {
      respuesta = ">> HABILITADO LECTURA SENSOR";
    } else {
      respuesta = ">> DESHABILITADO LECTURA SENSOR";
    }

    /*comando para habilitar o deshabilitar puerto serial secundario*/
  } else if (comando.startsWith("DVL+EN_SERIAL=")) {
    String v = comando.substring(String("DVL+EN_SERIAL=").length());
    v.trim();
    int val = v.toInt();
    if ((val == 1 || val == 2) && (en_serial == 0 || en_modbus != 0) &&
        !cambiarUART2(serialBaud, paridadModbus, false)) {
      respuesta = "ERROR: No se pudo configurar UART2 para serial";
      Serial.println(respuesta);
      return respuesta;
    }
    if (val == 1 || val == 2) {
      en_serial = val;
    } else {
      en_serial = 0;
    }
    preferences.begin("enables", false);
    preferences.putUInt("serial", en_serial);
    if (en_serial != 0) {
      pinMode(SENSOR_POWER_PIN, OUTPUT);
      digitalWrite(SENSOR_POWER_PIN, HIGH);
      en_modbus = 0;
      preferences.putUInt("modbus", 0);
      modbus_set_enabled(false);
    }
    preferences.end();
    if (en_serial == 1) {
      respuesta = ">> HABILITADO LECTURA SERIAL (EN_MODBUS=0)";
    } else if (en_serial == 2) {
      respuesta =
          ">> HABILITADO SERIAL BRIDGE / RETRANSMISION (EN_MODBUS=0)";
    } else {
      respuesta = ">> DESHABILITADO LECTURA SERIAL";
    }
  } /*comando para habilitar MODBUS (excluyente con EN_SERIAL)*/
  else if (comando.startsWith("DVL+EN_MODBUS=")) {
    String v = comando.substring(String("DVL+EN_MODBUS=").length());
    v.trim();
    if (v == "1" && en_modbus == 0 &&
        !cambiarUART2(serialBaud, paridadModbus, true)) {
      respuesta = "ERROR: No se pudo configurar UART2 para Modbus";
      Serial.println(respuesta);
      return respuesta;
    }
    en_modbus = (v == "1") ? 1 : 0;

    preferences.begin("enables", false);
    preferences.putUInt("modbus", en_modbus);
    if (en_modbus == 1) {
      en_serial = 0; // Exclusión
      preferences.putUInt("serial", 0);
      modbus_set_enabled(true);
      respuesta = ">> HABILITADO MODBUS (EN_SERIAL=0)";
    } else {
      modbus_set_enabled(false);
      respuesta = ">> DESHABILITADO MODBUS";
    }
    preferences.end();
  }

  /*comando para habilitar o deshabilitar BLE*/
  else if (comando.startsWith("DVL+EN_BLE=")) {
    String v = comando.substring(String("DVL+EN_BLE=").length());
    v.trim();
    en_ble = (v == "1") ? 1 : 0;

    preferences.begin("enables", false);
    preferences.putUInt("ble", en_ble);
    preferences.end();
    if (en_ble == 1) {
      respuesta = ">> HABILITADO BLE";
    } else {
      respuesta = ">> DESHABILITADO BLE";
    }
  }

  /*comando para habilitar o deshabilitar ADC*/
  else if (comando.startsWith("DVL+EN_ADC=")) {
    String v = comando.substring(String("DVL+EN_ADC=").length());
    v.trim();
    en_adc = (v == "1") ? 1 : 0;

    preferences.begin("enables", false);
    preferences.putUInt("adc", en_adc);
    preferences.end();
    if (en_adc == 1) {
      respuesta = ">> HABILITADO REPORTE ADC INDEPENDIENTE";
    } else {
      respuesta = ">> DESHABILITADO REPORTE ADC INDEPENDIENTE";
    }
  }

  /*comando para habilitar o deshabilitar MODEM*/
  else if (comando.startsWith("DVL+EN_MODEM=")) {
    String v = comando.substring(String("DVL+EN_MODEM=").length());
    v.trim();
    en_modem = (v == "1") ? 1 : 0;

    preferences.begin("enables", false);
    preferences.putUInt("modem", en_modem);
    preferences.end();
    if (en_modem == 1) {
      asegurarModemEncendido();
      forceModemTechReconfig();
      if (en_wifi != 1 || WiFi.status() != WL_CONNECTED) {
        TINY_GSM_USE_WIFI = false;
        TINY_GSM_USE_GPRS = true;
      }
      respuesta = ">> HABILITADO MODEM";
    } else {
      TINY_GSM_USE_WIFI = true;
      TINY_GSM_USE_GPRS = false;
      respuesta = ">> DESHABILITADO MODEM";
    }
  }

  /*comando para nivel de verborragia/debug del modem (0=Normal, 1=Detallado, 2=Detallado+Raw AT)*/
  else if (comando.startsWith("DVL+DBG_MODEM=")) {
    String v = comando.substring(String("DVL+DBG_MODEM=").length());
    v.trim();
    int lvl = v.toInt();
    if (lvl >= 0 && lvl <= 2) {
      modemDebugLevel = (uint8_t)lvl;
      preferences.begin("enables", false);
      preferences.putUInt("modem_dbg", modemDebugLevel);
      preferences.end();
      if (modemDebugLevel == 0) {
        respuesta = ">> DBG_MODEM=0 (MODO NORMAL / RESUMIDO)";
      } else if (modemDebugLevel == 1) {
        respuesta = ">> DBG_MODEM=1 (DIAGNOSTICO DETALLADO DE ESTADOS Y SENAL)";
      } else {
        respuesta = ">> DBG_MODEM=2 (VERBORRAGICO TOTAL + TRAZA COMANDOS AT CRUDOS)";
      }
    } else {
      respuesta = "[ERR] Valor invalido. Use DVL+DBG_MODEM=0, 1 o 2";
    }
  }

  else if (comando.startsWith("DVL+DBG_BLE=")) {
    String v = comando.substring(String("DVL+DBG_BLE=").length());
    v.trim();
    if (v == "0" || v == "1" || v == "2") {
      uint8_t lvl = (uint8_t)v.toInt();
      bleDebugLevel.store(lvl);
      preferences.begin("enables", false);
      preferences.putUInt("ble_dbg", lvl);
      preferences.end();
      respuesta = ">> DBG_BLE=" + String(lvl);
    } else {
      respuesta = "[ERR] Valor invalido. Use DVL+DBG_BLE=0, 1 o 2";
    }
  }

  /*comando para seleccionar modo de tecnologia celular (0=Auto, 1=CAT-M1, 2=NB-IoT, 3=2G)*/
  else if (comando.startsWith("DVL+MODEM_TECH=")) {
    String v = comando.substring(String("DVL+MODEM_TECH=").length());
    v.trim();
    int tech = v.toInt();
    if (tech >= 0 && tech <= 3) {
      modemTechMode = (uint8_t)tech;
      preferences.begin("enables", false);
      preferences.putUInt("modem_tech", modemTechMode);
      preferences.end();
      forceModemTechReconfig();
      respuesta = ">> MODEM_TECH=" + String(modemTechMode) + " (" + getModemTechModeName(modemTechMode) + ")";
    } else {
      respuesta = "[ERR] Valor invalido. Use DVL+MODEM_TECH=0 (Auto), 1 (CAT-M1), 2 (NB-IoT) o 3 (2G)";
    }
  }

  /*comando para habilitar o deshabilitar GPS*/
  else if (comando.startsWith("DVL+EN_GPS=")) {
    String v = comando.substring(String("DVL+EN_GPS=").length());
    v.trim();
    if (v == "0" || v == "1" || v == "2") {
      en_gps = (uint)v.toInt();
      preferences.begin("enables", false);
      preferences.putUInt("gps", en_gps);
      preferences.end();
      if (en_gps == 1) {
        respuesta = ">> HABILITADO GPS (SIEMPRE)";
      } else if (en_gps == 2) {
        respuesta = ">> HABILITADO GPS (SOLO SIN COORDENADAS VALIDAS)";
      } else {
        respuesta = ">> DESHABILITADO GPS";
      }
    } else {
      respuesta = "[ERR] Modo GPS invalido (0=OFF, 1=SIEMPRE, 2=SIN_COORDENADAS)";
    }
  } else if (comando.startsWith("DVL+SGPS_TIME=")) {
    String arg = comando.substring(String("DVL+SGPS_TIME=").length());
    arg.trim();
    int commaIdx = arg.indexOf(',');
    String tStr = (commaIdx != -1) ? arg.substring(0, commaIdx) : arg;
    String rStr = (commaIdx != -1) ? arg.substring(commaIdx + 1) : "";
    tStr.trim();
    rStr.trim();

    char *endT = nullptr;
    unsigned long tVal = strtoul(tStr.c_str(), &endT, 10);
    bool tOk = tStr.length() > 0 && endT != nullptr && *endT == '\0' &&
               tVal >= GPS_TIMEOUT_MIN_SEC && tVal <= GPS_TIMEOUT_MAX_SEC;

    bool updateRetry = (commaIdx != -1);
    unsigned long rVal = 0;
    bool rOk = true;
    if (updateRetry) {
      char *endR = nullptr;
      rVal = strtoul(rStr.c_str(), &endR, 10);
      rOk = rStr.length() > 0 && endR != nullptr && *endR == '\0' &&
            (rVal == 0 || (rVal >= GPS_RETRY_MIN_SEC && rVal <= GPS_RETRY_MAX_SEC));
    }

    if (tOk && rOk && gpsSetTiming((uint32_t)tVal, (uint32_t)rVal, updateRetry)) {
      respuesta = ">> GPS_TIME SETEADO: TIMEOUT=" + String(gpsGetTimeoutSec()) +
                  "s, REINTENTO=" + String(gpsGetRetryIntervalSec()) + "s";
    } else {
      respuesta = "[ERR] Uso: DVL+SGPS_TIME=<30..180>[,<0 o 300..604800>]";
    }
  } else if (comando == "DVL+QGPS_TIME") {
    respuesta = "GPS_TIMEOUT=" + String(gpsGetTimeoutSec()) +
                "s | GPS_RETRY=" + String(gpsGetRetryIntervalSec()) + "s";
  } else if (comando == "DVL+GPS_FIX") {
    String gpsErr = "";
    if (gpsRequestManualFix(&gpsErr)) {
      respuesta = ">> GPS_FIX INICIADO (TIMEOUT=" + String(gpsGetTimeoutSec()) + "s)";
    } else {
      respuesta = "[ERR] " + gpsErr;
    }
  } else if (comando == "DVL+QGPS") {
    respuesta = gpsGetStatusString();
  }

  /*comando para habilitar o deshabilitar WiFi*/
  else if (comando.startsWith("DVL+EN_WIFI=")) {
    String v = comando.substring(String("DVL+EN_WIFI=").length());
    v.trim();
    int val = v.toInt();
    if (val == 1) {
      en_wifi = 1;
    } else if (val == 2) {
      en_wifi = 2;
    } else {
      en_wifi = 0;
    }

    preferences.begin("enables", false);
    preferences.putUInt("wifi", en_wifi);
    preferences.end();
    if (en_wifi == 1) {
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      TINY_GSM_USE_WIFI = true;
      TINY_GSM_USE_GPRS = false;
      respuesta = ">> HABILITADO WIFI CLIENTE (INTENTANDO CONEXION)";
    } else if (en_wifi == 2) {
      WiFi.disconnect(true);
      TINY_GSM_USE_WIFI = false;
      TINY_GSM_USE_GPRS = true;
      iniciarBridgeAP();
      respuesta = ">> HABILITADO WIFI AP BRIDGE";
    } else {
      TINY_GSM_USE_WIFI = false;
      TINY_GSM_USE_GPRS = true;
      WiFi.softAPdisconnect(true);
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      respuesta = ">> DESHABILITADO WIFI (USANDO EXCLUSIVAMENTE MODEM)";
    }
  }

  /*comando para configurar credenciales WiFi (DVL+SWIFI=<ssid>,<password> o DVL+SWIFI=, para borrar)*/
  else if (comando.startsWith("DVL+SWIFI=")) {
    String args = comando.substring(String("DVL+SWIFI=").length());
    int commaIdx = args.indexOf(',');
    if (commaIdx == -1) {
      respuesta = "[ERR] Formato incorrecto. Uso: DVL+SWIFI=<ssid>,<password> (o DVL+SWIFI=, para borrar)";
    } else {
      String nuevoSsid = args.substring(0, commaIdx);
      String nuevoPass = args.substring(commaIdx + 1);
      nuevoSsid.trim();
      nuevoPass.trim();

      if (nuevoSsid.length() == 0 && nuevoPass.length() == 0) {
        ssid = "";
        password = "";
        preferences.begin("wifi", false);
        preferences.putString("ssid", "");
        preferences.putString("password", "");
        preferences.end();
        wifiReconfigPending = true;
        respuesta = ">> WIFI BORRADO OK";
      } else if (nuevoSsid.length() < 1 || nuevoSsid.length() > 32) {
        respuesta = "[ERR] SSID invalido (debe tener entre 1 y 32 caracteres)";
      } else if (nuevoPass.length() != 0 && (nuevoPass.length() < 8 || nuevoPass.length() > 63)) {
        respuesta = "[ERR] Password WiFi invalido (vacio para red abierta o de 8 a 63 caracteres)";
      } else {
        ssid = nuevoSsid;
        password = nuevoPass;
        preferences.begin("wifi", false);
        preferences.putString("ssid", ssid);
        preferences.putString("password", password);
        preferences.end();
        wifiReconfigPending = true;
        if (en_wifi == 1) {
          respuesta = ">> WIFI CONFIGURADO: SSID=" + ssid + " (RECONECTANDO)";
        } else {
          respuesta = ">> WIFI CONFIGURADO: SSID=" + ssid + " (GUARDADO EN FLASH, EN_WIFI=" + String(en_wifi) + ")";
        }
      }
    }
  }

  /* comando para configurar tramas:
     DVL+MODBUS=idx,ID,FUNC,ADDR,QTY
     idx: 1..MODBUS_MAX_FRAMES, ID/FUNC/ADDR/QTY en decimal o 0xNN hex
  */
  else if (comando.startsWith("DVL+MODBUS=")) {
    String args = comando.substring(String("DVL+MODBUS=").length());
    args.trim();

    int c1 = args.indexOf(',');
    int c2 = (c1 >= 0) ? args.indexOf(',', c1 + 1) : -1;
    int c3 = (c2 >= 0) ? args.indexOf(',', c2 + 1) : -1;
    int c4 = (c3 >= 0) ? args.indexOf(',', c3 + 1) : -1;
    int c5 = (c4 >= 0) ? args.indexOf(',', c4 + 1) : -1;

    if (c1 < 0 || c2 < 0 || c3 < 0 || c4 < 0 || c5 >= 0) {
      respuesta = "[ERR] Formato: DVL+MODBUS=idx,ID,FUNC,ADDR,QTY";
    } else {
      auto parseAny = [](const String &s) -> long {
        return strtol(s.c_str(), nullptr, 0);
      };

      uint8_t idx = 0;
      bool validIdx = parseModbusIndex(args.substring(0, c1), idx);
      uint8_t id = (uint8_t)parseAny(args.substring(c1 + 1, c2));
      uint8_t func = (uint8_t)parseAny(args.substring(c2 + 1, c3));
      uint16_t addr = (uint16_t)parseAny(args.substring(c3 + 1, c4));
      String qtyArg = args.substring(c4 + 1);
      qtyArg.trim();

      uint16_t qty = (uint16_t)parseAny(qtyArg);

      if (!validIdx) {
        respuesta = "[ERR] idx debe ser 1.." + String(MODBUS_MAX_FRAMES);
      } else if ((func == 0x03 || func == 0x04) && (qty < 1 || qty > 125)) {
        respuesta = "[ERR] QTY invalido para FUNC 0x03/0x04 (rango 1..125 registros)";
      } else if ((func == 0x01 || func == 0x02) && (qty < 1 || qty > 2000)) {
        respuesta = "[ERR] QTY invalido para FUNC 0x01/0x02 (rango 1..2000 bits)";
      } else if (func < 0x01 || func > 0x06) {
        respuesta = "[ERR] FUNC Modbus no soportada (permitidas: 1..6)";
      } else {
        bool ok = modbus_set_frame(idx, id, func, addr, qty);
        if (ok) {
          respuesta = "[OK] MODBUS#" + String(idx) + " ID=0x" +
                      String(id, HEX) + " FUNC=0x" + String(func, HEX) +
                      " ADDR=0x" + String(addr, HEX) + " QTY=0x" +
                      String(qty, HEX);
        } else {
          respuesta = "[ERR] No se pudo guardar la trama";
        }
      }
    }
  }

  /* limpiar tramas: DVL+MODBUSCLR=idx | DVL+MODBUSCLR=ALL */
  else if (comando.startsWith("DVL+MODBUSCLR=")) {
    String arg = comando.substring(String("DVL+MODBUSCLR=").length());
    arg.trim();
    bool ok = false;
    if (arg.equalsIgnoreCase("ALL")) {
      ok = modbus_clear_frame(0);
      respuesta = ok ? "[OK] Todas las tramas Modbus borradas"
                     : "[ERR] No se pudo borrar";
    } else {
      uint8_t idx = 0;
      if (!parseModbusIndex(arg, idx)) {
        respuesta = "[ERR] idx debe ser 1.." + String(MODBUS_MAX_FRAMES);
      } else {
        ok = modbus_clear_frame(idx);
        respuesta = ok ? "[OK] Trama Modbus #" + String(idx) + " borrada"
                       : "[ERR] No se pudo borrar la trama";
      }
    }
  }

  /* consultas */
  else if (comando == "DVL+QEN_MODBUS") {
    preferences.begin("enables", true);
    en_modbus = preferences.getUInt("modbus", 0);
    preferences.end();
    respuesta = "EN_MODBUS=" + String(en_modbus);
  } else if (comando == "DVL+QMODBUS") {
    respuesta = modbus_get_frames_summary();
  } else if (comando == "DVL+QFIL") {
    respuesta =
        "FIL0=" + String(filterADC[0][0]) + "," + String(filterADC[0][1]) +
        " | FIL1=" + String(filterADC[1][0]) + "," + String(filterADC[1][1]);

  } else if (comando == "DVL+QFACTOR") {
    respuesta =
        "FAC0=" + String(paramADC[0][0]) + "," + String(paramADC[0][1]) +
        " | FAC1=" + String(paramADC[1][0]) + "," + String(paramADC[1][1]);

  } else if (comando.startsWith("DVL+SALI=")) {
    int val = comando.substring(9).toInt();
    if (val > 0) {
      cantMed = val;
      preferences.begin("adc_config", false);
      preferences.putInt("cantMed", cantMed);
      preferences.end();
      respuesta = "ALISADO SETEADO OK";
    } else {
      respuesta = "ERROR: Valor debe ser mayor a 0";
    }

    /* COMANDO TIME ADC */
  } else if (comando.startsWith("DVL+STADC=")) {
    int val = comando.substring(10).toInt();
    if (val >= 1 && val <= 65000) {
      tADC = (uint16_t)val;
      preferences.begin("adc_config", false);
      preferences.putInt("tADC", tADC);
      preferences.end();
      respuesta = "TIME ADC SETEADO OK";
    } else {
      respuesta = "ERROR: Valor fuera de rango (1-65000)";
    }

  } else if (comando == "DVL+QTADC") {
    respuesta = "TIME ADC=" + String(tADC);

  } else if (comando == "DVL+QALI") {
    respuesta = "ALISADO=" + String(cantMed);

  /* MOTOR DE EVENTOS (MICRO-PLC) */
  } else if (comando.startsWith("DVL+SEVT=")) {
    String arg = comando.substring(9);
    int firstComma = arg.indexOf(',');
    if (firstComma != -1) {
      int id = -1;
      String resto = arg.substring(firstComma + 1);
      String err = "";
      if (!parseEventoId(arg.substring(0, firstComma), id)) {
        respuesta = "[ERR] ID invalido (0-" + String(MAX_EVENTOS - 1) + ")";
      } else if (configurarEvento(id, resto, err)) {
        respuesta = ">> EVENTO EV" + String(id) + " CONFIGURADO OK";
      } else {
        respuesta = "[ERR] " + err;
      }
    } else {
      respuesta = "[ERR] Formato incorrecto. Uso: DVL+SEVT=<0.." + String(MAX_EVENTOS - 1) + ">,<en>,<src>,<op>,<th>,<ton>,<act>,<trg> o DVL+SEVT=<id>,0";
    }

  } else if (comando.startsWith("DVL+QEVT=")) {
    int id = -1;
    if (!parseEventoId(comando.substring(9), id)) {
      respuesta = "[ERR] ID invalido (0-" + String(MAX_EVENTOS - 1) + ")";
    } else {
      respuesta = obtenerConfiguracionEvento(id);
    }

  } else if (comando == "DVL+EVT_STATUS") {
    extern float ADCValue[2];
    respuesta = obtenerEstadoEventos(leer_tension_principal(), leer_tension_backup(), ADCValue[0], ADCValue[1]);

  } else if (comando.startsWith("DVL+EVT_STATUS=")) {
    extern float ADCValue[2];
    String arg = comando.substring(15);
    arg.trim();
    int dashIdx = arg.indexOf('-');
    if (dashIdx != -1) {
      int startId = -1, endId = -1;
      if (!parseEventoId(arg.substring(0, dashIdx), startId) ||
          !parseEventoId(arg.substring(dashIdx + 1), endId)) {
        respuesta = "[ERR] Rango invalido (0-" + String(MAX_EVENTOS - 1) + ", max 10 por consulta). Ej: DVL+EVT_STATUS=0-9";
      } else {
        respuesta = obtenerEstadoEventosRango(startId, endId, leer_tension_principal(), leer_tension_backup(), ADCValue[0], ADCValue[1]);
      }
    } else {
      int id = -1;
      if (!parseEventoId(arg, id)) {
        respuesta = "[ERR] ID invalido (0-" + String(MAX_EVENTOS - 1) + "). Uso: DVL+EVT_STATUS, =<id> o =<ini>-<fin>";
      } else {
        respuesta = obtenerEstadoEventoIndividual(id, leer_tension_principal(), leer_tension_backup(), ADCValue[0], ADCValue[1]);
      }
    }

  /* DISPARADORES POR FECHA Y HORA (DT0..DT3 PARA MOTOR DE EVENTOS) */
  } else if (comando.startsWith("DVL+SDT=")) {
    String arg = comando.substring(8);
    int firstComma = arg.indexOf(',');
    if (firstComma != -1) {
      int id = arg.substring(0, firstComma).toInt();
      String resto = arg.substring(firstComma + 1);
      String err = "";
      if (configurarDisparadorFechaHora(id, resto, err)) {
        respuesta = ">> DISPARADOR DT" + String(id) + " CONFIGURADO OK (" + obtenerDisparadorFechaHora(id) + ")";
      } else {
        respuesta = "[ERR] " + err;
      }
    } else {
      respuesta = "[ERR] Formato incorrecto. Uso: DVL+SDT=<0..3>,<YYYY-MM-DD HH:MM:SS>[,<tz>] (o HH:MM:SS[,<tz>] o 0 para desactivar)";
    }

  } else if (comando.startsWith("DVL+QDT=")) {
    int id = comando.substring(8).toInt();
    respuesta = obtenerDisparadorFechaHora(id);

  } else if (comando == "DVL+QDT") {
    respuesta = obtenerTodosDisparadoresFechaHora();

  } else if (comando == "DVL+RESET") {
    respuesta = ">> Reiniciando dispositivo...";
    DVL_PRINTLN(respuesta); // Lo mostramos antes del reset
    delay(100); // Pequeña pausa para que se imprima correctamente
    ESP.restart();
  } else if (comando == "DVL+EXP_RESET") {
    respuesta = ">> Reiniciando expansora...";
    Serial.println(respuesta);
    pinMode(SENSOR_POWER_PIN, OUTPUT);
    digitalWrite(SENSOR_POWER_PIN, LOW);  // Apaga la expansora
    delay(1000);                          // Espera 1 segundo
    digitalWrite(SENSOR_POWER_PIN, HIGH); // Vuelve a encenderla

    /*COMANDOS DE CONSULTA*/
  } else if (comando == "DVL+QTIME") {
    respuesta = "TIME=" + String(publishInterval);

  } else if (comando == "DVL+QKA") {
    respuesta = "KEEP_ALIVE=" + String(keepAliveInterval);

  } else if (comando == "DVL+QFINI") {
    respuesta = "START_MARKER=" + startMarker;

  } else if (comando == "DVL+QFFIN") {
    respuesta = "END_MARKER=" + endMarker;

  } else if (comando == "DVL+QPARSE") {
    respuesta = "SEPARATOR=" + String(separator);

  } else if (comando == "DVL+QAPN") {
    respuesta = "APN=" + apn;

  } else if (comando == "DVL+QLAT") {
    respuesta = "LAT=" + ultimaLat;

  } else if (comando == "DVL+QLONG") {
    respuesta = "LONG=" + ultimaLon;

  } else if (comando == "DVL+QEN_SENSOR") {
    preferences.begin("enables", true);
    en_sensor = preferences.getUInt("sensor", 0);
    preferences.end();
    respuesta = "EN_SENSOR=" + String(en_sensor);

  } else if (comando == "DVL+QEN_SERIAL") {
    preferences.begin("enables", true);
    en_serial = preferences.getUInt("serial", 0);
    preferences.end();
    respuesta = "EN_SERIAL=" + String(en_serial);

  } else if (comando == "DVL+QBAUD") {
    respuesta = "BAUD=" + String(serialBaud);

  } else if (comando == "DVL+QPARITY_MODBUS") {
    respuesta = "PARITY_MODBUS=" + String(obtenerParidadModbus());

  } else if (comando == "DVL+QEN_BLE") {
    preferences.begin("enables", true);
    en_ble = preferences.getUInt("ble", 0);
    preferences.end();
    respuesta = "EN_BLE=" + String(en_ble);

  } else if (comando == "DVL+QEN_ADC") {
    preferences.begin("enables", true);
    en_adc = preferences.getUInt("adc", 0);
    preferences.end();
    respuesta = "EN_ADC=" + String(en_adc);

  } else if (comando == "DVL+QEN_MODEM") {
    preferences.begin("enables", true);
    en_modem = preferences.getUInt("modem", 1);
    preferences.end();
    respuesta = "EN_MODEM=" + String(en_modem);

  } else if (comando == "DVL+QDBG_MODEM") {
    preferences.begin("enables", true);
    modemDebugLevel = (uint8_t)preferences.getUInt("modem_dbg", 0);
    preferences.end();
    respuesta = "DBG_MODEM=" + String(modemDebugLevel);

  } else if (comando == "DVL+QDBG_BLE") {
    respuesta = "DBG_BLE=" + String(bleDebugLevel.load());

  } else if (comando == "DVL+QMODEM_TECH") {
    preferences.begin("enables", true);
    modemTechMode = (uint8_t)preferences.getUInt("modem_tech", 0);
    preferences.end();
    respuesta = "MODEM_TECH=" + String(modemTechMode) + " (" + getModemTechModeName(modemTechMode) + ") | ACTIVA=" + getGSMTech();

  } else if (comando == "DVL+MODEM_STATUS") {
    respuesta = getModemDetailedStatus(modem);

  } else if (comando == "DVL+QEN_GPS") {
    preferences.begin("enables", true);
    en_gps = preferences.getUInt("gps", 1);
    preferences.end();
    respuesta = "EN_GPS=" + String(en_gps);

  } else if (comando == "DVL+QEN_WIFI") {
    preferences.begin("enables", true);
    en_wifi = preferences.getUInt("wifi", 1);
    preferences.end();
    respuesta = "EN_WIFI=" + String(en_wifi);

  } else if (comando == "DVL+QWIFI") {
    String ssidMostrado = ssid.length() > 0 ? ssid : "(VACIO)";
    String passMostrado = password.length() > 0 ? password : "(SIN_PASS)";
    String estadoWifi = (WiFi.status() == WL_CONNECTED)
                            ? ("CONECTADO (IP " + WiFi.localIP().toString() + ", RSSI " + String(WiFi.RSSI()) + " dBm)")
                            : "DESCONECTADO";
    String transporteActivo = "NINGUNO";
    if (TINY_GSM_USE_WIFI && WiFi.status() == WL_CONNECTED) {
      transporteActivo = "WIFI";
    } else if (TINY_GSM_USE_GPRS && en_modem && (isGprsActive || isModemConnected)) {
      transporteActivo = "GPRS";
    }
    respuesta = "WIFI_SSID=" + ssidMostrado + " | PASS=" + passMostrado +
                " | EN_WIFI=" + String(en_wifi) + " | ESTADO=" + estadoWifi +
                " | ACTIVO=" + transporteActivo;

  } else if (comando.startsWith("EXP+")) {
    // Reenvia el comando al puerto serial secundario
    SensorSerial.println(comando);

    // Esperar y leer respuesta de la expansora
    unsigned long startTime = millis();
    String respuestaExp = "";

    while (millis() - startTime < 5000) { // espera hasta 500 ms
      while (SensorSerial.available()) {
        char c = SensorSerial.read();
        respuestaExp += c;
      }
    }

    if (respuestaExp.length() > 0) {
      respuesta = "RESP_EXPANSORA: " + respuestaExp;
    } else {
      respuesta = "[WARN] No se recibio respuesta de la expansora.";
    }
  } else {
    respuesta = "[ERR] Comando no reconocido.";
  }

  // Siempre lo mostramos tambien por Serial
  Serial.println(respuesta);
  return respuesta;
}

void guardarConfiguracionParser() {
  preferences.begin("parser",
                    false); // Abre un espacio (namespace) llamado "parser" para
                            // escribir (false significa modo escritura).
  preferences.putString("start", startMarker);
  preferences.putString("end", endMarker);
  preferences.putUChar("sep", separator);
  preferences.end();
}

void cargarConfiguracionParser() {
  preferences.begin("parser", true);
  startMarker = preferences.getString(
      "start", "DATA,"); // esto carga los datos escritos en memoria. El primer
                         // parametro es la 'clave' con el que se guarda esa
                         // variable en flash, y el segundo, se usa como valor
                         // si no hay nada guardado en la flash
  endMarker = preferences.getString("end", "\r");
  separator = preferences.getUChar("sep", ',');
  preferences.end();
}

String getStartMarker() { return startMarker; }

String getEndMarker() { return endMarker; }

char getSeparator() { return separator; }

String *getSensorValues() { return sensorValues; }

void escucharComandos() {
  while (Serial.available()) {
    String comando = Serial.readStringUntil('\n');
    comando.trim();
    if (comando.length() > 0) {
      procesarComando(comando);
    }
  }
}
