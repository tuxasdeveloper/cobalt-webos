// SPDX-License-Identifier: Apache-2.0
// The microphone through PulseAudio, in place of
// starboard/linux/shared/microphone/microphone_impl.cc. That one opens the
// default ALSA device, which on webOS is a PulseAudio sink without a source.

// clang-format off
#include "starboard/shared/starboard/microphone/microphone_internal.h"
// clang-format on

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "starboard/common/log.h"

namespace {

constexpr int kSampleRate = 16'000;
constexpr int kMinReadBytes = kSampleRate / 100 * sizeof(int16_t);
constexpr int kMaxBufferBytes = 32 * 1024;
// The virtual source that webOS routes to the microphone for voice input.
constexpr char kSource[] = "voiceassistance";
const SbMicrophoneId kMicrophoneId = reinterpret_cast<SbMicrophoneId>(1);

// A PulseAudio connection with its thread. All calls between Lock and Unlock
// are safe, and Wait lets the thread run until a callback signals it.
class Connection {
 public:
  Connection() : loop_(pa_threaded_mainloop_new()) {
    pa_threaded_mainloop_start(loop_);
    Lock();
    context_ = pa_context_new(pa_threaded_mainloop_get_api(loop_), "Cobalt");
    pa_context_set_state_callback(
        context_,
        [](pa_context*, void* self) {
          static_cast<Connection*>(self)->Signal();
        },
        this);
    if (pa_context_connect(context_, nullptr, PA_CONTEXT_NOAUTOSPAWN,
                           nullptr) >= 0) {
      while (PA_CONTEXT_IS_GOOD(pa_context_get_state(context_)) && !ready()) {
        Wait();
      }
    }
    Unlock();
  }
  ~Connection() {
    Lock();
    pa_context_set_state_callback(context_, nullptr, nullptr);
    pa_context_disconnect(context_);
    pa_context_unref(context_);
    Unlock();
    pa_threaded_mainloop_stop(loop_);
    pa_threaded_mainloop_free(loop_);
  }
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  void Lock() { pa_threaded_mainloop_lock(loop_); }
  void Unlock() { pa_threaded_mainloop_unlock(loop_); }
  void Wait() { pa_threaded_mainloop_wait(loop_); }
  void Signal() { pa_threaded_mainloop_signal(loop_, 0); }
  bool ready() const {
    return pa_context_get_state(context_) == PA_CONTEXT_READY;
  }
  pa_context* context() const { return context_; }

 private:
  pa_threaded_mainloop* const loop_;
  pa_context* context_;
};

class PulseMicrophone : public SbMicrophonePrivate {
 public:
  explicit PulseMicrophone(int buffer_bytes) : buffer_bytes_(buffer_bytes) {}
  ~PulseMicrophone() override { Close(); }

  bool Open() override {
    pulse_.Lock();
    if (stream_) {
      Discard();
    } else {
      Connect();
    }
    const bool open = stream_;
    pulse_.Unlock();
    return open;
  }

  bool Close() override {
    pulse_.Lock();
    Disconnect();
    pulse_.Unlock();
    return true;
  }

  int Read(void* out_audio_data, int audio_data_size) override {
    if (!out_audio_data || audio_data_size <= 0) {
      return -1;
    }
    pulse_.Lock();
    int copied = -1;
    if (stream_ && pa_stream_get_state(stream_) == PA_STREAM_READY) {
      copied =
          Copy(static_cast<uint8_t*>(out_audio_data), audio_data_size & ~1);
    }
    pulse_.Unlock();
    return copied;
  }

 private:
  // The methods below need the lock.

  void Connect() {
    if (!pulse_.ready()) {
      SB_LOG(ERROR) << "Microphone: no connection to PulseAudio";
      return;
    }
    const pa_sample_spec format = {PA_SAMPLE_S16LE, kSampleRate, 1};
    stream_ = pa_stream_new(pulse_.context(), "voice search", &format, nullptr);
    if (!stream_) {
      return;
    }
    pa_stream_set_state_callback(
        stream_,
        [](pa_stream*, void* self) {
          static_cast<PulseMicrophone*>(self)->pulse_.Signal();
        },
        this);
    pa_buffer_attr buffer;
    std::memset(&buffer, 0xff, sizeof(buffer));  // The server's defaults.
    buffer.maxlength = buffer_bytes_;
    buffer.fragsize = kMinReadBytes;
    if (pa_stream_connect_record(stream_, kSource, &buffer,
                                 PA_STREAM_ADJUST_LATENCY) >= 0) {
      while (pa_stream_get_state(stream_) == PA_STREAM_CREATING) {
        pulse_.Wait();
      }
    }
    if (pa_stream_get_state(stream_) != PA_STREAM_READY) {
      SB_LOG(ERROR) << "Microphone: cannot record from " << kSource << ": "
                    << pa_strerror(pa_context_errno(pulse_.context()));
      Disconnect();
    }
  }

