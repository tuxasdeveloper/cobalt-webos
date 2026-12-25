// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_MEMORY_STATUS_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_MEMORY_STATUS_WEBOS_H_

#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Asks Cobalt to free memory each time that the webOS memory manager reports a
// worse level, before the memory manager starts to close applications.
void AttachMemoryStatus(LSHandle* handle);
void DetachMemoryStatus();

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_MEMORY_STATUS_WEBOS_H_
