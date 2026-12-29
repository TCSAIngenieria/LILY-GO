#define TINY_GSM_MODEM_SIM7000
#define TINY_GSM_RX_BUFFER 1024 // Set RX buffer to 1Kb

#define SerialAT Serial1
#define SerialMon Serial

#include <SPI.h>
#include <TinyGsmClient.h>

// #include <SD.h>
#include "esp_system.h"
#include "esp_task_wdt.h"
#include <Preferences.h>
#include <PubSubClient.h>
#include <WebServer.h>
#include <WiFi.h>
#include <ArduinoJson.h>

#include "ADC.h"
#include "BLE_MOKO.h"
#include "Comandos.h"
#include "DS18B20.h"
#include "Debug.h"
#include "FOTA.h"
#include "Fechayhora.h"
#include "Flash.h"
#include "GNSS.h"
#include "GPRS.h"
#include "MQTT.h"
#include "Modbus.h"
#include "MotorEventos.h"
#include "SerialSecundario.h"
#include "TensionAlimentacion.h"
#include "WebServerConfig.h"
#include "BridgeAP.h"

#ifdef DUMP_AT_COMMANDS
#include <StreamDebugger.h>
StreamDebugger debugger(SerialAT, SerialMon);
TinyGsm modem(debugger);
#else
TinyGsm modem(modemStream);
#endif

WiFiClient espClient;
TinyGsmClient gsmClient(modem);

// Cliente MQTT comun para los dos tipos de conectividad
PubSubClient mqtt(espClient); // lo inicializamos con uno cualquiera

HardwareSerial SensorSerial(2); // UART2

#define LED_PIN 2
#define WDT_TIMEOUT 120 // segundos para que reinicie por watchdog

String versionado = "V09.01.00";

/*VARIABLES MQTT*/
unsigned long ledTimer = 0;
bool ledState = false;
bool mqttActivo = false;
unsigned long mqttUltimaConexionOK = 0;
const unsigned long MQTT_TIMEOUT = 300000; // 5 minutos

unsigned long lastMqttResubscribe = 0;
const unsigned long mqttResubscribeInterval = 10000; // cada 10 segundos

// Variables generales
String ident = "";
String topic1;
unsigned long numeroPaquete = 0;
unsigned long rebootCount = 0;

// Habilitacion modulos
extern uint en_sensor;
extern uint en_serial;
extern uint en_modbus;
extern uint32_t serialBaud;
extern uint en_ble;
extern uint en_adc;
extern uint en_modem;
extern uint en_gps;
extern uint en_wifi;

// WIFI
extern bool wifiConfigurado;
unsigned long configure_wifi_time = 0;
bool wifiReconfigPending = false;
int wifiMqttFailCount = 0;
const int WIFI_MQTT_MAX_FAILS = 3;

Preferences preferences;

// Valores puerto serial secundario;
extern String sensorValues[16];

// Credenciales GPRS
extern String apn;
const char gprsUser[] = "";
const char gprsPass[] = "";

// Datos estaticos del modem
String modemIMEI = "";
String modemIMSI = "";
String modemICCID = "";

// conectividad
bool TINY_GSM_USE_GPRS = true;  // uso del gprs
bool TINY_GSM_USE_WIFI = false; // uso del wifi

// Control de fases
bool faseGPS = true;           // Empezamos buscando latitud/longitud
bool faseGPRS_WIFI = false;    // Activamos GPRS luego del GPS

/*Tiempo de busqueda de latitud y longitud de GPS al inicio*/
unsigned long tiempoInicioGPS = 0;
const unsigned long tiempoLimiteGPS = 1UL * 60UL * 1000UL; // 1 minuto

/* Temporizador para intentos de GPRS */
unsigned long lastGprsConnectAttempt = 0;
const unsigned long gprsConnectInterval = 10000; // 10 segundos

/*Variables para reinicio de modem si no se inicia bien*/
int contadorErroresModem = 0;
const int limiteErroresModem = 5;

/* Posicion  */
extern String ultimaLat;
extern String ultimaLon;

/* Variable tiempo intento de coneccion wifi */
unsigned long startAttemptTime = millis();

/* Variables para envio de datos por mqtt */
unsigned long lastPublish = 0;
extern unsigned long publishInterval; // intervalo de publicacion del dato //300
                                      // segundos por default//
extern unsigned long keepAliveInterval; // intervalo de publicacion de keep-alive // 900 seg por default
unsigned long lastReconnectAttempt = 0;

/*BOToN MODO AP*/
#define AP_BUTTON_PIN 0        // GPIO del boton (ejemplo: GPIO 0)
#define BUTTON_PRESS_TIME 5000 // 5 segundos
unsigned long buttonPressStartTime = 0;
bool buttonWasPressed = false;

/* Sensor */
SensorInterface *sensor;
BLEMokoScanner bleScanner;

unsigned long last_Sensor_read = 0;
const unsigned long Sensor_read_Interval =
    5000; // intervalo de lectura de sensor //5 segundos por default
String valorStr = "";

/*Lectura de paquetes en flash*/
const unsigned long Packets_read_Interval = 2000;
unsigned long last_flash_read = 0;

/*Variables para ADC*/
float ADCValue[2];
float filterADC[2][2] = {{0, 0}, {0, 0}};
float ADCValueAnt[2] = {0, 0};
int cantMed = 50;
float paramADC[2][2] = {{1, 0}, {1, 0}};
uint16_t tADC = 1;
uint16_t cADC = 0;

