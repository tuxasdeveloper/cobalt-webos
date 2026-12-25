// SPDX-License-Identifier: Apache-2.0
// Tells whether the application is still on screen when it loses the keyboard.
#include "starboard/webos/shared/foreground_webos.h"

#include <pbnjson.hpp>
#include <string>

#include "starboard/webos/shared/luna_subscription.h"

namespace starboard::webos {
namespace {

// Home covers the application without minimizing it.
constexpr char kHome[] = "com.webos.app.home";

// Used only on the GLib thread.
std::string g_app_id;
void (*g_changed)(void*) = nullptr;
void* g_data = nullptr;
Cover g_cover = Cover::kUnknown;

// The list has the top window of every level of the screen: the application
// or the one that replaced it, Home, popups, notifications and so on.
void OnForeground(const pbnjson::JValue& payload) {
  const pbnjson::JValue list = payload["foregroundAppInfo"];
  if (!list.isArray()) {
    return;
  }
  bool present = false;
  bool home = false;
  for (ssize_t i = 0; i < list.arraySize(); ++i) {
    const pbnjson::JValue id = list[i]["appId"];
    const std::string name = id.isString() ? id.asString() : "";
    present |= name == g_app_id;
    home |= name == kHome;
  }
  g_cover = present && !home ? Cover::kNone : Cover::kFull;
  g_changed(g_data);
}

LunaSubscription g_subscription("com.webos.service.applicationmanager",
                                "getForegroundAppInfo",
                                "{\"subscribe\":true,\"extraInfo\":true}",
                                OnForeground);

}  // namespace

void AttachForeground(LSHandle* handle,
                      const char* app_id,
                      void (*changed)(void* data),
                      void* data) {
  g_app_id = app_id;
  g_changed = changed;
  g_data = data;
  g_cover = Cover::kUnknown;
  g_subscription.Attach(handle);
}

void DetachForeground() {
  g_subscription.Detach();
  g_cover = Cover::kUnknown;
}

Cover GetCover() {
  return g_cover;
}

}  // namespace starboard::webos
