// SPDX-License-Identifier: Apache-2.0
// Network status from webOS Connection Manager, in place of Starboard's
// Linux netlink notifier (starboard/shared/linux/system_network_status.cc).
#include "starboard/webos/shared/network_status_webos.h"

#include <atomic>
#include <pbnjson.hpp>
#include <string>

#include "starboard/common/log.h"
#include "starboard/shared/starboard/application.h"
#include "starboard/system.h"

namespace starboard::webos {
namespace {

constexpr char kService[] = "com.webos.service.connectionmanager";
constexpr char kGetStatus[] =
    "luna://com.webos.service.connectionmanager/getStatus";

// Written on the GLib thread, read on any thread.
std::atomic<bool> g_online{true};

// Used only on the GLib thread that owns the luna handle.
LSHandle* g_handle = nullptr;
void* g_server_status = nullptr;
LSMessageToken g_subscription = LSMESSAGE_TOKEN_INVALID;
bool g_refused = false;

void SetOnline(bool online) {
  if (g_online.exchange(online) == online)
    return;
  SB_LOG(INFO) << "Connection Manager reports the network "
               << (online ? "connected" : "disconnected");
  auto* application = starboard::Application::Get();
  if (online)
    application->InjectOsNetworkConnectedEvent();
  else
    application->InjectOsNetworkDisconnectedEvent();
}

bool LinkConnected(const pbnjson::JValue& status, const char* technology) {
  if (!status.hasKey(technology))
    return false;
  const pbnjson::JValue link = status[technology];
  if (!link.isObject() || !link.hasKey("state"))
    return false;
  const pbnjson::JValue state = link["state"];
  return state.isString() && state.asString() == "connected";
}

void Cancel() {
  if (g_subscription == LSMESSAGE_TOKEN_INVALID)
    return;
  LSCallCancel(g_handle, g_subscription, nullptr);
  g_subscription = LSMESSAGE_TOKEN_INVALID;
}

bool Status(LSHandle*, LSMessage* message, void*) {
  const pbnjson::JValue status =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  if (!status.isObject())
    return true;
  const pbnjson::JValue ok = status["returnValue"];
  if (!ok.isBoolean() || !ok.asBool()) {
    // A hub refusal or the service going away ends the subscription. The
    // server status callback subscribes again when the service returns.
    const pbnjson::JValue text = status["errorText"];
    const std::string error = text.isString() ? text.asString() : "";
    if (error.rfind("Denied method call", 0) == 0 ||
        error.rfind("Not permitted to send", 0) == 0) {
      if (!g_refused) {
        SB_LOG(WARNING) << "Connection Manager refused getStatus: "
                        << LSMessageGetPayload(message);
      }
      g_refused = true;
    }
    Cancel();
    SetOnline(true);
    return true;
  }
  // isInternetConnectionAvailable is true only in connman's "online" state,
  // which needs connman's reachability check to pass. On networks that block
  // that check connman stays "ready" although streaming works, so a
  // connected wired or Wi-Fi link also counts. Only no link at all, or
  // offline mode, reports the network as disconnected to YouTube.
  const pbnjson::JValue internet = status["isInternetConnectionAvailable"];
  SetOnline((internet.isBoolean() && internet.asBool()) ||
            LinkConnected(status, "wired") || LinkConnected(status, "wifi"));
  return true;
}

void Subscribe() {
  if (g_refused || g_subscription != LSMESSAGE_TOKEN_INVALID)
    return;
  LSError error;
  LSErrorInit(&error);
  if (!LSCall(g_handle, kGetStatus, "{\"subscribe\":true}", Status, nullptr,
              &g_subscription, &error)) {
    SB_LOG(WARNING) << "Connection Manager getStatus call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    g_subscription = LSMESSAGE_TOKEN_INVALID;
  }
}

bool ServerStatus(LSHandle*, const char*, bool connected, void*) {
  if (connected) {
    Subscribe();
  } else {
    Cancel();
    SetOnline(true);
  }
  return true;
}

}  // namespace

void AttachNetworkStatus(LSHandle* handle) {
  g_handle = handle;
  LSError error;
  LSErrorInit(&error);
  // Reports the current state at once, then each start and stop, so a
  // loader started before Connection Manager still subscribes.
  if (!LSRegisterServerStatusEx(handle, kService, ServerStatus, nullptr,
                                &g_server_status, &error)) {
    SB_LOG(WARNING) << "Connection Manager status watch failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    g_server_status = nullptr;
    Subscribe();
  }
}

void DetachNetworkStatus() {
  if (!g_handle)
    return;
  if (g_server_status)
    LSCancelServerStatus(g_handle, g_server_status, nullptr);
  g_server_status = nullptr;
  Cancel();
  g_handle = nullptr;
  g_refused = false;
}

}  // namespace starboard::webos

bool SbSystemNetworkIsDisconnected() {
  return !starboard::webos::g_online.load();
}