// Tarea paralela para entrar en modo AP
void buttonTaskTracker(void *pvParameters) {
  pinMode(AP_BUTTON_PIN, INPUT_PULLUP);
  unsigned long pressStart = 0;
  bool pressed = false;

  while (true) {
    if (digitalRead(AP_BUTTON_PIN) == LOW) {
      if (!pressed) {
        pressStart = millis();
        pressed = true;
      } else if (millis() - pressStart >= BUTTON_PRESS_TIME) {
        Serial.println("\n Boton presionado entrando en Tarea Paralela! "
                       "Reiniciando a Modo AP...");

        // Guardamos la bandera para forzar el AP en el reinicio
        Preferences pref_temp;
        pref_temp.begin("device", false);
        pref_temp.putBool("forceAP", true);
        pref_temp.end();
        ESP.restart();
      }
    } else {
      pressed = false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

void setup() {
  SerialMon.begin(115200); // puerto serial primario

  preferences.begin("enables", true);
  modemDebugLevel = (uint8_t)preferences.getUInt("modem_dbg", 0);
  uint8_t bleDbg = (uint8_t)preferences.getUInt("ble_dbg", 0);
  bleDebugLevel.store(bleDbg <= 2 ? bleDbg : 0);
  modemTechMode = (uint8_t)preferences.getUInt("modem_tech", 0);
  preferences.end();
  forceModemTechReconfig();

  iniciarSerialModem();

  cargarConfiguracionUART2();

  preferences.begin("enables", true);
  en_sensor = preferences.getUInt("sensor", 0);
  en_serial = preferences.getUInt("serial", 0);
  en_modbus = preferences.getUInt("modbus", 0);
  en_ble = preferences.getUInt("ble", 0);
  en_adc = preferences.getUInt("adc", 0);
  en_modem = preferences.getUInt("modem", 1);
  en_gps = preferences.getUInt("gps", 1);
  en_wifi = preferences.getUInt("wifi", 1);
  preferences.end();

  if (en_serial > 2) {
    en_serial = 0;
  }

  // UART2: aplica la paridad guardada solo si arranca en modo Modbus.
  if (!iniciarUART2(en_modbus != 0)) {
    DVL_PRINTLN("[UART2] ERROR: No se pudo iniciar el puerto secundario.");
  }
  modbus_begin(&SensorSerial);
  modbus_load_from_prefs();

  // --- Contador de reinicios y Lectura de AP Mode ---
  preferences.begin("device", false);
  bool forceAP = preferences.getBool("forceAP", false);
  if (forceAP) {
    preferences.putBool("forceAP",
                        false); // Limpiar para que no re-entre siempre
  }
  rebootCount = preferences.getULong("reboot", 0);
  rebootCount++;
  preferences.putULong("reboot", rebootCount);
  preferences.end();

  /*CONFIGURACION WIFI*/
  preferences.begin("wifi", true);
  ssid = preferences.getString("ssid", "");
  password = preferences.getString("password", "");
  preferences.end();
  if (forceAP) {
    Serial.println("\n===============================================");
    Serial.println(" Entrando en MODO CONFIGURACION (AP) INMEDIATO ");
    Serial.println("===============================================\n");

    pinMode(LED_PIN, OUTPUT);

    wifiConfigurado = false;
    iniciarModoConfiguracion();
    iniciarWebServerPrivado();

    // Bucle infinito, omite el modem y Sensores por completo
    while (true) {
      server.handleClient();
      adminServer.handleClient();

      // Parpadeo bien rapido (estroboscopico) de 50ms para modo AP
      if ((millis() / 50) % 2 == 0) {
        digitalWrite(LED_PIN, HIGH);
      } else {
        digitalWrite(LED_PIN, LOW);
      }
      delay(10); // delay minimo para dar aire al perro guardian
    }
  }

  // Lanza la tarea paralela de monitoreo del boton en el Nucleo 0
  xTaskCreatePinnedToCore(buttonTaskTracker, "ButtonTask", 4096, NULL, 1, NULL,
                          0);
  // ----------------------

  preferences.begin("adc_config", true);
  tADC = (uint16_t)preferences.getInt("tADC", 1);
  if (tADC == 0)
    tADC = 1; // Safety check
  preferences.end();

  if (en_modbus) {
    modbus_set_enabled(true);
    en_serial = 0; // Exclusión mutua
  } else {
    modbus_set_enabled(false);
  }

  if (en_serial) {
    pinMode(SENSOR_POWER_PIN, OUTPUT);
    digitalWrite(SENSOR_POWER_PIN, HIGH); // La expansora arranca encendida
  }

  if (en_ble) {
    bleScanner.begin();
  }

  /*ACA TENGO QUE PONER EL SENSOR QUE VOY A UTILIZAR*/
  sensor = new DS18B20();

  if (en_modem) {
    asegurarModemEncendido(); // Asegurar que el módem esté encendido y respondiendo a comandos AT
  } else {
    DVL_PRINTLN("[MODEM] Deshabilitado por configuracion (EN_MODEM=0).");
    TINY_GSM_USE_WIFI = true;
    TINY_GSM_USE_GPRS = false;
  }

  static const esp_task_wdt_config_t wdt_config = {
      .timeout_ms = WDT_TIMEOUT * 1000,
      .idle_core_mask = (1 << portNUM_PROCESSORS) - 1, // ambos cores
      .trigger_panic = true};

  // Inicializa el watchdog
  esp_task_wdt_delete(NULL); // Elimina la tarea actual del watchdog anterior
  esp_task_wdt_deinit();     // Desactiva completamente el WDT actual
  esp_task_wdt_init(&wdt_config); // Ahora si, lo inicializa con 120 segundos
  esp_task_wdt_add(NULL);         // Agrega la tarea actual al nuevo WDT

  flash_init();
  initADC();
  initTensionAlimentacion();
  initMotorEventos();

  // Inicializacion del sensor
  sensor->begin();

  // Seteo el LED output
  pinMode(LED_PIN, OUTPUT); // Seteo el LED OFF

  /*BOToN AP*/
  pinMode(AP_BUTTON_PIN,
          INPUT_PULLUP); // Boton con logica inversa (presionado = LOW)

  /*LECTURA ID*/
  ident = leer_de_flash("ident", "60000");
  ident.toUpperCase();

  topic1 = "DVL/LILY-GO/" + ident;
  topic1.toUpperCase();
  DVL_PRINT("TOPIC MQTT: ");
  DVL_PRINTLN(topic1);

  /*CONFIGURACIoN WEB SERVER ADMIN*/
  preferences.begin("mqtt", true);
  MQTT_BROKER = preferences.getString(
      // "ip", "192.168.7.24"); // test old ingenieria 
      "ip", "iot.tcsa.com.ar"); // test y produccion
  MQTT_PORT = preferences.getInt(
      // "port", 1884); // test ingenieria
      "port", 1883); // produccion
  preferences.end();

  /*BROKER MQTT*/
  DVL_PRINT("Broker cargado: ");
  DVL_PRINT(MQTT_BROKER);
  DVL_PRINT("  Puerto: ");
  DVL_PRINTLN(MQTT_PORT);

  // La carga del WiFi se movio al principio del setup para verificar el modo AP

  if (en_wifi == 1 && ssid.length() > 0) {
    conectar_WiFi();
  } else if (en_wifi == 2) {
    wifiConfigurado = false;
    TINY_GSM_USE_WIFI = false;
    TINY_GSM_USE_GPRS = (en_modem != 0);
    iniciarBridgeAP();
  } else {
    wifiConfigurado = false;
    if (en_modem) {
      TINY_GSM_USE_WIFI = false;
      TINY_GSM_USE_GPRS = true;
    } else {
      TINY_GSM_USE_WIFI = true;
      TINY_GSM_USE_GPRS = false;
    }
  }

  lectura_flash();
  cargarConfiguracionParser();

  /*Configuracion MQTT*/
  mqtt.setSocketTimeout(20);
  mqtt.setKeepAlive(120);
  mqtt.setBufferSize(2048);
  mqtt.setServer(MQTT_BROKER.c_str(), MQTT_PORT);
  mqtt.setCallback(mqttCallback);

  preferences.begin("fota", true);
  String storedURL = preferences.getString("url", "");
  preferences.end();

  if (storedURL.length() == 0) {
    preferences.begin("fota", false);
    preferences.putString("url", "https://raw.githubusercontent.com/");
    preferences.end();
  }
}

void loop() {

  mqtt.loop();
  if (mqtt.connected()) {
    mqttUltimaConexionOK = millis();
    if (TINY_GSM_USE_WIFI) {
      wifiMqttFailCount = 0;
    }
    FOTA.checkAndPublishPostBootResult();
  }
  unsigned long now = millis();
  static unsigned long unahora = 0;
  static int activeMqttClient = 0; // 0=ninguno, 1=WiFi, 2=GPRS
  static unsigned long lastNoDataMessage = 0;
  static bool firstKeepAliveSent = false;
  static unsigned long last_10ms_event = 0;
  static unsigned long last_100ms_event = 0;
  static unsigned long last_1s_event = 0;

  // Estructura principal de tiempo
  if (now - last_1s_event >= 1000) {
    last_1s_event = now;
  }

  if (now - last_100ms_event >= 100) {
    static float vPrinActual = 0.0f;
    static float vBackActual = 0.0f;
    static unsigned long lastTensionRead = 0;
    if (now - lastTensionRead >= 500 || lastTensionRead == 0) {
      lastTensionRead = now;
      vPrinActual = leer_tension_principal();
      vBackActual = leer_tension_backup();
    }
    procesarMotorEventos(vPrinActual, vBackActual, ADCValue[0], ADCValue[1]);
    last_100ms_event = now;
    if (++cADC >= tADC) {
      procesarADC(ADCValue);
      cADC = 0;
    }
  }

  if (now - last_10ms_event >= 10) {
    last_10ms_event = now;
  }

  // (La deteccion del boton AP ahora se maneja en la tarea paralela
  // buttonTaskTracker)

  // ========== FASE GPS E INICIALIZACION DE MODEM ==========
  if (faseGPS) {
    if (!en_modem) {
      DVL_PRINTLN("[MODEM] Deshabilitado por configuracion (EN_MODEM=0). Omitiendo GPS e inicio GSM.");
      faseGPS = false;
      faseGPRS_WIFI = true;
      digitalWrite(LED_PIN, false);
    } else {
      if (en_gps && tiempoLimiteGPS > 0) {
        DVL_PRINTLN("[GPS] Entrando a fase GPS bloqueante...");
        enableGPS();
        float lat, lon;
        int gpsYear = 0, gpsMonth = 0, gpsDay = 0;
        int gpsHour = 0, gpsMinute = 0, gpsSecond = 0;
        unsigned long tiempoInicioBloqueo = millis();
        bool fix_conseguido = false;

        while (!fix_conseguido &&
               millis() - tiempoInicioBloqueo < tiempoLimiteGPS) {

          esp_task_wdt_reset();
          if (modem.getGPS(&lat, &lon, nullptr, nullptr, nullptr, nullptr,
                           nullptr, &gpsYear, &gpsMonth, &gpsDay,
                           &gpsHour, &gpsMinute, &gpsSecond)) {
            fix_conseguido = true;
            setClockFromGpsUtc(gpsYear, gpsMonth, gpsDay,
                               gpsHour, gpsMinute, gpsSecond);
            String nuevaLat = String(lat, 6);
            String nuevaLon = String(lon, 6);
            setLocationValid(true);

            setLatitude(nuevaLat);
            setLongitude(nuevaLon);
            ultimaLat = nuevaLat;
            ultimaLon = nuevaLon;

            DVL_PRINTLN("GPS FIX conseguido:");
            DVL_PRINTLN("Latitud actual: " + ultimaLat);
            DVL_PRINTLN("Longitud actual: " + ultimaLon);

            guardar_en_flash("lat", nuevaLat);
            guardar_en_flash("lon", nuevaLon);
            esp_task_wdt_reset();
          }

          // Parpadeo LED sin delay bloqueante
          static unsigned long lastBlink = 0;
          if (millis() - lastBlink > 300) {
            digitalWrite(LED_PIN, !digitalRead(LED_PIN));
            lastBlink = millis();
            esp_task_wdt_reset();
          }
          esp_task_wdt_reset();
          delay(10); // pequeño delay para no saturar CPU
        }

        // Apagamos GPS antes de pasar a fase de datos (sin reiniciar hardware del modem)
        disableGPS();
        delay(500);
      } else {
        DVL_PRINTLN("[GPS] Omitido (EN_GPS=0). Iniciando modem directamente para conexion celular...");
      }

      // Inicializacion supervisada del modem (se ejecuta siempre que en_modem == 1, con o sin GPS)
      esp_task_wdt_reset();
      if (!modem.init()) {
        DVL_PRINTLN("[MODEM] Fallo en modem.init()");
        contadorErroresModem++;
        DVL_PRINT("[MODEM] Contador de errores de modem: ");
        DVL_PRINTLN(contadorErroresModem);

        if (contadorErroresModem >= limiteErroresModem) {
          DVL_PRINTLN("[MODEM] Se alcanzo el limite de errores. Reiniciando modem...");
          modemRestart(); // Reinicio completo del modem
          contadorErroresModem = 0;
          delay(3000);
          esp_task_wdt_reset();

          if (!modem.init()) {
            DVL_PRINTLN("[MODEM] Fallo tras reinicio forzado del modem. Reiniciando placa...");
            ESP.restart();
          } else {
            DVL_PRINTLN("[MODEM] Modem recuperado.");
            isModemReady = true;
            preconfigureModemAPN(modem, apn);
            faseGPS = false;
            faseGPRS_WIFI = true;
            digitalWrite(LED_PIN, false);
          }
        }
      } else {
        DVL_PRINTLN("[MODEM] Modem iniciado correctamente.");
        isModemReady = true;
        preconfigureModemAPN(modem, apn);
        faseGPS = false;
        faseGPRS_WIFI = true;
        digitalWrite(LED_PIN, false);
      }
    }
  }

  /*ACA SE FIJA SI ESTOY CONECTADO A WIFI O A RED CELULAR (USANDO ESTADO CACHEADO)*/
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 10000) { // cada 10 segundos
    if (TINY_GSM_USE_WIFI && WiFi.status() == WL_CONNECTED) {
      DVL_PRINTLN("Conectado por WiFi");
    } else if (TINY_GSM_USE_GPRS && isModemConnected && isGprsActive) {
      DVL_PRINTLN("Conectado por GPRS (" + getGSMTech() + ")");
    } else {
      DVL_PRINTLN("No hay conexion activa");
    }
    lastCheck = millis();
  }

  // ========== FASE GPRS/WIFI ==========
  if (faseGPRS_WIFI) {

    if (wifiReconfigPending) {
      wifiReconfigPending = false;
      wifiMqttFailCount = 0;
      lastReconnectAttempt = 0;
      if (en_wifi == 1) {
        mqtt.disconnect();
        if (ssid.length() > 0) {
          DVL_PRINTLN("[WIFI] Aplicando nueva configuracion WiFi: " + ssid);
          WiFi.disconnect(false, false);
          TINY_GSM_USE_WIFI = true;
          TINY_GSM_USE_GPRS = false;
        } else {
          DVL_PRINTLN("[WIFI] Credenciales WiFi borradas.");
          WiFi.disconnect(true, false);
          if (en_modem) {
            TINY_GSM_USE_WIFI = false;
            TINY_GSM_USE_GPRS = true;
          }
        }
      }
    }

    if (now - unahora >= (60UL * 1000UL * 60UL)) { // contador 1 hora
      unahora = now;
      if (en_wifi == 1 && ssid.length() > 0 && WiFi.status() != WL_CONNECTED) {
        DVL_PRINTLN("[WIFI] Reintento periodico (1h) de conexion a red WiFi...");
        wifiMqttFailCount = 0;
        lastReconnectAttempt = 0;
        TINY_GSM_USE_WIFI = true;
        TINY_GSM_USE_GPRS = false;
      }
    }

    if (TINY_GSM_USE_WIFI && !TINY_GSM_USE_GPRS) {
      if (activeMqttClient != 1) {
        mqtt.disconnect();
        mqtt.setClient(espClient);
        activeMqttClient = 1;
        lastReconnectAttempt = 0;
      }
      if (WiFi.status() != WL_CONNECTED) {
        if (ssid.length() > 0) {
          conectar_WiFi();
        } else if (en_modem) {
          WiFi.disconnect(true, false);
          TINY_GSM_USE_WIFI = false;
          TINY_GSM_USE_GPRS = true;
        }
      }

    } else if (!TINY_GSM_USE_WIFI && TINY_GSM_USE_GPRS && en_modem) {

      if (activeMqttClient != 2) {
        mqtt.disconnect();
        mqtt.setClient(gsmClient);
        activeMqttClient = 2;
        lastReconnectAttempt = 0;
      }
      updateNetworkConnection(modem); // Conexion y registro celular no bloqueante

      // Solo intentar activar contexto de datos GPRS cuando ya estamos registrados en una celda movil
      if (isModemConnected && !isGprsActive) {
        if (millis() - lastGprsConnectAttempt >= gprsConnectInterval) {
          lastGprsConnectAttempt = millis();
          static int gprsFailCount = 0;
          mqtt.disconnect(); // Asegurar que no quede estado MQTT previo abierto
          DVL_PRINTLN("[GPRS] Red movil registrada (" + getGSMTech() + "). Conectando sesion de datos con APN: " + apn + "...");
          esp_task_wdt_reset();
          if (modem.gprsConnect(apn.c_str(), gprsUser, gprsPass)) {
            esp_task_wdt_reset();
            isGprsActive = true;
            gprsFailCount = 0;
            lastReconnectAttempt = 0; // Conectar a MQTT inmediatamente
            DVL_PRINTLN("[GPRS] Sesion de datos conectada correctamente. IP: " + modem.localIP().toString());
            if (modemDebugLevel >= 1) {
              DVL_PRINTLN(getModemDetailedStatus(modem));
            }
            // MQTT Broker setup
            mqtt.setServer(MQTT_BROKER.c_str(), MQTT_PORT);
            mqtt.setCallback(mqttCallback);
          } else {
            esp_task_wdt_reset();
            isGprsActive = false;
            gprsFailCount++;
            DVL_PRINTF("[GPRS] Fallo al activar sesion de datos GPRS (intento %d/5)\n", gprsFailCount);
            if (modemDebugLevel >= 1) {
              DVL_PRINTLN(getModemDetailedStatus(modem));
            }
            if (gprsFailCount >= 5) {
              DVL_PRINTLN("[GPRS] 5 fallos consecutivos de sesion GPRS. Reiniciando modem para limpiar contexto PDP...");
              gprsFailCount = 0;
              modemRestart();
            }
          }
        }
      }
    }
  }

  // Atiende avisos de hora aun cuando NTP falla o no hay sesion de datos.
  if (en_modem && TINY_GSM_USE_GPRS) {
    serviceClockFromModem(modem, isModemConnected && isGprsActive);
  }

  bool hasNetwork = (TINY_GSM_USE_WIFI && WiFi.status() == WL_CONNECTED) ||
                    (TINY_GSM_USE_GPRS && isModemConnected && isGprsActive);

  if (!hasNetwork && mqtt.connected()) {
    mqtt.disconnect();
  }

  if (hasNetwork && !mqtt.connected()) {
    uint32_t t = millis();
    if (lastReconnectAttempt == 0 || t - lastReconnectAttempt > 10000) {
      lastReconnectAttempt = t;
      if (TINY_GSM_USE_WIFI && activeMqttClient != 1) {
        mqtt.setClient(espClient);
        activeMqttClient = 1;
      } else if (TINY_GSM_USE_GPRS && activeMqttClient != 2) {
        mqtt.setClient(gsmClient);
        activeMqttClient = 2;
      }
      esp_task_wdt_reset();
      bool mqttOk = mqttConnect();
      esp_task_wdt_reset();

      if (TINY_GSM_USE_WIFI) {
        if (mqttOk) {
          wifiMqttFailCount = 0;
        } else {
          wifiMqttFailCount++;
          DVL_PRINTF("[WIFI] Fallo conexion MQTT sobre WiFi (%d/%d)\n",
                     wifiMqttFailCount, WIFI_MQTT_MAX_FAILS);
          if (en_modem && wifiMqttFailCount >= WIFI_MQTT_MAX_FAILS) {
            DVL_PRINTLN("[WIFI->GPRS] WiFi asociado pero sin acceso al broker MQTT. Conmutando a modem celular...");
            wifiMqttFailCount = 0;
            mqtt.disconnect();
            if (en_wifi == 1) {
              WiFi.disconnect(true, false);
            }
            TINY_GSM_USE_WIFI = false;
            TINY_GSM_USE_GPRS = true;
            unahora = millis();
            lastReconnectAttempt = 0;
            mqttUltimaConexionOK = millis();
          }
        }
      }
    }
  }

  bleScanner.loop(); // Tambien atiende EN_BLE=0 para detener y limpiar.
  {
    static std::vector<MokoSensorData> blePeriodData;
    static unsigned long lastBlePublish = 0;
    static unsigned long lastBleDebugLog = 0;
    static bool firstBlePending = true;
    if (!en_ble) {
      blePeriodData.clear();
      lastBlePublish = lastBleDebugLog = 0;
      firstBlePending = true;
    } else {
      const unsigned long bleNow = millis();
      if (lastBlePublish == 0) lastBlePublish = bleNow;
      auto storePeriodReading = [&](const MokoSensorData &data) {
        for (auto &existing : blePeriodData) {
          if (existing.mac == data.mac && existing.frameType == data.frameType &&
              existing.uuid == data.uuid) {
            // Una transicion mas nueva puede llegar antes que el cierre del scan.
            if ((int32_t)((uint32_t)data.lastUpdate - (uint32_t)existing.lastUpdate) >= 0)
              existing = data;
            return;
          }
        }
        blePeriodData.push_back(data);
      };
      auto feedEventEngine = [&](const MokoSensorData &bleData) {
        float bTemp = (bleData.temperature != 0.0f) ? bleData.temperature : 0.0f;
        float bHum  = (bleData.humidity != 0.0f) ? bleData.humidity : 0.0f;
        bool hasDoor = bleData.hasDoorOpen || bleData.hasDoorStatus;
        bool hasMov  = bleData.hasMotionStatus || bleData.hasPirRaw;
        float bDoor = bleData.hasDoorOpen ? (bleData.doorOpen ? 1.0f : 0.0f) : (float)bleData.door;
        float bMov  = bleData.hasMotionStatus ? (float)bleData.motion : (bleData.hasPirRaw ? (float)bleData.pirRaw : 0.0f);
        float bBatMv = (bleData.batteryMv > 0 && bleData.batteryMv != UINT16_MAX)
                           ? (float)bleData.batteryMv
                           : 0.0f;
        actualizarDatosBLE(bleData.mac, bTemp, bHum, bDoor, bMov, bBatMv, hasDoor, hasMov);
      };
      auto publishBleData = [&](const MokoSensorData &bleData, const String &date) {
        // Topic for BLE: DVL/LILY-GO/<ident>/BLE/<MAC>[/<SUBTOPICO>]
        String topicBLE = "DVL/LILY-GO/" + ident + "/BLE/" + bleData.mac;
        String subtopicoBLE = resolverSubtopicoBLE(bleData);
        if (subtopicoBLE.length() > 0) {
          topicBLE += "/" + subtopicoBLE;
        }
        topicBLE.toUpperCase();

        unsigned long numPkt = obtener_y_avanzar_numero_paquete();

        String jsonBLE = create_mqtt_json_ble(
            topicBLE, ident, date, bleData, ultimaLat, ultimaLon,
            leer_tension_backup(), leer_tension_principal(), numPkt);

        if (jsonBLE.length() == 0) {
          DVL_PRINTLN("Se omite envio BLE: JSON sin memoria.");
          return;
        }

        if (mqtt.connected()) {
          if (publish_mqtt_json(topicBLE, jsonBLE)) {
            mqttUltimaConexionOK = millis();
          } else {
            DVL_PRINTLN("Fallo al publicar BLE online");
          }
        } else {
          flash_save_packet(jsonBLE.c_str());
          DVL_PRINTLN("MQTT desconectado. Datos BLE guardados en flash.");
        }
      };

      if (bleScanner.hasNewData()) {
        std::vector<MokoSensorData> bleDataList = bleScanner.getLatestData();
        for (const auto &bleData : bleDataList) {
          feedEventEngine(bleData);
          storePeriodReading(bleData);
        }

        // Diagnostico BLE: una linea por MAC de esta ventana cada 15 s.
        uint8_t dbgLvl = bleDebugLevel.load();
        if (dbgLvl == 0) lastBleDebugLog = 0;
        if (dbgLvl >= 1 && (lastBleDebugLog == 0 ||
                            bleNow - lastBleDebugLog >= 15000UL)) {
          for (size_t i = 0; i < bleDataList.size(); ++i) {
            bool first = true;
            for (size_t j = 0; j < i; ++j)
              if (bleDataList[j].mac == bleDataList[i].mac) { first = false; break; }
            if (!first) continue;

            // Priorizar la trama de esta MAC que traiga batteryMv valido (ej. 0x70/0x40 sobre 0x50).
            const MokoSensorData *best = &bleDataList[i];
            if (best->batteryMv == 0 || best->batteryMv == UINT16_MAX) {
              for (size_t k = i + 1; k < bleDataList.size(); ++k) {
                if (bleDataList[k].mac == best->mac &&
                    bleDataList[k].batteryMv > 0 &&
                    bleDataList[k].batteryMv != UINT16_MAX) {
                  best = &bleDataList[k];
                  break;
                }
              }
            }

            const char *protocol = best->uuid == "EA01" ? "EA01" :
                                   best->uuid == "620A" ? "620A" :
                                   (best->frameType >= 0x40 && best->frameType <= 0x70)
                                       ? "FEAB/H4" : "NO_IDENTIFICADO";
            const char *name = best->name.length() ? best->name.c_str() : "(sin nombre)";
            if (best->batteryMv > 0 && best->batteryMv != UINT16_MAX) {
              DVL_PRINTF("[BLE OK] name=%s MAC=%s servicio=%s RSSI=%d battery_mv=%u\n",
                         name, best->mac.c_str(), protocol, best->rssi, (unsigned)best->batteryMv);
            } else {
              DVL_PRINTF("[BLE OK] name=%s MAC=%s servicio=%s RSSI=%d battery_mv=n/d\n",
                         name, best->mac.c_str(), protocol, best->rssi);
            }
          }
          if (!bleDataList.empty()) lastBleDebugLog = bleNow;
        }
      }

      const bool stimeDue = (firstBlePending && !blePeriodData.empty()) ||
                            (publishInterval > 0 && bleNow - lastBlePublish >= publishInterval * 1000UL);

      // Publicaciones inmediatas por transicion de puerta (alimentan MotorEventos al instante).
      const auto doorChanges = bleScanner.getDoorChanges();
      for (const auto &data : doorChanges) {
        feedEventEngine(data);
        publishBleData(data, printCurrentTime());
        if (!stimeDue) {
          storePeriodReading(data);
        }
      }

      if (stimeDue) {
        for (const auto &data : blePeriodData) publishBleData(data, printCurrentTime());
        blePeriodData.clear();
        firstBlePending = false;
        lastBlePublish = bleNow;
      }
    }
  }

  /*LOOP CADA 5 SEGUNDOS*/
  if (en_sensor) {
    // ---- LECTURA SENSOR ----
    if (now - last_Sensor_read > Sensor_read_Interval) {
      last_Sensor_read = now;
      float valor = sensor->readValue(); // Lee valor actual del sensor
      valorStr = String(valor, 2);       // Guarda en string para el JSON
      esp_task_wdt_reset();
    }

    /*DE ACa SALE LA LECTURA DEL SENSOR Y SU REINICIO SI SE TILDA*/
    sensor->loop();
  }

  // ---- LECTURA DE FLASH (vaciado por lotes para no bloquear loop/WDT) ----
  if (now - last_flash_read > Packets_read_Interval) {
    last_flash_read = now;
    const int MAX_FLASH_BATCH = 5;
    int sentInBatch = 0;
    int attempts = 0;
    bool networkReady = mqtt.connected() &&
                        ((WiFi.status() == WL_CONNECTED) ||
                         (en_modem && isGprsActive && isModemConnected));

    while (networkReady && !flash_buffer_empty() &&
           sentInBatch < MAX_FLASH_BATCH && attempts < (MAX_FLASH_BATCH * 2)) {
      attempts++;
      const char *packetStr = flash_get_next_packet();
      esp_task_wdt_reset();

      if (packetStr == nullptr) {
        if (flash_buffer_empty()) break;
        continue; // Saltar entrada faltante/corrupta ya avanzada
      }

      String sendTopic = topic1;
      DynamicJsonDocument doc(2048);
      if (!deserializeJson(doc, packetStr) && doc.containsKey("topic")) {
        sendTopic = doc["topic"].as<String>();
      }

      if (publish_mqtt_json(sendTopic, String(packetStr))) {
        flash_mark_packet_sent();
        mqttUltimaConexionOK = millis();
        sentInBatch++;
        mqtt.loop();
        vTaskDelay(1);
      } else {
        break;
      }

      networkReady = mqtt.connected() &&
                     ((WiFi.status() == WL_CONNECTED) ||
                      (en_modem && isGprsActive && isModemConnected));
    }
  }

  // ---- ENViO DATOS CADA INTERVALO ----  //
  if (now - lastPublish > publishInterval * 1000) {

    lastPublish = now;

    if (WiFi.status() == WL_CONNECTED) {
      updateClockFromNTP_wifi();
    }

    DVL_PRINT("Dato sensor: ");
    DVL_PRINTLN(valorStr);

    if (en_sensor == 1) {
      float valSensor = valorStr.toFloat();
      if (valSensor >= -20.0 && valSensor <= 50.0) {
        DVL_PRINT("Sensor habilitado. Enviando dato por MQTT...");

        String topicSensor = topic1 + "/DS18B20";
        topicSensor.toUpperCase();

        unsigned long numPkt = obtener_y_avanzar_numero_paquete();
        String jsonsensor = create_mqtt_json_sensor(
            topicSensor, ident, valorStr, printCurrentTime(), numPkt);

        if (mqtt.connected()) {

          if (topicSensor.length() == 0 || jsonsensor.length() == 0) {
            DVL_PRINTLN(" ERROR: Topico o mensaje MQTT vacio. No se publica.");
          } else {
            if (publish_mqtt_json(topicSensor, jsonsensor)) {
              mqttUltimaConexionOK = millis(); //  Reset al publicar con exito
            }
          }

        } else {
          flash_save_packet(jsonsensor.c_str());

          DVL_PRINTLN(mqtt.connected());

          DVL_PRINTLN(WiFi.status());
        }
      } else {
        DVL_PRINT("Lectura de sensor fuera de rango (-20 a +50), descartada: ");
        DVL_PRINTLN(valorStr);
      }
    }

    if (en_serial == 1) {

      DVL_PRINT("Serial habilitado. Enviando dato por MQTT...");

      String topicSerial = topic1 + "/SERIAL";
      topicSerial.toUpperCase();

      unsigned long numPkt = obtener_y_avanzar_numero_paquete();
      String jsonserial = create_mqtt_json_serial(
          topicSerial, ident, sensorValues[0], sensorValues[1], sensorValues[2],
          sensorValues[3], sensorValues[4], sensorValues[5], sensorValues[6],
          sensorValues[7], sensorValues[8], sensorValues[9], sensorValues[10],
          sensorValues[11], sensorValues[12], sensorValues[13],
          sensorValues[14], sensorValues[15], printCurrentTime(), ultimaLat,
          ultimaLon, numPkt);

      if (mqtt.connected()) {

        if (topicSerial.length() == 0 || jsonserial.length() == 0) {
          DVL_PRINTLN(" ERROR: Topico o mensaje MQTT vacio. No se publica.");
        } else {
          if (publish_mqtt_json(topicSerial, jsonserial)) {
            mqttUltimaConexionOK = millis(); //  Reset al publicar con exito
          }
        }

      } else {

        flash_save_packet(jsonserial.c_str());
        DVL_PRINTLN(mqtt.connected());
        DVL_PRINTLN(WiFi.status());
      }
    }

    if (en_modbus == 1) {

      DVL_PRINT("Modbus habilitado. Enviando dato por MQTT...");

      for (int frameIdx = 1; frameIdx <= MODBUS_MAX_FRAMES; frameIdx++) {
        ModbusFrameCfg frame;
        if (!modbus_get_frame(frameIdx, frame) || !frame.used) {
          continue;
        }

        // Un topic por consulta configurada (idx), incluso para el mismo esclavo.
        String topicModbus = topic1 + "/MODBUS/" + String(frameIdx);
        topicModbus.toUpperCase();

        unsigned long numPkt = obtener_y_avanzar_numero_paquete();
        String jsonmodbus = create_mqtt_json_modbus(
            topicModbus, ident, printCurrentTime(), ultimaLat, ultimaLon,
            numPkt, frameIdx);

        if (mqtt.connected()) {
          if (topicModbus.length() == 0 || jsonmodbus.length() == 0) {
            DVL_PRINTLN(" ERROR: Topico o mensaje MQTT vacio. No se publica.");
          } else if (publish_mqtt_json(topicModbus, jsonmodbus)) {
            mqttUltimaConexionOK = millis();
          } else {
            DVL_PRINTLN("Fallo al publicar sensor Modbus online");
          }
        } else {
          flash_save_packet(jsonmodbus.c_str());
          DVL_PRINTLN("MQTT desconectado. Datos Modbus guardados en flash.");
        }
      }
    }

    if (en_adc == 1) {
      DVL_PRINT("ADC habilitado. Enviando reporte ADC...");
      String topicADC = topic1 + "/ADC";
  topicADC.toUpperCase();
      String jsonadc = create_mqtt_json_adc(
          topicADC, ident, printCurrentTime(), ADCValue[0], ADCValue[1]);

      if (mqtt.connected()) {
        if (publish_mqtt_json(topicADC, jsonadc)) {
          mqttUltimaConexionOK = millis();
        }
      } else {
        flash_save_packet(jsonadc.c_str());
      }
    }

    esp_task_wdt_reset();
  }

  // Keep Alive: envio inmediato al conectar por primera vez a MQTT y luego cada keepAliveInterval segundos
  bool dueInitialKA = (!firstKeepAliveSent && mqtt.connected());
  bool duePeriodicKA = (now - lastNoDataMessage >= keepAliveInterval * 1000UL);
  if (dueInitialKA || duePeriodicKA) {
    String cType = "NO_CONECTADO";
    String cDetail = "N/A";
    String rsrq = "N/A";
    String rsrp = "N/A";
    String rssi = "N/A";

    if (WiFi.status() == WL_CONNECTED) {
      cType = "WIFI";
      cDetail = WiFi.SSID();
      rssi = String(WiFi.RSSI());
    } else if (en_modem && (isGprsActive || isModemConnected)) {
      cType = "GSM";
      cDetail = getGSMTech();
      if (mqtt.connected()) {
        getModemSignalInfo(modem, rsrq, rsrp, rssi);
      }
    }

    // Consultar info unica del modem solo cuando ya esta inicializado, maximo cada 30s
    if (en_modem && isModemReady && (modemIMEI.length() < 10 || modemICCID.length() < 10)) {
      static unsigned long lastModemQuery = 0;
      if (lastModemQuery == 0 || (millis() - lastModemQuery > 30000)) {
        modemIMEI = modem.getIMEI();
        modemIMSI = modem.getIMSI();
        modemICCID = modem.getSimCCID();
        modemICCID.toUpperCase();
        lastModemQuery = millis();
      }
    }

    if (mqtt.connected()) {
      String jsonKeepAlive = create_mqtt_json_keepalive(
          topic1, ident, printCurrentTime(), ultimaLat, ultimaLon, versionado,
          rebootCount, cType, cDetail, modemIMEI, modemIMSI, modemICCID, rsrq,
          rsrp, rssi, leer_tension_backup(), leer_tension_principal());
      if (publish_mqtt_json(topic1, jsonKeepAlive)) {
        firstKeepAliveSent = true;
      }
    } else if (modemDebugLevel >= 1) {
      DVL_PRINTLN("[MQTT-DBG] Keep-Alive omitido: esperando conexion activa al broker MQTT...");
    }
    lastNoDataMessage = millis();
  }

  if (mqttActivo && millis() - mqttUltimaConexionOK > MQTT_TIMEOUT) {
    DVL_PRINTLN("🕒 Tiempo sin reconexion MQTT superado. Reiniciando...");
    delay(1000);
    ESP.restart();
  }

  // ---- OTRAS FUNCIONES ----

  escucharComandos();
  FOTA.processPending();

  // Solo leo SerialSecundario si está habilitado EN_SERIAL
  if (en_serial == 1) {
    leerSensorSerial(SensorSerial);
  } else if (en_serial == 2) {
    leerYRetransmitirSerial(SensorSerial);
  }

  // Solo ciclo Modbus si está habilitado
  if (en_modbus && modbus_get_enabled()) {
    modbus_loop();
  }

  if (en_wifi == 2) {
    mantenerBridgeAP();
  }
  actualizarLED();
  esp_task_wdt_reset(); // Alimenta el WDT de loopTask
  vTaskDelay(1);        // Cede CPU 1 a IDLE1 para alimentar su WDT y evitar busy-wait al 100%
}

void actualizarLED() {
  unsigned long now = millis();

  // 1. MQTT Activo y debidamente conectado
  if (mqttActivo && mqtt.connected() &&
      (now - mqttUltimaConexionOK <= MQTT_TIMEOUT)) {
    int seqMQTT = now % 5000; // Ciclo de 5 segundos

    if (WiFi.status() == WL_CONNECTED) {
      // WiFi: 1 parpadeo de apagado cada 5 segundos
      if (seqMQTT >= 0 && seqMQTT < 100) {
        digitalWrite(LED_PIN, LOW);
      } else {
        digitalWrite(LED_PIN, HIGH);
      }
    } else {
      // GPRS: 2 parpadeos de apagado cada 5 segundos
      if ((seqMQTT >= 0 && seqMQTT < 100) || (seqMQTT > 200 && seqMQTT < 300)) {
        digitalWrite(LED_PIN, LOW);
      } else {
        digitalWrite(LED_PIN, HIGH);
      }
    }
    return;
  }

  // Si no hay conexion a MQTT, dependemos de que red estemos usando.
  int seq = now % 2000; // Ciclo general de 2 segundos para las secuencias

  // 2. Conectado a WiFi -> Triple parpadeo veloz (3 destellos cortos cada 2
  // seg)
  if (WiFi.status() == WL_CONNECTED) {
    if ((seq >= 0 && seq < 100) || (seq > 200 && seq < 300) ||
        (seq > 400 && seq < 500)) {
      digitalWrite(LED_PIN, HIGH);
    } else {
      digitalWrite(LED_PIN, LOW);
    }
    return;
  }

  // 3. Conectado a GPRS -> Parpadeo singular y corto (1 latido cada 2 seg)
  if (en_modem && (isGprsActive || isModemConnected)) {
    if (seq >= 0 && seq < 200) { // 200ms prendido, 1800ms apagado
      digitalWrite(LED_PIN, HIGH);
    } else {
      digitalWrite(LED_PIN, LOW);
    }
    return;
  }

  // 4. Completamente Desconectado -> LED Apagado
  digitalWrite(LED_PIN, LOW);
}

unsigned long obtener_y_avanzar_numero_paquete() {
  unsigned long actual = numeroPaquete;
  numeroPaquete++;
  if (numeroPaquete >= 7000)
    numeroPaquete = 0;
  return actual;
}

void imprimirDiagnosticoWiFi() {
  const char *hostname = WiFi.getHostname();

  DVL_PRINTLN("");
  DVL_PRINTLN("========== DIAGNOSTICO WIFI ==========");
  DVL_PRINT("ID LILY: ");
  DVL_PRINTLN(ident);
  DVL_PRINT("Hostname: ");
  DVL_PRINTLN(hostname ? hostname : "N/A");
  DVL_PRINT("SSID: ");
  DVL_PRINTLN(WiFi.SSID());
  DVL_PRINT("BSSID/AP MAC: ");
  DVL_PRINTLN(WiFi.BSSIDstr());
  DVL_PRINT("MAC LILY (STA): ");
  DVL_PRINTLN(WiFi.macAddress());
  DVL_PRINT("IP asignada: ");
  DVL_PRINTLN(WiFi.localIP());
  DVL_PRINT("Mascara de red: ");
  DVL_PRINTLN(WiFi.subnetMask());
  DVL_PRINT("Gateway: ");
  DVL_PRINTLN(WiFi.gatewayIP());
  DVL_PRINT("DNS primario: ");
  DVL_PRINTLN(WiFi.dnsIP(0));
  DVL_PRINT("DNS secundario: ");
  DVL_PRINTLN(WiFi.dnsIP(1));
  DVL_PRINT("Canal WiFi: ");
  DVL_PRINTLN(WiFi.channel());
  DVL_PRINT("RSSI: ");
  DVL_PRINT(WiFi.RSSI());
  DVL_PRINTLN(" dBm");
  DVL_PRINTLN("Asignacion IP: DHCP");
  DVL_PRINT("Broker MQTT: ");
  DVL_PRINT(MQTT_BROKER);
  DVL_PRINT(":");
  DVL_PRINTLN(MQTT_PORT);
  DVL_PRINTLN("======================================");
}

void conectar_WiFi() {
  if (en_wifi != 1 || ssid.length() == 0) {
    if (en_wifi != 1) {
      DVL_PRINTLN("WiFi no habilitado en modo Cliente (EN_WIFI != 1).");
    } else {
      DVL_PRINTLN("WiFi sin SSID configurado.");
    }
    wifiConfigurado = false;
    if (en_modem) {
      TINY_GSM_USE_WIFI = false;
      TINY_GSM_USE_GPRS = true;
    } else {
      TINY_GSM_USE_WIFI = true;
      TINY_GSM_USE_GPRS = false;
    }
    return;
  }

  DVL_PRINTLN("Intentando conectar a WiFi guardada...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), password.c_str());

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
    delay(500);
    DVL_PRINT(".");
    esp_task_wdt_reset();
  }

  if (WiFi.status() == WL_CONNECTED) {
    DVL_PRINTLN("Conectado a WiFi!");
    wifiConfigurado = true;
    wifiMqttFailCount = 0;
    TINY_GSM_USE_WIFI = true;
    TINY_GSM_USE_GPRS = false;
    imprimirDiagnosticoWiFi();
  } else {
    DVL_PRINTLN("No se pudo conectar a WiFi.");
    wifiConfigurado = false;
    if (en_modem) {
      WiFi.disconnect(true, false);
      TINY_GSM_USE_WIFI = false;
      TINY_GSM_USE_GPRS = true;
    } else {
      TINY_GSM_USE_WIFI = true;
      TINY_GSM_USE_GPRS = false;
    }
  }
}
