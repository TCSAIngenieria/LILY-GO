#include "BLE_MOKO.h"
#include "Debug.h"

#include "esp_task_wdt.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <utility>
#include <vector>

extern uint en_ble;
std::atomic<uint8_t> bleDebugLevel{0};
static std::atomic<bool> _blePausedForFota{false};

void setBlePausedForFota(bool paused) { _blePausedForFota.store(paused); }
bool isBlePausedForFota() { return _blePausedForFota.load(); }

static std::vector<std::string> bleDebugSeen;
static const size_t MAX_BLE_DEBUG_SEEN = 64;
static const size_t MAX_DOOR_STATES = 32;

static std::vector<MokoSensorData> _tempDataList;
static std::vector<MokoSensorData> _h4DataList;
static std::vector<std::pair<String, String>> _namedDevices;
static const size_t MAX_NAMED_DEVICES = 32;
static bool _foundDevice = false;

static void rememberNamedDevice(const String &cleanMac, const String &name) {
  for (auto it = _namedDevices.begin(); it != _namedDevices.end(); ++it) {
    if (it->first == cleanMac) {
      _namedDevices.erase(it);
      break;
    }
  }
  if (_namedDevices.size() >= MAX_NAMED_DEVICES) {
    _namedDevices.erase(_namedDevices.begin());
  }
  _namedDevices.emplace_back(cleanMac, name);
}

static SemaphoreHandle_t _bleMutex = nullptr;
static volatile bool _acceptResults = false;
static volatile bool _scanComplete = false;
static volatile int _scanResultCount = 0;

static const uint16_t MOKO_DOOR_MANUFACTURER_ID = 0x620A;
static const size_t MOKO_DOOR_IBEACON_LENGTH = 25;

static String cleanMacAddress(const std::string &macAddress) {
  String cleanMac = String(macAddress.c_str());
  cleanMac.replace(":", "");
  return cleanMac;
}

static void storeLatest(std::vector<MokoSensorData> &list,
                        const MokoSensorData &data) {
  for (auto &existing : list) {
    if (existing.mac == data.mac && existing.frameType == data.frameType &&
        existing.uuid == data.uuid) {
      existing = data;
      return;
    }
  }
  list.push_back(data);
}

static uint16_t readU16BE(const std::string &data, size_t index) {
  return ((uint16_t)(uint8_t)data[index] << 8) | (uint8_t)data[index + 1];
}

static bool mokoDoorTryParseAdvertisement(
    const NimBLEAdvertisedDevice *device, MokoSensorData &data) {

  if (!device->haveManufacturerData()) {
    return false;
  }

  std::string mfgData = device->getManufacturerData();
  if (mfgData.length() != MOKO_DOOR_IBEACON_LENGTH) {
    return false;
  }

  uint16_t manufacturerId =
      ((uint16_t)(uint8_t)mfgData[1] << 8) | (uint8_t)mfgData[0];
  if (manufacturerId != MOKO_DOOR_MANUFACTURER_ID ||
      (uint8_t)mfgData[2] != 0x02 || (uint8_t)mfgData[3] != 0x15) {
    return false;
  }

  uint8_t status = (uint8_t)mfgData[4];
  uint8_t doorRaw = (status >> 3) & 0x01;
  uint8_t pirRaw = status & 0x01;
  uint16_t batteryMv = readU16BE(mfgData, 18);

  data = MokoSensorData();
  data.valid = true;
  data.name =
      device->haveName() ? String(device->getName().c_str()) : "MkiBeacon";
  data.mac = cleanMacAddress(device->getAddress().toString());
  data.tag_id = data.mac;
  data.rssi = device->getRSSI();
  data.lastUpdate = millis();
  data.frameType = 0x81;
  data.uuid = "620A";
  data.manufacturerId = manufacturerId;

  data.door = doorRaw;
  data.doorOpen = doorRaw == 1;
  data.hasDoorStatus = true;
  data.hasDoorOpen = true;

  data.motion = pirRaw;
  data.pirRaw = pirRaw;
  data.hasPirRaw = true;
  data.pirValid = true;
  data.hasMotionStatus = true;

  // Rango amplio de sanidad (1 V a 15 V) para admitir packs multi-celda y filtrar basura.
  if (batteryMv >= 1000 && batteryMv <= 15000) {
    data.batteryMv = batteryMv;
  }

  data.ibeaconUuid = "";
  for (int i = 4; i <= 19; i++) {
    char buf[3];
    sprintf(buf, "%02X", (uint8_t)mfgData[i]);
    data.ibeaconUuid += String(buf);
  }
  data.major = readU16BE(mfgData, 20);
  data.minor = readU16BE(mfgData, 22);
  data.rssi1m = (int8_t)mfgData[24];

  return true;
}

