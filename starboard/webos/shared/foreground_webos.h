// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_FOREGROUND_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_FOREGROUND_WEBOS_H_

#include <luna-service2/lunaservice.h>

namespace starboard::webos {

enum class Cover {
  kUnknown,  // SAM has not told, or cannot.
  kNone,     // On screen. A notification or the volume may be above.
  kFull,     // Home or another application is in front.
};

// Follows the windows in front, as SAM reports them. Call these on the thread
// that dispatches the handle's context. |changed| runs after every report.
void AttachForeground(LSHandle* handle,
                      const char* app_id,
                      void (*changed)(void* data),
                      void* data);
void DetachForeground();

Cover GetCover();

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_FOREGROUND_WEBOS_H_
