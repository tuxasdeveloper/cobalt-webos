// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/application_webos.h"

#include <glib-unix.h>
#include <linux/input-event-codes.h>
#include <luna-service2/lunaservice.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>
#include <pbnjson.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "starboard/common/log.h"
#include "starboard/input.h"
#include "starboard/shared/starboard/audio_sink/audio_sink_internal.h"
#include "starboard/webos/shared/audio_focus_webos.h"
#include "starboard/webos/shared/foreground_webos.h"
#include "starboard/webos/shared/launch_link_webos.h"
#include "starboard/webos/shared/locale_webos.h"
#include "starboard/webos/shared/media_session_webos.h"
#include "starboard/webos/shared/memory_status_webos.h"
#include "starboard/webos/shared/network_status_webos.h"
#include "starboard/webos/shared/speech_webos.h"
#include "starboard/webos/shared/video_layer.h"
#if defined(SB_WEBOS_GMP)
#include "webos-foreign-client-protocol.h"
#endif
#include "webos-shell-client-protocol.h"
#include "xdg-shell-client-protocol.h"

struct SbWindowPrivate {
  wl_surface* surface = nullptr;
  xdg_surface* role = nullptr;
  xdg_toplevel* toplevel = nullptr;
  wl_shell_surface* legacy_role = nullptr;
  wl_webos_shell_surface* metadata = nullptr;
  wl_egl_window* egl = nullptr;
  int width;
  int height;
  int scale = 1;
  int pending_width = 0;
  int pending_height = 0;
  bool configured = false;
  std::map<wl_output*, int> outputs;

  ~SbWindowPrivate() {
    if (egl)
      wl_egl_window_destroy(egl);
    if (metadata)
      wl_webos_shell_surface_destroy(metadata);
    if (toplevel)
      xdg_toplevel_destroy(toplevel);
    if (role)
      xdg_surface_destroy(role);
    if (legacy_role)
      wl_shell_surface_destroy(legacy_role);
    if (surface)
      wl_surface_destroy(surface);
  }
};