class MyAdvertisedDeviceCallbacks : public NimBLEScanCallbacks {
public:
  explicit MyAdvertisedDeviceCallbacks(BLEMokoScanner *owner) : owner(owner) {}

  void onResult(const NimBLEAdvertisedDevice *advertisedDevice) override {
    if (!_acceptResults || advertisedDevice == nullptr) {
      return;
    }

    if (_bleMutex != nullptr &&
        xSemaphoreTake(_bleMutex, pdMS_TO_TICKS(100)) != pdTRUE) {
      return;
    }

    if (_acceptResults) {
      _scanResultCount = _scanResultCount + 1;
      processResult(advertisedDevice);
    }

    if (_bleMutex != nullptr) {
      xSemaphoreGive(_bleMutex);
    }
  }

  void onScanEnd(const NimBLEScanResults &scanResults, int reason) override {
    (void)scanResults;
    (void)reason;
    if (_bleMutex != nullptr) {
      xSemaphoreTake(_bleMutex, portMAX_DELAY);
    }
    if (_acceptResults) {
      _acceptResults = false;
      _scanComplete = true;
    }
    if (_bleMutex != nullptr) {
      xSemaphoreGive(_bleMutex);
    }
  }

private:
  BLEMokoScanner *owner;

  void processResult(const NimBLEAdvertisedDevice *advertisedDevice) {
    std::string macAddress = advertisedDevice->getAddress().toString();
    if (bleDebugLevel.load() >= 2) {
      bool seen = false;
      for (const auto &mac : bleDebugSeen) {
        if (mac == macAddress) {
          seen = true;
          break;
        }
      }
      if (!seen && bleDebugSeen.size() < MAX_BLE_DEBUG_SEEN) {
        bleDebugSeen.push_back(macAddress);
        DVL_PRINTF("[BLE] name=%s MAC=%s RSSI=%d\n",
                   advertisedDevice->haveName()
                       ? advertisedDevice->getName().c_str()
                       : "(sin nombre)",
                   macAddress.c_str(), advertisedDevice->getRSSI());
      }
    }

    String cleanMac = cleanMacAddress(macAddress);
    bool hasBrandName =
        advertisedDevice->haveName() &&
        (advertisedDevice->getName().find("DVL") != std::string::npos ||
         advertisedDevice->getName().find("PaPeR") != std::string::npos);
    bool hasMkName =
        advertisedDevice->haveName() &&
        advertisedDevice->getName().find("MK") != std::string::npos;
    bool named = hasBrandName || hasMkName;

    // ==================== MOKO BEACONX PRO (H4 Pro) ====================
    bool isMoko = false;
    const std::vector<uint8_t> &payload_check = advertisedDevice->getPayload();
    bool isEa01 = payload_check.size() >= 31 && payload_check[4] == 0x16 &&
                  payload_check[5] == 0x01 && payload_check[6] == 0xEA;
    for (size_t i = 0; i + 1 < payload_check.size(); i++) {
      if (payload_check[i] == 0x16 && i + 3 < payload_check.size() &&
          payload_check[i + 1] == 0xAB && payload_check[i + 2] == 0xFE) {
        isMoko = true;
        break;
      }
    }

    if (!named && !isMoko) {
      return;
    }

    if (named) {
      if (hasBrandName) {
        rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));
      }

