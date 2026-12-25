// SPDX-License-Identifier: Apache-2.0
#include "starboard/webos/shared/player_worker_handler_gmp.h"

#include <glib.h>
#include <gmp/MediaPlayerClient.h>
#include <gst/gst.h>

#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <limits>
#include <mutex>
#include <thread>

#include "starboard/common/log.h"
#include "starboard/common/media.h"
#include "starboard/shared/starboard/media/mime_type.h"
#include "starboard/webos/shared/application_webos.h"

namespace starboard {
namespace {

constexpr int64_t kUpdateIntervalUsec = 100'000;
// Play once data for this long is buffered. g-media-pipeline does not watch for
// underruns, so pause when a stream has less than the low mark left. The audio
// sink alone holds about 200 ms.
constexpr int64_t kStartBufferUsec = 500'000;
constexpr int64_t kLowBufferUsec = 200'000;
// Take samples up to this far ahead of the media time. g-media-pipeline would
// otherwise queue up to 19 MB of what Cobalt already holds.
constexpr int64_t kMaxBufferUsec = 8'000'000;
// Report an error once the pipeline refused to play or pause this many times
// in a row, one attempt per update, so that Cobalt creates another player.
constexpr int kMaxStateChangeFailures = 10;

// g-media-pipeline attaches its bus watch, timers and Luna client to the
// default GLib main context, which nothing else in this process runs. All of
// its calls but Feed() are made on the thread that runs the context, so that
// none can race with a callback.
class GmpThread {
 public:
  static GmpThread& Get() {
    static GmpThread* thread = new GmpThread;
    return *thread;
  }

  // Runs |function| on the thread and waits for it.
  void Invoke(std::function<void()> function) {
    struct Call {
      std::function<void()> function;
      std::mutex mutex;
      std::condition_variable condition;
      bool done = false;
    } call{std::move(function)};
    GSource* source = g_idle_source_new();
    g_source_set_priority(source, G_PRIORITY_HIGH);
    g_source_set_callback(
        source,
        [](gpointer data) -> gboolean {
          auto& call = *static_cast<Call*>(data);
          call.function();
          std::lock_guard lock(call.mutex);
          call.done = true;
          call.condition.notify_one();
          return G_SOURCE_REMOVE;
        },
        &call, nullptr);
    g_source_attach(source, g_main_context_default());
    g_source_unref(source);
    std::unique_lock lock(call.mutex);
    call.condition.wait(lock, [&] { return call.done; });
  }

