// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/locale_webos.h"

#include <algorithm>
#include <cstdlib>
#include <pbnjson.hpp>
#include <string>

#include "starboard/common/log.h"

namespace starboard::webos {
namespace {

constexpr char kGetSettings[] =
    "luna://com.webos.settingsservice/getSystemSettings";
constexpr int kTimeoutMs = 1000;

struct Reply {
  bool done = false;
  std::string language;
};

bool OnReply(LSHandle*, LSMessage* message, void* data) {
  auto& reply = *static_cast<Reply*>(data);
  reply.done = true;
  // Also gets the error that the hub sends for a timeout or a refusal.
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  const pbnjson::JValue language =
      payload["settings"]["localeInfo"]["locales"]["UI"];
  if (language.isString()) {
    reply.language = language.asString();
  } else {
    SB_LOG(WARNING) << "No language from the settings service: "
                    << LSMessageGetPayload(message);
  }
  return true;
}

}  // namespace

void SetLocaleFromSettings(LSHandle* handle, GMainContext* context) {
  Reply reply;
  LSMessageToken token = LSMESSAGE_TOKEN_INVALID;
  LSError error;
  LSErrorInit(&error);
  if (!LSCallOneReply(handle, kGetSettings, "{\"keys\":[\"localeInfo\"]}",
                      OnReply, &reply, &token, &error) ||
      !LSCallSetTimeout(handle, token, kTimeoutMs, &error)) {
    SB_LOG(WARNING) << "Settings service call failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    if (token != LSMESSAGE_TOKEN_INVALID)
      LSCallCancel(handle, token, nullptr);
    return;
  }
  // The timeout is a reply as well, which ends the wait.
  while (!reply.done)
    g_main_context_iteration(context, TRUE);
  if (reply.language.empty())
    return;
  // webOS has BCP 47 tags such as "en-US", and LANG POSIX names.
  std::replace(reply.language.begin(), reply.language.end(), '-', '_');
  setenv("LANG", (reply.language + ".UTF-8").c_str(), 1);
  SB_LOG(INFO) << "Language " << reply.language << " from the webOS settings";
}

}  // namespace starboard::webos
