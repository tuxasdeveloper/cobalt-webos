// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_VIDEO_LAYER_H_
#define STARBOARD_WEBOS_SHARED_VIDEO_LAYER_H_

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <wayland-egl.h>
#include <mutex>
#include "starboard/player.h"

#include "starboard/common/log.h"
#include "starboard/common/rect.h"
#include "starboard/shared/starboard/player/filter/cpu_video_frame.h"

namespace starboard::webos {

// Keep ANGLE's UI in a pbuffer and blend it over the latest VP9 frame.
// Both producers can present independently to the single webOS card.
class VideoLayer {
 public:
  ~VideoLayer() {
    if (context_)
      eglDestroyContext(display_, context_);
    if (target_)
      eglDestroySurface(display_, target_);
  }
  EGLSurface ui = EGL_NO_SURFACE;
  SbPlayer owner = kSbPlayerInvalid;
  scoped_refptr<VideoFrame> previous;
  Rect bounds;

  bool Init(EGLDisplay display,
            EGLConfig config,
            EGLNativeWindowType win,
            const EGLint* attrs) {
    display_ = display;
    target_ = eglCreateWindowSurface(display_, config, win, attrs);
    if (!target_ || !eglQuerySurface(display_, target_, EGL_WIDTH, &width_) ||
        !eglQuerySurface(display_, target_, EGL_HEIGHT, &height_))
      return false;
    EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, version);
    EGLContext old = eglGetCurrentContext();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface read = eglGetCurrentSurface(EGL_READ);
    if (!context_ || !eglMakeCurrent(display_, target_, target_, context_))
      return false;
    eglSwapInterval(display_, 0);
    program_ = glCreateProgram();
    Shader(GL_VERTEX_SHADER, R"(#version 300 es
      out vec2 uv;
      void main() {
        vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1);
        gl_Position = vec4(2.0*p-1.0, 0.0, 1.0);
        uv = vec2(p.x, 1.0-p.y);
      })");
    Shader(GL_FRAGMENT_SHADER, R"(#version 300 es
      precision highp float;
      in vec2 uv;
      uniform sampler2D y_tex, u_tex, v_tex, ui_tex;
      uniform vec4 bounds;
      uniform vec2 screen;
      out vec4 color;
      void main() {
        vec4 overlay = texture(ui_tex, vec2(uv.x, 1.0-uv.y));
        vec2 pos = (uv*screen-bounds.xy)/max(bounds.zw,vec2(1.0));
        if (bounds.z <= 0.0 || any(lessThan(pos, vec2(0.0))) ||
            any(greaterThan(pos, vec2(1.0)))) {
          color = overlay;
          return;
        }
        float y = 1.16438*(texture(y_tex,pos).r-16.0/255.0);
        float u = texture(u_tex,pos).r-128.0/255.0;
        float v = texture(v_tex,pos).r-128.0/255.0;
        color = overlay+(1.0-overlay.a)*vec4(y+1.79274*v, y-0.21325*u-0.53291*v, y+2.1124*u, 1.0);
      })");
    glLinkProgram(program_);
    GLint linked = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &linked);
    if (linked) {
      glUseProgram(program_);
      glGenTextures(4, textures_);
      const char* names[] = {"y_tex", "u_tex", "v_tex", "ui_tex"};
      glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      for (int i = 0; i < 4; ++i) {
        glUniform1i(glGetUniformLocation(program_, names[i]), i);
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures_[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      }
      SB_LOG(INFO) << "Wayland video renderer: "
                   << reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    }
    eglMakeCurrent(display_, draw, read, old);
    EGLint size[] = {EGL_WIDTH, width_, EGL_HEIGHT, height_, EGL_NONE};
    if (linked)
      ui = eglCreatePbufferSurface(display_, config, size);
    return ui != EGL_NO_SURFACE;
  }

  bool Draw(bool update_ui) {
    if (!update_ui && !ready_)
      return true;
    EGLContext old = eglGetCurrentContext();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
    EGLSurface read = eglGetCurrentSurface(EGL_READ);
    if (!eglMakeCurrent(display_, target_, update_ui ? ui : target_, context_))
      return false;
    if (update_ui) {
      glActiveTexture(GL_TEXTURE3);
      if (!ready_)
        glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, width_, height_, 0);
      else
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width_, height_);
      ready_ = true;
    }
    if (previous && previous.get() != uploaded_.get()) {
      auto& frame = *static_cast<CpuVideoFrame*>(previous.get());
      uploaded_ = previous;
      for (int i = 0; i < 3; ++i) {
        const auto& plane = frame.GetPlane(i);
        glActiveTexture(GL_TEXTURE0 + i);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, plane.pitch_in_bytes);
        if (plane.size != sizes_[i]) {
          glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, plane.size.width,
                       plane.size.height, 0, GL_RED, GL_UNSIGNED_BYTE,
                       plane.data);
          sizes_[i] = plane.size;
        } else {
          glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, plane.size.width,
                          plane.size.height, GL_RED, GL_UNSIGNED_BYTE,
                          plane.data);
        }
      }
    }
    glUniform2f(glGetUniformLocation(program_, "screen"), width_, height_);
    glUniform4f(glGetUniformLocation(program_, "bounds"), bounds.x, bounds.y,
                bounds.size.width, bounds.size.height);
    glViewport(0, 0, width_, height_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    bool ok = eglSwapBuffers(display_, target_);
    return eglMakeCurrent(display_, draw, read, old) && ok;
  }

 private:
  void Shader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    glAttachShader(program_, shader);
    glDeleteShader(shader);
  }
  scoped_refptr<VideoFrame> uploaded_;
  bool ready_ = false;
  EGLDisplay display_ = EGL_NO_DISPLAY;
  EGLContext context_ = EGL_NO_CONTEXT;
  EGLSurface target_ = EGL_NO_SURFACE;
  GLuint program_ = 0;
  GLuint textures_[4] = {};
  Size sizes_[3] = {};
  int width_ = 0;
  int height_ = 0;
};

inline std::mutex layer_mutex;
inline std::unique_ptr<VideoLayer> layer;

inline void PresentFrame(SbPlayer player,
                         const scoped_refptr<VideoFrame>& frame,
                         const Rect& rect) {
  std::lock_guard lock(layer_mutex);
  if (!layer)
    return;
  if (!frame || frame->is_end_of_stream() || rect.IsEmpty()) {
    if (layer->owner != player)
      return;
    layer->previous = nullptr;
    layer->owner = kSbPlayerInvalid;
    layer->bounds = {};
  } else {
    if (layer->previous.get() == frame.get() && layer->bounds == rect)
      return;
    layer->owner = player;
    layer->previous = frame;
    layer->bounds = rect;
  }
  if (!layer->Draw(false))
    SB_LOG(ERROR) << "Could not present video";
}
}  // namespace starboard::webos
#endif