namespace starboard {
namespace webos {
namespace {

// Wayland axis units in one wheel notch.
constexpr double kWheelNotch = 10.0;
constexpr uint32_t kWheelRestMs = 500;

// Drags with the left button, in parts of the window's height: the movement
// that makes a press a drag, and the movement for each arrow key.
constexpr float kDragStart = 0.015f;
constexpr float kDragStep = 1.0f / 6;

SbKey TranslateKey(uint32_t code, xkb_keysym_t symbol) {
  switch (code) {
    case KEY_UP:
      return kSbKeyUp;
    case KEY_DOWN:
      return kSbKeyDown;
    case KEY_LEFT:
      return kSbKeyLeft;
    case KEY_RIGHT:
      return kSbKeyRight;
    case KEY_ENTER:
    case KEY_OK:
      return kSbKeyReturn;
    case KEY_BACK:
      return kSbKeyEscape;
    case KEY_PLAY:
    case KEY_PLAYPAUSE:
    case KEY_PAUSECD:
    case KEY_PLAYCD:
      return kSbKeyMediaPlayPause;
    case KEY_REWIND:
      return kSbKeyMediaRewind;
    case KEY_FASTFORWARD:
      return kSbKeyMediaFastForward;
    default:
      break;
  }
  if (symbol >= XKB_KEY_a && symbol <= XKB_KEY_z)
    return static_cast<SbKey>(kSbKeyA + symbol - XKB_KEY_a);
  if (symbol >= XKB_KEY_A && symbol <= XKB_KEY_Z)
    return static_cast<SbKey>(kSbKeyA + symbol - XKB_KEY_A);
  if (symbol >= XKB_KEY_0 && symbol <= XKB_KEY_9)
    return static_cast<SbKey>(kSbKey0 + symbol - XKB_KEY_0);
  switch (symbol) {
    case XKB_KEY_Up:
      return kSbKeyUp;
    case XKB_KEY_Down:
      return kSbKeyDown;
    case XKB_KEY_Left:
      return kSbKeyLeft;
    case XKB_KEY_Right:
      return kSbKeyRight;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
      return kSbKeyReturn;
    case XKB_KEY_BackSpace:
      return kSbKeyBackspace;
    case XKB_KEY_Escape:
    case XKB_KEY_XF86Back:
      return kSbKeyEscape;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
      return kSbKeyTab;
    case XKB_KEY_space:
      return kSbKeySpace;
    case XKB_KEY_Delete:
      return kSbKeyDelete;
    case XKB_KEY_semicolon:
      return kSbKeyOem1;
    case XKB_KEY_slash:
      return kSbKeyOem2;
    case XKB_KEY_grave:
      return kSbKeyOem3;
    case XKB_KEY_bracketleft:
      return kSbKeyOem4;
    case XKB_KEY_backslash:
      return kSbKeyOem5;
    case XKB_KEY_bracketright:
      return kSbKeyOem6;
    case XKB_KEY_apostrophe:
      return kSbKeyOem7;
    case XKB_KEY_equal:
      return kSbKeyOemPlus;
    case XKB_KEY_minus:
      return kSbKeyOemMinus;
    case XKB_KEY_comma:
      return kSbKeyOemComma;
    case XKB_KEY_period:
      return kSbKeyOemPeriod;
    case XKB_KEY_Shift_L:
    case XKB_KEY_Shift_R:
      return kSbKeyShift;
    case XKB_KEY_Control_L:
    case XKB_KEY_Control_R:
      return kSbKeyControl;
    case XKB_KEY_Alt_L:
    case XKB_KEY_Alt_R:
      return kSbKeyMenu;
    case XKB_KEY_XF86AudioPlay:
    case XKB_KEY_XF86AudioPause:
      return kSbKeyMediaPlayPause;
    case XKB_KEY_XF86AudioStop:
      return kSbKeyMediaStop;
    case XKB_KEY_XF86AudioNext:
      return kSbKeyMediaNextTrack;
    case XKB_KEY_XF86AudioPrev:
      return kSbKeyMediaPrevTrack;
    case XKB_KEY_XF86AudioRewind:
      return kSbKeyMediaRewind;
    case XKB_KEY_XF86AudioForward:
      return kSbKeyMediaFastForward;
    default:
      return kSbKeyUnknown;
  }
}

int PollTimeout(int64_t microseconds) {
  return std::clamp<int64_t>(microseconds / 1000 + (microseconds % 1000 > 0), 0,
                             INT_MAX);
}

// Synchronize setup without waiting indefinitely on an unresponsive compositor.
template <typename Done>
bool DispatchUntil(wl_display* display, Done done) {
  const int64_t deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
  while (!done()) {
    if (wl_display_dispatch_pending(display) < 0)
      return false;
    if (done())
      return true;
    if (g_get_monotonic_time() >= deadline)
      return false;
    if (wl_display_prepare_read(display) != 0)
      continue;
    pollfd fd = {wl_display_get_fd(display), POLLIN, 0};
    if (wl_display_flush(display) < 0) {
      if (errno != EAGAIN) {
        wl_display_cancel_read(display);
        return false;
      }
      fd.events |= POLLOUT;
    }
    const int result =
        poll(&fd, 1, PollTimeout(deadline - g_get_monotonic_time()));
    if (result > 0 && (fd.revents & POLLIN)) {
      if (wl_display_read_events(display) < 0)
        return false;
    } else {
      wl_display_cancel_read(display);
    }
    if ((result < 0 && errno != EINTR) ||
        (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
      return false;
  }
  return true;
}

// Enough for the first page or a video to come up.
constexpr guint kStartLinkRepeatSeconds = 10;

}  // namespace

class ApplicationWebos::Platform {
 public:
  explicit Platform(ApplicationWebos& application)
      : app(application), wake_fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}
  ~Platform() {
    if (wake_fd >= 0)
      close(wake_fd);
  }

  void Initialize();
  void Teardown();
  void RegisterLifecycle();
  void Dispatch(int64_t timeout);
  void Wake();
  std::unique_lock<std::mutex> LockFromCaller();
  SbWindow CreateWindow(const SbWindowOptions* options);
  void ApplySize(int width, int height, int scale);
  void UpdateScale();
  void DropKeyboard();
  void UpdatePointer(bool available);
  void ReleaseButtons();
  void LeavePointer();
  void MovePointer(wl_fixed_t x, wl_fixed_t y);
  void DragPointer();
  void PressArrow(uint32_t code);
  void Mouse(SbInputEventType type,
             SbKey key = kSbKeyUnknown,
             SbInputVector delta = {});
  void EmitKey(uint32_t code, bool pressed, bool repeat);
  void CancelRepeat();
  void SetVisibility(bool visible);
  void HideIfCovered();
  void CancelStartLink();
  void FailDisplay();
#if defined(SB_WEBOS_GMP)
  void* CreateVideoWindow(std::string* id);
  void SetVideoWindowRect(void* exported, const Rect& rect);
#endif

  static void Bind(void*, wl_registry*, uint32_t, const char*, uint32_t);
  static void Remove(void*, wl_registry*, uint32_t);
  static gboolean Signal(gpointer);
  static gboolean RepeatStartLink(gpointer);
  static bool Lifecycle(LSHandle*, LSMessage*, void*);

  ApplicationWebos& app;
  std::mutex mutex;
  std::atomic<int> lock_waiters{0};
  const int wake_fd;
  const char* app_id = "com.webos.app.youtube.cobalt";
  wl_display* display = nullptr;
  wl_registry* registry = nullptr;
  wl_compositor* compositor = nullptr;
  xdg_wm_base* xdg = nullptr;
  wl_shell* legacy_shell = nullptr;
  wl_webos_shell* shell = nullptr;
#if defined(SB_WEBOS_GMP)
  wl_webos_foreign* foreign = nullptr;
  std::set<wl_webos_exported*> video_windows;
#endif
  wl_seat* seat = nullptr;
  uint32_t seat_name = 0;
  wl_keyboard* keyboard = nullptr;
  wl_pointer* pointer = nullptr;
  wl_surface* cursor = nullptr;
  bool pointer_focus = false;
  SbInputVector position = {};
  std::map<uint32_t, SbKey> buttons;
  double scroll_x = 0;  // Wheel motion short of a notch.
  double scroll_y = 0;
  uint32_t scroll_time = 0;
  enum class Drag { kNone, kPressed, kVertical, kHorizontal };
  Drag drag = Drag::kNone;  // The left button, see DragPointer().
  SbInputVector drag_start = {};
  float drag_done = 0;  // Drag motion that already became arrow keys.
  std::map<uint32_t, std::pair<wl_output*, int>> outputs;
  std::unique_ptr<SbWindowPrivate> window;
  xkb_context* xkb = nullptr;
  xkb_state* key_state = nullptr;
  bool managed = false;
  bool keyboard_focus = false;
  bool focus_lost = false;  // Since the application was last shown.
  std::string start_link;
  guint start_link_source = 0;
  std::map<uint32_t, SbKey> pressed_keys;
  uint32_t repeating_key = 0;
  guint repeat_source = 0;
  int repeat_rate = 0;
  int repeat_delay = 0;
  GMainContext* context = nullptr;
  GSource* signal_sources[2] = {};
  LSHandle* luna = nullptr;
  LSMessageToken subscription = LSMESSAGE_TOKEN_INVALID;
  bool display_failed = false;
  bool visible = true;
  bool frozen = false;
};

void ApplicationWebos::Platform::Initialize() {
  if (const char* id = getenv("APP_ID"); id && *id)
    app_id = id;
  setenv("XDG_RUNTIME_DIR", "/tmp/xdg", 0);
  context = g_main_context_new();
  const int signals[] = {SIGTERM, SIGINT};
  for (size_t index = 0; index < 2; ++index) {
    signal_sources[index] = g_unix_signal_source_new(signals[index]);
    g_source_set_callback(signal_sources[index], Signal, this, nullptr);
    g_source_attach(signal_sources[index], context);
  }
  xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  display = wl_display_connect(nullptr);
  if (!display) {
    FailDisplay();
    return;
  }
  registry = wl_display_get_registry(display);
  static const wl_registry_listener listener = {Bind, Remove};
  wl_registry_add_listener(registry, &listener, this);
  bool synced = false;
  wl_callback* sync = wl_display_sync(display);
  static const wl_callback_listener done_listener = {
      [](void* data, wl_callback*, uint32_t) {
        *static_cast<bool*>(data) = true;
      }};
  wl_callback_add_listener(sync, &done_listener, &synced);
  const bool ready = DispatchUntil(display, [&] { return synced; });
  wl_callback_destroy(sync);
  if (!ready || !compositor || !shell || (!xdg && !legacy_shell)) {
    FailDisplay();
    return;
  }
  RegisterLifecycle();
  if (!start_link.empty()) {
    GSource* timer = g_timeout_source_new_seconds(kStartLinkRepeatSeconds);
    g_source_set_callback(timer, RepeatStartLink, this, nullptr);
    start_link_source = g_source_attach(timer, context);
    g_source_unref(timer);
  }
}

void ApplicationWebos::Platform::Teardown() {
  std::lock_guard lock(mutex);
  UpdatePointer(false);
  DropKeyboard();
#if defined(SB_WEBOS_GMP)
  for (wl_webos_exported* exported : video_windows)
    wl_webos_exported_destroy(exported);
  video_windows.clear();
  if (foreign)
    wl_webos_foreign_destroy(foreign);
  foreign = nullptr;
#endif
  window.reset();
  if (luna) {
    DetachMediaSession();
    CancelStartLink();
    DetachForeground();
    DetachNetworkStatus();
    DetachMemoryStatus();
    DetachSpeech();
    if (subscription != LSMESSAGE_TOKEN_INVALID)
      LSCallCancel(luna, subscription, nullptr);
    LSUnregister(luna, nullptr);
    luna = nullptr;
  }
  for (GSource* source : signal_sources) {
    g_source_destroy(source);
    g_source_unref(source);
  }
  g_main_context_unref(context);
  if (xkb)
    xkb_context_unref(xkb);
  for (auto& entry : outputs)
    wl_output_destroy(entry.second.first);
  if (seat)
    wl_seat_destroy(seat);
  if (xdg)
    xdg_wm_base_destroy(xdg);
  if (legacy_shell)
    wl_shell_destroy(legacy_shell);
  if (shell)
    wl_webos_shell_destroy(shell);
  if (compositor)
    wl_compositor_destroy(compositor);
  if (registry)
    wl_registry_destroy(registry);
  if (display)
    wl_display_disconnect(display);
  display = nullptr;
}

gboolean ApplicationWebos::Platform::Signal(gpointer data) {
  static_cast<Platform*>(data)->app.Stop(0);
  return G_SOURCE_REMOVE;
}

void ApplicationWebos::Platform::RegisterLifecycle() {
  LSError error;
  LSErrorInit(&error);
  const char* name = getenv("LS2_NAME");
  if (!LSRegister(name && *name ? name : app_id, &luna, &error) ||
      !LSGmainContextAttach(luna, context, &error)) {
    SB_LOG(WARNING) << "Luna service registration failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
    return;
  }
  SetLocaleFromSettings(luna, context);
  AttachMediaSession(luna, context, app_id);
  AttachForeground(
      luna, app_id,
      [](void* data) { static_cast<Platform*>(data)->HideIfCovered(); }, this);
  AttachNetworkStatus(luna);
  AttachMemoryStatus(luna);
  AttachSpeech(luna, context, app_id);
  if (!LSCall(luna, "luna://com.webos.service.applicationmanager/registerApp",
              "{\"subscribe\":true}", Lifecycle, this, &subscription, &error)) {
    SB_LOG(WARNING) << "SAM registration failed: "
                    << (error.message ? error.message : "unknown error");
    LSErrorFree(&error);
  }
}

bool ApplicationWebos::Platform::Lifecycle(LSHandle*,
                                           LSMessage* message,
                                           void* data) {
  auto& p = *static_cast<Platform*>(data);
  const pbnjson::JValue payload =
      pbnjson::JDomParser::fromString(LSMessageGetPayload(message));
  if (!payload.isObject())
    return true;
  if (payload.hasKey("returnValue")) {
    if (!payload["returnValue"].asBool()) {
      SB_LOG(WARNING) << "SAM rejected lifecycle registration";
      return true;
    }
    p.managed = true;
  }
  if (!payload.hasKey("event") || !payload["event"].isString())
    return true;
  p.managed = true;
  const std::string event = payload["event"].asString();
  const char* name = event.c_str();
  if (!strcmp(name, "close")) {
    p.app.Stop(0);
  } else if (!strcmp(name, "relaunch") || !strcmp(name, "launch") ||
             !strcmp(name, "foreground") || !strcmp(name, "resume")) {
    if (p.window && !strcmp(name, "relaunch")) {
      wl_webos_shell_surface_set_state(p.window->metadata,
                                       WL_WEBOS_SHELL_SURFACE_STATE_FULLSCREEN);
    }
    p.SetVisibility(true);
    const std::string link = GetLaunchLink(payload["parameters"]);
    if (!link.empty()) {
      p.CancelStartLink();
      p.app.Link(link.c_str());
    }
  } else if (!strcmp(name, "pause") || !strcmp(name, "hide") ||
             !strcmp(name, "hidden") || !strcmp(name, "background")) {
    if (p.window && !strcmp(name, "pause")) {
      wl_webos_shell_surface_set_state(p.window->metadata,
                                       WL_WEBOS_SHELL_SURFACE_STATE_MINIMIZED);
    }
    p.SetVisibility(false);
  } else if (!strcmp(name, "suspend") && !p.frozen) {
    p.SetVisibility(false);
    p.app.Freeze(nullptr, nullptr);
    p.frozen = true;
  }
  return true;
}

void ApplicationWebos::Platform::SetVisibility(bool show) {
  if (show && frozen) {
    app.Unfreeze(nullptr, nullptr);
    frozen = false;
  }
  if (visible == show)
    return;
  // Hiding releases held buttons but keeps pointer focus. The compositor
  // sends no new enter if the pointer never left the surface, and Mouse()
  // already drops input while hidden.
  if (!show)
    ReleaseButtons();
  visible = show;
  focus_lost = false;
  SetMediaSessionVisible(show);
  if (show) {
    app.Reveal(nullptr, nullptr);
    if (keyboard_focus)
      app.Focus(nullptr, nullptr);
  } else {
    CancelRepeat();
    while (!pressed_keys.empty())
      EmitKey(pressed_keys.begin()->first, false, false);
    app.Conceal(nullptr, nullptr);
  }
}

// Without the keyboard the application may still be on screen, below a
// notification for example. The report on the windows and the change of the
// focus come in any order.
void ApplicationWebos::Platform::HideIfCovered() {
  if (focus_lost && !keyboard_focus && GetCover() != Cover::kNone)
    SetVisibility(false);
}

// YouTube shows a page such as "Welcome back" at some starts without an
// account, and forgets the start link when the user goes on as a guest. It
// keeps a link that arrives while the page is up. So send the link again if
// nothing plays after a while.
gboolean ApplicationWebos::Platform::RepeatStartLink(gpointer data) {
  auto& p = *static_cast<Platform*>(data);
  p.start_link_source = 0;
  if (p.visible && !HasPlayed()) {
    SB_LOG(INFO) << "Nothing plays yet, sending the start link again";
    p.app.Link(p.start_link.c_str());
  }
  return G_SOURCE_REMOVE;
}

void ApplicationWebos::Platform::CancelStartLink() {
  if (!start_link_source)
    return;
  g_source_destroy(g_main_context_find_source_by_id(context, start_link_source));
  start_link_source = 0;
}

void ApplicationWebos::Platform::FailDisplay() {
  if (display_failed)
    return;
  display_failed = true;
  SB_LOG(ERROR) << "webOS Wayland connection or shell unavailable";
  app.Stop(1);
}

void ApplicationWebos::Platform::Wake() {
  if (wake_fd < 0)
    return;
  const uint64_t signal = 1;
  ssize_t result;
  do {
    result = write(wake_fd, &signal, sizeof(signal));
  } while (result < 0 && errno == EINTR);
}

std::unique_lock<std::mutex> ApplicationWebos::Platform::LockFromCaller() {
  ++lock_waiters;
  Wake();
  std::unique_lock lock(mutex);
  --lock_waiters;
  return lock;
}

void ApplicationWebos::Platform::Dispatch(int64_t timeout) {
  // EGL can read on its own queue. Preparing before poll prevents it from
  // draining the socket while the default queue still has events to dispatch.
  // Other callers signal the wake fd before waiting for this lock.
  if (lock_waiters.load())
    return;
  std::unique_lock lock(mutex);
  wl_display* connection = display_failed ? nullptr : display;
  if (connection) {
    if (wl_display_dispatch_pending(connection) < 0) {
      FailDisplay();
      return;
    }
    if (wl_display_prepare_read(connection) != 0)
      return;
  }

  g_main_context_acquire(context);
  int priority;
  const bool ready = g_main_context_prepare(context, &priority);
  int glib_timeout;
  std::vector<GPollFD> glib_fds;
  int count =
      g_main_context_query(context, priority, &glib_timeout, nullptr, 0);
  for (;;) {
    glib_fds.resize(count);
    const int needed = g_main_context_query(context, priority, &glib_timeout,
                                            glib_fds.data(), glib_fds.size());
    if (needed <= count)
      break;
    count = needed;
  }
  std::vector<pollfd> fds = {
      {wake_fd, POLLIN, 0},
      {connection ? wl_display_get_fd(connection) : -1, POLLIN, 0}};
  for (const auto& fd : glib_fds)
    fds.push_back({fd.fd, static_cast<short>(fd.events), 0});

  if (connection && wl_display_flush(connection) < 0) {
    if (errno == EAGAIN) {
      fds[1].events |= POLLOUT;
    } else {
      wl_display_cancel_read(connection);
      FailDisplay();
      g_main_context_release(context);
      return;
    }
  }
  int wait = ready ? 0 : PollTimeout(timeout);
  if (glib_timeout >= 0)
    wait = std::min(wait, glib_timeout);
  if (wake_fd < 0)
    wait = std::min(wait, 10);
  const int poll_result = poll(fds.data(), fds.size(), wait);
  if (poll_result >= 0) {
    uint64_t wakeup;
    if (fds[0].revents & POLLIN)
      (void)read(wake_fd, &wakeup, sizeof(wakeup));
    for (size_t i = 0; i < glib_fds.size(); ++i)
      glib_fds[i].revents = fds[i + 2].revents;
  }
  if (connection) {
    if (fds[1].revents & POLLIN) {
      if (wl_display_read_events(connection) < 0)
        FailDisplay();
    } else {
      wl_display_cancel_read(connection);
    }
    if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL))
      FailDisplay();
    if (!display_failed && wl_display_dispatch_pending(connection) < 0)
      FailDisplay();
  }
  if (g_main_context_check(context, priority, glib_fds.data(), glib_fds.size()))
    g_main_context_dispatch(context);
  g_main_context_release(context);
}

void ApplicationWebos::Platform::Bind(void* data,
                                      wl_registry* registry,
                                      uint32_t name,
                                      const char* interface,
                                      uint32_t version) {
  auto& p = *static_cast<Platform*>(data);
  if (!strcmp(interface, wl_compositor_interface.name) && !p.compositor) {
    p.compositor = static_cast<wl_compositor*>(wl_registry_bind(
        registry, name, &wl_compositor_interface, std::min(version, 4u)));
  } else if (!strcmp(interface, xdg_wm_base_interface.name) && !p.xdg) {
    p.xdg = static_cast<xdg_wm_base*>(
        wl_registry_bind(registry, name, &xdg_wm_base_interface, 1));
    static const xdg_wm_base_listener listener = {
        [](void*, xdg_wm_base* base, uint32_t serial) {
          xdg_wm_base_pong(base, serial);
        }};
    xdg_wm_base_add_listener(p.xdg, &listener, &p);
  } else if (!strcmp(interface, wl_shell_interface.name) && !p.legacy_shell) {
    p.legacy_shell = static_cast<wl_shell*>(
        wl_registry_bind(registry, name, &wl_shell_interface, 1));
  } else if (!strcmp(interface, wl_webos_shell_interface.name) && !p.shell) {
    p.shell = static_cast<wl_webos_shell*>(wl_registry_bind(
        registry, name, &wl_webos_shell_interface, std::min(version, 2u)));
#if defined(SB_WEBOS_GMP)
  } else if (!strcmp(interface, wl_webos_foreign_interface.name) &&
             !p.foreign) {
    p.foreign = static_cast<wl_webos_foreign*>(
        wl_registry_bind(registry, name, &wl_webos_foreign_interface, 1));
#endif
  } else if (!strcmp(interface, wl_output_interface.name) && version >= 2) {
    auto* output = static_cast<wl_output*>(
        wl_registry_bind(registry, name, &wl_output_interface, 2));
    p.outputs.emplace(name, std::make_pair(output, 1));
    static const wl_output_listener listener = {
        [](void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t,
           const char*, const char*, int32_t) {},
        [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
        [](void*, wl_output*) {},
        [](void* data, wl_output* output, int32_t scale) {
          auto& p = *static_cast<Platform*>(data);
          for (auto& entry : p.outputs) {
            if (entry.second.first == output)
              entry.second.second = scale;
          }
          if (p.window && p.window->outputs.count(output)) {
            p.window->outputs[output] = scale;
            p.UpdateScale();
          }
        },
        nullptr,
        nullptr};
    wl_output_add_listener(output, &listener, &p);
  } else if (!strcmp(interface, wl_seat_interface.name) && !p.seat) {
    p.seat_name = name;
    p.seat = static_cast<wl_seat*>(wl_registry_bind(
        registry, name, &wl_seat_interface, std::min(version, 4u)));
    static const wl_seat_listener seat_listener = {
        [](void* data, wl_seat* seat, uint32_t capabilities) {
          auto& p = *static_cast<Platform*>(data);
          p.UpdatePointer(capabilities & WL_SEAT_CAPABILITY_POINTER);
          if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD)) {
            p.DropKeyboard();
            return;
          }
          if (p.keyboard)
            return;
          p.keyboard = wl_seat_get_keyboard(seat);
          static const wl_keyboard_listener listener = {
              [](void* data, wl_keyboard*, uint32_t format, int32_t fd,
                 uint32_t size) {
                auto& p = *static_cast<Platform*>(data);
                p.CancelRepeat();
                if (p.key_state)
                  xkb_state_unref(p.key_state);
                p.key_state = nullptr;
                if (size && p.xkb &&
                    format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
                  void* map =
                      mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
                  if (map != MAP_FAILED) {
                    auto* bytes = static_cast<const char*>(map);
                    if (bytes[size - 1] == '\0') {
                      xkb_keymap* keymap = xkb_keymap_new_from_string(
                          p.xkb, bytes, XKB_KEYMAP_FORMAT_TEXT_V1,
                          XKB_KEYMAP_COMPILE_NO_FLAGS);
                      if (keymap) {
                        p.key_state = xkb_state_new(keymap);
                        xkb_keymap_unref(keymap);
                      }
                    }
                    munmap(map, size);
                  }
                }
                close(fd);
              },
              [](void* data, wl_keyboard*, uint32_t, wl_surface* surface,
                 wl_array*) {
                auto& p = *static_cast<Platform*>(data);
                if (!p.window || p.window->surface != surface)
                  return;
                p.keyboard_focus = true;
                p.focus_lost = false;
                if (p.visible)
                  p.app.Focus(nullptr, nullptr);
              },
              [](void* data, wl_keyboard*, uint32_t, wl_surface*) {
                auto& p = *static_cast<Platform*>(data);
                if (!p.keyboard_focus)
                  return;
                p.CancelRepeat();
                while (!p.pressed_keys.empty())
                  p.EmitKey(p.pressed_keys.begin()->first, false, false);
                p.keyboard_focus = false;
                if (p.visible)
                  p.app.Blur(nullptr, nullptr);
                // Home can take focus without sending a minimized event.
                // SAM will deliver relaunch even after Cobalt drops its
                // surface.
                if (p.managed) {
                  p.focus_lost = true;
                  p.HideIfCovered();
                }
              },
              [](void* data, wl_keyboard*, uint32_t, uint32_t, uint32_t code,
                 uint32_t state) {
                auto& p = *static_cast<Platform*>(data);
                if (!p.keyboard_focus || !p.visible)
                  return;
                const bool pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
                p.EmitKey(code, pressed, false);
                if (code == p.repeating_key)
                  p.CancelRepeat();
                if (!pressed || p.repeat_rate <= 0 || !p.key_state ||
                    !p.pressed_keys.count(code) ||
                    !xkb_keymap_key_repeats(xkb_state_get_keymap(p.key_state),
                                            code + 8))
                  return;
                p.CancelRepeat();
                p.repeating_key = code;
                GSource* timer = g_timeout_source_new(p.repeat_delay);
                g_source_set_callback(
                    timer,
                    [](gpointer data) -> gboolean {
                      auto& p = *static_cast<Platform*>(data);
                      p.EmitKey(p.repeating_key, true, true);
                      GSource* repeats = g_timeout_source_new(
                          std::max(1, 1000 / p.repeat_rate));
                      g_source_set_callback(
                          repeats,
                          [](gpointer data) -> gboolean {
                            auto& p = *static_cast<Platform*>(data);
                            p.EmitKey(p.repeating_key, true, true);
                            return G_SOURCE_CONTINUE;
                          },
                          &p, nullptr);
                      p.repeat_source = g_source_attach(repeats, p.context);
                      g_source_unref(repeats);
                      return G_SOURCE_REMOVE;
                    },
                    &p, nullptr);
                p.repeat_source = g_source_attach(timer, p.context);
                g_source_unref(timer);
              },
              [](void* data, wl_keyboard*, uint32_t, uint32_t depressed,
                 uint32_t latched, uint32_t locked, uint32_t group) {
                auto& p = *static_cast<Platform*>(data);
                if (p.key_state)
                  xkb_state_update_mask(p.key_state, depressed, latched, locked,
                                        0, 0, group);
              },
              [](void* data, wl_keyboard*, int32_t rate, int32_t delay) {
                auto& p = *static_cast<Platform*>(data);
                p.CancelRepeat();
                p.repeat_rate = rate;
                p.repeat_delay = std::max(0, delay);
              }};
          wl_keyboard_add_listener(p.keyboard, &listener, &p);
        },
        [](void*, wl_seat*, const char*) {}};
    wl_seat_add_listener(p.seat, &seat_listener, &p);
  }
}

