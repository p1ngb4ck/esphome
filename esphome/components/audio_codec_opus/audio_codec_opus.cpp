#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_AUDIO_CODEC_OPUS)

#include "esphome/components/audio/audio_codec.h"
#include "esphome/core/log.h"

#include <micro_opus/ogg_opus_decoder.h>
#include <opus.h>

#include <algorithm>
#include <cinttypes>

namespace esphome::audio {

ESPHOME_LOG_TAG(TAG, "audio.decoder");

class OpusDecoderBackend : public AudioDecoderBackend {
 public:
  esp_err_t start(AudioDecoderIO &io) override {
    *io.free_buffer_required = io.output->capacity();
    return ESP_OK;
  }

  FileDecoderState decode(AudioDecoderIO &io) override {
    bool processed_header = this->decoder_.is_initialized();

    size_t bytes_consumed, samples_decoded;

    micro_opus::OggOpusResult result =
        this->decoder_.decode(io.input->data(), io.input->available(), io.output->get_buffer_end(), io.output->free(),
                              bytes_consumed, samples_decoded);

    io.input->consume(bytes_consumed);

    if (result == micro_opus::OGG_OPUS_OK) {
      if (!processed_header && this->decoder_.is_initialized()) {
        *io.stream_info = AudioStreamInfo(this->decoder_.get_bit_depth(), this->decoder_.get_channels(),
                                          this->decoder_.get_sample_rate());
      }
      if (samples_decoded > 0 && io.stream_info->has_value()) {
        io.output->increase_buffer_length(io.stream_info->value().frames_to_bytes(samples_decoded));
      }
    } else if (result == micro_opus::OGG_OPUS_OUTPUT_BUFFER_TOO_SMALL) {
      // At least 20 ms and never shrunk: the last packet can be shorter
      static constexpr uint32_t MIN_OUTPUT_UNITS_PER_SECOND = 50;
      const size_t min_output_bytes = this->decoder_.get_sample_rate() / MIN_OUTPUT_UNITS_PER_SECOND *
                                      this->decoder_.get_channels() * sizeof(int16_t);
      *io.free_buffer_required = std::max(this->decoder_.get_required_output_buffer_size(), min_output_bytes);
      if (bytes_consumed > 0) {
        ESP_LOGV(TAG, "Opus packet dropped, output buffer needs %zu bytes", *io.free_buffer_required);
      }
      if (io.output->capacity() < *io.free_buffer_required && !io.output->reallocate(*io.free_buffer_required)) {
        return FileDecoderState::FAILED;
      }
    } else if (result == micro_opus::OGG_OPUS_ALLOCATION_FAILED) {
      ESP_LOGE(TAG, "Opus decoder allocation failed");
      return FileDecoderState::FAILED;
    } else {
      if (bytes_consumed > 0) {
        ESP_LOGV(TAG, "Opus packet error, skipped: %" PRId8, result);
      } else {
        ESP_LOGE(TAG, "Opus decoder failed: %" PRId8, result);
      }
      return FileDecoderState::POTENTIALLY_FAILED;
    }
    return FileDecoderState::MORE_TO_PROCESS;
  }

  bool has_pending_output() const override { return this->decoder_.get_pending_samples() > 0; }

 protected:
  micro_opus::OggOpusDecoder decoder_;
};

static AudioDecoderBackend *create_backend(const AudioHeap &heap) {
  return make_decoder_backend<OpusDecoderBackend>(heap);
}

static void *voice_encoder_create(uint32_t sample_rate, uint8_t channels, int32_t bitrate, int complexity, bool fec,
                                  bool mono) {
  int err = OPUS_OK;
  OpusEncoder *encoder = opus_encoder_create(static_cast<opus_int32>(sample_rate), channels,
                                             channels > 1 ? OPUS_APPLICATION_AUDIO : OPUS_APPLICATION_VOIP, &err);
  if (encoder == nullptr || err != OPUS_OK)
    return nullptr;
  opus_encoder_ctl(encoder, OPUS_SET_BITRATE(static_cast<opus_int32>(bitrate)));
  if (complexity >= 0)
    opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(complexity));
  if (fec) {
    opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(1));
    opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(10));
  }
  if (channels > 1 && mono)
    opus_encoder_ctl(encoder, OPUS_SET_FORCE_CHANNELS(1));
  return encoder;
}

static void voice_encoder_destroy(void *encoder) { opus_encoder_destroy(static_cast<OpusEncoder *>(encoder)); }

static int32_t voice_encoder_lookahead(void *encoder) {
  opus_int32 lookahead = 0;
  opus_encoder_ctl(static_cast<OpusEncoder *>(encoder), OPUS_GET_LOOKAHEAD(&lookahead));
  return lookahead;
}

static int voice_encoder_encode(void *encoder, const int16_t *pcm, size_t frame_samples, uint8_t *out,
                                size_t out_max) {
  return opus_encode(static_cast<OpusEncoder *>(encoder), pcm, static_cast<int>(frame_samples), out,
                     static_cast<opus_int32>(out_max));
}

static void *voice_decoder_create(uint32_t sample_rate, uint8_t channels) {
  int err = OPUS_OK;
  OpusDecoder *decoder = opus_decoder_create(static_cast<opus_int32>(sample_rate), channels, &err);
  if (decoder == nullptr || err != OPUS_OK)
    return nullptr;
  return decoder;
}

static void voice_decoder_destroy(void *decoder) { opus_decoder_destroy(static_cast<OpusDecoder *>(decoder)); }

static int voice_decoder_decode(void *decoder, const uint8_t *payload, size_t len, int16_t *pcm, size_t max_samples,
                                bool fec) {
  return opus_decode(static_cast<OpusDecoder *>(decoder), payload, static_cast<opus_int32>(len), pcm,
                     static_cast<int>(max_samples), fec ? 1 : 0);
}

static const OpusVoiceApi VOICE_API = {
    voice_encoder_create, voice_encoder_destroy, voice_encoder_lookahead, voice_encoder_encode,
    voice_decoder_create, voice_decoder_destroy, voice_decoder_decode,
};

static const AudioCodecInfo CODEC_INFO = {AudioFileType::OPUS, create_backend, &VOICE_API};

const AudioCodecInfo *opus_codec() { return &CODEC_INFO; }

}

#endif
