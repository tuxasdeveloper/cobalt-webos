// SPDX-License-Identifier: Apache-2.0
// Audio sink buffer size for webOS, in place of
// starboard/shared/starboard/audio_sink/audio_sink_get_min_buffer_size_in_frames.cc.
//
// The audio renderer caches about 1.4 times this size plus 1024 frames, and
// that cache includes the frames the output device already holds. On the
// Raspberry Pi 5 the PulseAudio HDMI sink holds about 85 ms, which left the
// stream's own queue empty with the shared 5 * 1024 frames (8192 cached frames,
// 170 ms at 48 kHz), and PulseAudio underran at the start of playback. With
// 10 * 1024 frames the renderer caches 15360 frames (320 ms at 48 kHz), which
// stays within the 16384 frames the PulseAudio stream is given.
#include "starboard/audio_sink.h"

#include "starboard/common/log.h"

int SbAudioSinkGetMinBufferSizeInFrames(int channels,
                                        SbMediaAudioSampleType sample_type,
                                        int sampling_frequency_hz) {
  if (channels <= 0 || channels > SbAudioSinkGetMaxChannels()) {
    SB_LOG(ERROR) << "Not support channels count " << channels;
    return -1;
  }
  if (sample_type != kSbMediaAudioSampleTypeInt16Deprecated &&
      sample_type != kSbMediaAudioSampleTypeFloat32) {
    SB_LOG(ERROR) << "Not support sample type " << sample_type;
    return -1;
  }
  if (sampling_frequency_hz <= 0) {
    SB_LOG(ERROR) << "Not support sample frequency " << sampling_frequency_hz;
    return -1;
  }
  if (sampling_frequency_hz < 24000) {
    return 6 * 1024;
  }
  return 10 * 1024;
}
