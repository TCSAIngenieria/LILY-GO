#include "BLE_MOKO.h"
#include "Debug.h"

#include "esp_task_wdt.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <utility>
#include <vector>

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

static int batteryPercentFromMilliVolts(uint16_t battMv) {
  int battPct = map(battMv, 2000, 3600, 0, 100);
  return constrain(battPct, 0, 100);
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

  if (batteryMv >= 2000 && batteryMv <= 5000) {
    data.batteryMv = batteryMv;
    data.batteryLevel = batteryPercentFromMilliVolts(batteryMv);
    data.batteryValid = true;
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

  DVL_PRINTF("  MOKO Door -> door_open=%s, pir_motion=%s, battery=%u mV\n",
             data.doorOpen ? "true" : "false",
             data.motion == 1 ? "true" : "false", data.batteryMv);
  return true;
}

class MyAdvertisedDeviceCallbacks : public NimBLEScanCallbacks {
public:
  void onResult(const NimBLEAdvertisedDevice *advertisedDevice) override {
    if (!_acceptResults || advertisedDevice == nullptr) {
      return;
    }

    if (_bleMutex != nullptr &&
        xSemaphoreTake(_bleMutex, pdMS_TO_TICKS(100)) != pdTRUE) {
      return;
    }

    if (_acceptResults) {
      processResult(advertisedDevice);
    }

    if (_bleMutex != nullptr) {
      xSemaphoreGive(_bleMutex);
    }
  }

  void onScanEnd(const NimBLEScanResults &scanResults, int reason) override {
    (void)reason;
    if (_bleMutex != nullptr) {
      xSemaphoreTake(_bleMutex, portMAX_DELAY);
    }
    if (_acceptResults) {
      _acceptResults = false;
      _scanResultCount = scanResults.getCount();
      _scanComplete = true;
    }
    if (_bleMutex != nullptr) {
      xSemaphoreGive(_bleMutex);
    }
  }

private:
  void processResult(const NimBLEAdvertisedDevice *advertisedDevice) {
    DVL_PRINT("BLE Found: ");
    DVL_PRINT(advertisedDevice->getName().c_str());
    DVL_PRINT(" MAC: ");
    DVL_PRINT(advertisedDevice->getAddress().toString().c_str());
    DVL_PRINT(" RSSI: ");
    DVL_PRINTLN(advertisedDevice->getRSSI());

    std::string macAddress = advertisedDevice->getAddress().toString();
    String cleanMac = cleanMacAddress(macAddress);
    bool named = advertisedDevice->haveName() &&
                 (advertisedDevice->getName().find("DVL") != std::string::npos ||
                  advertisedDevice->getName().find("PaPeR") != std::string::npos);
    if (named) {
      rememberNamedDevice(cleanMac, String(advertisedDevice->getName().c_str()));

      // MOKO Door usa manufacturer data; darle prioridad sobre los slots FEAB.
      MokoSensorData doorData;
      if (mokoDoorTryParseAdvertisement(advertisedDevice, doorData)) {
        storeLatest(_tempDataList, doorData);
        _foundDevice = true;
        return;
      }
    }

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

    if (isMoko) {
      DVL_PRINTLN("================================================");
      DVL_PRINTLN(">>> MOKO BEACONX PRO FOUND <<<");
      DVL_PRINTLN("================================================");

      // --- Basic Info ---
      DVL_PRINT("  Name: ");
      if (advertisedDevice->haveName()) {
        DVL_PRINTLN(advertisedDevice->getName().c_str());
      } else {
        DVL_PRINTLN("(none)");
      }
      DVL_PRINT("  MAC: ");
      DVL_PRINTLN(macAddress.c_str());
      DVL_PRINT("  RSSI: ");
      DVL_PRINTLN(advertisedDevice->getRSSI());
      DVL_PRINT("  Address Type: ");
      DVL_PRINTLN(advertisedDevice->getAddress().getType());

      // --- Manufacturer Data ---
      DVL_PRINTLN("  --- Manufacturer Data ---");
      if (advertisedDevice->haveManufacturerData()) {
        std::string mfgData = advertisedDevice->getManufacturerData();
        DVL_PRINT("  Length: ");
        DVL_PRINTLN(mfgData.length());
        DVL_PRINT("  Hex: ");
        String mfgHex = "";
        for (size_t i = 0; i < mfgData.length(); i++) {
          char buf[4];
          sprintf(buf, "%02X ", (unsigned char)mfgData[i]);
          mfgHex += String(buf);
        }
        DVL_PRINTLN(mfgHex);
      } else {
        DVL_PRINTLN("  (none)");
      }

      // --- Service UUIDs ---
      DVL_PRINTLN("  --- Service UUIDs ---");
      if (advertisedDevice->haveServiceUUID()) {
        DVL_PRINT("  UUID: ");
        DVL_PRINTLN(advertisedDevice->getServiceUUID().toString().c_str());
      } else {
        DVL_PRINTLN("  (none)");
      }

      // --- Full Payload Hex Dump ---
      const std::vector<uint8_t> &payload = advertisedDevice->getPayload();
      DVL_PRINTLN("  --- Full Payload Hex Dump ---");
      DVL_PRINT("  Payload Length: ");
      DVL_PRINTLN(payload.size());
      String fullHex = "";
      for (size_t i = 0; i < payload.size(); i++) {
        char buf[8];
        sprintf(buf, "[%02d]%02X ", (int)i, payload[i]);
        fullHex += String(buf);
        if ((i + 1) % 8 == 0) {
          DVL_PRINT("  ");
          DVL_PRINTLN(fullHex);
          fullHex = "";
        }
      }
      if (fullHex.length() > 0) {
        DVL_PRINT("  ");
        DVL_PRINTLN(fullHex);
      }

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
      h4Data.batteryLevel = 0;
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
          DVL_PRINT("  >>> MOKO Service Data found! Frame Type: 0x");
          char ftBuf[3];
          sprintf(ftBuf, "%02X", frameType);
          DVL_PRINTLN(ftBuf);
          h4Data.uuid = String(ftBuf);

          size_t frameStart = i + 3; // position of frameType byte

          h4Data.frameType = frameType;

          switch (frameType) {
            case 0x40: { // Device Info
              if (frameStart + 14 < payload.size()) {
                h4Data.rangingData = (int8_t)payload[frameStart + 1];
                h4Data.advInterval = payload[frameStart + 2] * 100;
                
                uint16_t battMv = ((uint16_t)payload[frameStart + 3] << 8) | payload[frameStart + 4];
                int battPct = constrain(map(battMv, 2000, 3600, 0, 100), 0, 100);
                h4Data.batteryLevel = battPct;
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

                DVL_PRINTF("  H4Pro [0x40] -> DevType: %d, Batt: %d%%, FW: %s, TagID: %s\n", h4Data.deviceType, h4Data.batteryLevel, fwBuf, h4Data.tag_id.c_str());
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

                DVL_PRINTF("  H4Pro [0x50] -> UUID: %s, Maj: %d, Min: %d\n", h4Data.ibeaconUuid.c_str(), h4Data.major, h4Data.minor);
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
                int battPct = constrain(map(battMv, 2000, 3600, 0, 100), 0, 100);
                h4Data.batteryLevel = battPct;
                h4Data.batteryMv = battMv;

                h4Data.tag_id = "";
                for (int j = 15; j <= 20; j++) { // RFU byte skipped
                  char tagBuf[3];
                  sprintf(tagBuf, "%02X", payload[frameStart + j]);
                  h4Data.tag_id += String(tagBuf);
                }

                DVL_PRINTF("  H4Pro [0x60] -> ACC(raw): %d,%d,%d, Batt: %d%%\n", rawX, rawY, rawZ, battPct);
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
                int battPct = constrain(map(battMv, 2000, 3600, 0, 100), 0, 100);
                h4Data.batteryLevel = battPct;
                h4Data.batteryMv = battMv;

                // Ranging data (Tx Power at 0m, signed int8, index 11 -> frameStart + 1)
                h4Data.rangingData = (int8_t)payload[frameStart + 1];

                // Adv interval (unsigned int8, unit: 100ms, index 12 -> frameStart + 2)
                h4Data.advInterval = payload[frameStart + 2] * 100;

                // Device type (unsigned int8, index 19 -> frameStart + 9)
                h4Data.deviceType = payload[frameStart + 9];

                DVL_PRINTF("  H4Pro [0x70] -> DevType: %d, Temp: %.1f C, Hum: %.1f %%, Batt: %d%%\n",
                              h4Data.deviceType, h4Data.temperature, h4Data.humidity, battPct);
                DVL_PRINTF("  Ranging: %d dBm, AdvInt: %d ms\n",
                              h4Data.rangingData, h4Data.advInterval);
                h4Data.valid = true;
              }
              break;
            }
            default:
              DVL_PRINTF("  H4Pro Unknown Frame Type: 0x%02X\n", frameType);
              break;
          }

          if (!h4Data.valid) {
            // Print raw bytes for any other frame type for discovery
            DVL_PRINT("  Frame 0x");
            DVL_PRINT(ftBuf);
            DVL_PRINT(" raw bytes: ");
            if (i > 0) {
              uint8_t adLen = payload[i - 1];
              String adHex = "";
              for (size_t j = i; j < i + adLen && j < payload.size(); j++) {
                char abuf[4];
                sprintf(abuf, "%02X ", payload[j]);
                adHex += String(abuf);
              }
              DVL_PRINTLN(adHex);
            }
          }
        }
      }

      // Guardar toda trama H4 Pro valida (0x40, 0x50, 0x60, 0x70); el nombre
      // asociado en cache valida el reporte por MAC al cerrar el scan.
      if (h4Data.valid &&
          (h4Data.frameType == 0x40 || h4Data.frameType == 0x50 ||
           h4Data.frameType == 0x60 || h4Data.frameType == 0x70)) {
        storeLatest(_h4DataList, h4Data);
      }
      DVL_PRINTLN("================================================");
      return;
    }
    // ==================== END H4 PRO ====================

    if (!named) {
      return;
    }

    if (isEa01) {
      DVL_PRINTLN(">>> TARGET DEVICE FOUND (DVL/EA01) <<<");
      DVL_PRINT("MAC: ");
      DVL_PRINTLN(macAddress.c_str());
      DVL_PRINT("RSSI: ");
      DVL_PRINTLN(advertisedDevice->getRSSI());

      if (advertisedDevice->haveName()) {
        DVL_PRINT("Name: ");
        DVL_PRINTLN(advertisedDevice->getName().c_str());
      }

      if (advertisedDevice->haveManufacturerData()) {
        std::string data = advertisedDevice->getManufacturerData();
        DVL_PRINT("Manufacturer Data (Hex): ");
        String hexData = "";
        for (int i = 0; i < data.length(); i++) {
          char output[3];
          sprintf(output, "%02X", (unsigned char)data[i]);
          hexData += String(output);
        }
        DVL_PRINTLN(hexData);

        MokoSensorData _tempData;
        _tempData.rawHex = hexData;
        _tempData.valid = true;
        _tempData.name = "TARGET_DEVICE";
        _tempData.mac = macAddress.c_str();
        _tempData.rssi = advertisedDevice->getRSSI();
        _tempData.lastUpdate = millis();
      } else {
        DVL_PRINTLN("No Manufacturer Data");
      }

      if (advertisedDevice->haveServiceUUID()) {
        DVL_PRINT("Service UUID: ");
        DVL_PRINTLN(advertisedDevice->getServiceUUID().toString().c_str());
      }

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
        int battPct = map(battMv, 2000, 3100, 0, 100);
        battPct = constrain(battPct, 0, 100);
        _tempData.batteryLevel = battPct;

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

        DVL_PRINTF("[DVL/EA01] Parsed -> Temp: %.2f C, Hum: %.2f %%, Bat: "
                      "%d%%, D: %d, M: %d, X: %.0f, Y: %.0f, Z: %.0f\n",
                      _tempData.temperature, _tempData.humidity, battPct,
                      _tempData.door, _tempData.motion, _tempData.accelX,
                      _tempData.accelY, _tempData.accelZ);
        DVL_PRINTF("   >>> TagID: %s | UUID: %s\n", _tempData.tag_id.c_str(),
                      _tempData.uuid.c_str());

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

        storeLatest(_tempDataList, _tempData);
        _foundDevice = true;
        return;
      }

      DVL_PRINTLN("------------------------------------------------");
    }

    if (advertisedDevice->haveManufacturerData() &&
        advertisedDevice->getManufacturerData().length() == 7) {
      DVL_PRINT("BLE: DVL L02 device found! Name: ");
      DVL_PRINTLN(advertisedDevice->getName().c_str());
      DVL_PRINT("RSSI: ");
      DVL_PRINTLN(advertisedDevice->getRSSI());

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
        DVL_PRINT("Raw Hex Data: ");
        DVL_PRINTLN(hexData);

        if (data.length() >= 7) {
          uint8_t batt = (uint8_t)data[2];
          _tempData.batteryLevel =
              map(batt, 0, 100, 0, 3000);

          int16_t tempRaw = ((uint8_t)data[3] << 8) | (uint8_t)data[4];
          _tempData.temperature = tempRaw / 100.0;

          uint16_t humRaw = ((uint8_t)data[5] << 8) | (uint8_t)data[6];
          _tempData.humidity = humRaw / 100.0;

          DVL_PRINTF("Parsed -> Temp: %.2f C, Hum: %.2f %%, Batt: %d %%\n",
                        _tempData.temperature, _tempData.humidity, (int)batt);
        }

        storeLatest(_tempDataList, _tempData);
        _foundDevice = true;
      }
    }
  }
};

