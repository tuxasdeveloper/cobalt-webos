// Copyright 2019 The Cobalt Authors. All Rights Reserved.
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

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <vector>

#include "starboard/egl.h"
#include "starboard/webos/shared/application_webos.h"
#include "starboard/webos/shared/video_layer.h"

#if !defined(EGL_VERSION_1_0) || !defined(EGL_VERSION_1_1) || \
    !defined(EGL_VERSION_1_2) || !defined(EGL_VERSION_1_3) || \
    !defined(EGL_VERSION_1_4)
#error "EGL version must be >= 1.4"
#endif

namespace {

// Convenience functions that redirect to the intended function but "cast" the
// type of the SbEglNative*Type parameter into the desired type. Depending on
// the platform, the type of cast to use is different so either C-style casts or
// constructor-style casts are needed to work across platforms (or provide
// implementations for these functions for each platform).

SbEglBoolean SbEglCopyBuffers(SbEglDisplay dpy,
                              SbEglSurface surface,
                              SbEglNativePixmapType target) {
  return eglCopyBuffers(dpy, surface, (EGLNativePixmapType)target);
}

SbEglSurface SbEglCreatePixmapSurface(SbEglDisplay dpy,
                                      SbEglConfig config,
                                      SbEglNativePixmapType pixmap,
                                      const SbEglInt32* attrib_list) {
  return eglCreatePixmapSurface(dpy, config, (EGLNativePixmapType)pixmap,
                                attrib_list);
}

SbEglSurface SbEglCreateWindowSurface(SbEglDisplay dpy,
                                      SbEglConfig config,
                                      SbEglNativeWindowType win,
                                      const SbEglInt32* attrib_list) {
  using namespace starboard::webos;
  std::lock_guard lock(layer_mutex);
  auto next = std::make_unique<VideoLayer>();
  if (layer || !next->Init(dpy, config, (EGLNativeWindowType)win, attrib_list))
    return EGL_NO_SURFACE;
  layer = std::move(next);
  return layer->ui;
}

EGLBoolean DestroySurface(EGLDisplay display, EGLSurface surface) {
  using namespace starboard::webos;
  std::lock_guard lock(layer_mutex);
  if (layer && layer->ui == surface)
    layer.reset();
  return eglDestroySurface(display, surface);
}

EGLBoolean SwapBuffers(EGLDisplay display, EGLSurface surface) {
  using namespace starboard::webos;
  std::lock_guard lock(layer_mutex);
  if (layer && layer->ui == surface)
    return layer->Draw(true);
  return eglSwapBuffers(display, surface);
}

SbEglDisplay SbEglGetDisplay(SbEglNativeDisplayType display_id) {
  if (display_id != SB_EGL_DEFAULT_DISPLAY)
    return eglGetDisplay((EGLNativeDisplayType)display_id);

  auto* app = static_cast<starboard::webos::ApplicationWebos*>(
      starboard::Application::Get());
  auto* native = app ? app->GetNativeDisplay() : nullptr;
  if (!native)
    return EGL_NO_DISPLAY;
  auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
      eglGetProcAddress("eglGetPlatformDisplayEXT"));
  if (get_platform_display) {
    EGLDisplay display =
        get_platform_display(EGL_PLATFORM_WAYLAND_EXT, native, nullptr);
    if (display != EGL_NO_DISPLAY)
      return display;
  }
  return eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(native));
}

#if defined(EGL_VERSION_1_5) && !BUILDFLAG(IS_ANDROID)
SbEglDisplay SbEglGetPlatformDisplay(SbEglEnum platform,
                                     void* native_display,
                                     const SbEglAttrib* attrib_list) {
  // TODO: Revisit adapter and add a provision to crash or handle cases
  // where attrib_list contains pointers too large to be converted to EGLAttrib.
  return eglGetPlatformDisplay(platform, native_display,
                               reinterpret_cast<const EGLAttrib*>(attrib_list));
}
#endif  // defined EGL_VERSION_1_5

