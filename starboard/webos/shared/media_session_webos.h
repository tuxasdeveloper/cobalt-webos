// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_MEDIA_SESSION_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_MEDIA_SESSION_WEBOS_H_

#include <glib.h>
#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Cobalt's dev.cobalt.extension.MediaSession, backed by
// com.webos.service.mediacontroller.
const void* GetMediaSessionApi();

// Call these on the thread that dispatches |context|, with the luna handle
// attached to it. Media Controller calls are queued to that context.
void AttachMediaSession(LSHandle* handle,
                        GMainContext* context,
                        const char* app_id);
void DetachMediaSession();
void SetMediaSessionVisible(bool visible);

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_MEDIA_SESSION_WEBOS_H_