void ApplicationWebos::Platform::Remove(void* data,
                                        wl_registry*,
                                        uint32_t name) {
  auto& p = *static_cast<Platform*>(data);
  if (p.seat && name == p.seat_name) {
    p.UpdatePointer(false);
    p.DropKeyboard();
    wl_seat_destroy(p.seat);
    p.seat = nullptr;
  }
  auto output = p.outputs.find(name);
  if (output == p.outputs.end())
    return;
  if (p.window) {
    p.window->outputs.erase(output->second.first);
    p.UpdateScale();
  }
  wl_output_destroy(output->second.first);
  p.outputs.erase(output);
}

void ApplicationWebos::Platform::CancelRepeat() {
  if (!repeat_source)
    return;
  GSource* source = g_main_context_find_source_by_id(context, repeat_source);
  if (source)
    g_source_destroy(source);
  repeat_source = 0;
  repeating_key = 0;
}

void ApplicationWebos::Platform::Mouse(SbInputEventType type,
                                       SbKey key,
                                       SbInputVector delta) {
  if (!window || !visible || !pointer_focus)
    return;
  auto* input = new SbInputData{};
  input->device_type = kSbInputDeviceTypeMouse;
  input->device_id = 2;
  input->window = window.get();
  input->type = type;
  input->key = key;
  input->position = position;
  input->delta = delta;
  input->pressure = NAN;
  input->size = {NAN, NAN};
  input->tilt = {NAN, NAN};
  if (buttons.count(BTN_LEFT))
    input->key_modifiers |= kSbKeyModifiersPointerButtonLeft;
  if (buttons.count(BTN_MIDDLE))
    input->key_modifiers |= kSbKeyModifiersPointerButtonMiddle;
  if (buttons.count(BTN_RIGHT))
    input->key_modifiers |= kSbKeyModifiersPointerButtonRight;
  app.Inject(
      new Event(kSbEventTypeInput, input, DeleteDestructor<SbInputData>));
}

