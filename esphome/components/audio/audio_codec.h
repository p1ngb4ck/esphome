#pragma once

#ifdef USE_ESP32

#include "audio.h"
#include "audio_transfer_buffer.h"

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include "esp_err.h"

#include <cstddef>
#include <cstdint>

namespace esphome::audio {

enum class FileDecoderState : uint8_t {
  MORE_TO_PROCESS,
  IDLE,
  POTENTIALLY_FAILED,
  FAILED,
  END_OF_FILE,
};

struct AudioDecoderIO {
  AudioReadableBuffer *input;
  AudioTransferBuffer *output;
  optional<AudioStreamInfo> *stream_info;
  size_t *free_buffer_required;
};

class AudioDecoderBackend {
 public:
  virtual ~AudioDecoderBackend() = default;
  virtual esp_err_t start(AudioDecoderIO &io) = 0;
  virtual FileDecoderState decode(AudioDecoderIO &io) = 0;
  // Still outputs audio on calls without input once the input has ended
  virtual bool drains_at_end() const { return false; }
  // Holds the rest of a frame that did not fit in the output buffer
  virtual bool has_pending_output() const { return false; }
};

struct OpusVoiceApi {
  void *(*encoder_create)(uint32_t sample_rate, uint8_t channels, int32_t bitrate, int complexity, bool fec,
                          bool mono);
  void (*encoder_destroy)(void *encoder);
  int32_t (*encoder_lookahead)(void *encoder);
  int (*encoder_encode)(void *encoder, const int16_t *pcm, size_t frame_samples, uint8_t *out, size_t out_max);
  void *(*decoder_create)(uint32_t sample_rate, uint8_t channels);
  void (*decoder_destroy)(void *decoder);
  int (*decoder_decode)(void *decoder, const uint8_t *payload, size_t len, int16_t *pcm, size_t max_samples,
                        bool fec);
};

struct AudioCodecInfo {
  AudioFileType type;
  AudioDecoderBackend *(*create)(const AudioHeap &heap);
  const OpusVoiceApi *voice;
};

bool audio_codec_register(const AudioCodecInfo *info);
void audio_codec_unregister(const AudioCodecInfo *info);
bool audio_codec_available(AudioFileType type);
bool audio_codec_in_use(AudioFileType type);
const AudioCodecInfo *audio_codec_acquire(AudioFileType type);
void audio_codec_release(AudioFileType type);
bool audio_codec_registered(const AudioCodecInfo *info);
// Main loop, while a codec leaves: a task that used it ends, or sets busy
CallbackManager<void(AudioFileType, bool *)> &audio_codec_leave_callbacks();

template<typename T> AudioDecoderBackend *make_decoder_backend(const AudioHeap &heap) {
  return make_audio_object<T>(heap).release();
}

class AudioCodec : public Component {
 public:
  explicit AudioCodec(const AudioCodecInfo *info) : info_(info) {}

  void setup() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

 protected:
  static void undo_(void *target, void *first, void *second);

  const AudioCodecInfo *info_;
  bool registered_{false};
};

const AudioCodecInfo *wav_codec();
const AudioCodecInfo *flac_codec();
const AudioCodecInfo *mp3_codec();
const AudioCodecInfo *opus_codec();

}

#endif
