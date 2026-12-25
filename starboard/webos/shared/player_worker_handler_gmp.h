// SPDX-License-Identifier: Apache-2.0
#ifndef STARBOARD_WEBOS_SHARED_PLAYER_WORKER_HANDLER_GMP_H_
#define STARBOARD_WEBOS_SHARED_PLAYER_WORKER_HANDLER_GMP_H_

#include <cstdint>
#include <memory>
#include <string>

#include "starboard/decode_target.h"
#include "starboard/player.h"
#include "starboard/shared/starboard/media/media_util.h"
#include "starboard/shared/starboard/player/job_queue.h"
#include "starboard/shared/starboard/player/player_worker.h"

namespace gmp::player {
class MediaPlayerClient;
}

namespace starboard {

// Plays through g-media-pipeline, the webOS media pipeline: it acquires the
// decoders from the resource manager, decodes and renders with GStreamer, and
// shows the video in a window exported below the application's surface.
class GmpPlayerWorkerHandler : public PlayerWorker::Handler,
                               private JobQueue::JobOwner {
 public:
  GmpPlayerWorkerHandler(const SbPlayerCreationParam* creation_param,
                         SbDecodeTargetGraphicsContextProvider* provider);
  ~GmpPlayerWorkerHandler() override;

 private:
  // What was fed since the last seek.
  struct Stream {
    bool present = false;
    bool ended = false;
    int64_t last_timestamp = 0;  // Microseconds.
  };

  Result<void> Init(JobQueue* job_queue,
                    SbPlayer player,
                    UpdateMediaInfoCB update_media_info_cb,
                    GetPlayerStateCB get_player_state_cb,
                    UpdatePlayerStateCB update_player_state_cb,
                    UpdatePlayerErrorCB update_player_error_cb) override;
  Result<void> Seek(int64_t seek_to_time, int ticket) override;
  Result<void> WriteSamples(const InputBuffers& input_buffers,
                            int* samples_written) override;
  Result<void> WriteEndOfStream(SbMediaType sample_type) override;
  Result<void> SetPause(bool pause) override;
  Result<void> SetPlaybackRate(double playback_rate) override;
  void SetVolume(double volume) override;
  Result<void> SetBounds(const Bounds& bounds) override;
  void Stop() override;
  SbDecodeTarget GetCurrentDecodeTarget() override {
    return kSbDecodeTargetInvalid;
  }
  void SetMaxVideoInputSize(int) override {}
  void SetMaxVideoResolution(const std::string&) override {}
  void SetVideoSurfaceView(void*) override {}
  void SetExperimentalFeatures(const ExperimentalFeatures&) override {}

  bool Load();
  void Unload();
  void OnNotify(int type, int64_t value, int generation);
  void OnPrerolled();
  bool PipelinePrerolled();
  void OnStateChangeFailed(bool play);
  void Update();
  void ApplyVolume();
  void ApplyPlaybackRate();
  void QueryPosition();
  int64_t BufferedAhead() const;
  int GetDroppedFrames();

  UpdateMediaInfoCB update_media_info_cb_;
  GetPlayerStateCB get_player_state_cb_;
  UpdatePlayerStateCB update_player_state_cb_;
  UpdatePlayerErrorCB update_player_error_cb_;

  AudioStreamInfo audio_info_;
  VideoStreamInfo video_info_;
  int frame_rate_ = 30;

  std::unique_ptr<gmp::player::MediaPlayerClient> client_;
  // Identifies |client_| in its notifications, which arrive asynchronously.
  int generation_ = 0;
  void* video_window_ = nullptr;
  std::string window_id_;
  Bounds bounds_ = {};

  Stream audio_;
  Stream video_;
  int64_t position_ = 0;  // Microseconds.
  bool loaded_ = false;
  bool prerolled_ = false;
  bool seek_pending_ = false;  // Seeking without reloading, not yet prerolled.
  int state_change_failures_ = 0;  // Refused plays or pauses in a row.
  bool playing_ = false;
  bool started_ = false;  // Has played since the last seek.
  bool paused_ = false;
  double playback_rate_ = 1.0;  // As Cobalt set it, 0 in a pause.
  double pipeline_rate_ = 1.0;
  double volume_ = 1.0;
  uint64_t dropped_before_ = 0;  // Up to the last reset of the sink's count.
  uint64_t sink_dropped_ = 0;
  JobQueue::JobToken update_job_token_ = JobQueue::JobToken::kUnscheduled;
};

}  // namespace starboard

#endif  // STARBOARD_WEBOS_SHARED_PLAYER_WORKER_HANDLER_GMP_H_
