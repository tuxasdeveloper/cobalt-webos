// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/speech_webos.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <pbnjson.hpp>
#include <string>
#include <utility>

#include "starboard/common/log.h"
#include "starboard/extension/accessibility.h"
#include "starboard/shared/starboard/application.h"
#include "starboard/speech_synthesis.h"
#include "starboard/system.h"
#include "starboard/webos/shared/luna_subscription.h"

namespace starboard::webos {
namespace {

constexpr int kInvalidParameter = 8003;

// Written on the GLib thread, read on any thread.
std::atomic<bool> g_supported{false};
std::atomic<bool> g_has_setting{false};
std::atomic<bool> g_guidance{false};

std::mutex g_mutex;
GMainContext* g_context = nullptr;  // Guarded by g_mutex.

// Used only on the GLib thread.
LSHandle* g_handle = nullptr;
std::string g_app_id;

bool GuidanceEnabled() {
  return g_supported && g_guidance;
}

// Changes one of the two conditions, and tells Cobalt about the result.
void Set(std::atomic<bool>* condition, bool value) {
  const bool before = GuidanceEnabled();
  *condition = value;
  const bool enabled = GuidanceEnabled();
  if (enabled != before) {
    SB_LOG(INFO) << "Audio guidance " << (enabled ? "on" : "off");
    Application::Get()->InjectAccessibilityTextToSpeechSettingsChangedEvent(
        enabled);
  }
}

bool OnLanguages(LSHandle*, LSMessage* message, void*) {
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  const pbnjson::JValue languages = payload["Languages"];
  const bool supported = languages.isArray() && languages.arraySize() > 0;
  if (!supported) {
    SB_LOG(INFO) << "No speech synthesis: " << LSMessageGetPayload(message);
  }
  Set(&g_supported, supported);
  return true;
}

bool OnReply(LSHandle*, LSMessage* message, void*) {
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  const pbnjson::JValue ok = payload["returnValue"];
  const pbnjson::JValue code = payload["errorCode"];
  // The service refuses a stop without speech, and Cobalt cancels before each
  // new text.
  const bool nothing_to_stop =
      code.isNumber() && code.asNumber<int>() == kInvalidParameter;
  if ((!ok.isBoolean() || !ok.asBool()) && !nothing_to_stop) {
    SB_LOG(WARNING) << "Speech request failed: "
                    << LSMessageGetPayload(message);
  }
  return true;
}

void Call(const char* method, pbnjson::JValue payload, LSFilterFunc reply) {
  const std::string uri = std::string("luna://com.webos.service.tts/") + method;
  LSError error;
  LSErrorInit(&error);
  if (!LSCallOneReply(g_handle, uri.c_str(), payload.stringify().c_str(), reply,
                      nullptr, nullptr, &error)) {
    SB_LOG(WARNING) << uri << " call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
  }
}

void OnSetting(const pbnjson::JValue& payload) {
  const pbnjson::JValue value = payload["settings"]["audioGuidance"];
  if (!value.isString()) {
    return;
  }
  g_has_setting = true;
  std::string text = value.asString();
  std::transform(text.begin(), text.end(), text.begin(), g_ascii_tolower);
  Set(&g_guidance, text == "on");
  if (g_guidance && !g_supported) {
    // Not before, since the call starts the service.
    pbnjson::JValue request = pbnjson::Object();
    request.put("displayId", 0);
    Call("getAvailableLanguages", request, OnLanguages);
  }
}

LunaSubscription g_setting("com.webos.settingsservice",
                           "getSystemSettings",
                           "{\"category\":\"Session0\","
                           "\"keys\":[\"audioGuidance\"],\"subscribe\":true}",
                           OnSetting);

struct Request {
  const char* method;
  std::string text;
};

gboolean Send(gpointer data) {
  const auto& request = *static_cast<Request*>(data);
  if (!g_handle) {
    return G_SOURCE_REMOVE;
  }
  pbnjson::JValue payload = pbnjson::Object();
  payload.put("appID", g_app_id);
  payload.put("displayId", 0);
  if (!request.text.empty()) {
    // Starboard names the language as POSIX does, such as "en_US.UTF-8".
    std::string language = SbSystemGetLocaleId();
    language = language.substr(0, language.find('.'));
    std::replace(language.begin(), language.end(), '_', '-');
    payload.put("text", request.text);
    payload.put("language", language);
    payload.put("clear", false);  // Speak after the texts before it.
  }
  Call(request.method, payload, OnReply);
  return G_SOURCE_REMOVE;
}

// Cobalt calls from its own threads, but the handle belongs to the GLib one.
void Queue(Request request) {
  std::lock_guard lock(g_mutex);
  if (!g_context) {
    return;
  }
  GSource* source = g_idle_source_new();
  g_source_set_callback(
      source, Send, new Request(std::move(request)),
      [](gpointer data) { delete static_cast<Request*>(data); });
  g_source_attach(source, g_context);
  g_source_unref(source);
}

bool GetTextToSpeechSettings(SbAccessibilityTextToSpeechSettings* settings) {
  if (!settings) {
    return false;
  }
  settings->has_text_to_speech_setting = g_has_setting;
  settings->is_text_to_speech_enabled = GuidanceEnabled();
  return true;
}

// webOS OSE has no settings for these.
bool GetDisplaySettings(SbAccessibilityDisplaySettings*) {
  return false;
}

bool GetCaptionSettings(SbAccessibilityCaptionSettings*) {
  return false;
}

bool SetCaptionsEnabled(bool) {
  return false;
}

const StarboardExtensionAccessibilityApi kAccessibilityApi = {
    kStarboardExtensionAccessibilityName,
    1,
    &GetTextToSpeechSettings,
    &GetDisplaySettings,
    &GetCaptionSettings,
    &SetCaptionsEnabled,
};

}  // namespace

void AttachSpeech(LSHandle* handle, GMainContext* context, const char* app_id) {
  g_handle = handle;
  g_app_id = app_id;
  {
    std::lock_guard lock(g_mutex);
    g_context = context;
  }
  g_setting.Attach(handle);
}

void DetachSpeech() {
  {
    std::lock_guard lock(g_mutex);
    g_context = nullptr;
  }
  g_setting.Detach();
  g_supported = false;
  g_handle = nullptr;
}

const void* GetAccessibilityApi() {
  return &kAccessibilityApi;
}

}  // namespace starboard::webos

bool SbSpeechSynthesisIsSupported() {
  return starboard::webos::g_supported;
}

void SbSpeechSynthesisSpeak(const char* text) {
  if (text && *text) {
    starboard::webos::Queue({"speak", text});
  }
}

void SbSpeechSynthesisCancel() {
  starboard::webos::Queue({"stop", ""});
}