void ApplicationWebos::Platform::MovePointer(wl_fixed_t x, wl_fixed_t y) {
  if (!pointer_focus || !window)
    return;
  position = {static_cast<float>(wl_fixed_to_double(x) * window->scale),
              static_cast<float>(wl_fixed_to_double(y) * window->scale)};
  if (drag == Drag::kNone)
    Mouse(kSbInputEventTypeMove);
  else
    DragPointer();
}

void ApplicationWebos::Platform::PressArrow(uint32_t code) {
  EmitKey(code, true, false);
  EmitKey(code, false, false);
}

// YouTube TV ignores drags, like wheel events, so a drag with the left button
// becomes arrow keys, as if it held the page: up shows what is below, left
// shows what is to the right. The app hears of the press only when the button
// is let go without a drag, as a click; and of no motion meanwhile, which would
// move its focus to whatever is under the pointer.
void ApplicationWebos::Platform::DragPointer() {
  const float height = static_cast<float>(window->height * window->scale);
  const float dx = position.x - drag_start.x;
  const float dy = position.y - drag_start.y;
  if (drag == Drag::kPressed) {
    if (std::max(std::fabs(dx), std::fabs(dy)) < height * kDragStart)
      return;
    drag = std::fabs(dy) >= std::fabs(dx) ? Drag::kVertical : Drag::kHorizontal;
    drag_done = 0;
  }
  const bool vertical = drag == Drag::kVertical;
  const float moved = vertical ? dy : dx;
  const float step = height * kDragStep;
  // The first key comes early, so that a flick gives one, the others at the
  // half steps. Turning back takes more, so that a trembling hand does not
  // press to and fro.
  while (true) {
    const float left = (moved - drag_done) / step;
    if (std::fabs(left) < (drag_done == 0          ? 0.35f
                           : left * drag_done < 0 ? 0.8f
                                                  : 0.5f))
      break;
    const bool forward = left < 0;
    drag_done += forward ? -step : step;
    PressArrow(vertical ? (forward ? KEY_DOWN : KEY_UP)
                        : (forward ? KEY_RIGHT : KEY_LEFT));
  }
}

