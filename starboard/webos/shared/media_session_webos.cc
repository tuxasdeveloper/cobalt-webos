// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/media_session_webos.h"

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <pbnjson.hpp>
#include <string>

#include "starboard/common/log.h"
#include "starboard/extension/media_session.h"
#include "starboard/webos/shared/audio_focus_webos.h"

namespace starboard::webos {
namespace {

using pbnjson::JValue;

constexpr char kService[] = "luna://com.webos.service.mediacontroller/";
// A registration that failed for another reason than a refusal is tried
// again after this delay, doubled after each failure in a row up to the
// maximum.
constexpr guint kRetrySeconds = 5;
constexpr guint kMaxRetrySeconds = 60;

JValue Parse(LSMessage* message) {
  return pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
}

bool GetBool(const JValue& object, const char* key) {
  if (!object.isObject() || !object.hasKey(key))
    return false;
  const JValue value = object[key];
  return value.isBoolean() && value.asBool();
}

std::string GetString(const JValue& object, const char* key) {
  if (!object.isObject() || !object.hasKey(key))
    return {};
  const JValue value = object[key];
  return value.isString() ? value.asString() : std::string();
}

std::string Seconds(int64_t microseconds) {
  char text[32];
  snprintf(text, sizeof(text), "%.3f", microseconds / 1e6);
  return text;
}

const char* PlayStatus(CobaltExtensionMediaSessionPlaybackState state) {
  switch (state) {
    case kCobaltExtensionMediaSessionPlaying:
      return "PLAYSTATE_PLAYING";
    case kCobaltExtensionMediaSessionPaused:
      return "PLAYSTATE_PAUSED";
    default:
      return "PLAYSTATE_STOPPED";
  }
}

// Key names sent by Media Controller for Bluetooth AVRCP and
// injectMediaKeyEvent.
bool ToAction(const char* key, CobaltExtensionMediaSessionAction* action) {
  static const struct {
    const char* key;
    CobaltExtensionMediaSessionAction action;
  } kActions[] = {
      {"play", kCobaltExtensionMediaSessionActionPlay},
      {"pause", kCobaltExtensionMediaSessionActionPause},
      {"stop", kCobaltExtensionMediaSessionActionStop},
      {"next", kCobaltExtensionMediaSessionActionNexttrack},
      {"previous", kCobaltExtensionMediaSessionActionPrevioustrack},
      {"fastForward", kCobaltExtensionMediaSessionActionSeekforward},
      {"rewind", kCobaltExtensionMediaSessionActionSeekbackward},
      {"skipAd", kCobaltExtensionMediaSessionActionSkipad},
  };
  for (const auto& entry : kActions) {
    if (!strcmp(key, entry.key)) {
      *action = entry.action;
      return true;
    }
  }
  return false;
}

// Written on Cobalt threads and read on the GLib thread.
struct State {
  CobaltExtensionMediaSessionPlaybackState playback =
      kCobaltExtensionMediaSessionNone;
  bool visible = true;
  std::string title;
  std::string artist;
  std::string album;
  int64_t duration = -1;
  int64_t position = -1;
  CobaltExtensionMediaSessionInvokeActionCallback invoke = nullptr;
  CobaltExtensionMediaSessionUpdatePlatformPlaybackStateCallback update =
      nullptr;
  void* context = nullptr;
};

std::mutex g_mutex;
State g_state;                   // Guarded by g_mutex.
GMainContext* g_loop = nullptr;  // Guarded by g_mutex.
bool g_sync_queued = false;      // Guarded by g_mutex.

// Used only on the GLib thread that owns the luna handle.
struct Session {
  LSHandle* handle = nullptr;
  std::string app_id;
  std::string media_id;
  LSMessageToken subscription = LSMESSAGE_TOKEN_INVALID;
  bool registered = false;
  bool active = false;
  bool denied = false;
  bool inject_denied = false;
  bool paused_others = false;  // Pause injected in this activation period.
  int failures = 0;            // Registrations that failed in a row.
  GSource* retry = nullptr;    // Timer for the next registration attempt.
  CobaltExtensionMediaSessionPlaybackState sent_playback =
      kCobaltExtensionMediaSessionNone;
  std::string sent_metadata;
  std::string sent_position;
};
Session g_session;

JValue WithId() {
  JValue payload = pbnjson::Object();
  payload.put("mediaId", g_session.media_id);
  return payload;
}

bool Reply(LSHandle*, LSMessage* message, void* method) {
  if (!GetBool(Parse(message), "returnValue")) {
    SB_LOG(WARNING) << "Media Controller " << static_cast<const char*>(method)
                    << " failed: " << LSMessageGetPayload(message);
  }
  return true;
}

// The hub refuses a call with "Denied method call ..." (ACL group) or "Not
// permitted to send to ..." (outbound list). Only those stop later attempts;
// other errors, such as Media Controller restarting, are tried again.
bool IsRefusal(const JValue& payload) {
  const std::string error = GetString(payload, "errorText");
  return error.rfind("Denied method call", 0) == 0 ||
         error.rfind("Not permitted to send", 0) == 0;
}

bool InjectReply(LSHandle*, LSMessage* message, void*) {
  const JValue payload = Parse(message);
  if (GetBool(payload, "returnValue"))
    return true;
  if (!IsRefusal(payload)) {
    SB_LOG(WARNING) << "Media Controller injectMediaKeyEvent failed: "
                    << LSMessageGetPayload(message);
  } else if (!g_session.inject_denied) {
    g_session.inject_denied = true;
    SB_LOG(WARNING) << "Media Controller will not pause other sessions: "
                    << LSMessageGetPayload(message);
  }
  return true;
}

void Call(const char* method, JValue payload, LSFilterFunc reply = Reply) {
  const std::string uri = std::string(kService) + method;
  const std::string text = payload.stringify();
  LSError error;
  LSErrorInit(&error);
  if (!LSCallOneReply(g_session.handle, uri.c_str(), text.c_str(), reply,
                      const_cast<char*>(method), nullptr, &error)) {
    SB_LOG(WARNING) << "Media Controller " << method << " call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
  }
}

void CallWithId(const char* method) {
  Call(method, WithId());
}

void Invoke(CobaltExtensionMediaSessionAction action) {
  CobaltExtensionMediaSessionActionDetails details;
  CobaltExtensionMediaSessionActionDetailsInit(&details, action);
  // Cobalt posts the action to its own sequence. Holding the lock keeps the
  // callback registered for the duration of the call.
  std::lock_guard lock(g_mutex);
  if (g_state.invoke)
    g_state.invoke(details, g_state.context);
}

void Sync();

void CancelRetry() {
  auto& s = g_session;
  if (!s.retry)
    return;
  g_source_destroy(s.retry);
  g_source_unref(s.retry);
  s.retry = nullptr;
}

// Forgets the registration, so that everything is sent again after the next.
void DropRegistration() {
  auto& s = g_session;
  if (s.handle && s.subscription != LSMESSAGE_TOKEN_INVALID)
    LSCallCancel(s.handle, s.subscription, nullptr);
  s.subscription = LSMESSAGE_TOKEN_INVALID;
  s.registered = false;
  s.active = false;
  s.paused_others = false;
  s.sent_playback = kCobaltExtensionMediaSessionNone;
  s.sent_metadata.clear();
  s.sent_position.clear();
}

// Registers again after a delay. Sync() does not register while it waits.
void ScheduleRetry(const char* reason) {
  auto& s = g_session;
  if (s.retry)
    return;
  ++s.failures;
  const guint delay = std::min(kRetrySeconds << std::min(s.failures - 1, 4),
                               kMaxRetrySeconds);
  SB_LOG_IF(WARNING, s.failures == 1)
      << "Media Controller registration failed: " << reason
      << ", trying again in " << delay << " s";
  GMainContext* loop;
  {
    std::lock_guard lock(g_mutex);
    loop = g_loop;
  }
  if (!loop)
    return;
  s.retry = g_timeout_source_new_seconds(delay);
  g_source_set_callback(
      s.retry,
      [](gpointer) -> gboolean {
        g_source_unref(g_session.retry);
        g_session.retry = nullptr;
        Sync();
        return G_SOURCE_REMOVE;
      },
      nullptr, nullptr);
  g_source_attach(s.retry, loop);
}

// Subscription replies for registerMediaSession. Media Controller sends key
// events for every session to every subscriber, so match the media ID.
bool KeyEvent(LSHandle*, LSMessage* message, void*) {
  const JValue payload = Parse(message);
  if (!payload.isObject())
    return true;
  auto& s = g_session;
  if (!GetBool(payload, "returnValue")) {
    DropRegistration();
    if (IsRefusal(payload)) {
      SB_LOG_IF(WARNING, !s.denied) << "Media Controller registration refused: "
                                    << LSMessageGetPayload(message);
      s.denied = true;
    } else {
      ScheduleRetry(LSMessageGetPayload(message));
    }
    return true;
  }
  if (s.failures > 0) {
    SB_LOG(INFO) << "Media Controller registration restored";
    s.failures = 0;
  }
  const std::string key = GetString(payload, "keyEvent");
  if (key.empty() || GetString(payload, "mediaId") != g_session.media_id)
    return true;
  CobaltExtensionMediaSessionAction action;
  if (!ToAction(key.c_str(), &action)) {
    SB_LOG(INFO) << "Ignoring Media Controller key " << key;
    return true;
  }
  Invoke(action);
  return true;
}

void Register() {
  auto& s = g_session;
  JValue payload = WithId();
  payload.put("appId", s.app_id);
  payload.put("subscribe", true);
  const std::string uri = std::string(kService) + "registerMediaSession";
  const std::string text = payload.stringify();
  LSError error;
  LSErrorInit(&error);
  if (!LSCall(s.handle, uri.c_str(), text.c_str(), KeyEvent, nullptr,
              &s.subscription, &error)) {
    s.subscription = LSMESSAGE_TOKEN_INVALID;
    ScheduleRetry(error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    return;
  }
  s.registered = true;
}

void SendMetadata(const State& state) {
  auto& s = g_session;
  JValue metadata = pbnjson::Object();
  if (!state.title.empty())
    metadata.put("title", state.title);
  if (!state.artist.empty())
    metadata.put("artist", state.artist);
  if (!state.album.empty())
    metadata.put("album", state.album);
  // Live streams report an unbounded duration.
  if (state.duration > 0 && state.duration < INT64_MAX / 2)
    metadata.put("totalDuration", Seconds(state.duration));
  const std::string text = metadata.stringify();
  if (text != s.sent_metadata) {
    JValue payload = WithId();
    payload.put("mediaMetaData", metadata);
    Call("setMediaMetaData", payload);
    s.sent_metadata = text;
  }
  if (state.position >= 0) {
    const std::string position = Seconds(state.position);
    if (position != s.sent_position) {
      JValue payload = WithId();
      payload.put("playPosition", position);
      Call("setMediaPlayPosition", payload);
      s.sent_position = position;
    }
  }
}

void Sync() {
  State state;
  {
    std::lock_guard lock(g_mutex);
    g_sync_queued = false;
    state = g_state;
  }
  const auto playback = state.playback;
  UpdateAudioFocus(
      playback != kCobaltExtensionMediaSessionNone && state.visible,
      playback == kCobaltExtensionMediaSessionPlaying);
  auto& s = g_session;
  if (!s.handle || s.denied)
    return;
  if (playback != kCobaltExtensionMediaSessionNone && !s.registered &&
      !s.retry) {
    Register();
  }
  if (!s.registered)
    return;

  const bool playing = playback == kCobaltExtensionMediaSessionPlaying;
  const bool want_active =
      playback != kCobaltExtensionMediaSessionNone && state.visible;
  // Media Controller sends keys to the most recently activated session and
  // does not arbitrate between players. On the first PLAYING of each
  // activation period, pause the session that holds the keys (leaving the
  // stack first if Cobalt is on top), then take them. Later resumes in the
  // same period do not pause anyone, so a player the user started on top of
  // Cobalt is not paused again each time Cobalt resumes.
  const bool pause_others = want_active && playing && !s.paused_others &&
                            !s.inject_denied;
  if (want_active && (!s.active || pause_others)) {
    if (pause_others) {
      if (s.active)
        CallWithId("deactivateMediaSession");
      JValue pause = pbnjson::Object();
      pause.put("displayId", 0);
      pause.put("keyEvent", "pause");
      Call("injectMediaKeyEvent", pause, InjectReply);
      s.paused_others = true;
    }
    CallWithId("activateMediaSession");
    s.active = true;
  } else if (!want_active && s.active) {
    CallWithId("deactivateMediaSession");
    s.active = false;
    s.paused_others = false;
  }

  if (playback != s.sent_playback) {
    JValue payload = WithId();
    payload.put("playStatus", PlayStatus(playback));
    Call("setMediaPlayStatus", payload);
    s.sent_playback = playback;
  }
  if (playback == kCobaltExtensionMediaSessionNone) {
    s.sent_metadata.clear();
    s.sent_position.clear();
  } else {
    SendMetadata(state);
  }
}

// Requires g_mutex.
void QueueSync() {
  if (!g_loop || g_sync_queued)
    return;
  g_sync_queued = true;
  // Always queue: g_main_context_invoke would run Sync on the calling Cobalt
  // thread whenever the context is not owned at that moment.
  GSource* source = g_idle_source_new();
  g_source_set_callback(
      source,
      [](gpointer) -> gboolean {
        Sync();
        return G_SOURCE_REMOVE;
      },
      nullptr, nullptr);
  g_source_attach(source, g_loop);
  g_source_unref(source);
}

std::string Copy(const char* text) {
  return text ? text : "";
}

void OnMediaSessionStateChanged(CobaltExtensionMediaSessionState state) {
  std::lock_guard lock(g_mutex);
  g_state.playback = state.actual_playback_state;
  g_state.duration = state.duration;
  g_state.position =
      state.has_position_state ? state.current_playback_position : -1;
  const auto* metadata = state.metadata;
  g_state.title = metadata ? Copy(metadata->title) : "";
  g_state.artist = metadata ? Copy(metadata->artist) : "";
  g_state.album = metadata ? Copy(metadata->album) : "";
  QueueSync();
}

void RegisterMediaSessionCallbacks(
    void* context,
    CobaltExtensionMediaSessionInvokeActionCallback invoke,
    CobaltExtensionMediaSessionUpdatePlatformPlaybackStateCallback update) {
  std::lock_guard lock(g_mutex);
  g_state.context = context;
  g_state.invoke = invoke;
  g_state.update = update;
}

void DestroyMediaSessionClientCallback() {
  std::lock_guard lock(g_mutex);
  const bool visible = g_state.visible;
  g_state = State();
  g_state.visible = visible;
  QueueSync();
}

void UpdateActiveSessionPlatformPlaybackState(
    CobaltExtensionMediaSessionPlaybackState state) {
  std::lock_guard lock(g_mutex);
  if (g_state.update && g_state.context)
    g_state.update(state, g_state.context);
}

const CobaltExtensionMediaSessionApi kMediaSessionApi = {
    kCobaltExtensionMediaSessionName,
    1,
    &OnMediaSessionStateChanged,
    &RegisterMediaSessionCallbacks,
    &DestroyMediaSessionClientCallback,
    &UpdateActiveSessionPlatformPlaybackState,
};

}  // namespace

const void* GetMediaSessionApi() {
  return &kMediaSessionApi;
}

void AttachMediaSession(LSHandle* handle,
                        GMainContext* context,
                        const char* app_id) {
  g_session = Session();
  g_session.handle = handle;
  g_session.app_id = app_id;
  // Media Controller keeps sessions of processes that exit without
  // unregistering, so do not reuse an ID across launches.
  g_session.media_id = std::string(app_id) + "-" + std::to_string(getpid());
  AttachAudioFocus(handle, [](bool playing) {
    Invoke(playing ? kCobaltExtensionMediaSessionActionPlay
                   : kCobaltExtensionMediaSessionActionPause);
  });
  std::lock_guard lock(g_mutex);
  g_loop = context;
  g_sync_queued = false;
  QueueSync();
}

void DetachMediaSession() {
  {
    std::lock_guard lock(g_mutex);
    g_loop = nullptr;
  }
  DetachAudioFocus();
  CancelRetry();
  auto& s = g_session;
  if (s.handle && s.registered && !s.denied) {
    if (s.sent_playback != kCobaltExtensionMediaSessionNone) {
      JValue payload = WithId();
      payload.put("playStatus", PlayStatus(kCobaltExtensionMediaSessionNone));
      Call("setMediaPlayStatus", payload);
    }
    if (s.active)
      CallWithId("deactivateMediaSession");
    CallWithId("unregisterMediaSession");
  }
  if (s.handle && s.subscription != LSMESSAGE_TOKEN_INVALID)
    LSCallCancel(s.handle, s.subscription, nullptr);
  g_session = Session();
}

void SetMediaSessionVisible(bool visible) {
  std::lock_guard lock(g_mutex);
  if (g_state.visible == visible)
    return;
  g_state.visible = visible;
  QueueSync();
}

}  // namespace starboard::webos