      // MOKO Door usa manufacturer data; darle prioridad sobre los slots FEAB.
      MokoSensorData doorData;
      if (mokoDoorTryParseAdvertisement(advertisedDevice, doorData)) {
        if (!hasBrandName) {
          rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));
        }
        storeLatest(_tempDataList, doorData);
        owner->noteDoor(doorData);
        _foundDevice = true;
        return;
      }
    }

    if (isMoko) {
      const std::vector<uint8_t> &payload = advertisedDevice->getPayload();
      // --- Build rawHex string ---
      String rawHexStr = "";
      for (size_t i = 0; i < payload.size(); i++) {
        char buf[3];
        sprintf(buf, "%02X", payload[i]);
        rawHexStr += String(buf);
      }

      // --- Prepare MokoSensorData ---
      MokoSensorData h4Data;
      h4Data.valid = false;
      if (advertisedDevice->haveName()) {
        h4Data.name = String(advertisedDevice->getName().c_str());
      } else {
        h4Data.name = "unknown";
      }
      String cleanMacH4 = String(macAddress.c_str());
      cleanMacH4.replace(":", "");
      h4Data.mac = cleanMacH4;
      h4Data.rssi = advertisedDevice->getRSSI();
      h4Data.rawHex = rawHexStr;
      h4Data.lastUpdate = millis();
      h4Data.accelX = 0;
      h4Data.accelY = 0;
      h4Data.accelZ = 0;
      h4Data.motion = 0;
      h4Data.door = 0;
      h4Data.hasMotionStatus = false;
      h4Data.hasDoorStatus = false;
      h4Data.tag_id = "";
      h4Data.uuid = "";
      h4Data.temperature = 0;
      h4Data.humidity = 0;
      h4Data.rangingData = 0;
      h4Data.advInterval = 0;
      h4Data.deviceType = 0;
      h4Data.frameType = 0;
      h4Data.deviceProperty = 0;
      h4Data.switchStatus = 0;
      h4Data.firmwareVersion = "";
      h4Data.ibeaconUuid = "";
      h4Data.major = 0;
      h4Data.minor = 0;
      h4Data.rssi1m = 0;
      h4Data.samplingRate = 0;
      h4Data.fullScale = 0;
      h4Data.motionThresh = 0;

      // --- Search for MOKO Service Data (UUID 0xFEAB) in payload ---
      for (size_t i = 0; i + 1 < payload.size(); i++) {
        // AD Type 0x16 = Service Data, followed by UUID 0xFEAB (little-endian: AB FE)
        if (payload[i] == 0x16 && i + 3 < payload.size() &&
            payload[i + 1] == 0xAB && payload[i + 2] == 0xFE) {
          uint8_t frameType = payload[i + 3];
          char ftBuf[3];
          sprintf(ftBuf, "%02X", frameType);
          h4Data.uuid = String(ftBuf);

          size_t frameStart = i + 3; // position of frameType byte

          h4Data.frameType = frameType;
          // Una trama nueva sin campo de bateria (0x50) no hereda la anterior.
          h4Data.batteryMv = 0;

          switch (frameType) {
            case 0x40: { // Device Info
              if (frameStart + 14 < payload.size()) {
                h4Data.rangingData = (int8_t)payload[frameStart + 1];
                h4Data.advInterval = payload[frameStart + 2] * 100;
                
                uint16_t battMv = ((uint16_t)payload[frameStart + 3] << 8) | payload[frameStart + 4];
                h4Data.batteryMv = battMv;
                
                h4Data.deviceProperty = payload[frameStart + 5];
                h4Data.switchStatus = payload[frameStart + 6];
                
                h4Data.tag_id = "";
                for (int j = 7; j <= 12; j++) {
                  char tagBuf[3];
                  sprintf(tagBuf, "%02X", payload[frameStart + j]);
                  h4Data.tag_id += String(tagBuf);
                }
                
                char fwBuf[16];
                sprintf(fwBuf, "V%d.%d.%d", payload[frameStart + 13] >> 4, payload[frameStart + 13] & 0x0F, payload[frameStart + 14] & 0x0F);
                h4Data.firmwareVersion = String(fwBuf);

                if (frameStart + 15 < payload.size()) {
                  h4Data.deviceType = payload[frameStart + 15];
                }

                h4Data.valid = true;
              }
              break;
            }
            case 0x50: { // iBeacon
              // Notice: iBeacon payload might use slightly different index for frameType, 
              // but assuming UUID 0xFEAB is still present and frameType is right after.
              if (frameStart + 22 < payload.size()) {
                h4Data.rssi1m = (int8_t)payload[frameStart + 1]; // -100~0dBm (similar to ranging)
                h4Data.advInterval = payload[frameStart + 2] * 100;
                
                h4Data.ibeaconUuid = "";
                for (int j = 3; j <= 18; j++) {
                  char uBuf[3];
                  sprintf(uBuf, "%02X", payload[frameStart + j]);
                  h4Data.ibeaconUuid += String(uBuf);
                }
                
                h4Data.major = ((uint16_t)payload[frameStart + 19] << 8) | payload[frameStart + 20];
                h4Data.minor = ((uint16_t)payload[frameStart + 21] << 8) | payload[frameStart + 22];

                h4Data.valid = true;
              }
              break;
            }
            case 0x60: { // 3-axis ACC
              if (frameStart + 20 < payload.size()) {
                h4Data.rangingData = (int8_t)payload[frameStart + 1];
                h4Data.advInterval = payload[frameStart + 2] * 100;
                h4Data.samplingRate = payload[frameStart + 3];
                h4Data.fullScale = payload[frameStart + 4];
                h4Data.motionThresh = payload[frameStart + 5];

                int16_t rawX = ((uint16_t)payload[frameStart + 6] << 8) | payload[frameStart + 7];
                int16_t rawY = ((uint16_t)payload[frameStart + 8] << 8) | payload[frameStart + 9];
                int16_t rawZ = ((uint16_t)payload[frameStart + 10] << 8) | payload[frameStart + 11];

                // Simplified accel storage, true mg requires calculating based on scale
                h4Data.accelX = rawX;
                h4Data.accelY = rawY;
                h4Data.accelZ = rawZ;

                uint16_t battMv = ((uint16_t)payload[frameStart + 12] << 8) | payload[frameStart + 13];
                h4Data.batteryMv = battMv;

                h4Data.tag_id = "";
                for (int j = 15; j <= 20; j++) { // RFU byte skipped
                  char tagBuf[3];
                  sprintf(tagBuf, "%02X", payload[frameStart + j]);
                  h4Data.tag_id += String(tagBuf);
                }

                h4Data.valid = true;
              }
              break;
            }
            case 0x70: { // T&H data
              if (frameStart + 15 < payload.size()) {
                // Tag ID (MAC from frame, index 20-25 -> frameStart + 10 to + 15)
                h4Data.tag_id = "";
                for (int j = 10; j <= 15; j++) {
                  char tagBuf[3];
                  sprintf(tagBuf, "%02X", payload[frameStart + j]);
                  h4Data.tag_id += String(tagBuf);
                }

                // Temperature (0.1 °C, index 13-14 -> frameStart + 3, 4)
                int16_t tempRaw = ((uint16_t)payload[frameStart + 3] << 8) | payload[frameStart + 4];
                h4Data.temperature = tempRaw / 10.0;

                // Humidity (0.1 %, index 15-16 -> frameStart + 5, 6)
                uint16_t humRaw = ((uint16_t)payload[frameStart + 5] << 8) | payload[frameStart + 6];
                h4Data.humidity = humRaw / 10.0;

                // Battery (mV, index 17-18 -> frameStart + 7, 8)
                uint16_t battMv = ((uint16_t)payload[frameStart + 7] << 8) | payload[frameStart + 8];
                h4Data.batteryMv = battMv;

                // Ranging data (Tx Power at 0m, signed int8, index 11 -> frameStart + 1)
                h4Data.rangingData = (int8_t)payload[frameStart + 1];

                // Adv interval (unsigned int8, unit: 100ms, index 12 -> frameStart + 2)
                h4Data.advInterval = payload[frameStart + 2] * 100;

                // Device type (unsigned int8, index 19 -> frameStart + 9)
                h4Data.deviceType = payload[frameStart + 9];

                h4Data.valid = true;
              }
              break;
            }
            default:
              break;
          }

        }
      }

      // Guardar toda trama H4 Pro valida (0x40, 0x50, 0x60, 0x70); el nombre
      // asociado en cache valida el reporte por MAC al cerrar el scan.
      if (h4Data.valid &&
          (h4Data.frameType == 0x40 || h4Data.frameType == 0x50 ||
           h4Data.frameType == 0x60 || h4Data.frameType == 0x70)) {
        if (hasMkName && !hasBrandName) {
          rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));
        }
        storeLatest(_h4DataList, h4Data);
      }
      return;
    }
    // ==================== END H4 PRO ====================

    if (!named) {
      return;
    }

    if (isEa01) {
      const std::vector<uint8_t> &payloadVector =
          advertisedDevice->getPayload();

      // PARSEO ESPECIFICO PARA MOKO L02S (Service Data 0xEA01)
      if (payloadVector.size() >= 31) {
        MokoSensorData _tempData;

        int16_t tempRaw =
            ((uint16_t)payloadVector[19] << 8) | payloadVector[20];
        _tempData.temperature = tempRaw / 10.0;

        uint16_t humRaw =
            ((uint16_t)payloadVector[21] << 8) | payloadVector[22];
        _tempData.humidity = humRaw / 10.0;

        uint16_t battMv =
            ((uint16_t)payloadVector[23] << 8) | payloadVector[24];
        _tempData.batteryMv = battMv;

        uint8_t statusByte = payloadVector[8];
        _tempData.motion = (statusByte >> 1) & 0x01;
        _tempData.door = (statusByte >> 0) & 0x01;
        _tempData.doorOpen = _tempData.door == 1;
        _tempData.hasMotionStatus = true;
        _tempData.hasDoorStatus = true;
        _tempData.hasDoorOpen = true;

        _tempData.accelX =
            (int16_t)((payloadVector[13] << 8) | payloadVector[14]);
        _tempData.accelY =
            (int16_t)((payloadVector[15] << 8) | payloadVector[16]);
        _tempData.accelZ =
            (int16_t)((payloadVector[17] << 8) | payloadVector[18]);

        _tempData.tag_id = "";
        if (payloadVector.size() >= 31) {
          for (int i = 0; i < 6; i++) {
            char buf[3];
            sprintf(buf, "%02X", payloadVector[25 + i]);
            _tempData.tag_id += String(buf);
          }
        }
        _tempData.uuid = "EA01";


        _tempData.rawHex = "";
        for (size_t i = 0; i < payloadVector.size(); i++) {
          char output[3];
          sprintf(output, "%02X", payloadVector[i]);
          _tempData.rawHex += String(output);
        }

        _tempData.valid = true;
        _tempData.name = advertisedDevice->getName().c_str();
        String cleanMac = macAddress.c_str();
        cleanMac.replace(":", "");
        _tempData.mac = cleanMac;
        _tempData.rssi = advertisedDevice->getRSSI();
        _tempData.lastUpdate = millis();

        if (hasMkName && !hasBrandName) {
          rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));
        }
        storeLatest(_tempDataList, _tempData);
        if (_tempData.hasDoorOpen) {
          owner->noteDoor(_tempData);
        }
        _foundDevice = true;
        return;
      }

    }

    // Parser tentativo del commit 8db595a: nunca se valido una trama de 7 bytes
    // ni sus offsets. Se desactiva para no publicar datos falsos de otros BLE.
    // Rehabilitar solo con captura real y especificacion de fabricante confirmada.
