// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_LUNA_SUBSCRIPTION_H_
#define STARBOARD_WEBOS_SHARED_LUNA_SUBSCRIPTION_H_

#include <luna-service2/lunaservice.h>

#include <pbnjson.hpp>

namespace starboard::webos {

// Returns whether the hub, and not the service, answered |payload| because the
// application's role or permissions do not allow the call.
bool IsRefusedByHub(const pbnjson::JValue& payload);

// Follows a subscription method, and subscribes again when the service
// restarts. Use it on the thread that dispatches the handle's GLib context.
// All strings must outlive the object.
class LunaSubscription {
 public:
  // Gets every successful reply.
  using Callback = void (*)(const pbnjson::JValue& payload);

  LunaSubscription(const char* service,
                   const char* method,
                   const char* request,
                   Callback callback)
      : service_(service),
        method_(method),
        request_(request),
        callback_(callback) {}

  void Attach(LSHandle* handle);
  void Detach();

 private:
  static bool OnServerStatus(LSHandle*, const char*, bool, void*);
  static bool OnReply(LSHandle*, LSMessage*, void*);
  void Subscribe();
  void Cancel();

  const char* const service_;
  const char* const method_;
  const char* const request_;
  const Callback callback_;
  LSHandle* handle_ = nullptr;
  void* server_status_ = nullptr;
  LSMessageToken token_ = LSMESSAGE_TOKEN_INVALID;
  bool refused_ = false;
};

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_LUNA_SUBSCRIPTION_H_
