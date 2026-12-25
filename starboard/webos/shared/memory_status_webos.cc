// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/memory_status_webos.h"

#include <pbnjson.hpp>
#include <string>

#include "starboard/common/log.h"
#include "starboard/shared/starboard/application.h"
#include "starboard/webos/shared/luna_subscription.h"

namespace starboard::webos {
namespace {

// Used only on the GLib thread.
int g_severity = 0;

void OnStatus(const pbnjson::JValue& payload) {
  // The service also posts when an application starts or stops.
  const pbnjson::JValue level = payload["system"]["level"];
  if (!level.isString()) {
    return;
  }
  const std::string name = level.asString();
  const int severity = name == "critical" ? 2 : name == "low" ? 1 : 0;
  if (severity != g_severity) {
    SB_LOG(INFO) << "Memory level " << name;
  }
  if (severity > g_severity) {
    Application::Get()->InjectLowMemoryEvent();
  }
  g_severity = severity;
}

LunaSubscription g_subscription("com.webos.service.memorymanager",
                                "getMemoryStatus",
                                "{\"subscribe\":true}",
                                OnStatus);

}  // namespace

void AttachMemoryStatus(LSHandle* handle) {
  g_severity = 0;
  g_subscription.Attach(handle);
}

void DetachMemoryStatus() {
  g_subscription.Detach();
}

}  // namespace starboard::webos