void ApplicationWebos::Platform::ReleaseButtons() {
  EmitKey(KEY_BACK, false, false);  // Back held on a mouse button.
  drag = Drag::kNone;
  while (!buttons.empty()) {
    auto key = buttons.begin()->second;
    buttons.erase(buttons.begin());
    Mouse(kSbInputEventTypeUnpress, key);
  }
}

void ApplicationWebos::Platform::LeavePointer() {
  ReleaseButtons();
  pointer_focus = false;
}

void ApplicationWebos::Platform::UpdatePointer(bool available) {
  if (!available) {
    LeavePointer();
    if (pointer) {
      if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
        wl_pointer_release(pointer);
      else
        wl_pointer_destroy(pointer);
      pointer = nullptr;
    }
    if (cursor) {
      wl_surface_destroy(cursor);
      cursor = nullptr;
    }
    return;
  }
  if (pointer)
    return;
  pointer = wl_seat_get_pointer(seat);
  // The seat is bound at v4, before frame and axis_source events.
  static const wl_pointer_listener listener = {
      .enter =
          [](void* data, wl_pointer* ptr, uint32_t serial, wl_surface* surface,
             wl_fixed_t x, wl_fixed_t y) {
            auto& p = *static_cast<Platform*>(data);
            if (!p.window || surface != p.window->surface)
              return;
            p.pointer_focus = true;
            // Request Luna Surface Manager's system arrow, as LVGL Home does.
            if (!p.cursor)
              p.cursor = wl_compositor_create_surface(p.compositor);
            wl_pointer_set_cursor(ptr, serial, p.cursor, 255, 255);
            p.MovePointer(x, y);
          },
      .leave =
          [](void* data, wl_pointer*, uint32_t, wl_surface*) {
            static_cast<Platform*>(data)->LeavePointer();
          },
      .motion =
          [](void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
            static_cast<Platform*>(data)->MovePointer(x, y);
          },
      .button =
          [](void* data, wl_pointer*, uint32_t, uint32_t, uint32_t code,
             uint32_t state) {
            auto& p = *static_cast<Platform*>(data);
            if (!p.pointer_focus || !p.visible)
              return;
            const bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
            // With only a mouse there is no Back key, and YouTube TV has no
            // on-screen Back in places such as the Shorts player. The right
            // and thumb back buttons act as the remote's Back key.
            if (code == BTN_RIGHT || code == BTN_SIDE) {
              p.EmitKey(KEY_BACK, pressed, false);
              return;
            }
            if (code == BTN_LEFT) {
              if (pressed) {
                p.drag = Drag::kPressed;
                p.drag_start = p.position;
              } else if (p.drag == Drag::kPressed) {
                p.drag = Drag::kNone;
                p.buttons.emplace(code, kSbKeyMouse1);
                p.Mouse(kSbInputEventTypePress, kSbKeyMouse1);
                p.buttons.erase(code);
                p.Mouse(kSbInputEventTypeUnpress, kSbKeyMouse1);
              } else {
                p.drag = Drag::kNone;
              }
              return;
            }
            SbKey key;
            switch (code) {
              case BTN_MIDDLE:
                key = kSbKeyMouse2;
                break;
              case BTN_EXTRA:
                key = kSbKeyMouse5;
                break;
              default:
                return;
            }
            if (pressed) {
              if (p.buttons.emplace(code, key).second)
                p.Mouse(kSbInputEventTypePress, key);
            } else if (p.buttons.erase(code)) {
              p.Mouse(kSbInputEventTypeUnpress, key);
            }
          },
      .axis =
          [](void* data, wl_pointer*, uint32_t time, uint32_t axis,
             wl_fixed_t value) {
            auto& p = *static_cast<Platform*>(data);
            if (!p.pointer_focus || !p.visible)
              return;
            // YouTube TV's grids follow the remote's arrow keys and ignore
            // wheel events, so each wheel notch becomes one arrow key.
            // Sending the wheel event as well would move Shorts twice.
            // A notch is 10 units; smooth wheels and touchpads send less, so
            // the motion is accumulated per axis.
            // What is left of an earlier scroll does not count.
            if (time - p.scroll_time > kWheelRestMs)
              p.scroll_x = p.scroll_y = 0;
            p.scroll_time = time;
            const bool vertical = axis == WL_POINTER_AXIS_VERTICAL_SCROLL;
            double& total = vertical ? p.scroll_y : p.scroll_x;
            const double delta = wl_fixed_to_double(value);
            if ((total > 0 && delta < 0) || (total < 0 && delta > 0))
              total = 0;
            total += delta;
            while (total >= kWheelNotch || total <= -kWheelNotch) {
              const bool forward = total > 0;
              total -= forward ? kWheelNotch : -kWheelNotch;
              p.PressArrow(vertical ? (forward ? KEY_DOWN : KEY_UP)
                                    : (forward ? KEY_RIGHT : KEY_LEFT));
            }
          }};
  wl_pointer_add_listener(pointer, &listener, this);
}

