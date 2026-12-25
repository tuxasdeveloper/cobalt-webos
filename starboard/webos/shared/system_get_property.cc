// SPDX-License-Identifier: Apache-2.0

#include "starboard/system.h"

#include <cstring>
#include <fstream>
#include <string>

#include "starboard/common/device_type.h"

namespace {

// The first string of a file. Device tree files hold strings that end in NUL.
std::string ReadString(const char* path) {
  std::ifstream file(path);
  std::string text;
  std::getline(file, text);
  return text.c_str();
}

// The last string, which in a "compatible" file of the device tree is the
// chip, such as "brcm,bcm2712". The first one is the board, by its vendor.
std::string ReadLastString(const char* path) {
  std::ifstream file(path);
  std::string text;
  for (std::string next; std::getline(file, next, '\0');) {
    text = next;
  }
  return text;
}

std::string GetModel() {
  if (*WEBOS_DEVICE_MODEL) {
    return WEBOS_DEVICE_MODEL;
  }
  const std::string model = ReadString("/proc/device-tree/model");
  return model.empty() ? ReadString("/sys/class/dmi/id/product_name") : model;
}

std::string GetBrand() {
  if (*WEBOS_DEVICE_BRAND) {
    return WEBOS_DEVICE_BRAND;
  }
  const std::string board = ReadString("/proc/device-tree/compatible");
  return board.empty() ? ReadString("/sys/class/dmi/id/sys_vendor")
                       : board.substr(0, board.find(','));
}

std::string GetChipset() {
  const std::string chip = ReadLastString("/proc/device-tree/compatible");
  return chip.substr(chip.find(',') + 1);
}

std::string GetFirmwareVersion() {
  constexpr char kKey[] = "VERSION_ID=";
  std::ifstream file("/etc/os-release");
  for (std::string line; std::getline(file, line);) {
    if (line.rfind(kKey, 0) != 0) {
      continue;
    }
    std::string value = line.substr(sizeof(kKey) - 1);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      value = value.substr(1, value.size() - 2);
    }
    return value;
  }
  return "";
}

std::string GetProperty(SbSystemPropertyId property_id) {
  switch (property_id) {
    case kSbSystemPropertyFriendlyName:
      return "webOS OSE";
    case kSbSystemPropertyPlatformName:
      return "Wayland; webOS OSE";
    case kSbSystemPropertyBrandName:
      return GetBrand();
    case kSbSystemPropertyModelName:
      return GetModel();
    case kSbSystemPropertyChipsetModelNumber:
      return GetChipset();
    case kSbSystemPropertyFirmwareVersion:
      return GetFirmwareVersion();
    case kSbSystemPropertyModelYear:
      return WEBOS_DEVICE_MODEL_YEAR;
    case kSbSystemPropertySystemIntegratorName:
      return WEBOS_DEVICE_INTEGRATOR;
    case kSbSystemPropertyDeviceType:
      return starboard::kSystemDeviceTypeOverTheTopBox;
    default:
      return "";
  }
}

}  // namespace

bool SbSystemGetProperty(SbSystemPropertyId property_id,
                         char* out_value,
                         int value_length) {
  if (!out_value || value_length <= 0) {
    return false;
  }
  const std::string value = GetProperty(property_id);
  if (value.empty() || value.size() >= static_cast<size_t>(value_length)) {
    return false;
  }
  std::memcpy(out_value, value.c_str(), value.size() + 1);
  return true;
}
