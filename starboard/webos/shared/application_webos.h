// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_APPLICATION_WEBOS_H_
#define STARBOARD_WEBOS_SHARED_APPLICATION_WEBOS_H_

#include <memory>
#include <string>

#include "starboard/shared/starboard/queue_application.h"
#include "starboard/window.h"

struct wl_display;

namespace starboard {
namespace webos {

class ApplicationWebos final : public QueueApplication {
 public:
  ApplicationWebos(SbEventHandleCallback callback, std::string start_link);
  ~ApplicationWebos() override;

  SbWindow CreateWindow(const SbWindowOptions* options);
  bool DestroyWindow(SbWindow window);
  bool GetWindowSize(SbWindow window, SbWindowSize* size);
  void* GetNativeWindow(SbWindow window);
  wl_display* GetNativeDisplay();

#if defined(SB_WEBOS_GMP)
  // Exports a window below the application's surface, in which the media
  // pipeline shows the video. |id| receives the name that the pipeline imports
  // it by. Returns null on failure.
  void* CreateVideoWindow(std::string* id);
  void SetVideoWindowRect(void* window, const Rect& rect);
  void DestroyVideoWindow(void* window);
#endif

 private:
  class Platform;
  std::unique_ptr<Platform> platform_;

  void AcceptFrame(SbPlayer player,
                   const scoped_refptr<VideoFrame>& frame,
                   int z_index,
                   const Rect& rect) override;
  void Initialize() override;
  void Teardown() override;
  bool IsStartImmediate() override;
  bool MayHaveSystemEvents() override;
  Event* WaitForSystemEventWithTimeout(int64_t time) override;
  void WakeSystemEventWait() override;
};

}  // namespace webos
}  // namespace starboard
#endif  // STARBOARD_WEBOS_SHARED_APPLICATION_WEBOS_H_