// QtWayland 6.8's linux-dmabuf compositor has no shader for ABGR16161616.
// Only advertise window configs with 8-bit RGB channels. Keep pbuffer-only
// configs available for offscreen work and filter before truncating the list.
EGLBoolean WindowConfigs(EGLDisplay display,
                         const EGLint* attrs,
                         EGLConfig* result,
                         EGLint capacity,
                         EGLint* count) {
  auto query = [&](EGLConfig* configs, EGLint size, EGLint* total) {
    return attrs ? eglChooseConfig(display, attrs, configs, size, total)
                 : eglGetConfigs(display, configs, size, total);
  };
  if (!count || (result && capacity < 0))
    return query(result, capacity, count);
  EGLint total = 0;
  if (!query(nullptr, 0, &total))
    return EGL_FALSE;
  std::vector<EGLConfig> configs(total);
  if (total && !query(configs.data(), total, &total))
    return EGL_FALSE;
  *count = 0;
  for (int i = 0; i < total; ++i) {
    if (result && *count == capacity)
      break;
    EGLint type = 0;
    EGLint red = 0;
    if (!eglGetConfigAttrib(display, configs[i], EGL_SURFACE_TYPE, &type) ||
        !eglGetConfigAttrib(display, configs[i], EGL_RED_SIZE, &red))
      return EGL_FALSE;
    if ((type & EGL_WINDOW_BIT) && red != 8)
      continue;
    if (result)
      result[*count] = configs[i];
    ++*count;
  }
  return EGL_TRUE;
}

EGLBoolean ChooseConfig(EGLDisplay display,
                        const EGLint* attrs,
                        EGLConfig* result,
                        EGLint capacity,
                        EGLint* count) {
  static constexpr EGLint defaults[] = {EGL_NONE};
  return WindowConfigs(display, attrs ? attrs : defaults, result, capacity,
                       count);
}

EGLBoolean GetConfigs(EGLDisplay display,
                      EGLConfig* result,
                      EGLint capacity,
                      EGLint* count) {
  return WindowConfigs(display, nullptr, result, capacity, count);
}

const SbEglInterface g_sb_egl_interface = {
    &ChooseConfig,
    &SbEglCopyBuffers,
    &eglCreateContext,
    &eglCreatePbufferSurface,
    &SbEglCreatePixmapSurface,
    &SbEglCreateWindowSurface,
    &eglDestroyContext,
    &DestroySurface,
    &eglGetConfigAttrib,
    &GetConfigs,
    &eglGetCurrentDisplay,
    &eglGetCurrentSurface,
    &SbEglGetDisplay,
    &eglGetError,
    &eglGetProcAddress,
    &eglInitialize,
    &eglMakeCurrent,
    &eglQueryContext,
    &eglQueryString,
    &eglQuerySurface,
    &SwapBuffers,
    &eglTerminate,
    &eglWaitGL,
    &eglWaitNative,
    &eglBindTexImage,
    &eglReleaseTexImage,
    &eglSurfaceAttrib,
    &eglSwapInterval,
    &eglBindAPI,
    &eglQueryAPI,
    &eglCreatePbufferFromClientBuffer,
    &eglReleaseThread,
    &eglWaitClient,
    &eglGetCurrentContext,

    nullptr,  // eglCreateSync
    nullptr,  // eglDestroySync
    nullptr,  // eglClientWaitSync
    nullptr,  // eglGetSyncAttrib
    nullptr,  // eglCreateImage
    nullptr,  // eglDestroyImage
#if BUILDFLAG(IS_ANDROID) || !defined(EGL_VERSION_1_5)
    nullptr,  // eglGetPlatformDisplay
#else
    &SbEglGetPlatformDisplay,
#endif        // BUILDFLAG(IS_ANDROID) || !defined(EGL_VERSION_1_5)
    nullptr,  // eglCreatePlatformWindowSurface
    nullptr,  // eglCreatePlatformPixmapSurface
    nullptr,  // eglWaitSync
};

}  // namespace

const SbEglInterface* SbGetEglInterface() {
  return &g_sb_egl_interface;
}