void ApplicationWebos::Platform::DropKeyboard() {
  CancelRepeat();
  if (keyboard) {
    if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
      wl_keyboard_release(keyboard);
    else
      wl_keyboard_destroy(keyboard);
    keyboard = nullptr;
  }
  if (key_state) {
    xkb_state_unref(key_state);
    key_state = nullptr;
  }
  pressed_keys.clear();
  keyboard_focus = false;
}

void ApplicationWebos::Platform::EmitKey(uint32_t code,
                                         bool pressed,
                                         bool repeat) {
  // Home and audio volume are managed by webOS.
  if (!window || code == KEY_HOMEPAGE || code == KEY_VOLUMEUP ||
      code == KEY_VOLUMEDOWN || code == KEY_MUTE)
    return;
  const xkb_keycode_t keycode = code + 8;
  const auto symbol = key_state ? xkb_state_key_get_one_sym(key_state, keycode)
                                : XKB_KEY_NoSymbol;
  const auto character =
      key_state ? xkb_state_key_get_utf32(key_state, keycode) : 0;
  SbKey key = TranslateKey(code, symbol);
  if (key == kSbKeyUnknown && key_state) {
    const xkb_keysym_t* base = nullptr;
    xkb_keymap* keymap = xkb_state_get_keymap(key_state);
    xkb_layout_index_t layout = xkb_state_key_get_layout(key_state, keycode);
    if (layout != XKB_LAYOUT_INVALID &&
        xkb_keymap_key_get_syms_by_level(keymap, keycode, layout, 0, &base) ==
            1) {
      key = TranslateKey(code, base[0]);
    }
  }
  if (!pressed || repeat) {
    auto entry = pressed_keys.find(code);
    if (entry == pressed_keys.end())
      return;
    key = entry->second;
    if (!pressed)
      pressed_keys.erase(entry);
  } else {
    if (key == kSbKeyUnknown && !character)
      return;
    if (!pressed_keys.emplace(code, key).second)
      return;
  }
  auto* input = new SbInputData{};
  input->window = window.get();
  input->type = pressed ? kSbInputEventTypePress : kSbInputEventTypeUnpress;
  input->device_type = kSbInputDeviceTypeKeyboard;
  input->device_id = 1;
  input->key = key;
  input->character = pressed && character >= 32 ? character : 0;
  input->key_location = kSbKeyLocationUnspecified;
  if (key_state) {
    const auto active = [this](const char* name) {
      return xkb_state_mod_name_is_active(key_state, name,
                                          XKB_STATE_MODS_EFFECTIVE) > 0;
    };
    if (active(XKB_MOD_NAME_SHIFT))
      input->key_modifiers |= kSbKeyModifiersShift;
    if (active(XKB_MOD_NAME_CTRL))
      input->key_modifiers |= kSbKeyModifiersCtrl;
    if (active(XKB_MOD_NAME_ALT))
      input->key_modifiers |= kSbKeyModifiersAlt;
    if (active(XKB_MOD_NAME_LOGO))
      input->key_modifiers |= kSbKeyModifiersMeta;
  }
  app.Inject(
      new Event(kSbEventTypeInput, input, DeleteDestructor<SbInputData>));
}

