#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_AUDIO_CODEC_FLAC)

#include "esphome/components/audio/audio_codec.h"
#include "esphome/core/log.h"

#include <micro_flac/flac_decoder.h>

namespace esphome::audio {

ESPHOME_LOG_TAG(TAG, "audio.decoder");

class FlacDecoderBackend : public AudioDecoderBackend {
 public:
  esp_err_t start(AudioDecoderIO &io) override {
    *io.free_buffer_required = io.output->capacity();
    return ESP_OK;
  }

  FileDecoderState decode(AudioDecoderIO &io) override {
    size_t bytes_consumed, samples_decoded;

    const size_t input_length = io.input->available();
    micro_flac::FLACDecoderResult result =
        this->decoder_.decode(io.input->data(), input_length, io.output->get_buffer_end(), io.output->free(),
                              bytes_consumed, samples_decoded);

    io.input->consume(bytes_consumed);

    if (input_length == 0 && samples_decoded == 0 &&
        (result == micro_flac::FLAC_DECODER_SUCCESS || result == micro_flac::FLAC_DECODER_NEED_MORE_DATA)) {
      return FileDecoderState::END_OF_FILE;
    }

    if (result == micro_flac::FLAC_DECODER_SUCCESS) {
      if (samples_decoded > 0 && io.stream_info->has_value()) {
        io.output->increase_buffer_length(io.stream_info->value().samples_to_bytes(samples_decoded));
      }
    } else if (result == micro_flac::FLAC_DECODER_HEADER_READY) {
      const auto &info = this->decoder_.get_stream_info();
      *io.stream_info = AudioStreamInfo(info.bits_per_sample(), info.num_channels(), info.sample_rate());

      *io.free_buffer_required = this->decoder_.get_output_buffer_size_samples() * info.bytes_per_sample();
      if (!io.output->reallocate(*io.free_buffer_required)) {
        return FileDecoderState::FAILED;
      }
    } else if (result == micro_flac::FLAC_DECODER_END_OF_STREAM) {
      return FileDecoderState::END_OF_FILE;
    } else if (result == micro_flac::FLAC_DECODER_NEED_MORE_DATA) {
      return FileDecoderState::MORE_TO_PROCESS;
    } else if (result == micro_flac::FLAC_DECODER_ERROR_OUTPUT_TOO_SMALL) {
      const auto &info = this->decoder_.get_stream_info();
      *io.free_buffer_required = this->decoder_.get_output_buffer_size_samples() * info.bytes_per_sample();
      if (!io.output->reallocate(*io.free_buffer_required)) {
        return FileDecoderState::FAILED;
      }
    } else if (!io.stream_info->has_value()) {
      ESP_LOGE(TAG, "FLAC header error: %d", static_cast<int>(result));
      return FileDecoderState::FAILED;
    } else {
      switch (result) {
        // Corrupt frame: skipping the consumed bytes resyncs on the next one
        case micro_flac::FLAC_DECODER_ERROR_BAD_BLOCK_SIZE:
        case micro_flac::FLAC_DECODER_ERROR_BAD_HEADER:
        case micro_flac::FLAC_DECODER_ERROR_BAD_LPC_PARAMS:
        case micro_flac::FLAC_DECODER_ERROR_BAD_RICE_PARTITION:
        case micro_flac::FLAC_DECODER_ERROR_BAD_SAMPLE_DEPTH:
        case micro_flac::FLAC_DECODER_ERROR_BAD_SAMPLE_RATE:
        case micro_flac::FLAC_DECODER_ERROR_BLOCK_SIZE_NOT_DIVISIBLE_RICE:
        case micro_flac::FLAC_DECODER_ERROR_CRC_MISMATCH:
        case micro_flac::FLAC_DECODER_ERROR_RESERVED_CHANNEL_ASSIGNMENT:
        case micro_flac::FLAC_DECODER_ERROR_RESERVED_RESIDUAL_CODING_METHOD:
        case micro_flac::FLAC_DECODER_ERROR_RESERVED_SUBFRAME_TYPE:
        case micro_flac::FLAC_DECODER_ERROR_SYNC_NOT_FOUND:
          ESP_LOGV(TAG, "FLAC frame error, resyncing: %d", static_cast<int>(result));
          return FileDecoderState::POTENTIALLY_FAILED;
        case micro_flac::FLAC_DECODER_ERROR_FRAME_MISMATCH:
          ESP_LOGE(TAG, "FLAC frame format doesn't match the stream's");
          return FileDecoderState::FAILED;
        default:
          ESP_LOGE(TAG, "FLAC decoder failed: %d", static_cast<int>(result));
          return FileDecoderState::FAILED;
      }
    }

    return FileDecoderState::MORE_TO_PROCESS;
  }

  bool drains_at_end() const override { return true; }
  bool has_pending_output() const override { return this->decoder_.get_pending_samples() > 0; }

 protected:
  micro_flac::FLACDecoder decoder_;
};

static AudioDecoderBackend *create_backend(const AudioHeap &heap) {
  return make_decoder_backend<FlacDecoderBackend>(heap);
}

static const AudioCodecInfo CODEC_INFO = {AudioFileType::FLAC, create_backend, nullptr};

const AudioCodecInfo *flac_codec() { return &CODEC_INFO; }

}

#endif
