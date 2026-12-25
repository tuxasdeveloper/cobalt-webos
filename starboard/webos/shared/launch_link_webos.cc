// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/launch_link_webos.h"

#include "starboard/common/log.h"

namespace starboard::webos {
namespace {

constexpr char kHome[] = "https://www.youtube.com/tv?";

}  // namespace

// "contentTarget" is what the YouTube application on webOS TVs takes, and
// "target" what the webOS browser takes. The value is a URL, or only the query
// of one, such as "v=<video id>".
std::string GetLaunchLink(const pbnjson::JValue& parameters) {
  if (!parameters.isObject())
    return "";
  for (const char* name : {"contentTarget", "target"}) {
    if (!parameters.hasKey(name) || !parameters[name].isString())
      continue;
    const std::string link = parameters[name].asString();
    if (link.empty())
      continue;
    if (link.rfind("https://", 0) == 0 || link.rfind("http://", 0) == 0)
      return link;
    if (link.find("://") == std::string::npos &&
        link.find('=') != std::string::npos) {
      return kHome + link.substr(link[0] == '?' ? 1 : 0);
    }
    SB_LOG(WARNING) << "Ignoring the launch parameter " << name
                    << ", which is not a web link";
  }
  return "";
}

}  // namespace starboard::webos
