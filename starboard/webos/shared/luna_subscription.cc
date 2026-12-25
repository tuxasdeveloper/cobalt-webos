// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/luna_subscription.h"

#include <string>

#include "starboard/common/log.h"

namespace starboard::webos {

bool IsRefusedByHub(const pbnjson::JValue& payload) {
  const pbnjson::JValue text = payload["errorText"];
  const std::string error = text.isString() ? text.asString() : "";
  return error.rfind("Denied method call", 0) == 0 ||
         error.rfind("Not permitted to send", 0) == 0;
}

void LunaSubscription::Attach(LSHandle* handle) {
  handle_ = handle;
  LSError error;
  LSErrorInit(&error);
  // Reports the current state at once, then each start and stop.
  if (!LSRegisterServerStatusEx(handle, service_, OnServerStatus, this,
                                &server_status_, &error)) {
    SB_LOG(WARNING) << service_ << " status watch failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    server_status_ = nullptr;
    Subscribe();
  }
}

void LunaSubscription::Detach() {
  if (!handle_) {
    return;
  }
  if (server_status_) {
    LSCancelServerStatus(handle_, server_status_, nullptr);
  }
  server_status_ = nullptr;
  Cancel();
  handle_ = nullptr;
  refused_ = false;
}

// static
bool LunaSubscription::OnServerStatus(LSHandle*,
                                      const char*,
                                      bool connected,
                                      void* data) {
  auto* self = static_cast<LunaSubscription*>(data);
  if (connected) {
    self->Subscribe();
  } else {
    self->Cancel();
  }
  return true;
}

// static
bool LunaSubscription::OnReply(LSHandle*, LSMessage* message, void* data) {
  auto* self = static_cast<LunaSubscription*>(data);
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  const pbnjson::JValue ok = payload["returnValue"];
  if (ok.isBoolean() && !ok.asBool()) {
    SB_LOG(WARNING) << self->service_ << "/" << self->method_
                    << " failed: " << LSMessageGetPayload(message);
    self->refused_ = IsRefusedByHub(payload);
    self->Cancel();
    return true;
  }
  if (payload.isObject()) {
    self->callback_(payload);
  }
  return true;
}

void LunaSubscription::Subscribe() {
  if (refused_ || token_ != LSMESSAGE_TOKEN_INVALID) {
    return;
  }
  const std::string uri = std::string("luna://") + service_ + "/" + method_;
  LSError error;
  LSErrorInit(&error);
  if (!LSCall(handle_, uri.c_str(), request_, OnReply, this, &token_, &error)) {
    SB_LOG(WARNING) << uri << " call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    token_ = LSMESSAGE_TOKEN_INVALID;
  }
}

void LunaSubscription::Cancel() {
  if (token_ == LSMESSAGE_TOKEN_INVALID) {
    return;
  }
  LSCallCancel(handle_, token_, nullptr);
  token_ = LSMESSAGE_TOKEN_INVALID;
}

}  // namespace starboard::webos
