// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/audio_focus_webos.h"

#include <pbnjson.hpp>
#include <string>

#include "starboard/common/log.h"
#include "starboard/webos/shared/luna_subscription.h"

namespace starboard::webos {
namespace {

constexpr char kRequestFocus[] =
    "luna://com.webos.service.audiofocusmanager/requestFocus";
constexpr char kRequest[] =
    "{\"requestType\":\"AFREQUEST_GAIN\",\"streamType\":\"pmedia\","
    "\"displayId\":0,\"subscribe\":true}";

enum class Focus {
  kNone,
  kHeld,       // Requested or granted.
  kSuspended,  // The service grants it again later.
  kLost,       // Not requested again until the playback pauses.
};

// Used only on the GLib thread.
LSHandle* g_handle = nullptr;
void (*g_set_playing)(bool) = nullptr;
LSMessageToken g_token = LSMESSAGE_TOKEN_INVALID;
Focus g_focus = Focus::kNone;
bool g_refused = false;
bool g_played = false;

// The service releases the focus when its subscription ends.
void Release(Focus focus) {
  if (g_token != LSMESSAGE_TOKEN_INVALID) {
    LSCallCancel(g_handle, g_token, nullptr);
    g_token = LSMESSAGE_TOKEN_INVALID;
  }
  g_focus = focus;
}

bool OnFocus(LSHandle*, LSMessage* message, void*) {
  if (LSMessageGetResponseToken(message) != g_token) {
    return true;
  }
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  const pbnjson::JValue value = payload["result"];
  const std::string result = value.isString() ? value.asString() : "";
  if (result.empty()) {
    // Play without the focus, as on an image without the service.
    SB_LOG(WARNING) << "Audio focus request failed: "
                    << LSMessageGetPayload(message);
    g_refused = IsRefusedByHub(payload);
    Release(Focus::kLost);
    return true;
  }
  SB_LOG(INFO) << "Audio focus: " << result;
  if (result == "AF_GRANTED") {
    const bool resume = g_focus == Focus::kSuspended;
    g_focus = Focus::kHeld;
    if (resume) {
      g_set_playing(true);
    }
  } else if (result == "AF_PAUSE") {
    g_focus = Focus::kSuspended;
    g_set_playing(false);
  } else if (result == "AF_LOST" || result == "AF_CANNOTBEGRANTED") {
    Release(Focus::kLost);
    g_set_playing(false);
  }
  return true;
}

void Request() {
  LSError error;
  LSErrorInit(&error);
  g_focus = Focus::kHeld;
  if (!LSCall(g_handle, kRequestFocus, kRequest, OnFocus, nullptr, &g_token,
              &error)) {
    SB_LOG(WARNING) << "Audio focus call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    g_token = LSMESSAGE_TOKEN_INVALID;
    g_focus = Focus::kLost;
  }
}

}  // namespace

void AttachAudioFocus(LSHandle* handle, void (*set_playing)(bool playing)) {
  g_handle = handle;
  g_set_playing = set_playing;
}

void DetachAudioFocus() {
  if (!g_handle) {
    return;
  }
  Release(Focus::kNone);
  g_handle = nullptr;
  g_refused = false;
}

bool HasPlayed() {
  return g_played;
}

void UpdateAudioFocus(bool active, bool playing) {
  g_played |= active && playing;
  if (!g_handle || g_refused) {
    return;
  }
  if (active && playing) {
    if (g_focus == Focus::kNone) {
      Request();
    }
  } else if (!active || g_focus != Focus::kSuspended) {
    // A suspended focus stays requested, to continue after the interruption.
    Release(Focus::kNone);
  }
}

}  // namespace starboard::webos