BLEMokoScanner::BLEMokoScanner() {
  newDataAvailable = false;
  lastScanTime = 0;
  pBLEScan = nullptr;
  _initialized = false;
  _scanning = false;
  _scanStartTime = 0;
}

void BLEMokoScanner::begin() {
  if (_initialized) {
    return;
  }
  if (_bleMutex == nullptr) {
    _bleMutex = xSemaphoreCreateMutex();
  }
  DVL_PRINTLN("Inicializando NimBLE...");
  NimBLEDevice::setScanFilterMode(2); // misma MAC con distintos slots de datos
  NimBLEDevice::init("LILY-GO-BLE");
  pBLEScan = NimBLEDevice::getScan();
  pBLEScan->setScanCallbacks(new MyAdvertisedDeviceCallbacks());
  pBLEScan->setActiveScan(
      true); // Active scan to get Scan Response (Data might be there)
  pBLEScan->setInterval(100);
  pBLEScan->setWindow(99);
  pBLEScan->setDuplicateFilter(true); // Filter duplicates in a single scan session
  _initialized = true;
}

void BLEMokoScanner::loop() {
  if (!_initialized) {
    begin();
  }

  unsigned long now = millis();

  if (!_scanning) {
    if (now - lastScanTime > SCAN_INTERVAL) {
      DVL_PRINTLN("Iniciando escaneo NimBLE no bloqueante...");
      if (_bleMutex != nullptr) {
        xSemaphoreTake(_bleMutex, portMAX_DELAY);
      }
      _foundDevice = false;
      _scanComplete = false;
      _scanResultCount = 0;
      _tempDataList.clear();
      _h4DataList.clear();
      _acceptResults = (pBLEScan != nullptr);
      if (_bleMutex != nullptr) {
        xSemaphoreGive(_bleMutex);
      }

      if (pBLEScan != nullptr) {
        if (pBLEScan->start(SCAN_DURATION * 1000, false)) {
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
          DVL_PRINTLN("Fallo al iniciar pBLEScan->start()");
          lastScanTime = now;
        }
      } else {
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
      _scanResultCount =
          (pBLEScan != nullptr) ? pBLEScan->getResults().getCount() : 0;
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
    DVL_PRINT("Dispositivos encontrados: ");
    DVL_PRINTLN(_scanResultCount);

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
      latestData = _tempDataList;
      newDataAvailable = true;
      DVL_PRINTLN("Datos de sensor actualizados (" + String(latestData.size()) +
                  " tramas BLE).");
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

std::vector<MokoSensorData> BLEMokoScanner::getLatestData() {
  newDataAvailable = false; // Clear flag on read
  return latestData;
}

bool BLEMokoScanner::hasNewData() { return newDataAvailable; }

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