 private:
  GmpThread() {
    std::thread([] {
      pthread_setname_np(pthread_self(), "gmp");
      g_main_loop_run(g_main_loop_new(nullptr, FALSE));
    }).detach();
  }
};

webos::ApplicationWebos* GetApp() {
  return static_cast<webos::ApplicationWebos*>(Application::Get());
}

const char* GetAppId() {
  const char* id = getenv("APP_ID");
  return id && *id ? id : "com.webos.app.youtube.cobalt";
}

GMP_VIDEO_CODEC GetVideoCodec(SbMediaVideoCodec codec) {
  switch (codec) {
    case kSbMediaVideoCodecH264:
      return GMP_VIDEO_CODEC_H264;
    case kSbMediaVideoCodecVp8:
      return GMP_VIDEO_CODEC_VP8;
    case kSbMediaVideoCodecVp9:
      return GMP_VIDEO_CODEC_VP9;
    default:
      return GMP_VIDEO_CODEC_NONE;
  }
}

GMP_AUDIO_CODEC GetAudioCodec(SbMediaAudioCodec codec) {
  switch (codec) {
    case kSbMediaAudioCodecAac:
      return GMP_AUDIO_CODEC_AAC;
    case kSbMediaAudioCodecOpus:
      return GMP_AUDIO_CODEC_OPUS;
    default:
      return GMP_AUDIO_CODEC_NONE;
  }
}

// Plays or pauses the pipeline, on the g-media-pipeline thread. Play() returns
// true even when the pipeline refused the state, so also ask the pipeline
// whether its last state change failed.
bool SetPipelinePlaying(gmp::player::MediaPlayerClient& client, bool play) {
  if (!(play ? client.Play() : client.Pause()))
    return false;
  return gst_element_get_state(client.GetPipeline(), nullptr, nullptr, 0) !=
         GST_STATE_CHANGE_FAILURE;
}

}  // namespace

GmpPlayerWorkerHandler::GmpPlayerWorkerHandler(
    const SbPlayerCreationParam* creation_param,
    SbDecodeTargetGraphicsContextProvider*)
    : JobOwner(kDetached),
      audio_info_(creation_param->audio_stream_info),
      video_info_(creation_param->video_stream_info) {
  audio_.present = audio_info_.codec != kSbMediaAudioCodecNone;
  video_.present = video_info_.codec != kSbMediaVideoCodecNone;
  if (video_.present && !video_info_.mime.empty()) {
    if (auto mime = MimeType::Create(video_info_.mime)) {
      const int rate = mime->GetParamIntValue("framerate", 0);
      if (rate > 0)
        frame_rate_ = rate;
    }
  }
}

GmpPlayerWorkerHandler::~GmpPlayerWorkerHandler() {
  SB_DCHECK(!client_);
}

Result<void> GmpPlayerWorkerHandler::Init(
    JobQueue* job_queue,
    SbPlayer player,
    UpdateMediaInfoCB update_media_info_cb,
    GetPlayerStateCB get_player_state_cb,
    UpdatePlayerStateCB update_player_state_cb,
    UpdatePlayerErrorCB update_player_error_cb) {
  Attach(job_queue);
  update_media_info_cb_ = std::move(update_media_info_cb);
  get_player_state_cb_ = std::move(get_player_state_cb);
  update_player_state_cb_ = std::move(update_player_state_cb);
  update_player_error_cb_ = std::move(update_player_error_cb);

  if ((video_.present &&
       GetVideoCodec(video_info_.codec) == GMP_VIDEO_CODEC_NONE) ||
      (audio_.present &&
       GetAudioCodec(audio_info_.codec) == GMP_AUDIO_CODEC_NONE)) {
    return Failure("Codec not supported by the g-media-pipeline player.");
  }
  if (video_.present) {
    video_window_ = GetApp()->CreateVideoWindow(&window_id_);
    if (!video_window_)
      return Failure("Could not export a video window.");
  }
  update_job_token_ = Schedule([this] { Update(); }, kUpdateIntervalUsec);
  // The pipeline loads on the first seek, which gives the start position.
  return Success();
}

bool GmpPlayerWorkerHandler::Load() {
  MEDIA_LOAD_DATA_T data;
  if (video_.present) {
    data.videoCodec = GetVideoCodec(video_info_.codec);
    data.width = video_info_.frame_size.width;
    data.height = video_info_.frame_size.height;
    data.frameRate = frame_rate_;
    data.windowId = const_cast<char*>(window_id_.c_str());
  }
  if (audio_.present) {
    data.audioCodec = GetAudioCodec(audio_info_.codec);
    data.channels = audio_info_.number_of_channels;
    data.sampleRate = audio_info_.samples_per_second;
    data.bitsPerSample = audio_info_.bits_per_sample;
    // The OpusHead for Opus, the AudioSpecificConfig for AAC.
    const auto& config = audio_info_.audio_specific_config;
    data.codecData = const_cast<uint8_t*>(config.data());
    data.codecDataSize = config.size();
    if (audio_info_.codec == kSbMediaAudioCodecAac) {
      // Frames without ADTS headers. The pipeline frees this buffer with
      // delete[], so it gets a copy of its own.
      data.format = const_cast<char*>("raw");
      data.audioObjectType = 2;  // AAC LC, if there is no configuration.
      data.codecData = nullptr;
      if (!config.empty()) {
        data.codecData = new uint8_t[config.size()];
        std::copy(config.begin(), config.end(), data.codecData);
      }
    }
  }
  data.ptsToDecode = position_ * 1000;

  const int generation = ++generation_;
  bool result = false;
  GmpThread::Get().Invoke([&] {
    client_ = std::make_unique<gmp::player::MediaPlayerClient>(GetAppId());
    client_->RegisterCallback([this, generation](const gint type,
                                                 const gint64 value,
                                                 const gchar*, void*) {
      if (type == NOTIFY_LOAD_COMPLETED || type == NOTIFY_SEEK_DONE ||
          type == NOTIFY_END_OF_STREAM || type == NOTIFY_ERROR) {
        Schedule([this, type, value, generation] {
          OnNotify(type, value, generation);
        });
      }
    });
    result = client_->Load(&data);
  });
  if (result)
    ApplyVolume();
  SB_LOG(INFO) << "g-media-pipeline load at " << position_ << " us, video "
               << data.width << "x" << data.height << "@" << frame_rate_
               << " in \"" << window_id_
               << "\": " << (result ? "ok" : "failed");
  return result;
}

void GmpPlayerWorkerHandler::Unload() {
  if (client_) {
    dropped_before_ = GetDroppedFrames();
    sink_dropped_ = 0;
    GmpThread::Get().Invoke([&] { client_.reset(); });
  }
  ++generation_;  // Drop notifications that are still queued.
  loaded_ = false;
  seek_pending_ = false;
  state_change_failures_ = 0;
  pipeline_rate_ = 1.0;
}

Result<void> GmpPlayerWorkerHandler::Seek(int64_t seek_to_time, int) {
  SB_CHECK(BelongsToCurrentThread());
  position_ = std::max<int64_t>(seek_to_time, 0);
  audio_.ended = video_.ended = false;
  audio_.last_timestamp = video_.last_timestamp = position_;
  const bool was_playing = playing_;
  prerolled_ = playing_ = started_ = false;
  state_change_failures_ = 0;

  SB_LOG(INFO) << "Seek to " << position_;
  if (client_ && loaded_) {
    dropped_before_ = GetDroppedFrames();
    sink_dropped_ = 0;
    bool result = false;
    GmpThread::Get().Invoke([&] {
      // Preroll in pause. Update() starts playback once data is buffered. A
      // pipeline that keeps playing would leave |playing_| wrong, so load it
      // again instead.
      if (was_playing && !SetPipelinePlaying(*client_, false))
        return;
      result = client_->Seek(static_cast<int>(position_ / 1000));
    });
    if (result) {
      seek_pending_ = true;
      return Success();
    }
    SB_LOG(WARNING) << "g-media-pipeline could not seek, loading again";
  }
  // A pipeline cannot seek before it finished loading.
  Unload();
  if (!Load()) {
    Unload();
    return Failure("g-media-pipeline could not load the streams.");
  }
  return Success();
}

Result<void> GmpPlayerWorkerHandler::WriteSamples(
    const InputBuffers& input_buffers,
    int* samples_written) {
  SB_CHECK(BelongsToCurrentThread());
  *samples_written = 0;
  const bool is_audio =
      input_buffers.front()->sample_type() == kSbMediaTypeAudio;
  Stream& stream = is_audio ? audio_ : video_;
  if (!client_)
    return Failure("No pipeline to write to.");
  for (const auto& buffer : input_buffers) {
    if (buffer->drm_info())
      return Failure("Encrypted streams are not supported.");
    if (stream.ended) {
      SB_LOG(WARNING) << "Dropping a sample written after the end of stream";
    } else if (buffer->size() > 0) {
      const int64_t timestamp = std::max<int64_t>(buffer->timestamp(), 0);
      if (timestamp > position_ + kMaxBufferUsec)
        break;
      const MEDIA_STATUS_T status =
          client_->Feed(buffer->data(), buffer->size(), timestamp * 1000,
                        is_audio ? MEDIA_DATA_CH_B : MEDIA_DATA_CH_A);
      if (status == MEDIA_BUFFER_FULL)
        break;
      if (status != MEDIA_OK) {
        // An error that stopped the pipeline is reported by OnNotify().
        return Failure("g-media-pipeline refused a sample: " +
                       std::to_string(status));
      }
      stream.last_timestamp = std::max(stream.last_timestamp, timestamp);
    }
    ++*samples_written;
  }
  return Success();
}

Result<void> GmpPlayerWorkerHandler::WriteEndOfStream(SbMediaType sample_type) {
  SB_CHECK(BelongsToCurrentThread());
  Stream& stream = sample_type == kSbMediaTypeAudio ? audio_ : video_;
  if (stream.ended || !client_)
    return Success();
  stream.ended = true;
  // PushEndOfStream() ends both streams.
  if ((audio_.present && !audio_.ended) || (video_.present && !video_.ended))
    return Success();
  bool result = false;
  GmpThread::Get().Invoke([&] { result = client_->PushEndOfStream(); });
  SB_LOG(INFO) << "End of stream pushed";
  return result ? Success() : Failure("Could not push the end of stream.");
}

Result<void> GmpPlayerWorkerHandler::SetPause(bool pause) {
  paused_ = pause;
  Update();
  return Success();
}

Result<void> GmpPlayerWorkerHandler::SetPlaybackRate(double playback_rate) {
  // Cobalt pauses by setting the rate to 0.
  playback_rate_ = playback_rate;
  if (loaded_)
    ApplyPlaybackRate();
  Update();
  return Success();
}

// A pause leaves the pipeline's rate as it is.
void GmpPlayerWorkerHandler::ApplyPlaybackRate() {
  if (playback_rate_ <= 0 || playback_rate_ == pipeline_rate_)
    return;
  bool result = false;
  GmpThread::Get().Invoke(
      [&] { result = client_->SetPlaybackRate(playback_rate_); });
  SB_LOG(INFO) << "Playback rate " << playback_rate_ << " from " << position_
               << (result ? "" : " was refused");
  if (result)
    pipeline_rate_ = playback_rate_;
}

void GmpPlayerWorkerHandler::SetVolume(double volume) {
  volume_ = volume;
  ApplyVolume();
}

// Sets the gain of the stream, which YouTube uses to even out the loudness of
// its videos. MediaPlayerClient::SetVolume() would set the volume of the audio
// service's track instead, in whole percents, which the user controls and which
// only applications with an audio permission may change.
void GmpPlayerWorkerHandler::ApplyVolume() {
  if (!client_ || !audio_.present)
    return;
  GstElement* gain =
      gst_bin_get_by_name(GST_BIN(client_->GetPipeline()), "audio-volume");
  if (!gain) {
    SB_LOG(WARNING) << "Could not set the volume";
    return;
  }
  g_object_set(gain, "volume", std::clamp(volume_, 0.0, 1.0), nullptr);
  gst_object_unref(gain);
}

Result<void> GmpPlayerWorkerHandler::SetBounds(const Bounds& bounds) {
  if (bounds_ == bounds)
    return Success();
  const bool moved = bounds_.rect != bounds.rect;
  bounds_ = bounds;
  if (moved && video_window_) {
    SB_LOG(INFO) << "Set bounds to " << bounds.rect;
    // The compositor does not let waylandsink scale, so the sink attaches the
    // frame as it is and the compositor stretches it to the exported window.
    // Cobalt's rectangle already has the shape of the video.
    GetApp()->SetVideoWindowRect(video_window_, bounds.rect);
  }
  return Success();
}

void GmpPlayerWorkerHandler::Stop() {
  SB_CHECK(BelongsToCurrentThread());
  RemoveJobByToken(&update_job_token_);
  SB_LOG_IF(INFO, loaded_) << "Stopped at " << position_ << ", "
                           << GetDroppedFrames() << " frames dropped";
  Unload();
  if (video_window_)
    GetApp()->DestroyVideoWindow(video_window_);
  video_window_ = nullptr;
}

void GmpPlayerWorkerHandler::OnNotify(int type, int64_t value, int generation) {
  if (generation != generation_)
    return;
  switch (type) {
    case NOTIFY_LOAD_COMPLETED:
      loaded_ = true;
      ApplyPlaybackRate();
      OnPrerolled();
      break;
    case NOTIFY_SEEK_DONE:
      if (prerolled_)
        break;
      if (!PipelinePrerolled()) {
        // Update() notices when the last seek has prerolled.
        SB_LOG(INFO) << "Ignoring the end of an earlier seek";
        break;
      }
      OnPrerolled();
      break;
    case NOTIFY_END_OF_STREAM:
      // Seek() clears |ended|, so this end was reached before the last seek.
      if ((audio_.present && !audio_.ended) ||
          (video_.present && !video_.ended)) {
        SB_LOG(INFO) << "Ignoring the end of stream before the last seek";
        break;
      }
      SB_LOG(INFO) << "End of stream played";
      // Report the last position, which is dropped after the state changes.
      // |playing_| stays set because the pipeline does not pause by itself.
      Update();
      if (get_player_state_cb_() == kSbPlayerStatePresenting)
        update_player_state_cb_(kSbPlayerStateEndOfStream);
      break;
    case NOTIFY_ERROR:
      // Cobalt creates another player after a capability change, which is the
      // right answer when the resource manager gave the decoder away.
      if (value == GMP_ERROR_RES_ALLOC) {
        update_player_error_cb_(kSbPlayerErrorCapabilityChanged,
                                "The decoder was given to another application");
      } else {
        update_player_error_cb_(kSbPlayerErrorDecode, "g-media-pipeline error");
      }
      break;
    default:
      break;
  }
}

void GmpPlayerWorkerHandler::OnPrerolled() {
  if (prerolled_)
    return;
  prerolled_ = true;
  seek_pending_ = false;
  SB_LOG(INFO) << "Prerolled at " << position_;
  if (get_player_state_cb_() == kSbPlayerStatePrerolling)
    update_player_state_cb_(kSbPlayerStatePresenting);
  Update();
}

// Whether the pipeline has prerolled since the last seek. g-media-pipeline
// keeps one flag for all the seeks in flight, so two seeks in quick succession
// give one NOTIFY_SEEK_DONE, which can be the first seek's, and none for the
// second. The pipeline's state change stays asynchronous until the last seek
// has prerolled.
bool GmpPlayerWorkerHandler::PipelinePrerolled() {
  const GstStateChangeReturn result =
      gst_element_get_state(client_->GetPipeline(), nullptr, nullptr, 0);
  return result == GST_STATE_CHANGE_SUCCESS ||
         result == GST_STATE_CHANGE_NO_PREROLL;
}

// Logs the first refusal in a row and reports an error after too many.
void GmpPlayerWorkerHandler::OnStateChangeFailed(bool play) {
  ++state_change_failures_;
  SB_LOG_IF(WARNING, state_change_failures_ == 1)
      << "g-media-pipeline refused to " << (play ? "play" : "pause") << " at "
      << position_ << ", trying again";
  if (state_change_failures_ == kMaxStateChangeFailures) {
    update_player_error_cb_(kSbPlayerErrorDecode,
                            play ? "g-media-pipeline refused to play"
                                 : "g-media-pipeline refused to pause");
  }
}

// How far the stream with the least data is ahead of the media time.
int64_t GmpPlayerWorkerHandler::BufferedAhead() const {
  int64_t ahead = std::numeric_limits<int64_t>::max();
  for (const Stream* stream : {&audio_, &video_}) {
    if (stream->present && !stream->ended)
      ahead = std::min(ahead, stream->last_timestamp - position_);
  }
  return ahead;
}

// Asks the video sink if there is one. After a rate change the pipeline reports
// the audio sink's position, which jumps ahead by what that sink has buffered.
void GmpPlayerWorkerHandler::QueryPosition() {
  GstElement* element =
      video_.present
          ? gst_bin_get_by_name(GST_BIN(client_->GetPipeline()), "video-sink")
          : GST_ELEMENT(gst_object_ref(client_->GetPipeline()));
  if (!element)
    return;
  gint64 position = 0;
  if (gst_element_query_position(element, GST_FORMAT_TIME, &position) &&
      position >= 0) {
    position_ = position / 1000;
  }
  gst_object_unref(element);
}

// Returns the frames dropped since the player was created. The sink starts its
// count again with each segment, so at every seek and rate change.
int GmpPlayerWorkerHandler::GetDroppedFrames() {
  if (!video_.present || !client_)
    return static_cast<int>(dropped_before_ + sink_dropped_);
  GstElement* sink =
      gst_bin_get_by_name(GST_BIN(client_->GetPipeline()), "video-sink");
  if (!sink)
    return static_cast<int>(dropped_before_ + sink_dropped_);
  guint64 dropped = 0;
  GstStructure* stats = nullptr;
  g_object_get(sink, "stats", &stats, nullptr);
  if (stats) {
    gst_structure_get_uint64(stats, "dropped", &dropped);
    gst_structure_free(stats);
  }
  gst_object_unref(sink);
  if (dropped < sink_dropped_)
    dropped_before_ += sink_dropped_;
  sink_dropped_ = dropped;
  return static_cast<int>(dropped_before_ + sink_dropped_);
}

void GmpPlayerWorkerHandler::Update() {
  SB_CHECK(BelongsToCurrentThread());
  RemoveJobByToken(&update_job_token_);
  update_job_token_ = Schedule([this] { Update(); }, kUpdateIntervalUsec);

  if (client_ && seek_pending_ && !prerolled_ && PipelinePrerolled()) {
    OnPrerolled();  // Calls Update() again.
    return;
  }
  if (!client_ || !prerolled_ ||
      get_player_state_cb_() != kSbPlayerStatePresenting) {
    return;
  }
  QueryPosition();

  const bool wants_play = !paused_ && playback_rate_ > 0;
  // How long the buffered data lasts at the current rate.
  const int64_t ahead = static_cast<int64_t>(
      std::min(BufferedAhead(), kMaxBufferUsec) / pipeline_rate_);
  // |playing_| changes only once the pipeline took the state, so that Cobalt
  // is told what the pipeline does. A refused change is tried again on the
  // next update.
  if (playing_ && (!wants_play || ahead < kLowBufferUsec)) {
    SB_LOG_IF(WARNING, wants_play && state_change_failures_ == 0)
        << "Buffering at " << position_ << ", " << ahead << " us left";
    bool result = false;
    GmpThread::Get().Invoke(
        [&] { result = SetPipelinePlaying(*client_, false); });
    if (result) {
      playing_ = false;
      state_change_failures_ = 0;
    } else {
      OnStateChangeFailed(false);
    }
  } else if (!playing_ && wants_play && ahead >= kStartBufferUsec) {
    bool result = false;
    GmpThread::Get().Invoke(
        [&] { result = SetPipelinePlaying(*client_, true); });
    if (result) {
      SB_LOG_IF(INFO, !started_) << "Playing from " << position_;
      playing_ = started_ = true;
      state_change_failures_ = 0;
    } else {
      OnStateChangeFailed(true);
    }
  } else {
    state_change_failures_ = 0;  // No change is wanted any more.
  }
  update_media_info_cb_(position_, GetDroppedFrames(), playing_);
}

}  // namespace starboard
