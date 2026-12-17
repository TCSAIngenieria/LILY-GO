#ifndef BLE_MOKO_H
#define BLE_MOKO_H

#include <Arduino.h>
// Reordering includes: NimBLEDevice.h should be first as it sets up the
// environment
#include <NimBLEAdvertisedDevice.h>
#include <NimBLEDevice.h>
#include <NimBLEScan.h>
#include <NimBLEUtils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <atomic>
#include <vector>
#include <utility>

extern std::atomic<uint8_t> bleDebugLevel; // 0=apagado, 1=sensores aceptados, 2=visibles

void setBlePausedForFota(bool paused);
bool isBlePausedForFota();

struct MokoSensorData {
  bool valid = false;
  String name = "";
  String mac = "";
  int rssi = 0;
  float temperature = 0.0;
  float humidity = 0.0;
  uint16_t batteryMv = 0; // mV originales del anuncio; conjunto completo en H4.
  int rangingData = 0;
  int advInterval = 0;
  int deviceType = 0;
  uint16_t manufacturerId = 0;
  uint8_t frameType = 0;
  uint8_t deviceProperty = 0;
  uint8_t switchStatus = 0;
  String firmwareVersion = "";
  String ibeaconUuid = "";
  uint16_t major = 0;
  uint16_t minor = 0;
  int8_t rssi1m = 0;
  uint8_t samplingRate = 0;
  uint8_t fullScale = 0;
  uint8_t motionThresh = 0;
  float accelX = 0;
  float accelY = 0;
  float accelZ = 0;
  String rawHex = "";
  uint8_t motion = 0;
  uint8_t door = 0;
  bool doorOpen = false;
  bool hasDoorOpen = false;
  uint8_t pirRaw = 0;
  bool hasPirRaw = false;
  bool pirValid = false;
  bool hasMotionStatus = false;
  bool hasDoorStatus = false;
  String tag_id = "";
  String uuid = "";
  unsigned long lastUpdate = 0;
};

class BLEMokoScanner {
public:
  BLEMokoScanner();
  void begin();
  void loop();
  std::vector<MokoSensorData> getLatestData();
  std::vector<MokoSensorData> getDoorChanges();
  bool hasNewData();

private:
  NimBLEScan *pBLEScan;
  std::vector<MokoSensorData> latestData;
  std::vector<MokoSensorData> doorChanges;
  std::vector<std::pair<String, bool>> doorStates;
  SemaphoreHandle_t dataMutex;
  bool newDataAvailable;
  std::atomic<bool> scanEnabled;
  unsigned long lastScanTime;
  const unsigned long SCAN_INTERVAL = 300; // Pausa de 300 ms entre ventanas para coexistencia WiFi
  const int SCAN_DURATION = 5;

  friend class MyAdvertisedDeviceCallbacks;
  void noteDoor(const MokoSensorData &data);
  bool _initialized;
  bool _scanning;
  bool _scanStartFailed = false;
  unsigned long _scanStartTime;
};

String resolverSubtopicoBLE(const MokoSensorData &data);

#endif