#if 0
    if (advertisedDevice->haveManufacturerData() &&
        advertisedDevice->getManufacturerData().length() == 7) {

      MokoSensorData _tempData;
      _tempData.valid = true;
      _tempData.name = advertisedDevice->getName().c_str();
      String cleanMac = advertisedDevice->getAddress().toString().c_str();
      cleanMac.replace(":", "");
      _tempData.mac = cleanMac;
      _tempData.rssi = advertisedDevice->getRSSI();
      _tempData.lastUpdate = millis();

      if (advertisedDevice->haveManufacturerData()) {
        std::string data = advertisedDevice->getManufacturerData();
        String hexData = "";
        for (int i = 0; i < data.length(); i++) {
          char output[3];
          sprintf(output, "%02X", (unsigned char)data[i]);
          hexData += String(output);
        }
        _tempData.rawHex = hexData;

        if (data.length() >= 7) {
          int16_t tempRaw = ((uint8_t)data[3] << 8) | (uint8_t)data[4];
          _tempData.temperature = tempRaw / 100.0;

          uint16_t humRaw = ((uint8_t)data[5] << 8) | (uint8_t)data[6];
          _tempData.humidity = humRaw / 100.0;

        }

        if (hasMkName && !hasBrandName) {
          rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));
        }
        storeLatest(_tempDataList, _tempData);
        _foundDevice = true;
      }
    }
