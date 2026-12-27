#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_AUDIO_CODEC_WAV)

#include "esphome/components/audio/audio_codec.h"
#include "esphome/core/log.h"

#include <micro_wav/wav_decoder.h>

namespace esphome::audio {

ESPHOME_LOG_TAG(TAG, "audio.decoder");

class WavDecoderBackend : public AudioDecoderBackend {
 public:
  esp_err_t start(AudioDecoderIO &io) override {
    *io.free_buffer_required = 1024;
    if (io.output->capacity() < *io.free_buffer_required) {
      io.output->reallocate(*io.free_buffer_required);
    }
    return ESP_OK;
  }

  FileDecoderState decode(AudioDecoderIO &io) override {
    size_t bytes_consumed = 0;
    size_t samples_decoded = 0;

    micro_wav::WAVDecoderResult result =
        this->decoder_.decode(io.input->data(), io.input->available(), io.output->get_buffer_end(), io.output->free(),
                              bytes_consumed, samples_decoded);

    io.input->consume(bytes_consumed);

    if (result == micro_wav::WAV_DECODER_SUCCESS) {
      if (samples_decoded > 0 && io.stream_info->has_value()) {
        io.output->increase_buffer_length(io.stream_info->value().samples_to_bytes(samples_decoded));
      }
    } else if (result == micro_wav::WAV_DECODER_HEADER_READY) {
      *io.stream_info = AudioStreamInfo(this->decoder_.get_bits_per_sample(), this->decoder_.get_channels(),
                                        this->decoder_.get_sample_rate());
    } else if (result == micro_wav::WAV_DECODER_NEED_MORE_DATA) {
      return FileDecoderState::MORE_TO_PROCESS;
    } else if (result == micro_wav::WAV_DECODER_END_OF_STREAM) {
      return FileDecoderState::END_OF_FILE;
    } else {
      ESP_LOGE(TAG, "WAV decoder failed: %d", static_cast<int>(result));
      return FileDecoderState::FAILED;
    }

    return FileDecoderState::MORE_TO_PROCESS;
  }

 protected:
  micro_wav::WAVDecoder decoder_;
};

static AudioDecoderBackend *create_backend(const AudioHeap &heap) {
  return make_decoder_backend<WavDecoderBackend>(heap);
}

static const AudioCodecInfo CODEC_INFO = {AudioFileType::WAV, create_backend, nullptr};

const AudioCodecInfo *wav_codec() { return &CODEC_INFO; }

}

#endif
