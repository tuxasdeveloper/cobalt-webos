// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_LOCALE_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_LOCALE_WEBOS_H_

#include <glib.h>
#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Sets LANG to the language of the webOS user interface, which
// SbSystemGetLocaleId() returns. Waits for the settings service, so call it
// before the application starts. |context| must be attached to |handle|.
void SetLocaleFromSettings(LSHandle* handle, GMainContext* context);

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_LOCALE_WEBOS_H_