#endif
  }
};

BLEMokoScanner::BLEMokoScanner() {
  newDataAvailable = false;
  scanEnabled.store(false);
  dataMutex = nullptr;
  pBLEScan = nullptr;
  _initialized = false;
  _scanning = false;
  _scanStartTime = 0;
  lastScanTime = 0;
}

void BLEMokoScanner::begin() {
  if (_initialized) {
    return;
  }
  if (_bleMutex == nullptr) {
    _bleMutex = xSemaphoreCreateMutex();
  }
  if (_bleMutex == nullptr) {
    DVL_PRINTLN("No se pudo crear mutex de escaneo BLE");
    return;
  }
  dataMutex = xSemaphoreCreateMutex();
  if (dataMutex == nullptr) {
    DVL_PRINTLN("No se pudo crear mutex BLE");
    return;
  }
  DVL_PRINTLN("Inicializando NimBLE...");
  NimBLEDevice::setScanFilterMode(2); // misma MAC con distintos slots de datos
  NimBLEDevice::init("LILY-GO-BLE");
  pBLEScan = NimBLEDevice::getScan();
  if (pBLEScan == nullptr) {
    DVL_PRINTLN("Error: NimBLEDevice::getScan() devolvio nulo");
    return;
  }
  pBLEScan->setScanCallbacks(new MyAdvertisedDeviceCallbacks(this));
  pBLEScan->setActiveScan(
      true); // Active scan to get Scan Response (Data might be there)
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(40); // Coexistencia WiFi/BLE (~40% duty cycle)
  pBLEScan->setDuplicateFilter(true); // Filter duplicates in a single scan session
  pBLEScan->setMaxResults(64);
  _initialized = true;
}