SbWindow ApplicationWebos::Platform::CreateWindow(const SbWindowOptions* opts) {
  if (!display || display_failed || window)
    return kSbWindowInvalid;
  window = std::make_unique<SbWindowPrivate>();
  auto& w = *window;
  w.width = opts && opts->size.width > 0 ? opts->size.width : 1280;
  w.height = opts && opts->size.height > 0 ? opts->size.height : 720;
  const char* title = opts && opts->name && *opts->name ? opts->name : app_id;
  w.surface = wl_compositor_create_surface(compositor);
  static const wl_surface_listener surface_listener = {
      [](void* data, wl_surface*, wl_output* output) {
        auto& p = *static_cast<Platform*>(data);
        for (const auto& entry : p.outputs) {
          if (entry.second.first == output)
            p.window->outputs[output] = entry.second.second;
        }
        p.UpdateScale();
      },
      [](void* data, wl_surface*, wl_output* output) {
        auto& p = *static_cast<Platform*>(data);
        p.window->outputs.erase(output);
        p.UpdateScale();
      },
#if defined(WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION)
      nullptr,
      nullptr,
#endif
  };
  wl_surface_add_listener(w.surface, &surface_listener, this);
  if (xdg) {
    w.role = xdg_wm_base_get_xdg_surface(xdg, w.surface);
    w.toplevel = xdg_surface_get_toplevel(w.role);
    static const xdg_surface_listener role_listener = {
        [](void* data, xdg_surface* role, uint32_t serial) {
          auto& p = *static_cast<Platform*>(data);
          xdg_surface_ack_configure(role, serial);
          auto& w = *p.window;
          p.ApplySize(w.pending_width, w.pending_height, w.scale);
          w.configured = true;
        }};
    static const xdg_toplevel_listener toplevel_listener = {
        [](void* data, xdg_toplevel*, int32_t width, int32_t height,
           wl_array*) {
          auto& w = *static_cast<Platform*>(data)->window;
          w.pending_width = width;
          w.pending_height = height;
        },
        [](void* data, xdg_toplevel*) {
          static_cast<Platform*>(data)->app.Stop(0);
        },
        nullptr, nullptr};
    xdg_surface_add_listener(w.role, &role_listener, this);
    xdg_toplevel_add_listener(w.toplevel, &toplevel_listener, this);
    xdg_toplevel_set_title(w.toplevel, title);
    xdg_toplevel_set_app_id(w.toplevel, app_id);
    if (!opts || !opts->windowed)
      xdg_toplevel_set_fullscreen(w.toplevel, nullptr);
  } else {
    w.legacy_role = wl_shell_get_shell_surface(legacy_shell, w.surface);
    static const wl_shell_surface_listener legacy_listener = {
        [](void*, wl_shell_surface* role, uint32_t serial) {
          wl_shell_surface_pong(role, serial);
        },
        [](void* data, wl_shell_surface*, uint32_t, int32_t width,
           int32_t height) {
          auto& p = *static_cast<Platform*>(data);
          p.ApplySize(width, height, p.window->scale);
        },
        [](void*, wl_shell_surface*) {}};
    wl_shell_surface_add_listener(w.legacy_role, &legacy_listener, this);
    wl_shell_surface_set_title(w.legacy_role, title);
    wl_shell_surface_set_toplevel(w.legacy_role);
    w.configured = true;
  }
  w.metadata = wl_webos_shell_get_shell_surface(shell, w.surface);
  static const wl_webos_shell_surface_listener metadata_listener = {
      .state_changed =
          [](void* data, wl_webos_shell_surface*, uint32_t state) {
            auto& p = *static_cast<Platform*>(data);
            if (state == WL_WEBOS_SHELL_SURFACE_STATE_MINIMIZED) {
              p.SetVisibility(false);
            } else if (!p.frozen) {
              p.SetVisibility(true);
            }
          },
      .position_changed = [](void*, wl_webos_shell_surface*, int32_t,
                             int32_t) {},
      .close =
          [](void* data, wl_webos_shell_surface*) {
            static_cast<Platform*>(data)->app.Stop(0);
          },
      .exposed = [](void*, wl_webos_shell_surface*, wl_array*) {},
      .state_about_to_change = [](void*, wl_webos_shell_surface*, uint32_t) {},
      .addon_status_changed = [](void*, wl_webos_shell_surface*, uint32_t) {}};
  wl_webos_shell_surface_add_listener(w.metadata, &metadata_listener, this);
  wl_webos_shell_surface_set_property(w.metadata, "appId", app_id);
  wl_webos_shell_surface_set_property(w.metadata, "_WEBOS_WINDOW_TYPE",
                                      "_WEBOS_WINDOW_TYPE_CARD");
  wl_webos_shell_surface_set_property(w.metadata, "title", title);
  if (const char* id = getenv("DISPLAY_ID"); id && *id)
    wl_webos_shell_surface_set_property(w.metadata, "displayAffinity", id);
  wl_webos_shell_surface_set_key_mask(
      w.metadata, WL_WEBOS_SHELL_SURFACE_WEBOS_KEY_DEFAULT |
                      WL_WEBOS_SHELL_SURFACE_WEBOS_KEY_BACK);
  wl_surface_commit(w.surface);
  if (!DispatchUntil(display, [&] { return w.configured; }) ||
      (wl_display_flush(display) < 0 && errno != EAGAIN)) {
    FailDisplay();
  }
  if (!display_failed && w.configured)
    w.egl =
        wl_egl_window_create(w.surface, w.width * w.scale, w.height * w.scale);
  if (!w.egl)
    window.reset();
  return window.get();
}

