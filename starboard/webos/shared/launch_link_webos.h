// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_LAUNCH_LINK_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_LAUNCH_LINK_WEBOS_H_

#include <pbnjson.hpp>
#include <string>

namespace starboard::webos {

// Returns the deep link in the parameters of an application launch, or an empty
// string if there is none.
std::string GetLaunchLink(const pbnjson::JValue& parameters);

}  // namespace starboard::webos

#endif  // STARBOARD_WEBOS_SHARED_LAUNCH_LINK_WEBOS_H_