void BLEMokoScanner::loop() {
  if (!en_ble) {
    bool wasEnabled = scanEnabled.exchange(false);
    if (!wasEnabled && !_scanning) {
      return;
    }
    bool stillScanning = (_initialized && pBLEScan != nullptr && pBLEScan->isScanning());
    if (_bleMutex != nullptr) {
      xSemaphoreTake(_bleMutex, portMAX_DELAY);
      _acceptResults = false;
      if (!stillScanning) {
        _scanComplete = false;
        _tempDataList.clear();
        _h4DataList.clear();
        bleDebugSeen.clear();
      }
      xSemaphoreGive(_bleMutex);
    }
    if (wasEnabled && dataMutex != nullptr &&
        xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
      latestData.clear();
      doorChanges.clear();
      doorStates.clear();
      newDataAvailable = false;
      xSemaphoreGive(dataMutex);
    }
    if (!stillScanning) {
      _scanning = false;
      lastScanTime = 0;
      _scanStartFailed = false;
    }
    return;
  }
  if (!_initialized) {
    begin();
  }
  if (!_initialized) {
    return;
  }
  scanEnabled.store(true);

  if (isBlePausedForFota() && !_scanning) {
    return;
  }

  unsigned long now = millis();

  if (!_scanning) {
    // Pausa de 30 s tras fallo de inicio; entre ventanas exitosas se respeta SCAN_INTERVAL (300 ms).
    const unsigned long wait = _scanStartFailed ? 30000UL : SCAN_INTERVAL;
    if (now - lastScanTime > wait) {
      if (bleDebugLevel.load() >= 2) {
        DVL_PRINTLN("Iniciando escaneo NimBLE no bloqueante...");
      }
      if (_bleMutex != nullptr) {
        xSemaphoreTake(_bleMutex, portMAX_DELAY);
      }
      _foundDevice = false;
      _scanComplete = false;
      _scanResultCount = 0;
      _tempDataList.clear();
      _h4DataList.clear();
      bleDebugSeen.clear();
      _acceptResults = (pBLEScan != nullptr);
      if (_bleMutex != nullptr) {
        xSemaphoreGive(_bleMutex);
      }

      if (pBLEScan != nullptr) {
        if (pBLEScan->start(SCAN_DURATION * 1000, false)) {
          _scanStartFailed = false;
          _scanning = true;
          _scanStartTime = now;
        } else {
          if (_bleMutex != nullptr) {
            xSemaphoreTake(_bleMutex, portMAX_DELAY);
          }
          _acceptResults = false;
          _scanComplete = false;
          if (_bleMutex != nullptr) {
            xSemaphoreGive(_bleMutex);
          }
          _scanStartFailed = true;
          DVL_PRINTLN("Fallo al iniciar pBLEScan->start()");
          lastScanTime = now;
        }
      } else {
        _scanStartFailed = true;
        DVL_PRINTLN("Error: pBLEScan es nulo");
        lastScanTime = now;
      }
    }
    return;
  }

  // Esperar confirmacion formal de onScanEnd() desde Core 0 sin bloquear loop()
  if (!_scanComplete) {
    if (now - _scanStartTime >= (unsigned long)(SCAN_DURATION + 3) * 1000UL) {
      DVL_PRINTLN("[BLE] Timeout esperando fin de escaneo, deteniendo...");
      if (_bleMutex != nullptr) {
        xSemaphoreTake(_bleMutex, portMAX_DELAY);
      }
      _acceptResults = false;
      if (_bleMutex != nullptr) {
        xSemaphoreGive(_bleMutex);
      }

      // Llamar stop() fuera del mutex para evitar deadlock con la tarea host en Core 0
      if (pBLEScan != nullptr && pBLEScan->isScanning()) {
        pBLEScan->stop();
      }
      vTaskDelay(pdMS_TO_TICKS(10));

      if (_bleMutex != nullptr) {
        xSemaphoreTake(_bleMutex, portMAX_DELAY);
      }
      _scanComplete = true;
      if (_bleMutex != nullptr) {
        xSemaphoreGive(_bleMutex);
      }
    } else {
      return;
    }
  }

  if (pBLEScan != nullptr && pBLEScan->isScanning()) {
    return;
  }

  // Escaneo finalizado y callbacks en Core 0 concluidos: consolidar y liberar scan
  if (_bleMutex != nullptr) {
    xSemaphoreTake(_bleMutex, portMAX_DELAY);
  }

  if (pBLEScan != nullptr) {
    if (bleDebugLevel.load() >= 2) {
      DVL_PRINT("Anuncios BLE procesados: ");
      DVL_PRINTLN(_scanResultCount);
    }

    for (const auto &h4Data : _h4DataList) {
      for (const auto &device : _namedDevices) {
        if (device.first == h4Data.mac) {
          MokoSensorData data = h4Data;
          data.name = device.second;
          storeLatest(_tempDataList, data);
          _foundDevice = true;
          break;
        }
      }
    }

    if (_foundDevice && _tempDataList.size() > 0) {
      if (xSemaphoreTake(dataMutex, portMAX_DELAY) == pdTRUE) {
        for (const auto &data : _tempDataList) {
          storeLatest(latestData, data);
        }
        newDataAvailable = !latestData.empty();
        xSemaphoreGive(dataMutex);
      }
    }

    pBLEScan->clearResults();
  }

  _scanComplete = false;
  _acceptResults = false;

  if (_bleMutex != nullptr) {
    xSemaphoreGive(_bleMutex);
  }

  _scanning = false;
  lastScanTime = millis();
}

