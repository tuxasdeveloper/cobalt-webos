// Copyright 2023 The Cobalt Authors. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <malloc.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "starboard/configuration.h"
#include "starboard/event.h"
#include "starboard/shared/signal/crash_signals.h"
#include "starboard/shared/signal/debug_signals.h"
#include "starboard/shared/signal/suspend_signals.h"
#include "starboard/webos/shared/application_webos.h"
#include "starboard/webos/shared/launch_link_webos.h"

int SbRunStarboardMain(int argc, char** argv, SbEventHandleCallback callback) {
  // Developer Mode derives the LS2 role from appinfo.main. Launch the ELF
  // directly so its executable path matches the automatically generated role.
  char lite[] = "--evergreen_lite";
  char url[] = "--url=https://www.youtube.com/tv";
  // SAM adds the launch parameters as a JSON argument, which is not for Cobalt.
  std::string link;
  if (argc > 1 && argv[argc - 1][0] == '{') {
    link = starboard::webos::GetLaunchLink(
        pbnjson::JDomParser::fromString(argv[argc - 1]));
    argv[--argc] = nullptr;
  }
  const std::string start_link = link;
  if (!link.empty())
    link = "--link=" + link;
  char* guest_args[] = {argv[0], lite, url, nullptr};
  const char* id = getenv("APP_ID");
  if (id && !strcmp(id, "com.sample.youtube.cobalt") && getenv("LS2_NAME")) {
    const char* home = getenv("HOME");
    if (!home || home[0] != '/')
      return 1;
    std::string profile = std::string(home) + "/" + id;
    struct stat st;
    if ((mkdir(profile.c_str(), 0700) && errno != EEXIST) ||
        lstat(profile.c_str(), &st) || !S_ISDIR(st.st_mode) ||
        st.st_uid != geteuid() || chmod(profile.c_str(), 0700) ||
        setenv("HOME", profile.c_str(), 1))
      return 1;
    argc = 3;
    argv = guest_args;
  }
  std::vector<char*> args(argv, argv + argc);
  if (!link.empty())
    args.push_back(link.data());
  args.push_back(nullptr);
  // Set M_ARENA_MAX to a low value to slow memory growth due to fragmentation.
  mallopt(M_ARENA_MAX, 2);

  tzset();
  starboard::InstallCrashSignalHandlers();
  starboard::InstallDebugSignalHandlers();

#if defined(SB_HAS_QUIRK_BACKTRACE_DLOPEN_BUG) && \
    SB_HAS_QUIRK_BACKTRACE_DLOPEN_BUG
  // Call backtrace() once to work around potential
  // crash bugs in glibc, in dlopen()
  SbLogRawDumpStack(3);
#endif

  starboard::webos::ApplicationWebos application(callback, start_link);
  starboard::InstallSuspendSignalHandlers();

  int result = application.Run(static_cast<int>(args.size()) - 1, args.data());

  starboard::UninstallSuspendSignalHandlers();
  starboard::UninstallDebugSignalHandlers();
  starboard::UninstallCrashSignalHandlers();

  return result;
}
