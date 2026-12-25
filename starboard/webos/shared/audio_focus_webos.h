// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_AUDIO_FOCUS_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_AUDIO_FOCUS_WEBOS_H_

#include <luna-service2/lunaservice.h>

namespace starboard::webos {

// Holds the audio focus of com.webos.service.audiofocusmanager during
// playback. Call these on the thread that dispatches the handle's context.
// |set_playing| gets false when another application takes the focus, and true
// when a temporary loss, such as a call, ends.
void AttachAudioFocus(LSHandle* handle, void (*set_playing)(bool playing));
void DetachAudioFocus();

// |active| is false without media or while the application is hidden.
void UpdateAudioFocus(bool active, bool playing);

// Whether anything has played since the process started.
bool HasPlayed();

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_AUDIO_FOCUS_WEBOS_H_
