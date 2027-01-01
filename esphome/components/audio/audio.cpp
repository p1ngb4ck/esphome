#include "audio.h"

#ifdef USE_ESP32
#include "audio_codec.h"
#endif

#include "esphome/core/helpers.h"

#include <cstring>

namespace esphome::audio {

static bool can_decode(AudioFileType type) {
#ifdef USE_AUDIO_AAC_SUPPORT
  if (type == AudioFileType::AAC)
    return true;
#endif
#ifdef USE_ESP32
  return audio_codec_available(type);
#else
  return false;
#endif
}

// Euclidean's algorithm for finding the greatest common divisor
static uint32_t gcd(uint32_t a, uint32_t b) {
  while (b != 0) {
    uint32_t t = b;
    b = a % b;
    a = t;
  }
  return a;
}

AudioStreamInfo::AudioStreamInfo(uint8_t bits_per_sample, uint8_t channels, uint32_t sample_rate)
    : bits_per_sample_(bits_per_sample), channels_(channels), sample_rate_(sample_rate) {
  this->ms_sample_rate_gcd_ = gcd(1000, this->sample_rate_);
  this->bytes_per_sample_ = (this->bits_per_sample_ + 7) / 8;
}

uint32_t AudioStreamInfo::frames_to_microseconds(uint32_t frames) const {
  // In 64 bits: frames * 1000000 overflows 32 bits above 4294 frames, about 90 ms at 48 kHz.
  return (static_cast<uint64_t>(frames) * 1000000 + (this->sample_rate_ >> 1)) / this->sample_rate_;
}

uint32_t AudioStreamInfo::frames_to_milliseconds_with_remainder(uint32_t *total_frames) const {
  uint32_t unprocessable_frames = *total_frames % (this->sample_rate_ / this->ms_sample_rate_gcd_);
  uint32_t frames_for_ms_calculation = *total_frames - unprocessable_frames;

  uint32_t playback_ms = (static_cast<uint64_t>(frames_for_ms_calculation) * 1000) / this->sample_rate_;
  *total_frames = unprocessable_frames;
  return playback_ms;
}

bool AudioStreamInfo::operator==(const AudioStreamInfo &rhs) const {
  return (this->bits_per_sample_ == rhs.get_bits_per_sample()) && (this->channels_ == rhs.get_channels()) &&
         (this->sample_rate_ == rhs.get_sample_rate());
}

const char *audio_file_type_to_string(AudioFileType file_type) {
  switch (file_type) {
    case AudioFileType::AAC:
      return "AAC";
    case AudioFileType::FLAC:
      return "FLAC";
    case AudioFileType::MP3:
      return "MP3";
    case AudioFileType::OPUS:
      return "OPUS";
    case AudioFileType::WAV:
      return "WAV";
    default:
      return "unknown";
  }
}

AudioFileType detect_audio_file_type(const char *content_type, const char *url) {
  // Try Content-Type header first
  if (content_type != nullptr && content_type[0] != '\0') {
    if ((strcasecmp(content_type, "mp3") == 0 || strcasecmp(content_type, "audio/mp3") == 0 ||
         strcasecmp(content_type, "audio/mpeg") == 0) &&
        can_decode(AudioFileType::MP3)) {
      return AudioFileType::MP3;
    }
    if (strcasecmp(content_type, "audio/wav") == 0 && can_decode(AudioFileType::WAV)) {
      return AudioFileType::WAV;
    }
    if ((strcasecmp(content_type, "audio/flac") == 0 || strcasecmp(content_type, "audio/x-flac") == 0) &&
        can_decode(AudioFileType::FLAC)) {
      return AudioFileType::FLAC;
    }
    // Match "audio/ogg" with a codecs parameter containing "opus"
    // Valid forms: audio/ogg;codecs=opus, audio/ogg; codecs="opus", etc.
    // Plain "audio/ogg" without opus is not matched (almost always Ogg Vorbis)
    if (strncasecmp(content_type, "audio/ogg", 9) == 0 && str_endswith_ignore_case(content_type + 9, "opus") &&
        can_decode(AudioFileType::OPUS)) {
      return AudioFileType::OPUS;
    }
  }

  // Fallback to URL extension
  if (url != nullptr && url[0] != '\0') {
    if (str_endswith_ignore_case(url, ".wav") && can_decode(AudioFileType::WAV)) {
      return AudioFileType::WAV;
    }
    if (str_endswith_ignore_case(url, ".mp3") && can_decode(AudioFileType::MP3)) {
      return AudioFileType::MP3;
    }
    if (str_endswith_ignore_case(url, ".flac") && can_decode(AudioFileType::FLAC)) {
      return AudioFileType::FLAC;
    }
    if ((str_endswith_ignore_case(url, ".opus") || str_endswith_ignore_case(url, ".ogg")) &&
        can_decode(AudioFileType::OPUS)) {
      return AudioFileType::OPUS;
    }
#ifdef USE_AUDIO_AAC_SUPPORT
    if (str_endswith_ignore_case(url, ".aac") || str_endswith_ignore_case(url, ".m4a")) {
      return AudioFileType::AAC;
    }
#endif
  }

  return AudioFileType::NONE;
}

static inline int32_t read_sample(const uint8_t *p, size_t bytes) {
  switch (bytes) {
    case 2:
      return static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 16 | static_cast<uint32_t>(p[1]) << 24);
    case 3:
      return static_cast<int32_t>(static_cast<uint32_t>(p[0]) << 8 | static_cast<uint32_t>(p[1]) << 16 |
                                  static_cast<uint32_t>(p[2]) << 24);
    default:
      return static_cast<int32_t>(static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
                                  static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24);
  }
}

static inline void write_sample(uint8_t *p, int32_t value, size_t bytes) {
  const uint32_t v = static_cast<uint32_t>(value);
  for (size_t i = 0; i < bytes; i++)
    p[i] = static_cast<uint8_t>(v >> (32 - 8 * (bytes - i)));
}

static void convert_frame(const uint8_t *src, uint8_t *dst, uint8_t in_ch, uint8_t out_ch, size_t bytes) {
  int32_t in[MAX_MIXED_CHANNELS];
  for (uint8_t c = 0; c < in_ch; c++)
    in[c] = read_sample(src + c * bytes, bytes);
  if (out_ch == 1) {
    int64_t sum = 0;
    for (uint8_t c = 0; c < in_ch; c++)
      sum += in[c];
    write_sample(dst, static_cast<int32_t>(sum / in_ch), bytes);
    return;
  }
  for (uint8_t c = 0; c < out_ch; c++)
    write_sample(dst + c * bytes, in[c % in_ch], bytes);
}

void convert_channels(const uint8_t *src, uint8_t *dst, uint32_t frames, uint8_t in_ch, uint8_t out_ch,
                      size_t bytes) {
  const size_t in_frame = in_ch * bytes;
  const size_t out_frame = out_ch * bytes;
  if (out_frame <= in_frame) {
    for (uint32_t f = 0; f < frames; f++)
      convert_frame(src + f * in_frame, dst + f * out_frame, in_ch, out_ch, bytes);
  } else {
    for (uint32_t f = frames; f-- > 0;)
      convert_frame(src + f * in_frame, dst + f * out_frame, in_ch, out_ch, bytes);
  }
}

}  // namespace esphome::audio