void BLEMokoScanner::noteDoor(const MokoSensorData &data) {
  if (!scanEnabled.load() || dataMutex == nullptr ||
      xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
  if (data.valid && (data.hasDoorOpen || data.hasDoorStatus)) {
    const bool open = data.hasDoorOpen ? data.doorOpen : data.door != 0;
    for (auto it = doorStates.begin(); it != doorStates.end(); ++it) {
      if (it->first == data.mac) {
        if (it->second != open) {
          storeLatest(doorChanges, data);
        }
        doorStates.erase(it);
        doorStates.emplace_back(data.mac, open);
        xSemaphoreGive(dataMutex);
        return;
      }
    }
    if (doorStates.size() >= MAX_DOOR_STATES) {
      doorStates.erase(doorStates.begin());
    }
    // Primera lectura: referencia, sin publicacion inmediata.
    doorStates.emplace_back(data.mac, open);
  }
  xSemaphoreGive(dataMutex);
}

std::vector<MokoSensorData> BLEMokoScanner::getDoorChanges() {
  if (dataMutex == nullptr || xSemaphoreTake(dataMutex, portMAX_DELAY) != pdTRUE)
    return {};
  std::vector<MokoSensorData> changes;
  changes.swap(doorChanges);
  xSemaphoreGive(dataMutex);
  return changes;
}

std::vector<MokoSensorData> BLEMokoScanner::getLatestData() {
  if (dataMutex == nullptr || xSemaphoreTake(dataMutex, portMAX_DELAY) != pdTRUE) {
    return {};
  }
  newDataAvailable = false; // Clear flag on read
  std::vector<MokoSensorData> data;
  data.swap(latestData);
  xSemaphoreGive(dataMutex);
  return data;
}

bool BLEMokoScanner::hasNewData() {
  if (dataMutex == nullptr || xSemaphoreTake(dataMutex, portMAX_DELAY) != pdTRUE) {
    return false;
  }
  bool available = newDataAvailable;
  xSemaphoreGive(dataMutex);
  return available;
}

String resolverSubtopicoBLE(const MokoSensorData &data) {
  String uuidUpper = data.uuid;
  uuidUpper.trim();
  uuidUpper.toUpperCase();

  if (data.frameType == 0x40 || uuidUpper == "40") return "INFO";
  if (data.frameType == 0x50 || uuidUpper == "50") return "IBEACON";
  if (data.frameType == 0x60 || uuidUpper == "60") return "ACCEL";
  if (data.frameType == 0x70 || uuidUpper == "70") return "TH";
  return "";
}
