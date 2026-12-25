// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_SPEECH_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_SPEECH_WEBOS_H_

#include <glib.h>
#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Speech synthesis through com.webos.service.tts, switched by the audio
// guidance setting. While the setting is on, speech is supported when the
// service lists languages, which needs its credentials for the speech engine.
void AttachSpeech(LSHandle* handle, GMainContext* context, const char* app_id);
void DetachSpeech();

// dev.starboard.extension.Accessibility.
const void* GetAccessibilityApi();

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_SPEECH_WEBOS_H_
