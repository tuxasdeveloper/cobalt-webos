// SPDX-License-Identifier: Apache-2.0
#include "starboard/shared/starboard/media/media_support_internal.h"

#include "starboard/configuration_constants.h"
#include "starboard/gles.h"
#include "starboard/shared/starboard/media/media_util.h"

namespace starboard {

namespace {

// The video is decoded on the CPU. The Raspberry Pi 5, the only ARM64 machine
// of this port, has the headroom for 1080p at 60 fps. The limit of a virtual
// machine or PC depends on its host, so it stays at 720p30.
#if defined(__aarch64__)
constexpr int kMaxVideoWidth = 1920;
constexpr int kMaxVideoHeight = 1080;
constexpr int kMaxVideoFps = 60;
#else
constexpr int kMaxVideoWidth = 1280;
constexpr int kMaxVideoHeight = 720;
constexpr int kMaxVideoFps = 30;
#endif

}  // namespace

// Start with the software decoders built into this port. Do not select formats
// based on the host CPU count or the presence of optional desktop libraries.
bool MediaIsAudioSupported(SbMediaAudioCodec codec,
                           const MimeType*,
                           int64_t rate) {
  return codec == kSbMediaAudioCodecOpus &&
         rate <= kSbMediaMaxAudioBitrateInBitsPerSecond;
}

bool MediaIsVideoSupported(SbMediaVideoCodec codec,
                           const MimeType*,
                           int profile,
                           int,
                           int depth,
                           SbMediaPrimaryId primary,
                           SbMediaTransferId transfer,
                           SbMediaMatrixId matrix,
                           int width,
                           int height,
                           int64_t rate,
                           int fps,
                           bool texture) {
  return codec == kSbMediaVideoCodecVp9 && profile <= 0 &&
         Is8BitSDRVideo(depth, primary, transfer, matrix) &&
         width <= kMaxVideoWidth && height <= kMaxVideoHeight &&
         fps <= kMaxVideoFps &&
         rate <= kSbMediaMaxVideoBitrateInBitsPerSecond && !texture;
}

}  // namespace starboard
