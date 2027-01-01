#include "audio_decoder.h"

#ifdef USE_ESP32

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>

namespace esphome::audio {

ESPHOME_LOG_TAG(TAG, "audio.decoder");

static const uint32_t READ_WRITE_TIMEOUT_MS = 20;  // Timeout for transferring audio data

// Max consecutive decode iterations that consume input but produce no output; e.g., skipping a large metadata block,
// before yielding and returning.
static const uint8_t MAX_NO_OUTPUT_ITERATIONS = 32;

static const uint32_t MAX_POTENTIALLY_FAILED_COUNT = 10;

#ifdef USE_AUDIO_AAC_SUPPORT
// Widest frame this configuration declares, from codegen. Unlike FLAC, MP3 and Opus, AAC has
// no header pass here: the buffer is sized at start(), before anything of the stream has been
// read, so the count comes from the configuration rather than from the file.
static const uint8_t MAX_DECODED_CHANNELS = AUDIO_MAX_CHANNELS;
#endif

AudioDecoder::AudioDecoder(size_t input_buffer_size, size_t output_buffer_size, const AudioHeap &heap)
    : input_buffer_size_(input_buffer_size), heap_(heap) {
  this->output_transfer_buffer_ = AudioSinkTransferBuffer::create(output_buffer_size, heap);
}

AudioDecoder::~AudioDecoder() { this->release_backend_(); }

void AudioDecoder::release_backend_() {
  if (this->backend_ != nullptr) {
    if (this->heap_.is_set()) {
      this->backend_->~AudioDecoderBackend();
      this->heap_.release(this->backend_);
    } else {
      delete this->backend_;
    }
    this->backend_ = nullptr;
  }
  if (this->codec_ != nullptr) {
    this->codec_ = nullptr;
    audio_codec_release(this->audio_file_type_);
  }
}

esp_err_t AudioDecoder::add_source(std::weak_ptr<ring_buffer::RingBuffer> &input_ring_buffer) {
  // Zero-copy source reading directly from the ring buffer's internal storage. Raw file data is byte
  // aligned, so no frame alignment is required.
  auto source = RingBufferAudioSource::create(input_ring_buffer.lock(), this->input_buffer_size_, 1,
                                              this->heap_);
  if (source == nullptr) {
    // create() only returns nullptr for invalid arguments (expired ring buffer or zero buffer size)
    return ESP_ERR_INVALID_ARG;
  }
  this->input_buffer_ = std::move(source);
  return ESP_OK;
}

esp_err_t AudioDecoder::add_source(const uint8_t *data_pointer, size_t length) {
  auto source = make_audio_object<ConstAudioSourceBuffer>(this->heap_);
  if (source == nullptr) {
    return ESP_ERR_NO_MEM;
  }
  source->set_data(data_pointer, length);
  this->input_buffer_ = std::move(source);
  return ESP_OK;
}

esp_err_t AudioDecoder::add_sink(std::weak_ptr<ring_buffer::RingBuffer> &output_ring_buffer) {
  if (this->output_transfer_buffer_ != nullptr) {
    this->output_transfer_buffer_->set_sink(output_ring_buffer);
    return ESP_OK;
  }
  return ESP_ERR_NO_MEM;
}

#ifdef USE_SPEAKER
esp_err_t AudioDecoder::add_sink(speaker::Speaker *speaker) {
  if (this->output_transfer_buffer_ != nullptr) {
    this->output_transfer_buffer_->set_sink(speaker);
    return ESP_OK;
  }
  return ESP_ERR_NO_MEM;
}
#endif

esp_err_t AudioDecoder::add_sink(AudioSinkCallback *callback) {
  if (this->output_transfer_buffer_ != nullptr) {
    this->output_transfer_buffer_->set_sink(callback);
    return ESP_OK;
  }
  return ESP_ERR_NO_MEM;
}

esp_err_t AudioDecoder::start(AudioFileType audio_file_type) {
  if (this->output_transfer_buffer_ == nullptr) {
    return ESP_ERR_NO_MEM;
  }

  this->release_backend_();
  this->audio_file_type_ = audio_file_type;

  this->potentially_failed_count_ = 0;
  this->end_of_file_ = false;

  switch (this->audio_file_type_) {
#ifdef USE_AUDIO_AAC_SUPPORT
    case AudioFileType::AAC:
      this->aac_decoder_ = make_audio_object<esp_audio_codec_adapter::AACDecoder>(this->heap_);
      if (this->aac_decoder_ == nullptr) {
        return ESP_ERR_NO_MEM;
      }

      // AAC typically has 1024 samples per frame
      this->free_buffer_required_ =
          1024 * sizeof(int16_t) * MAX_DECODED_CHANNELS;  // samples * size per sample * channels

      // Reallocate the output transfer buffer to the smallest necessary size
      this->output_transfer_buffer_->reallocate(this->free_buffer_required_);
      break;
#endif
    case AudioFileType::NONE:
      return ESP_ERR_NOT_SUPPORTED;
    default: {
      const AudioCodecInfo *codec = audio_codec_acquire(this->audio_file_type_);
      if (codec == nullptr) {
        return ESP_ERR_NOT_SUPPORTED;
      }
      this->codec_ = codec;
      this->backend_ = codec->create(this->heap_);
      if (this->backend_ == nullptr) {
        this->release_backend_();
        return ESP_ERR_NO_MEM;
      }
      AudioDecoderIO io{this->input_buffer_.get(), this->output_transfer_buffer_.get(), &this->audio_stream_info_,
                        &this->free_buffer_required_};
      return this->backend_->start(io);
    }
  }

  return ESP_OK;
}

AudioDecoderState AudioDecoder::decode(bool stop_gracefully) {
  if (this->input_buffer_ == nullptr) {
    return AudioDecoderState::FAILED;
  }

  if (this->backend_ != nullptr && !audio_codec_registered(this->codec_)) {
    return AudioDecoderState::FAILED;
  }

  if (stop_gracefully) {
    if (this->output_transfer_buffer_->available() == 0) {
      if (this->end_of_file_) {
        // The file decoder indicates it reached the end of file
        return AudioDecoderState::FINISHED;
      }

      if (!this->input_buffer_->has_buffered_data() && !this->drains_at_end_() && !this->has_pending_output_()) {
        // If all the internal buffers are empty, the decoding is done
        return AudioDecoderState::FINISHED;
      }
    }
  }

  if (this->potentially_failed_count_ > MAX_POTENTIALLY_FAILED_COUNT) {
    if (stop_gracefully) {
      // No more new data is going to come in, so decoding is done
      return AudioDecoderState::FINISHED;
    }
    return AudioDecoderState::FAILED;
  }

  FileDecoderState state = FileDecoderState::MORE_TO_PROCESS;
  uint8_t no_output_iterations = 0;

  while (state == FileDecoderState::MORE_TO_PROCESS) {
    // Transfer decoded out
    if (!this->pause_output_) {
      // Never shift the data in the output transfer buffer to avoid unnecessary, slow data moves
      size_t bytes_written =
          this->output_transfer_buffer_->transfer_data_to_sink(pdMS_TO_TICKS(READ_WRITE_TIMEOUT_MS), false);

      if (this->audio_stream_info_.has_value()) {
        this->accumulated_frames_written_ += this->audio_stream_info_.value().bytes_to_frames(bytes_written);
        this->playback_ms_ +=
            this->audio_stream_info_.value().frames_to_milliseconds_with_remainder(&this->accumulated_frames_written_);
      }

      if ((bytes_written > 0) && (this->output_transfer_buffer_->available() == 0)) {
        // All decoded audio has been flushed to the sink; return so the caller can react to stop/pause before
        // decoding the next batch
        return AudioDecoderState::DECODING;
      }
    } else {
      // If paused, block to avoid wasting CPU resources
      delay(READ_WRITE_TIMEOUT_MS);
    }

    if (this->output_transfer_buffer_->available() > 0) {
      // Output transfer buffer indicates backpressure, return so caller can handle other events;
      // e.g., stop/pause, before trying again
      return AudioDecoderState::DECODING;
    }

    // Reaching here means no decoded output is pending (any would have returned above). Bounds long no-output
    // stretches; e.g., skipping a large metadata block, so a source that keeps the ring buffer full can't spin this
    // loop without yielding and trip the watchdog. The delay yields allowing other tasks to feed the watchdog and
    // the return keeps stop/pause responsive.
    if (++no_output_iterations >= MAX_NO_OUTPUT_ITERATIONS) {
      delay(1);
      return AudioDecoderState::DECODING;
    }

    // Expose the next chunk of file data. Every decoder buffers internally and consumes only what it
    // processed, so the source does not need to accumulate or stitch chunks across fill() calls.
    const bool pending = this->has_pending_output_();
    this->input_buffer_->fill(pending ? 0 : pdMS_TO_TICKS(READ_WRITE_TIMEOUT_MS));

    const size_t available_before_decode = this->input_buffer_->available();

    // Once the input has ended, a codec that drains is still called with no input, and reports END_OF_FILE when it
    // has nothing left. Decided after the fill, which waits for input the reader may still be handing over.
    const bool drain = available_before_decode == 0 && stop_gracefully && !this->input_buffer_->has_buffered_data() &&
                       this->drains_at_end_();

    if (available_before_decode == 0 && !drain && !pending) {
      // No data to decode, attempt to get more data next time
      state = FileDecoderState::IDLE;
    } else {
      switch (this->audio_file_type_) {
#ifdef USE_AUDIO_AAC_SUPPORT
        case AudioFileType::AAC:
          state = this->decode_aac_();
          break;
#endif
        case AudioFileType::NONE:
          state = FileDecoderState::IDLE;
          break;
        default:
          if (this->backend_ != nullptr) {
            AudioDecoderIO io{this->input_buffer_.get(), this->output_transfer_buffer_.get(),
                              &this->audio_stream_info_, &this->free_buffer_required_};
            state = this->backend_->decode(io);
          } else {
            state = FileDecoderState::IDLE;
          }
          break;
      }
    }

    if (state == FileDecoderState::POTENTIALLY_FAILED) {
      // An error that consumed input skipped past bad data, which is progress; resyncing through a corrupt
      // stretch can take an error every few bytes. Keep looping so the no-output bound above still yields.
      if (this->input_buffer_->available() < available_before_decode) {
        this->potentially_failed_count_ = 0;
        state = FileDecoderState::MORE_TO_PROCESS;
        if (this->resync_warning_.allow(millis())) {
          ESP_LOGW(TAG, "Skipping corrupt audio data");
        }
      } else {
        ++this->potentially_failed_count_;
      }
    } else if (state == FileDecoderState::END_OF_FILE) {
      if (!this->audio_stream_info_.has_value()) {
        // The input ended before a header or any audio: it held no stream
        return AudioDecoderState::FAILED;
      }
      this->end_of_file_ = true;
    } else if (state == FileDecoderState::FAILED) {
      return AudioDecoderState::FAILED;
    } else if (state == FileDecoderState::MORE_TO_PROCESS) {
      // Reset the failsafe only when the iteration made forward progress: input was consumed or output was
      // produced (output_transfer_buffer_ is drained empty above, so any available bytes are new). A
      // MORE_TO_PROCESS that neither consumes input nor produces output means the decoder is stalled; count it
      // toward the failsafe so a stuck stream eventually surfaces as FAILED instead of looping forever.
      if ((this->input_buffer_->available() < available_before_decode) ||
          (this->output_transfer_buffer_->available() > 0)) {
        this->potentially_failed_count_ = 0;
      } else {
        ++this->potentially_failed_count_;
      }
    }
  }
  return AudioDecoderState::DECODING;
}

#ifdef USE_AUDIO_AAC_SUPPORT
FileDecoderState AudioDecoder::decode_aac_() {
  // AAC decoder processes frames from the input buffer
  const uint8_t *buffer_start = this->input_buffer_->data();
  size_t buffer_length = this->input_buffer_->available();

  // Decode AAC frame
  auto result = this->aac_decoder_->decode_frame(buffer_start, buffer_length,
                                                 (int16_t *) this->output_transfer_buffer_->get_buffer_end(),
                                                 this->output_transfer_buffer_->free());

  if (result.status == esp_audio_codec_adapter::AAC_DECODER_SUCCESS) {
    // Update buffers
    this->input_buffer_->consume(result.bytes_consumed);
    this->output_transfer_buffer_->increase_buffer_length(result.output_samples * sizeof(int16_t));

    // Extract audio stream info on first successful decode
    if (!this->audio_stream_info_.has_value() && result.sample_rate > 0) {
      this->audio_stream_info_ =
          audio::AudioStreamInfo(16, result.channels, result.sample_rate);  // AAC outputs 16-bit PCM
    }

    return FileDecoderState::MORE_TO_PROCESS;
  } else if (result.status == esp_audio_codec_adapter::AAC_DECODER_OUT_OF_DATA) {
    // Need more data
    return FileDecoderState::IDLE;
  } else if (result.status == esp_audio_codec_adapter::AAC_DECODER_SYNC_ERROR) {
    // Recoverable sync error, skip some data and try again
    this->input_buffer_->consume(std::min(buffer_length, (size_t) 1));
    return FileDecoderState::POTENTIALLY_FAILED;
  } else {
    // Serious error
    return FileDecoderState::FAILED;
  }
}
#endif

}  // namespace esphome::audio

#endif
