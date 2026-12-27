#pragma once

#ifdef USE_ESP32

#include "audio.h"
#include "audio_codec.h"
#include "audio_transfer_buffer.h"

#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#ifdef USE_SPEAKER
#include "esphome/components/speaker/speaker.h"
#endif

#include "esp_err.h"

#ifdef USE_AUDIO_AAC_SUPPORT
// AAC comes from esp_audio_codec (via adapter for API compatibility)
#include "aac_decoder_adapter.h"
#endif

namespace esphome::audio {

enum class AudioDecoderState : uint8_t {
  DECODING = 0,  // More data is available to decode
  FINISHED,      // All file data has been decoded and transferred
  FAILED,        // Encountered an error
};

class AudioDecoder {
  /*
   * @brief Class that facilitates decoding an audio file.
   * The audio file is read from a source (ring buffer or const data pointer), decoded, and sent to an audio sink
   * (ring buffer, speaker component, or callback).
   */
 public:
  /// @brief Allocates the output transfer buffer and stores the input buffer size for later use by add_source()
  /// @param input_buffer_size Soft cap on the bytes a ring buffer source exposes per fill, in bytes.
  /// @param output_buffer_size Size of the output transfer buffer in bytes.
  /// @param heap Where its objects (sources, transfer buffer, codec decoders) come from; unset: new.
  AudioDecoder(size_t input_buffer_size, size_t output_buffer_size, const AudioHeap &heap = {});

  ~AudioDecoder();

  /// @brief Adds a source ring buffer for raw file data. Shares ownership of the ring buffer via a shared_ptr.
  /// The decoder reads directly from the ring buffer's internal storage with a zero-copy RingBufferAudioSource.
  /// @param input_ring_buffer weak_ptr of the source ring buffer to read from
  /// @return ESP_OK if successful, ESP_ERR_INVALID_ARG if the ring buffer is expired or the buffer size is zero
  esp_err_t add_source(std::weak_ptr<ring_buffer::RingBuffer> &input_ring_buffer);

  /// @brief Adds a sink ring buffer for decoded audio. Takes ownership of the ring buffer in a shared_ptr.
  /// @param output_ring_buffer weak_ptr of a shared_ptr of the sink ring buffer to transfer ownership
  /// @return ESP_OK if successful, ESP_ERR_NO_MEM if the transfer buffer wasn't allocated
  esp_err_t add_sink(std::weak_ptr<ring_buffer::RingBuffer> &output_ring_buffer);

#ifdef USE_SPEAKER
  /// @brief Adds a sink speaker for decoded audio.
  /// @param speaker pointer to speaker component
  /// @return ESP_OK if successful, ESP_ERR_NO_MEM if the transfer buffer wasn't allocated
  esp_err_t add_sink(speaker::Speaker *speaker);
#endif

  /// @brief Adds a const data pointer as the source for raw file data. Does not allocate a transfer buffer.
  /// @param data_pointer Pointer to the const audio data (e.g., stored in flash memory)
  /// @param length Size of the data in bytes
  /// @return ESP_OK
  esp_err_t add_source(const uint8_t *data_pointer, size_t length);

  /// @brief Adds a callback as the sink for decoded audio.
  /// @param callback Pointer to the AudioSinkCallback implementation
  /// @return ESP_OK if successful, ESP_ERR_NO_MEM if the transfer buffer wasn't allocated
  esp_err_t add_sink(AudioSinkCallback *callback);

  /// @brief Sets up decoding the file
  /// @param audio_file_type AudioFileType of the file
  /// @return ESP_OK if successful, ESP_ERR_NO_MEM if the transfer buffers fail to allocate, or ESP_ERR_NOT_SUPPORTED if
  /// the format isn't supported.
  esp_err_t start(AudioFileType audio_file_type);

  /// @brief Decodes audio from the ring buffer source and writes to the sink.
  /// @param stop_gracefully If true, it indicates the file source is finished. The decoder will decode all the
  /// remaining data and then finish.
  /// @return AudioDecoderState
  AudioDecoderState decode(bool stop_gracefully);

  /// @brief Gets the audio stream information, if it has been decoded from the files header
  /// @return optional<AudioStreamInfo> with the audio information. If not available yet, returns no value.
  const optional<audio::AudioStreamInfo> &get_audio_stream_info() const { return this->audio_stream_info_; }

  /// @brief Returns the duration of audio (in milliseconds) decoded and sent to the sink
  /// @return Duration of decoded audio in milliseconds
  uint32_t get_playback_ms() const { return this->playback_ms_; }

  /// @brief Pauses sending resampled audio to the sink. If paused, it will continue to process internal buffers.
  /// @param pause_state If true, audio data is not sent to the sink.
  void set_pause_output_state(bool pause_state) { this->pause_output_ = pause_state; }

  /// @brief Drops decoded audio not yet written to the sink (e.g. before decoding a new position of a stream).
  void discard_output() {
    if (this->output_transfer_buffer_ != nullptr)
      this->output_transfer_buffer_->decrease_buffer_length(this->output_transfer_buffer_->available());
  }

 protected:
#ifdef USE_AUDIO_AAC_SUPPORT
  FileDecoderState decode_aac_();
  AudioObjectPtr<esp_audio_codec_adapter::AACDecoder> aac_decoder_;
#endif
  void release_backend_();
  bool drains_at_end_() const { return this->backend_ != nullptr && this->backend_->drains_at_end(); }
  bool has_pending_output_() const { return this->backend_ != nullptr && this->backend_->has_pending_output(); }

  AudioDecoderBackend *backend_{nullptr};
  const AudioCodecInfo *codec_{nullptr};

  AudioObjectPtr<AudioReadableBuffer> input_buffer_;
  AudioObjectPtr<AudioSinkTransferBuffer> output_transfer_buffer_;

  AudioFileType audio_file_type_{AudioFileType::NONE};
  optional<AudioStreamInfo> audio_stream_info_{};

  size_t input_buffer_size_{0};
  size_t free_buffer_required_{0};
  AudioHeap heap_{};

  uint32_t potentially_failed_count_{0};
  RateLimiter<10000> resync_warning_;  // Corrupt data can take an error every few bytes; warn at most every 10 s
  uint32_t accumulated_frames_written_{0};
  uint32_t playback_ms_{0};

  bool end_of_file_{false};

  bool pause_output_{false};
};
}  // namespace esphome::audio

#endif