#if defined(SB_WEBOS_GMP)
void* ApplicationWebos::Platform::CreateVideoWindow(std::string* id) {
  if (display_failed || !window || !foreign)
    return nullptr;
  wl_webos_exported* exported = wl_webos_foreign_export_element(
      foreign, window->surface,
      WL_WEBOS_FOREIGN_WEBOS_EXPORTED_TYPE_VIDEO_OBJECT);
  id->clear();
  static const wl_webos_exported_listener listener = {
      [](void* data, wl_webos_exported*, const char* name, uint32_t) {
        // The name is only expected while this call waits for it.
        if (data)
          *static_cast<std::string*>(data) = name;
      }};
  wl_webos_exported_add_listener(exported, &listener, id);
  const bool named = DispatchUntil(display, [&] { return !id->empty(); });
  wl_webos_exported_set_user_data(exported, nullptr);
  if (!named) {
    wl_webos_exported_destroy(exported);
    return nullptr;
  }
  video_windows.insert(exported);
  return exported;
}

void ApplicationWebos::Platform::SetVideoWindowRect(void* exported,
                                                    const Rect& rect) {
  auto* target = static_cast<wl_webos_exported*>(exported);
  if (display_failed || !window || !video_windows.count(target))
    return;
  // The regions are in surface coordinates, |rect| in buffer pixels. The
  // compositor shows the whole source, so its region does not matter.
  const int scale = window->scale;
  wl_region* source = wl_compositor_create_region(compositor);
  wl_region_add(source, 0, 0, window->width, window->height);
  wl_region* destination = wl_compositor_create_region(compositor);
  wl_region_add(destination, rect.x / scale, rect.y / scale,
                rect.size.width / scale, rect.size.height / scale);
  wl_webos_exported_set_exported_window(target, source, destination);
  wl_region_destroy(source);
  wl_region_destroy(destination);
  wl_display_flush(display);
}
#endif

void ApplicationWebos::Platform::UpdateScale() {
  int scale = 1;
  for (const auto& entry : window->outputs)
    scale = std::max(scale, entry.second);
  ApplySize(window->width, window->height, scale);
}

void ApplicationWebos::Platform::ApplySize(int width, int height, int scale) {
  auto& w = *window;
  if (wl_surface_get_version(w.surface) <
      WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    scale = 1;
  width = width > 0 ? width : w.width;
  height = height > 0 ? height : w.height;
  if (width > INT_MAX / scale || height > INT_MAX / scale)
    return;
  if (width == w.width && height == w.height && scale == w.scale)
    return;
  if (scale != w.scale)
    wl_surface_set_buffer_scale(w.surface, scale);
  w.width = width;
  w.height = height;
  w.scale = scale;
  if (!w.egl)
    return;
  wl_egl_window_resize(w.egl, width * scale, height * scale, 0, 0);
  auto* data = new SbEventWindowSizeChangedData{
      &w, {width * scale, height * scale, 1.0f}};
  app.Inject(new Event(kSbEventTypeWindowSizeChanged, data,
                       DeleteDestructor<SbEventWindowSizeChangedData>));
}

ApplicationWebos::ApplicationWebos(SbEventHandleCallback callback,
                                   std::string start_link)
    : QueueApplication(callback), platform_(std::make_unique<Platform>(*this)) {
  platform_->start_link = std::move(start_link);
  // Categorize playback as media for the webOS audio policy. libpulse reads
  // this when the audio sink creates its context. A launcher may override it.
  setenv("PULSE_SINK", "pmedia", 0);
  SbAudioSinkImpl::Initialize();
}
ApplicationWebos::~ApplicationWebos() {
  SbAudioSinkImpl::TearDown();
}

void ApplicationWebos::AcceptFrame(SbPlayer player,
                                   const scoped_refptr<VideoFrame>& frame,
                                   int,
                                   const Rect& rect) {
  PresentFrame(player, frame, rect);
}

void ApplicationWebos::Initialize() {
  platform_->Initialize();
}
void ApplicationWebos::Teardown() {
  platform_->Teardown();
}
bool ApplicationWebos::IsStartImmediate() {
  return !platform_->display_failed;
}
bool ApplicationWebos::MayHaveSystemEvents() {
  return true;
}

Application::Event* ApplicationWebos::WaitForSystemEventWithTimeout(
    int64_t time) {
  platform_->Dispatch(time);
  return nullptr;
}
void ApplicationWebos::WakeSystemEventWait() {
  platform_->Wake();
}

SbWindow ApplicationWebos::CreateWindow(const SbWindowOptions* options) {
  auto lock = platform_->LockFromCaller();
  return platform_->CreateWindow(options);
}
bool ApplicationWebos::DestroyWindow(SbWindow window) {
  if (!window)
    return false;
  auto lock = platform_->LockFromCaller();
  if (platform_->window.get() != window)
    return false;
  platform_->CancelRepeat();
  platform_->pressed_keys.clear();
  platform_->keyboard_focus = false;
  platform_->LeavePointer();
  platform_->window.reset();
  return true;
}
bool ApplicationWebos::GetWindowSize(SbWindow window, SbWindowSize* size) {
  if (!window || !size)
    return false;
  auto lock = platform_->LockFromCaller();
  if (platform_->window.get() != window)
    return false;
  *size = {window->width * window->scale, window->height * window->scale, 1.0f};
  return true;
}
void* ApplicationWebos::GetNativeWindow(SbWindow window) {
  if (!window)
    return nullptr;
  auto lock = platform_->LockFromCaller();
  return platform_->window.get() == window ? window->egl : nullptr;
}
wl_display* ApplicationWebos::GetNativeDisplay() {
  auto lock = platform_->LockFromCaller();
  return platform_->display_failed ? nullptr : platform_->display;
}

#if defined(SB_WEBOS_GMP)
void* ApplicationWebos::CreateVideoWindow(std::string* id) {
  auto lock = platform_->LockFromCaller();
  return platform_->CreateVideoWindow(id);
}
void ApplicationWebos::SetVideoWindowRect(void* window, const Rect& rect) {
  auto lock = platform_->LockFromCaller();
  platform_->SetVideoWindowRect(window, rect);
}
void ApplicationWebos::DestroyVideoWindow(void* window) {
  auto lock = platform_->LockFromCaller();
  auto* exported = static_cast<wl_webos_exported*>(window);
  if (!platform_->video_windows.erase(exported))
    return;
  wl_webos_exported_destroy(exported);
  wl_display_flush(platform_->display);
}
#endif

}  // namespace webos
}  // namespace starboard

namespace {
starboard::webos::ApplicationWebos* GetApp() {
  return static_cast<starboard::webos::ApplicationWebos*>(
      starboard::Application::Get());
}
}  // namespace

SbWindow SbWindowCreate(const SbWindowOptions* options) {
  auto* app = GetApp();
  return app ? app->CreateWindow(options) : kSbWindowInvalid;
}
bool SbWindowDestroy(SbWindow window) {
  auto* app = GetApp();
  return app && app->DestroyWindow(window);
}
bool SbWindowGetSize(SbWindow window, SbWindowSize* size) {
  auto* app = GetApp();
  return app && app->GetWindowSize(window, size);
}
void* SbWindowGetPlatformHandle(SbWindow window) {
  auto* app = GetApp();
  return app ? app->GetNativeWindow(window) : nullptr;
}