  void Disconnect() {
    if (!stream_) {
      return;
    }
    pa_stream_set_state_callback(stream_, nullptr, nullptr);
    pa_stream_disconnect(stream_);
    pa_stream_unref(stream_);
    stream_ = nullptr;
    offset_ = 0;
  }

  void Discard() {
    uint8_t unused[kMinReadBytes];
    while (Copy(unused, sizeof(unused)) > 0) {
    }
  }

  int Copy(uint8_t* out, int size) {
    int copied = 0;
    while (copied < size) {
      const void* data;
      size_t available;
      if (pa_stream_peek(stream_, &data, &available) < 0) {
        return -1;
      }
      if (available == 0) {
        break;
      }
      const int count =
          std::min<int>(size - copied, static_cast<int>(available - offset_));
      if (data) {
        std::memcpy(out + copied, static_cast<const uint8_t*>(data) + offset_,
                    count);
      } else {
        std::memset(out + copied, 0, count);  // A hole in the recording.
      }
      copied += count;
      offset_ += count;
      if (offset_ == available) {
        pa_stream_drop(stream_);
        offset_ = 0;
      }
    }
    return copied;
  }

  const int buffer_bytes_;
  Connection pulse_;
  pa_stream* stream_ = nullptr;
  size_t offset_ = 0;  // Read bytes of the fragment that peek returns.
};

SbMicrophone g_microphone = kSbMicrophoneInvalid;

// Whether a real microphone is attached. webOS always has the virtual sources.
bool HasMicrophone() {
  struct Search {
    Connection pulse;
    bool found = false;
  } search;
  search.pulse.Lock();
  if (search.pulse.ready()) {
    pa_operation* operation = pa_context_get_source_info_list(
        search.pulse.context(),
        [](pa_context*, const pa_source_info* info, int end, void* data) {
          auto* search = static_cast<Search*>(data);
          if (end) {
            search->pulse.Signal();
          } else if ((info->flags & PA_SOURCE_HARDWARE) &&
                     info->monitor_of_sink == PA_INVALID_INDEX) {
            search->found = true;
          }
        },
        &search);
    while (operation &&
           pa_operation_get_state(operation) == PA_OPERATION_RUNNING &&
           search.pulse.ready()) {
      search.pulse.Wait();
    }
    if (operation) {
      pa_operation_unref(operation);
    }
  }
  search.pulse.Unlock();
  return search.found;
}

}  // namespace

// static
int SbMicrophonePrivate::GetAvailableMicrophones(
    SbMicrophoneInfo* out_info_array,
    int info_array_size) {
  if (!HasMicrophone()) {
    return 0;
  }
  if (out_info_array && info_array_size > 0) {
    out_info_array->id = kMicrophoneId;
    out_info_array->type = kSbMicrophoneUnknown;
    out_info_array->max_sample_rate_hz = kSampleRate;
    out_info_array->min_read_size = kMinReadBytes;
    snprintf(out_info_array->label, kSbMicrophoneLabelSize, "%s", kSource);
  }
  return 1;
}

// static
bool SbMicrophonePrivate::IsMicrophoneSampleRateSupported(SbMicrophoneId id,
                                                          int sample_rate) {
  return id == kMicrophoneId && sample_rate == kSampleRate;
}

// static
SbMicrophone SbMicrophonePrivate::CreateMicrophone(SbMicrophoneId id,
                                                   int sample_rate,
                                                   int buffer_bytes) {
  if (!IsMicrophoneSampleRateSupported(id, sample_rate) || buffer_bytes <= 0 ||
      buffer_bytes > kMaxBufferBytes || SbMicrophoneIsValid(g_microphone)) {
    return kSbMicrophoneInvalid;
  }
  g_microphone = new PulseMicrophone(buffer_bytes);
  return g_microphone;
}

// static
void SbMicrophonePrivate::DestroyMicrophone(SbMicrophone microphone) {
  if (!SbMicrophoneIsValid(microphone) || microphone != g_microphone) {
    return;
  }
  delete g_microphone;
  g_microphone = kSbMicrophoneInvalid;
}
