#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_AUDIO_CODEC_MP3)

#include "esphome/components/audio/audio_codec.h"
#include "esphome/core/log.h"

#include <micro_mp3/mp3_decoder.h>

#include <cinttypes>

namespace esphome::audio {

ESPHOME_LOG_TAG(TAG, "audio.decoder");

class Mp3DecoderBackend : public AudioDecoderBackend {
 public:
  esp_err_t start(AudioDecoderIO &io) override {
    *io.free_buffer_required = io.output->capacity();
    return ESP_OK;
  }

  FileDecoderState decode(AudioDecoderIO &io) override {
    size_t bytes_consumed = 0;
    size_t samples_decoded = 0;

    const size_t input_length = io.input->available();
    micro_mp3::Mp3Result result =
        this->decoder_.decode(io.input->data(), input_length, io.output->get_buffer_end(), io.output->free(),
                              bytes_consumed, samples_decoded);

    io.input->consume(bytes_consumed);

    if (input_length == 0 && samples_decoded == 0 &&
        (result == micro_mp3::MP3_OK || result == micro_mp3::MP3_NEED_MORE_DATA)) {
      return FileDecoderState::END_OF_FILE;
    }

    if (result == micro_mp3::MP3_OK) {
      if (samples_decoded > 0) {
        // Not at the header: junk can hold one that decodes nothing
        if (!io.stream_info->has_value()) {
          *io.stream_info = this->current_format_();
        }
        io.output->increase_buffer_length(io.stream_info->value().frames_to_bytes(samples_decoded));
      }
    } else if (result == micro_mp3::MP3_STREAM_INFO_READY || result == micro_mp3::MP3_STREAM_INFO_CHANGED) {
      const AudioStreamInfo info = this->current_format_();
      if (io.stream_info->has_value() && io.stream_info->value() != info) {
        ESP_LOGE(TAG, "MP3 format changed mid-stream to %" PRIu32 " Hz, %u channels", info.get_sample_rate(),
                 info.get_channels());
        return FileDecoderState::FAILED;
      }
      *io.free_buffer_required =
          this->decoder_.get_samples_per_frame() * this->decoder_.get_channels() * sizeof(int16_t);
      if (!io.output->reallocate(*io.free_buffer_required)) {
        return FileDecoderState::FAILED;
      }
    } else if (result == micro_mp3::MP3_NEED_MORE_DATA) {
      return FileDecoderState::MORE_TO_PROCESS;
    } else if (result == micro_mp3::MP3_OUTPUT_BUFFER_TOO_SMALL) {
      *io.free_buffer_required = this->decoder_.get_min_output_buffer_bytes();
      if (!io.output->reallocate(*io.free_buffer_required)) {
        return FileDecoderState::FAILED;
      }
    } else if (result == micro_mp3::MP3_DECODE_ERROR) {
      ESP_LOGV(TAG, "MP3 decoder skipped a corrupt frame");
      return FileDecoderState::POTENTIALLY_FAILED;
    } else {
      ESP_LOGE(TAG, "MP3 decoder failed: %d", static_cast<int>(result));
      return FileDecoderState::FAILED;
    }

    return FileDecoderState::MORE_TO_PROCESS;
  }

  bool drains_at_end() const override { return true; }
  bool has_pending_output() const override { return this->decoder_.get_pending_samples() > 0; }

 protected:
  AudioStreamInfo current_format_() const {
    return AudioStreamInfo(this->decoder_.get_bit_depth(), this->decoder_.get_channels(),
                           this->decoder_.get_sample_rate());
  }

  micro_mp3::Mp3Decoder decoder_;
};

static AudioDecoderBackend *create_backend(const AudioHeap &heap) {
  return make_decoder_backend<Mp3DecoderBackend>(heap);
}

static const AudioCodecInfo CODEC_INFO = {AudioFileType::MP3, create_backend, nullptr};

const AudioCodecInfo *mp3_codec() { return &CODEC_INFO; }

}

#endif
