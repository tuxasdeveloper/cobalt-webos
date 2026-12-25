// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_NETWORK_STATUS_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_NETWORK_STATUS_WEBOS_H_

#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Follows com.webos.service.connectionmanager/getStatus on the given handle,
// whose GLib context must be dispatched by the caller. Until a status
// arrives, and whenever the service is not running, the network is reported
// as connected, as Starboard's Linux implementation does at startup.
void AttachNetworkStatus(LSHandle* handle);
void DetachNetworkStatus();

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_NETWORK_STATUS_WEBOS_H_
